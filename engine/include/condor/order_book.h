#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

#include "condor/money.h"
#include "condor/state_machine.h"
#include "condor/types.h"

namespace condor {

// The engine's memory of every order it has seen. It is the only place an
// order's state changes, and every change goes through next_state(), so an
// order can never reach a state interface.md section 4 does not allow.
//
// Not thread safe on purpose: only the event loop thread touches it.
class OrderBook {
public:
    // Stores a new order, assigns its engine order_id ("E-1", "E-2", ...),
    // and resets it to NEW with nothing filled. Returns the stored order.
    // Empty if this strategy already used this client_order_id.
    const Order* add(Order order);

    // True if (strategy_id, client_order_id) was ever added. Feeds the
    // DUPLICATE_ID risk check.
    bool has_client_order_id(const std::string& strategy_id,
                             const std::string& client_order_id) const;

    const Order* find(const std::string& order_id) const;
    const Order* find_by_client_order_id(const std::string& strategy_id,
                                         const std::string& client_order_id) const;

    // Moves the order along one arrow of the state machine and returns the
    // new state. Empty, with the order untouched, if the order is unknown or
    // the transition is not allowed. Fills go through apply_fill instead.
    std::optional<OrderState> apply(const std::string& order_id, Transition t);

    // Records `qty` more units filled at `price` (net price per unit, the
    // same meaning as limit_price). Updates filled_qty and the
    // quantity-weighted avg_price, then moves to PARTIAL or FILLED. Empty,
    // with the order untouched, if the order is unknown, qty is not
    // positive, the fill would exceed the order qty, or the state does not
    // accept that fill.
    std::optional<OrderState> apply_fill(const std::string& order_id, int32_t qty, Money price);

    std::size_t size() const { return orders_.size(); }

private:
    static std::string client_key(const std::string& strategy_id,
                                  const std::string& client_order_id);

    std::unordered_map<std::string, Order> orders_;            // by order_id
    std::unordered_map<std::string, std::string> by_client_;   // client key -> order_id
    int64_t next_id_ = 1;
};

}  // namespace condor
