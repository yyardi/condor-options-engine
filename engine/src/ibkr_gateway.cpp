#include "condor/ibkr_gateway.h"

#include "condor/ibkr_order_flow.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

// IB TWS API (global namespace). condor::Order and ::Order coexist in this
// file, so IB types are always written fully qualified.
#include "CommonDefs.h"
#include "Contract.h"
#include "Decimal.h"
#include "DefaultEWrapper.h"
#include "EClientSocket.h"
#include "EReader.h"
#include "EReaderOSSignal.h"
#include "Execution.h"
#include "Order.h"
#include "OrderCancel.h"

namespace condor {
namespace {

Timestamp now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// "20261106" (IB) <-> "2026-11-06" (interface.md)
std::string ib_to_iso(const std::string& ib_date) {
    if (ib_date.size() != 8) return ib_date;
    return ib_date.substr(0, 4) + "-" + ib_date.substr(4, 2) + "-" + ib_date.substr(6, 2);
}
int days_to_expiry(const std::string& ib_date) {
    if (ib_date.size() != 8) return 0;
    const std::chrono::year_month_day ymd{
        std::chrono::year(std::stoi(ib_date.substr(0, 4))),
        std::chrono::month(static_cast<unsigned>(std::stoi(ib_date.substr(4, 2)))),
        std::chrono::day(static_cast<unsigned>(std::stoi(ib_date.substr(6, 2))))};
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    return static_cast<int>((std::chrono::sys_days(ymd) - today).count());
}

::Contract stock_contract(const std::string& underlying) {
    ::Contract c;
    c.symbol = underlying;
    c.secType = "STK";
    c.exchange = "SMART";
    c.currency = "USD";
    return c;
}

std::optional<double> unset_to_null(double value) {
    if (value == UNSET_DOUBLE || value == DBL_MAX) return std::nullopt;
    return value;
}

// conid lookup key for one option leg
std::string leg_key(const std::string& underlying, const std::string& iso_expiry,
                    std::int64_t strike_units, Right right) {
    return underlying + "|" + iso_expiry + "|" + std::to_string(strike_units) + "|" +
           std::string(to_string(right));
}

// Without a paid data subscription TWS sends quotes under the DELAYED_* tick
// types. Fold them onto the live ones so the handlers have one set of cases.
::TickType live_tick(::TickType field) {
    switch (field) {
        case DELAYED_BID: return BID;
        case DELAYED_ASK: return ASK;
        case DELAYED_LAST: return LAST;
        case DELAYED_CLOSE: return CLOSE;
        case DELAYED_BID_SIZE: return BID_SIZE;
        case DELAYED_ASK_SIZE: return ASK_SIZE;
        case DELAYED_MODEL_OPTION_COMPUTATION: return MODEL_OPTION;
        case DELAYED_BID_OPTION_COMPUTATION: return BID_OPTION_COMPUTATION;
        case DELAYED_ASK_OPTION_COMPUTATION: return ASK_OPTION_COMPUTATION;
        case DELAYED_LAST_OPTION_COMPUTATION: return LAST_OPTION_COMPUTATION;
        default: return field;
    }
}

}  // namespace

struct IbkrGateway::Impl : DefaultEWrapper {
    explicit Impl(IbkrConfig cfg)
        : config(std::move(cfg)), signal(1000 /*ms wait timeout*/), client(this, &signal) {}

    ~Impl() override { shutdown(); }

    // ---- wiring -----------------------------------------------------------
    IbkrConfig config;
    EReaderOSSignal signal;
    EClientSocket client;
    std::unique_ptr<EReader> reader;
    std::thread msg_thread;
    std::vector<std::thread> chain_threads;
    std::atomic<bool> running{false};
    GatewayListener* listener = nullptr;

    std::mutex mutex;
    std::condition_variable cv;

    // ---- request/response state (all guarded by mutex) ---------------------
    std::atomic<int> next_req_id{1000};
    int next_order_id = -1;  // from nextValidId

