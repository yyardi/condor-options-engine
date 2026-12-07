#include "condor/mock_gateway.h"

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace condor {
namespace {

// Greeks (and iv_rank) are written as null by strategy/replay.py when the
// mid is outside no-arbitrage bounds.
std::optional<double> optional_double(const nlohmann::json& j, const char* key) {
    const auto& value = j.at(key);
    if (value.is_null()) return std::nullopt;
    return value.get<double>();
}

ChainEvent parse_chain(const nlohmann::json& j) {
    ChainEvent ev;
    ev.ts = j.at("ts").get<std::int64_t>();
    ev.underlying = j.at("underlying").get<std::string>();
    ev.expiry = j.at("expiry").get<std::string>();
    ev.spot = Money::from_double(j.at("spot").get<double>());
    ev.dte = j.at("dte").get<int>();
    ev.iv_rank = optional_double(j, "iv_rank");

    const auto& options = j.at("options");
    ev.options.reserve(options.size());
    for (const auto& o : options) {
        OptionQuote q;
        q.strike = Money::from_double(o.at("strike").get<double>());
        const auto right_text = o.at("right").get<std::string>();
        const auto right = parse_right(right_text);
        if (!right) throw std::runtime_error("unknown right \"" + right_text + "\"");
        q.right = *right;
        q.bid = Money::from_double(o.at("bid").get<double>());
        q.ask = Money::from_double(o.at("ask").get<double>());
        q.iv = optional_double(o, "iv");
        q.delta = optional_double(o, "delta");
        q.gamma = optional_double(o, "gamma");
        q.vega = optional_double(o, "vega");
        q.theta = optional_double(o, "theta");
        ev.options.push_back(std::move(q));
    }
    return ev;
}

// Truncates toward zero when bid + ask is an odd number of $0.0001 units.
Money mid(const OptionQuote& quote) { return Money{(quote.bid.units + quote.ask.units) / 2}; }

// The quote for one option leg in this chain, if the chain carries it.
const OptionQuote* find_quote(const ChainEvent& chain, const Instrument& instrument) {
    if (!instrument.expiry || !instrument.right || !instrument.strike) return nullptr;
    if (instrument.underlying != chain.underlying || *instrument.expiry != chain.expiry)
        return nullptr;
    for (const OptionQuote& q : chain.options) {
        if (q.strike == *instrument.strike && q.right == *instrument.right) return &q;
    }
    return nullptr;
}

// All legs or nothing: the FillEvent for this order against this chain, if
// the chain quotes every leg AND the net mid respects the order's limit
// (a limit order never fills through its limit: a CREDIT order must collect
// at least limit_price per unit, a DEBIT order must pay at most limit_price).
std::optional<FillEvent> fill_against(const Order& order, const ChainEvent& chain) {
    FillEvent fill;
    fill.order_id = order.order_id;
    fill.ts = chain.ts;
    fill.legs.reserve(order.legs.size());
    std::int64_t net_credit = 0;  // per unit, in Money units: sells minus buys
    for (const OrderLeg& leg : order.legs) {
        const OptionQuote* quote = find_quote(chain, leg.instrument);
        if (!quote) return std::nullopt;
        const Money price = mid(*quote);
        net_credit += (leg.side == Side::SELL ? 1 : -1) * price.units * leg.ratio;
        fill.legs.push_back({leg.instrument, leg.side, order.qty * leg.ratio, price});
    }
    const bool limit_met = order.price_type == PriceType::CREDIT
                               ? net_credit >= order.limit_price.units
                               : -net_credit <= order.limit_price.units;
    if (!limit_met) return std::nullopt;
    return fill;
}

}  // namespace

MockGateway::MockGateway(std::string replay_path)
    : replay_path_(std::move(replay_path)) {}

bool MockGateway::connect() {
    file_.open(replay_path_);
    line_no_ = 0;
    return file_.is_open();
}

void MockGateway::disconnect() { file_.close(); }

void MockGateway::subscribe(const std::string& underlying) {
    subscriptions_.push_back(underlying);
}

void MockGateway::submit(const Order& order) {
    if (!listener_) throw std::logic_error("MockGateway: no listener set");
    pending_.push_back(order);
    listener_->on_order_ack(
        {order.order_id, "MOCK-" + std::to_string(next_broker_id_++), last_ts_});
}

void MockGateway::cancel(const std::string& order_id) {
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->order_id != order_id) continue;
        pending_.erase(it);
        if (!listener_) throw std::logic_error("MockGateway: no listener set");
        listener_->on_cancel_ack({order_id, last_ts_});
        return;
    }
    // unknown id: already filled, cancelled, or never submitted — ignore
}

void MockGateway::set_listener(GatewayListener* listener) { listener_ = listener; }

bool MockGateway::step() {
    if (!file_.is_open()) return false;

    std::string line;
    while (std::getline(file_, line)) {
        ++line_no_;
        if (line.empty()) continue;
        if (!listener_) throw std::logic_error("MockGateway: no listener set");

        ChainEvent ev;
        try {
            ev = parse_chain(nlohmann::json::parse(line));
        } catch (const std::exception& e) {
            throw std::runtime_error(replay_path_ + ":" + std::to_string(line_no_) +
                                     ": " + e.what());
        }
        last_ts_ = ev.ts;
        listener_->on_chain(ev);
        // Fill every pending order this chain fully quotes, in submit order.
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (auto fill = fill_against(*it, ev)) {
                it = pending_.erase(it);
                listener_->on_fill(*fill);
            } else {
                ++it;
            }
        }
        return true;
    }
    return false;
}

void MockGateway::run() {
    while (step()) {
    }
}

}  // namespace condor
