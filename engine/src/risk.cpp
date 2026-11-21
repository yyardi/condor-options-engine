#include "condor/risk.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace condor {
namespace {

bool is_option(const Instrument& i) {
    return i.expiry.has_value() && i.right.has_value() && i.strike.has_value();
}

// Value of one option at expiry with the underlying at `spot`, in Money units.
int64_t intrinsic(const Instrument& opt, int64_t spot) {
    const int64_t strike = opt.strike->units;
    return *opt.right == Right::CALL ? std::max<int64_t>(0, spot - strike)
                                     : std::max<int64_t>(0, strike - spot);
}

// Money units of `equity` allowed by a fractional limit.
int64_t limit_units(Money equity, double pct) {
    return std::llround(static_cast<double>(equity.units) * pct);
}

}  // namespace

bool is_defined_risk(const Order& order) {
    if (order.legs.empty()) return false;

    // net[(expiry, right)] = long ratio minus short ratio
    std::map<std::pair<std::string, Right>, int64_t> net;
    for (const OrderLeg& leg : order.legs) {
        if (leg.ratio <= 0) return false;
        if (!is_option(leg.instrument)) {
            if (leg.side == Side::SELL) return false;  // short stock has no cap
            continue;
        }
        const int64_t signed_ratio = leg.side == Side::BUY ? leg.ratio : -leg.ratio;
        net[{*leg.instrument.expiry, *leg.instrument.right}] += signed_ratio;
    }
    for (const auto& [key, value] : net) {
        if (value < 0) return false;
    }
    return true;
}

std::optional<Money> max_loss(const Order& order) {
    if (!is_defined_risk(order)) return std::nullopt;

    // Group option legs by expiry. Within one expiry the payoff at expiry is
    // piecewise linear in the underlying price, so its minimum sits at zero
    // or at one of the strikes. Coverage per right guarantees it does not
    // fall forever above the highest strike.
    std::map<std::string, std::vector<const OrderLeg*>> by_expiry;
    for (const OrderLeg& leg : order.legs) {
        if (is_option(leg.instrument)) by_expiry[*leg.instrument.expiry].push_back(&leg);
    }

    int64_t worst = 0;  // most negative payoff per unit, summed over expiries
    for (const auto& [expiry, legs] : by_expiry) {
        std::vector<int64_t> spots{0};
        for (const OrderLeg* leg : legs) spots.push_back(leg->instrument.strike->units);

        int64_t lowest = 0;
        for (int64_t spot : spots) {
            int64_t payoff = 0;
            for (const OrderLeg* leg : legs) {
                const int64_t sign = leg->side == Side::BUY ? 1 : -1;
                payoff += sign * leg->ratio * intrinsic(leg->instrument, spot);
            }
            lowest = std::min(lowest, payoff);
        }
        worst += lowest;
    }

    // A credit is kept whatever happens; a debit is lost on top.
    const int64_t premium = order.price_type == PriceType::CREDIT ? order.limit_price.units
                                                                  : -order.limit_price.units;
    const int64_t loss_per_unit = std::max<int64_t>(0, -worst - premium);
    return Money{loss_per_unit * kContractMultiplier * order.qty};
}

std::optional<RiskReason> check_order(const Order& order, const RiskContext& ctx,
                                      const RiskLimits& limits) {
    if (ctx.kill_switch) return RiskReason::KILL_SWITCH;
    if (!ctx.market_open) return RiskReason::MARKET_CLOSED;

    const std::optional<Money> loss = max_loss(order);
    if (!loss || order.qty <= 0) return RiskReason::UNDEFINED_RISK;

    if (loss->units > limit_units(ctx.account_equity, limits.max_loss_pct)) {
        return RiskReason::MAX_LOSS;
    }
    if (ctx.open_max_loss.units + loss->units >
        limit_units(ctx.account_equity, limits.max_underlying_pct)) {
        return RiskReason::MAX_EXPOSURE;
    }
    if (order.limit_price.units < 0 || !order.limit_price.is_cent_multiple()) {
        return RiskReason::BAD_PRICE;
    }
    if (ctx.client_order_id_seen) return RiskReason::DUPLICATE_ID;

    return std::nullopt;
}

}  // namespace condor