    std::map<int, std::vector<::ContractDetails>> contract_results;
    std::set<int> contract_done;

    struct OptParamsRow {
        std::string exchange;
        std::set<std::string> expirations;  // "YYYYMMDD"
        std::set<double> strikes;
    };
    std::map<int, std::vector<OptParamsRow>> opt_params;
    std::set<int> opt_params_done;

    // streaming underlying ticks, one per subscribed underlying
    struct StockTicks {
        std::string underlying;
        Money bid, ask, last;
        int32_t bid_size = 0, ask_size = 0;
    };
    std::map<int, StockTicks> stock_ticks;  // req id -> state

    // one in-flight snapshot row
    struct SnapshotRow {
        Money strike;
        Right right = Right::CALL;
        std::optional<Money> bid, ask;
        std::optional<double> iv, delta, gamma, vega, theta;
        bool has_model_greeks = false;
        bool done = false;
    };
    std::map<int, SnapshotRow> snapshot_rows;  // req id -> row

    std::map<std::string, int> leg_conids;  // leg_key() -> conid
    bool reported_no_subscription = false;  // error 354 is printed once

    struct LiveOrder {
        std::string engine_id;
        IbkrOrderTracker tracker;
    };
    std::map<int, LiveOrder> live_orders;            // IB order id -> state
    std::map<std::string, int> ib_id_by_engine_id;
    IbkrFillAggregator fills;

    // The vendored EClientSocket buffers sends without a lock, so every call
    // into the IB client goes through this mutex. Order: take `mutex` before
    // `send_mutex` when both are needed; never wait on `cv` holding it.
    std::mutex send_mutex;

    int request_id() { return next_req_id++; }

    // Waits for pred, a timeout, or shutdown. Callers re-check running.
    template <typename Predicate>
    bool wait_for(std::unique_lock<std::mutex>& lock, Predicate pred) {
        return cv.wait_for(lock, std::chrono::milliseconds(config.request_timeout_ms),
                           [&] { return !running || pred(); });
    }

    // ---- lifecycle ----------------------------------------------------------
    bool connect() {
        if (!client.eConnect(config.host.c_str(), config.port, config.client_id, false))
            return false;
        running = true;
        reader = std::make_unique<EReader>(&client, &signal);
        reader->start();
        msg_thread = std::thread([this] {
            while (running && client.isConnected()) {
                signal.waitForSignal();
                if (running) reader->processMsgs();
            }
        });
        // wait for TWS to hand out order ids; connection works without it,
        // submit() just rejects until it arrives
        {
            std::unique_lock<std::mutex> lock(mutex);
            wait_for(lock, [this] { return next_order_id > 0; });
        }
        // Only after the first reply: a request sent before the handshake
        // finishes makes TWS drop the session.
        std::lock_guard<std::mutex> send_lock(send_mutex);
        client.reqMarketDataType(config.market_data_type);
        return true;
    }

    void shutdown() {
        running = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            cv.notify_all();  // release any pipeline thread stuck in wait_for
        }
        if (client.isConnected()) client.eDisconnect();
        signal.issueSignal();
        if (msg_thread.joinable()) msg_thread.join();
        for (std::thread& t : chain_threads)
            if (t.joinable()) t.join();
        chain_threads.clear();
    }

