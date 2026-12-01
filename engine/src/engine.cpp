#include "condor/engine.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace condor {
namespace {

std::string underlying_of(const Order& order) {
    return order.legs.empty() ? std::string{} : order.legs.front().instrument.underlying;
}

const OrderLeg* find_leg(const Order& order, const Instrument& instrument) {
    for (const OrderLeg& leg : order.legs) {
        if (leg.instrument == instrument) return &leg;
    }
    return nullptr;
}

}  // namespace

Timestamp SystemClock::now() const {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

Engine::Engine(EngineConfig config, Gateway& gateway, EngineListener& listener,
               const Clock& clock)
    : config_(std::move(config)), gateway_(gateway), listener_(listener), clock_(clock) {}

// ---- queue ------------------------------------------------------------------

void Engine::post(Event event) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.emplace_back(std::move(event));
    }
    ready_.notify_one();
}

void Engine::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    ready_.notify_all();
}

void Engine::run() {
    for (;;) {
        std::optional<Event> item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) return;  // stopping and drained
            item = std::move(queue_.front());
            queue_.pop_front();
        }
        dispatch(*item);  // outside the lock: handlers may post new events
    }
}

void Engine::run_until_idle() {
    for (;;) {
        std::optional<Event> item;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (queue_.empty()) return;
            item = std::move(queue_.front());
            queue_.pop_front();
        }
        dispatch(*item);
    }
}

void Engine::dispatch(const Event& event) {
    std::visit([this](const auto& e) { handle(e); }, event);
}

// ---- helpers ----------------------------------------------------------------

Timestamp Engine::now() const { return config_.time_from_events ? event_time_ : clock_.now(); }

void Engine::publish(const std::string& order_id, std::optional<std::string> reason) {
    const Order* order = orders_.find(order_id);
    if (!order) return;
    listener_.on_execution(ExecutionReport{now(), *order, std::move(reason)});
    if (is_terminal(order->state)) std::erase(working_, order_id);
}

void Engine::request_cancel(const std::string& order_id) {
    if (!orders_.apply(order_id, Transition::CANCEL_REQUEST)) {
        ++error_count_;
        return;
    }
    publish(order_id);
    gateway_.cancel(order_id);
}

void Engine::cancel_all_working() {
    const std::vector<std::string> ids = working_;  // request_cancel does not shrink it, but stay safe
    for (const std::string& id : ids) {
        const Order* order = orders_.find(id);
        if (order && (order->state == OrderState::ACKED || order->state == OrderState::PARTIAL)) {
            request_cancel(id);
        }
    }
}

Money Engine::open_max_loss(const std::string& underlying) const {
    int64_t total = 0;

    // Positions already held, priced at their worst case with no premium credit.
    Order held;
    held.qty = 1;
    held.price_type = PriceType::CREDIT;
    held.legs = positions_.net_legs(underlying);
    if (!held.legs.empty()) {
        const std::optional<Money> loss = max_loss(held);
        if (!loss) return config_.account_equity;  // uncovered position: allow nothing more
        total += loss->units;
    }

    // Orders at the broker that could still fill.
    for (const std::string& id : working_) {
        const Order* order = orders_.find(id);
        if (!order || underlying_of(*order) != underlying) continue;
        if (const std::optional<Money> loss = max_loss(*order)) total += loss->units;
    }
    return Money{total};
}

// ---- market data ------------------------------------------------------------

void Engine::handle(const TickEvent& e) {
    event_time_ = std::max(event_time_, e.ts);
    listener_.on_tick(e);
}

void Engine::handle(const ChainEvent& e) {
    event_time_ = std::max(event_time_, e.ts);
    listener_.on_chain(e);
}

// ---- commands ---------------------------------------------------------------

