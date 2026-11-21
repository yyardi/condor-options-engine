#pragma once

#include <optional>

#include "condor/enums.h"
#include "condor/money.h"
#include "condor/types.h"

namespace condor {

// One option contract controls 100 shares (interface.md section 1).
inline constexpr int64_t kContractMultiplier = 100;

// Limits come from the engine config file, never from a strategy
// (interface.md section 5). Fractions of account equity.
struct RiskLimits {
    double max_loss_pct = 0.05;
    double max_underlying_pct = 0.20;
};

// Everything the checks need to know about the engine at the moment an
// order arrives. The event loop fills this in; the checks themselves hold
// no state, so the same order and context always give the same answer.
struct RiskContext {
    bool kill_switch = false;
    // The caller decides this from its clock. Backtest replay passes true:
    // the spec skips MARKET_CLOSED there.
    bool market_open = true;
    Money account_equity;
    // Sum of max loss over open positions on this order's underlying.
    Money open_max_loss;
    // True if this strategy already used this client_order_id.
    bool client_order_id_seen = false;
};

// Every short option is covered by a long of the same right and expiry,
// counting ratios. Short stock, an empty order, or a non-positive ratio
// is not defined risk.
bool is_defined_risk(const Order& order);

// Worst-case dollar loss of the whole order at expiry: contract multiplier
// and order qty applied, net of the credit received or debit paid. Never
// negative. Empty if the loss is unbounded.
std::optional<Money> max_loss(const Order& order);

// Runs the section 5 checks in table order and returns the first failure.
// Empty means the order may go to the gateway.
std::optional<RiskReason> check_order(const Order& order, const RiskContext& ctx,
                                      const RiskLimits& limits);

}  // namespace condor