    // ---- market data pipeline (runs on its own thread per underlying) -------
    void run_market_data(const std::string& underlying) {
        // 1. resolve the underlying conid
        const int conid = resolve_underlying_conid(underlying);
        if (conid == 0) {
            std::fprintf(stderr, "IbkrGateway: could not resolve %s\n", underlying.c_str());
            return;
        }

        // 2. stream underlying ticks
        const int tick_req = request_id();
        {
            std::lock_guard<std::mutex> lock(mutex);
            stock_ticks[tick_req].underlying = underlying;
        }
        {
            std::lock_guard<std::mutex> send_lock(send_mutex);
            client.reqMktData(tick_req, stock_contract(underlying), "", false, false, nullptr);
        }

        // 3. option chain parameters -> the expiry to publish
        const std::string expiry_ib = pick_expiry(underlying, conid);
        if (!running) return;
        if (expiry_ib.empty()) {
            std::fprintf(stderr, "IbkrGateway: no option expiries for %s\n", underlying.c_str());
            return;
        }

        // 4. wait for a spot price, then pick strikes around it
        const Money spot = wait_for_spot(tick_req);
        if (!running) return;
        if (spot.units == 0) {
            std::fprintf(stderr, "IbkrGateway: no price for %s\n", underlying.c_str());
            return;
        }

        // 5. conids for every option of that expiry; keep the window we want
        std::vector<std::pair<Money, Right>> window;  // (strike, right), sorted
        if (!discover_option_conids(underlying, expiry_ib, spot, window) || window.empty()) {
            if (running) {
                std::fprintf(stderr, "IbkrGateway: no option contracts for %s %s\n",
                             underlying.c_str(), expiry_ib.c_str());
            }
            return;
        }

        // 6. snapshot loop
        while (running) {
            emit_chain_snapshot(underlying, expiry_ib, window, tick_req);
            for (int waited = 0; running && waited < config.snapshot_interval_ms; waited += 100)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }

    int resolve_underlying_conid(const std::string& underlying) {
        const int req = request_id();
        {
            std::lock_guard<std::mutex> send_lock(send_mutex);
            client.reqContractDetails(req, stock_contract(underlying));
        }
        std::unique_lock<std::mutex> lock(mutex);
        if (!wait_for(lock, [&] { return contract_done.count(req) > 0; })) return 0;
        const auto& results = contract_results[req];
        return results.empty() ? 0 : results.front().contract.conId;
    }

    std::string pick_expiry(const std::string& underlying, int conid) {
        const int req = request_id();
        {
            std::lock_guard<std::mutex> send_lock(send_mutex);
            client.reqSecDefOptParams(req, underlying, "", "STK", conid);
        }
        std::unique_lock<std::mutex> lock(mutex);
        if (!wait_for(lock, [&] { return opt_params_done.count(req) > 0; })) return {};
        const auto& rows = opt_params[req];
        const OptParamsRow* chosen = nullptr;
        for (const auto& row : rows)
            if (row.exchange == "SMART") chosen = &row;
        if (!chosen && !rows.empty()) chosen = &rows.front();
        if (!chosen) return {};
        // expirations are "YYYYMMDD", so lexicographic order is date order
        const std::string today = [] {
            char buf[16];
            const auto t = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm tm_utc{};
            gmtime_r(&t, &tm_utc);
            std::strftime(buf, sizeof buf, "%Y%m%d", &tm_utc);
            return std::string(buf);
        }();
        std::string best;
        for (const std::string& expiry : chosen->expirations) {
            if (expiry < today) continue;
            if (best.empty()) best = expiry;
            if (config.target_dte <= 0) {
                if (expiry < best) best = expiry;
            } else if (std::abs(days_to_expiry(expiry) - config.target_dte) <
                       std::abs(days_to_expiry(best) - config.target_dte)) {
                best = expiry;
            }
        }
        return best;
    }

    Money wait_for_spot(int tick_req) {
        std::unique_lock<std::mutex> lock(mutex);
        wait_for(lock, [&] {
            const StockTicks& t = stock_ticks[tick_req];
            return t.last.units > 0 || (t.bid.units > 0 && t.ask.units > 0);
        });
        const StockTicks& t = stock_ticks[tick_req];
        if (t.last.units > 0) return t.last;
        if (t.bid.units > 0 && t.ask.units > 0) return Money{(t.bid.units + t.ask.units) / 2};
        return Money{0};
    }

    bool discover_option_conids(const std::string& underlying, const std::string& expiry_ib,
                                Money spot, std::vector<std::pair<Money, Right>>& window) {
        ::Contract opt;
        opt.symbol = underlying;
        opt.secType = "OPT";
        opt.exchange = "SMART";
        opt.currency = "USD";
        opt.lastTradeDateOrContractMonth = expiry_ib;
        const int req = request_id();
        {
            std::lock_guard<std::mutex> send_lock(send_mutex);
            client.reqContractDetails(req, opt);
        }

        std::unique_lock<std::mutex> lock(mutex);
        if (!wait_for(lock, [&] { return contract_done.count(req) > 0; })) return false;

        const std::string iso = ib_to_iso(expiry_ib);
        std::set<std::int64_t> strikes;
        for (const ::ContractDetails& details : contract_results[req]) {
            const ::Contract& c = details.contract;
            const auto right = parse_right(c.right.substr(0, 1));
            if (!right) continue;
            const Money strike = Money::from_double(c.strike);
            leg_conids[leg_key(underlying, iso, strike.units, *right)] = c.conId;
            const std::int64_t step = config.strike_step * Money::from_double(1.0).units;
            if (step == 0 || strike.units % step == 0) strikes.insert(strike.units);
        }
        contract_results.erase(req);

        // keep strikes_each_side around spot
        std::vector<std::int64_t> sorted(strikes.begin(), strikes.end());
        if (sorted.empty()) return false;
        const auto at_or_above = std::lower_bound(sorted.begin(), sorted.end(), spot.units);
        const auto first =
            at_or_above - std::min<std::ptrdiff_t>(config.strikes_each_side,
                                                   at_or_above - sorted.begin());
        const auto last = at_or_above + std::min<std::ptrdiff_t>(config.strikes_each_side,
                                                                 sorted.end() - at_or_above);
        for (auto it = first; it != last; ++it) {
            for (Right right : {Right::CALL, Right::PUT}) {
                if (leg_conids.count(leg_key(underlying, iso, *it, right)))
                    window.emplace_back(Money{*it}, right);
            }
        }
        return true;
    }

    void emit_chain_snapshot(const std::string& underlying, const std::string& expiry_ib,
                             const std::vector<std::pair<Money, Right>>& window, int tick_req) {
        const std::string iso = ib_to_iso(expiry_ib);
        // rows are tracked per round by req id, so concurrent subscriptions
        // never touch each other's in-flight rows
        std::vector<int> req_ids;
        for (const auto& [strike, right] : window) {
            int conid = 0;
            {
                std::lock_guard<std::mutex> lock(mutex);
                conid = leg_conids[leg_key(underlying, iso, strike.units, right)];
            }
            ::Contract by_conid;
            by_conid.conId = conid;
            by_conid.exchange = "SMART";
            const int req = request_id();
            {
                std::lock_guard<std::mutex> lock(mutex);
                SnapshotRow& row = snapshot_rows[req];
                row.strike = strike;
                row.right = right;
            }
            req_ids.push_back(req);
            std::lock_guard<std::mutex> send_lock(send_mutex);
            client.reqMktData(req, by_conid, "", true /*snapshot*/, false, nullptr);
        }

        std::unique_lock<std::mutex> lock(mutex);
        wait_for(lock, [&] {
            return std::all_of(req_ids.begin(), req_ids.end(), [&](int id) {
                const auto it = snapshot_rows.find(id);
                return it != snapshot_rows.end() && it->second.done;
            });
        });
        if (!running) return;

        ChainEvent ev;
        ev.ts = now_ns();
        ev.underlying = underlying;
        ev.expiry = iso;
        ev.dte = days_to_expiry(expiry_ib);
        const StockTicks& t = stock_ticks[tick_req];
        ev.spot = t.last.units > 0 ? t.last : Money{(t.bid.units + t.ask.units) / 2};
        for (int id : req_ids) {
            const SnapshotRow& row = snapshot_rows[id];
            if (!row.bid || !row.ask) continue;  // no two-sided quote this round
            OptionQuote q;
            q.strike = row.strike;
            q.right = row.right;
            q.bid = *row.bid;
            q.ask = *row.ask;
            q.iv = row.iv;
            q.delta = row.delta;
            q.gamma = row.gamma;
            q.vega = row.vega;
            q.theta = row.theta;
            ev.options.push_back(std::move(q));
        }
        for (int id : req_ids) snapshot_rows.erase(id);  // this round's rows only
        if (listener && !ev.options.empty()) listener->on_chain(ev);
    }

    // ---- orders -------------------------------------------------------------
    void submit(const Order& order) {
        if (!listener) throw std::logic_error("IbkrGateway: no listener set");
        std::lock_guard<std::mutex> lock(mutex);
        if (!client.isConnected()) {
            listener->on_order_reject({order.order_id, "not connected to TWS", now_ns()});
            return;
        }
        if (next_order_id <= 0) {
            listener->on_order_reject(
                {order.order_id, "no order id from TWS yet", now_ns()});
            return;
        }

        ::Contract bag;
        bag.secType = "BAG";
        bag.currency = "USD";
        bag.exchange = "SMART";
        auto legs = ::Contract::ComboLegListSPtr(new ::Contract::ComboLegList);
        std::vector<IbkrLegPlan> plans;
        for (const OrderLeg& leg : order.legs) {
            const Instrument& instrument = leg.instrument;
            bag.symbol = instrument.underlying;
            if (!instrument.expiry || !instrument.right || !instrument.strike) {
                listener->on_order_reject(
                    {order.order_id, "leg is not an option: " + instrument.underlying, now_ns()});
                return;
            }
            const std::string key = leg_key(instrument.underlying, *instrument.expiry,
                                            instrument.strike->units, *instrument.right);
            const auto it = leg_conids.find(key);
            if (it == leg_conids.end()) {
                listener->on_order_reject(
                    {order.order_id, "no conid for leg " + key + " (subscribe first)", now_ns()});
                return;
            }
            auto combo = ::ComboLegSPtr(new ::ComboLeg);
            combo->conId = it->second;
            combo->ratio = leg.ratio;
            combo->action = std::string(to_string(leg.side));
            combo->exchange = "SMART";
            legs->push_back(combo);
            plans.push_back({it->second, instrument, leg.side, order.qty * leg.ratio});
        }
        bag.comboLegs = legs;

        ::Order ib_order;
        ib_order.action = "BUY";  // leg sides carry the direction
        ib_order.orderType = "LMT";
        ib_order.tif = std::string(to_string(order.tif));
        ib_order.totalQuantity = DecimalFunctions::doubleToDecimal(order.qty);
        // IB combo convention: a net credit is a negative limit price
        ib_order.lmtPrice = order.price_type == PriceType::CREDIT
                                ? -order.limit_price.to_double()
                                : order.limit_price.to_double();

        const int ib_id = next_order_id++;
        live_orders[ib_id] = {order.order_id, IbkrOrderTracker{}};
        ib_id_by_engine_id[order.order_id] = ib_id;
        fills.start_order(order.order_id, std::move(plans));
        std::lock_guard<std::mutex> send_lock(send_mutex);
        client.placeOrder(ib_id, bag, ib_order);
    }

    void cancel(const std::string& order_id) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = ib_id_by_engine_id.find(order_id);
        if (it == ib_id_by_engine_id.end()) return;
        std::lock_guard<std::mutex> send_lock(send_mutex);
        client.cancelOrder(it->second, ::OrderCancel());
    }

