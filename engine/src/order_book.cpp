#include "condor/order_book.h"

#include <utility>

namespace condor {

std::string OrderBook::client_key(const std::string& strategy_id,
                                  const std::string& client_order_id) {
    // '\n' cannot appear in either id once they have come through JSON
    // parsing as plain strings, so the pair maps to one unambiguous key.
    return strategy_id + '\n' + client_order_id;
}

const Order* OrderBook::add(Order order) {
    const std::string key = client_key(order.strategy_id, order.client_order_id);
    if (by_client_.contains(key)) return nullptr;

    order.order_id = "E-" + std::to_string(next_id_++);
    order.state = OrderState::NEW;
    order.filled_qty = 0;
    order.avg_price.reset();

    const std::string id = order.order_id;
    by_client_.emplace(key, id);
    auto [it, inserted] = orders_.emplace(id, std::move(order));
    return &it->second;
}

bool OrderBook::has_client_order_id(const std::string& strategy_id,
                                    const std::string& client_order_id) const {
    return by_client_.contains(client_key(strategy_id, client_order_id));
}

const Order* OrderBook::find(const std::string& order_id) const {
    const auto it = orders_.find(order_id);
    return it == orders_.end() ? nullptr : &it->second;
}

const Order* OrderBook::find_by_client_order_id(const std::string& strategy_id,
                                                const std::string& client_order_id) const {
    const auto it = by_client_.find(client_key(strategy_id, client_order_id));
    return it == by_client_.end() ? nullptr : find(it->second);
}

std::optional<OrderState> OrderBook::apply(const std::string& order_id, Transition t) {
    // Fills carry a quantity and a price; they must not slip in without them.
    if (t == Transition::FILL_PARTIAL || t == Transition::FILL_COMPLETE) return std::nullopt;

    const auto it = orders_.find(order_id);
    if (it == orders_.end()) return std::nullopt;

    const std::optional<OrderState> next = next_state(it->second.state, t);
    if (!next) return std::nullopt;
    it->second.state = *next;
    return next;
}

std::optional<OrderState> OrderBook::apply_fill(const std::string& order_id, int32_t qty,
                                                Money price) {
    const auto it = orders_.find(order_id);
    if (it == orders_.end() || qty <= 0) return std::nullopt;

    Order& order = it->second;
    const int64_t filled_after = static_cast<int64_t>(order.filled_qty) + qty;
    if (filled_after > order.qty) return std::nullopt;

    const Transition t =
        filled_after == order.qty ? Transition::FILL_COMPLETE : Transition::FILL_PARTIAL;
    const std::optional<OrderState> next = next_state(order.state, t);
    if (!next) return std::nullopt;

    // Quantity-weighted average, rounded to the nearest Money unit.
    const int64_t paid_before = order.avg_price ? order.avg_price->units * order.filled_qty : 0;
    const int64_t paid_after = paid_before + price.units * qty;
    const int64_t half = filled_after / 2;
    const int64_t avg =
        paid_after >= 0 ? (paid_after + half) / filled_after : (paid_after - half) / filled_after;

    order.filled_qty = static_cast<int32_t>(filled_after);
    order.avg_price = Money{avg};
    order.state = *next;
    return next;
}

}  // namespace condor
