#include "condor/ibkr_order_flow.h"

#include <utility>

namespace condor {

void IbkrFillAggregator::start_order(const std::string& order_id, std::vector<IbkrLegPlan> legs) {
    OrderState state;
    state.legs.reserve(legs.size());
    for (IbkrLegPlan& plan : legs) state.legs.push_back({std::move(plan), 0, 0.0});
    orders_[order_id] = std::move(state);
}

std::optional<FillEvent> IbkrFillAggregator::on_execution(const std::string& order_id, int conid,
                                                          const std::string& exec_id, int32_t qty,
                                                          double price, Timestamp ts) {
    const auto order_it = orders_.find(order_id);
    if (order_it == orders_.end()) return std::nullopt;
    OrderState& order = order_it->second;
    if (order.emitted) return std::nullopt;
    if (!order.exec_ids.insert(exec_id).second) return std::nullopt;  // duplicate

    LegState* leg = nullptr;
    for (LegState& candidate : order.legs)
        if (candidate.plan.conid == conid) leg = &candidate;
    if (!leg || qty <= 0) return std::nullopt;

    leg->filled += qty;
    leg->notional += static_cast<double>(qty) * price;

    for (const LegState& state : order.legs)
        if (state.filled < state.plan.total_qty) return std::nullopt;

    order.emitted = true;
    FillEvent event;
    event.order_id = order_id;
    event.ts = ts;
    event.legs.reserve(order.legs.size());
    for (const LegState& state : order.legs) {
        LegFill fill;
        fill.instrument = state.plan.instrument;
        fill.side = state.plan.side;
        fill.qty = state.plan.total_qty;
        fill.price = Money::from_double(state.notional / state.filled);
        event.legs.push_back(std::move(fill));
    }
    return event;
}

IbkrOrderTracker::Action IbkrOrderTracker::ack_once() {
    if (acked_) return Action::None;
    acked_ = true;
    return Action::Ack;
}

IbkrOrderTracker::Action IbkrOrderTracker::on_status(const std::string& status) {
    if (status == "Submitted" || status == "PreSubmitted") return ack_once();
    if (status == "Filled") {
        terminal_ = true;
        return ack_once();
    }
    if (terminal_) return Action::None;
    if (status == "Cancelled" || status == "ApiCancelled") {
        terminal_ = true;
        return Action::CancelAck;
    }
    if (status == "Inactive") {
        terminal_ = true;
        return Action::Reject;
    }
    return Action::None;
}

IbkrOrderTracker::Action IbkrOrderTracker::on_execution() { return ack_once(); }

IbkrOrderTracker::Action IbkrOrderTracker::on_error(int code) {
    if (code == 202 || code == 161 || code == 399) return Action::None;
    if (code >= 2000 && code < 3000) return Action::None;
    if (terminal_) return Action::None;
    terminal_ = true;
    return Action::Reject;
}

}  // namespace condor