    // one tracker action -> at most one listener event
    void dispatch(IbkrOrderTracker::Action action, int ib_id, const std::string& engine_id,
                  const std::string& reject_reason) {
        if (!listener) return;
        switch (action) {
            case IbkrOrderTracker::Action::Ack:
                listener->on_order_ack({engine_id, std::to_string(ib_id), now_ns()});
                break;
            case IbkrOrderTracker::Action::CancelAck:
                listener->on_cancel_ack({engine_id, now_ns()});
                break;
            case IbkrOrderTracker::Action::Reject:
                listener->on_order_reject({engine_id, reject_reason, now_ns()});
                break;
            case IbkrOrderTracker::Action::None:
                break;
        }
    }

    // ---- EWrapper callbacks (reader thread) ---------------------------------
    void nextValidId(int orderId) override {
        std::lock_guard<std::mutex> lock(mutex);
        next_order_id = orderId;
        cv.notify_all();
    }

    void contractDetails(int reqId, const ::ContractDetails& details) override {
        std::lock_guard<std::mutex> lock(mutex);
        contract_results[reqId].push_back(details);
    }

    void contractDetailsEnd(int reqId) override {
        std::lock_guard<std::mutex> lock(mutex);
        contract_done.insert(reqId);
        cv.notify_all();
    }

