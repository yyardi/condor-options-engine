#include "condor/positions.h"

#include <algorithm>
#include <cstdlib>

#include "condor/enums.h"
#include "condor/risk.h"

namespace condor {

std::string instrument_key(const Instrument& i) {
    std::string key = i.underlying;
    if (i.expiry) key += "|" + *i.expiry;
    if (i.right) key += "|" + std::string(to_string(*i.right));
    if (i.strike) key += "|" + std::to_string(i.strike->units);
    return key;
}

void PositionBook::apply_fill(const std::string& strategy_id, const Instrument& instrument,
                              Side side, int32_t qty, Money price) {
    if (qty <= 0) return;
    Book& book = by_strategy_[strategy_id];
    Position& pos = book.by_instrument[instrument_key(instrument)];
    pos.instrument = instrument;

    const int64_t delta = side == Side::BUY ? qty : -qty;
    const int64_t before = pos.qty;
    const bool same_direction = before == 0 || (before > 0) == (delta > 0);

    if (same_direction) {
        const int64_t total = std::llabs(before) + std::llabs(delta);
        const int64_t cost = pos.avg_price.units * std::llabs(before) + price.units * std::llabs(delta);
        pos.avg_price = Money{(cost + total / 2) / total};
        pos.qty = static_cast<int32_t>(before + delta);
        return;
    }

    // Closing some or all of the position.
    const int64_t closed = std::min(std::llabs(before), std::llabs(delta));
    const int64_t per_contract =
        before > 0 ? price.units - pos.avg_price.units   // sold what we were long
                   : pos.avg_price.units - price.units;  // bought back what we were short
    book.realized = book.realized + Money{per_contract * closed * kContractMultiplier};

    const int64_t after = before + delta;
    pos.qty = static_cast<int32_t>(after);
    if (after == 0) {
        pos.avg_price = Money{};
    } else if ((after > 0) != (before > 0)) {
        pos.avg_price = price;  // flipped through zero: the remainder opens at this price
    }
}

std::vector<Position> PositionBook::positions(const std::string& strategy_id) const {
    std::vector<Position> out;
    const auto it = by_strategy_.find(strategy_id);
    if (it == by_strategy_.end()) return out;
    for (const auto& [key, pos] : it->second.by_instrument) {
        if (pos.qty != 0) out.push_back(pos);
    }
    return out;
}

Money PositionBook::realized_pnl(const std::string& strategy_id) const {
    const auto it = by_strategy_.find(strategy_id);
    return it == by_strategy_.end() ? Money{} : it->second.realized;
}

std::vector<OrderLeg> PositionBook::net_legs(const std::string& underlying) const {
    std::map<std::string, Position> net;
    for (const auto& [strategy, book] : by_strategy_) {
        for (const auto& [key, pos] : book.by_instrument) {
            if (pos.instrument.underlying != underlying) continue;
            Position& n = net[key];
            n.instrument = pos.instrument;
            n.qty += pos.qty;
        }
    }
    std::vector<OrderLeg> legs;
    for (const auto& [key, pos] : net) {
        if (pos.qty == 0) continue;
        legs.push_back(OrderLeg{pos.instrument, pos.qty > 0 ? Side::BUY : Side::SELL,
                                static_cast<int32_t>(std::abs(pos.qty))});
    }
    return legs;
}

}  // namespace condor