void Engine::handle(const CreateOrderCommand& e) {
    const Order& incoming = e.order;

    RiskContext ctx;
    ctx.kill_switch = kill_switch_;
    ctx.market_open = !config_.market_open || config_.market_open(now());
    ctx.account_equity = config_.account_equity;
    ctx.open_max_loss = open_max_loss(underlying_of(incoming));
    ctx.client_order_id_seen =
        orders_.has_client_order_id(incoming.strategy_id, incoming.client_order_id);

    const std::optional<RiskReason> failed = check_order(incoming, ctx, config_.limits);

    if (ctx.client_order_id_seen) {
        // The id belongs to an order the book already tracks, so this one is
        // never stored. Report the rejection without an engine order_id.
        Order rejected = incoming;
        rejected.order_id.clear();
        rejected.state = OrderState::RISK_REJECTED;
        rejected.filled_qty = 0;
        rejected.avg_price.reset();
        listener_.on_execution(ExecutionReport{
            now(), std::move(rejected),
            std::string(to_string(failed.value_or(RiskReason::DUPLICATE_ID)))});
        return;
    }

    const std::string id = orders_.add(incoming)->order_id;
    publish(id);  // NEW

    if (failed) {
        orders_.apply(id, Transition::RISK_FAIL);
        publish(id, std::string(to_string(*failed)));
        return;
    }
    if (!connected_) {
        // interface.md section 6: no new orders while the gateway is down.
        orders_.apply(id, Transition::RISK_FAIL);
        publish(id, std::string("GATEWAY_DISCONNECTED"));
        return;
    }

    orders_.apply(id, Transition::RISK_PASS);
    working_.push_back(id);
    publish(id);  // SENT
    gateway_.submit(*orders_.find(id));
}

void Engine::handle(const CancelOrderCommand& e) {
    const Order* order = orders_.find_by_client_order_id(e.strategy_id, e.client_order_id);
    if (!order) {
        ++error_count_;
        return;
    }
    request_cancel(order->order_id);
}

void Engine::handle(const KillCommand&) {
    kill_switch_ = true;
    cancel_all_working();
}

void Engine::handle(const TimerEvent& e) {
    event_time_ = std::max(event_time_, e.ts);
    // DAY orders do not survive the close.
    if (e.name == "market_close") cancel_all_working();
}

// ---- gateway results --------------------------------------------------------

void Engine::handle(const OrderAckEvent& e) {
    if (!orders_.apply(e.order_id, Transition::ACK)) {
        ++error_count_;
        return;
    }
    publish(e.order_id);
}

void Engine::handle(const OrderRejectEvent& e) {
    if (!orders_.apply(e.order_id, Transition::BROKER_REJECT)) {
        ++error_count_;
        return;
    }
    publish(e.order_id, e.reason);
}

void Engine::handle(const CancelAckEvent& e) {
    if (!orders_.apply(e.order_id, Transition::CANCEL_ACK)) {
        ++error_count_;
        return;
    }
    publish(e.order_id);
}

void Engine::handle(const FillEvent& e) {
    const Order* order = orders_.find(e.order_id);
    if (!order || e.legs.empty()) {
        ++error_count_;
        return;
    }

    // A fill reports each leg. Turn it back into order terms: how many units
    // of the whole order filled, and at what net price per unit.
    int64_t units = -1;
    int64_t net = 0;  // sells minus buys, per unit, in Money units
    for (const LegFill& fill : e.legs) {
        const OrderLeg* leg = find_leg(*order, fill.instrument);
        if (!leg || leg->side != fill.side || fill.qty <= 0 || fill.qty % leg->ratio != 0) {
            ++error_count_;
            return;
        }
        const int64_t leg_units = fill.qty / leg->ratio;
        if (units != -1 && leg_units != units) {
            ++error_count_;
            return;
        }
        units = leg_units;
        net += (fill.side == Side::SELL ? 1 : -1) * fill.price.units * leg->ratio;
    }
    if (e.legs.size() != order->legs.size()) {
        ++error_count_;
        return;
    }
    const Money price{order->price_type == PriceType::CREDIT ? net : -net};

    const std::string strategy_id = order->strategy_id;
    if (!orders_.apply_fill(e.order_id, static_cast<int32_t>(units), price)) {
        ++error_count_;
        return;
    }
    for (const LegFill& fill : e.legs) {
        positions_.apply_fill(strategy_id, fill.instrument, fill.side, fill.qty, fill.price);
    }

    publish(e.order_id);
    listener_.on_position(PositionReport{now(), strategy_id, positions_.positions(strategy_id),
                                         positions_.realized_pnl(strategy_id)});
}

void Engine::handle(const DisconnectEvent&) { connected_ = false; }

void Engine::handle(const ReconnectEvent&) { connected_ = true; }

}  // namespace condor