    void securityDefinitionOptionalParameter(int reqId, const std::string& exchange,
                                             int /*underlyingConId*/,
                                             const std::string& /*tradingClass*/,
                                             const std::string& /*multiplier*/,
                                             const std::set<std::string>& expirations,
                                             const std::set<double>& strikes) override {
        std::lock_guard<std::mutex> lock(mutex);
        opt_params[reqId].push_back({exchange, expirations, strikes});
    }

    void securityDefinitionOptionalParameterEnd(int reqId) override {
        std::lock_guard<std::mutex> lock(mutex);
        opt_params_done.insert(reqId);
        cv.notify_all();
    }

    void tickPrice(int reqId, ::TickType field, double price, const TickAttrib&) override {
        field = live_tick(field);
        std::lock_guard<std::mutex> lock(mutex);
        if (auto stock = stock_ticks.find(reqId); stock != stock_ticks.end()) {
            if (price <= 0) return;
            StockTicks& t = stock->second;
            if (field == BID) t.bid = Money::from_double(price);
            else if (field == ASK) t.ask = Money::from_double(price);
            else if (field == LAST) t.last = Money::from_double(price);
            else if (field == CLOSE && t.last.units == 0) t.last = Money::from_double(price);
            else return;
            cv.notify_all();
            if (listener && t.bid.units > 0 && t.ask.units > 0) {
                TickEvent ev;
                ev.instrument.underlying = t.underlying;
                ev.bid = t.bid;
                ev.ask = t.ask;
                ev.bid_size = t.bid_size;
                ev.ask_size = t.ask_size;
                ev.last = t.last;
                ev.ts = now_ns();
                listener->on_tick(ev);
            }
            return;
        }
        if (auto row = snapshot_rows.find(reqId); row != snapshot_rows.end()) {
            // IB sends -1 for "no quote"; a 0.00 bid is a real quote on far
            // wings and must stay in the chain
            if (field == BID && price >= 0) row->second.bid = Money::from_double(price);
            else if (field == ASK && price > 0) row->second.ask = Money::from_double(price);
        }
    }

    void tickSize(int reqId, ::TickType field, Decimal size) override {
        field = live_tick(field);
        std::lock_guard<std::mutex> lock(mutex);
        if (auto stock = stock_ticks.find(reqId); stock != stock_ticks.end()) {
            const auto value = static_cast<int32_t>(DecimalFunctions::decimalToDouble(size));
            if (field == BID_SIZE) stock->second.bid_size = value;
            else if (field == ASK_SIZE) stock->second.ask_size = value;
        }
    }

    void tickOptionComputation(int reqId, ::TickType tickType, int /*tickAttrib*/,
                               double impliedVol, double delta, double /*optPrice*/,
                               double /*pvDividend*/, double gamma, double vega, double theta,
                               double /*undPrice*/) override {
        // TWS computes greeks four ways: from its model and from the bid, ask
        // and last price. The model ones are preferred, but a snapshot often
        // ends before they arrive, so take the others until they do.
        tickType = live_tick(tickType);
        const bool model = tickType == MODEL_OPTION;
        if (!model && tickType != BID_OPTION_COMPUTATION && tickType != ASK_OPTION_COMPUTATION &&
            tickType != LAST_OPTION_COMPUTATION)
            return;
        if (!unset_to_null(delta)) return;
        std::lock_guard<std::mutex> lock(mutex);
        if (auto row = snapshot_rows.find(reqId); row != snapshot_rows.end()) {
            if (row->second.has_model_greeks && !model) return;
            row->second.has_model_greeks = model;
            row->second.iv = unset_to_null(impliedVol);
            row->second.delta = unset_to_null(delta);
            row->second.gamma = unset_to_null(gamma);
            row->second.vega = unset_to_null(vega);
            row->second.theta = unset_to_null(theta);
        }
    }

    void tickSnapshotEnd(int reqId) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (auto row = snapshot_rows.find(reqId); row != snapshot_rows.end()) {
            row->second.done = true;
            cv.notify_all();
        }
    }

    void orderStatus(int orderId, const std::string& status, Decimal /*filled*/,
                     Decimal /*remaining*/, double /*avgFillPrice*/, long long /*permId*/,
                     int /*parentId*/, double /*lastFillPrice*/, int /*clientId*/,
                     const std::string& /*whyHeld*/, double /*mktCapPrice*/) override {
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = live_orders.find(orderId);
        if (it == live_orders.end()) return;
        dispatch(it->second.tracker.on_status(status), orderId, it->second.engine_id,
                 "inactive at broker");
    }

    void execDetails(int /*reqId*/, const ::Contract& contract,
                     const ::Execution& execution) override {
        if (contract.secType == "BAG") return;  // the combo-level row duplicates the legs
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = live_orders.find(execution.orderId);
        if (it == live_orders.end() || !listener) return;

        // an execution implies the order was accepted: ack before any fill
        dispatch(it->second.tracker.on_execution(), execution.orderId, it->second.engine_id, "");

        const auto qty = static_cast<int32_t>(DecimalFunctions::decimalToDouble(execution.shares));
        if (auto event = fills.on_execution(it->second.engine_id, contract.conId,
                                            execution.execId, qty, execution.price, now_ns())) {
            listener->on_fill(*event);
        }
    }

    void error(int id, long long /*errorTimeMs*/, int errorCode, const std::string& errorString,
               const std::string& /*advancedOrderRejectJson*/) override {
        if (errorCode == 1100 || errorCode == 2110) {  // connectivity lost
            if (listener) listener->on_disconnect(errorString);
            return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        const auto it = live_orders.find(id);
        if (it != live_orders.end()) {
            dispatch(it->second.tracker.on_error(errorCode), id, it->second.engine_id,
                     std::to_string(errorCode) + ": " + errorString);
            return;
        }
        if (errorCode >= 2000 && errorCode < 3000) return;  // informational
        // "showing delayed data" notices, one per request on an account
        // without a live data subscription
        if (errorCode == 10167 || errorCode == 10090) return;
        if (errorCode == 354 && std::exchange(reported_no_subscription, true)) return;
        std::fprintf(stderr, "IbkrGateway: error id=%d code=%d %s\n", id, errorCode,
                     errorString.c_str());
    }

    void connectionClosed() override {
        const bool was_running = running.exchange(false);
        if (was_running && listener) listener->on_disconnect("TWS connection closed");
    }
};

IbkrGateway::IbkrGateway(IbkrConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}

IbkrGateway::~IbkrGateway() = default;

bool IbkrGateway::connect() { return impl_->connect(); }

void IbkrGateway::disconnect() { impl_->shutdown(); }

void IbkrGateway::subscribe(const std::string& underlying) {
    impl_->chain_threads.emplace_back(
        [impl = impl_.get(), underlying] { impl->run_market_data(underlying); });
}

void IbkrGateway::submit(const Order& order) { impl_->submit(order); }

void IbkrGateway::cancel(const std::string& order_id) { impl_->cancel(order_id); }

void IbkrGateway::set_listener(GatewayListener* listener) { impl_->listener = listener; }

}  // namespace condor
