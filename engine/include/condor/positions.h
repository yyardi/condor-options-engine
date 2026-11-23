#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "condor/money.h"
#include "condor/types.h"

namespace condor {

// One line of the POSITION message (interface.md section 3.3).
// qty is signed: negative is short.
struct Position {
    Instrument instrument;
    int32_t qty = 0;
    Money avg_price;

    bool operator==(const Position&) const = default;
};

// Net positions and realized P&L per strategy, built up from leg fills.
// Only the event loop thread touches it.
class PositionBook {
public:
    // Applies one leg fill. A fill in the direction of the position moves the
    // average price; a fill against it realizes P&L on the closed quantity.
    void apply_fill(const std::string& strategy_id, const Instrument& instrument, Side side,
                    int32_t qty, Money price);

    // Non-zero positions for one strategy, in a stable order.
    std::vector<Position> positions(const std::string& strategy_id) const;

    // Dollars, contract multiplier applied.
    Money realized_pnl(const std::string& strategy_id) const;

    // Net position on one underlying across every strategy, expressed as
    // order legs so the risk code can price its worst case.
    std::vector<OrderLeg> net_legs(const std::string& underlying) const;

private:
    struct Book {
        std::map<std::string, Position> by_instrument;  // key: instrument_key()
        Money realized;
    };
    std::map<std::string, Book> by_strategy_;
};

// "SPY|2026-11-06|P|6300000" for an option, "SPY" for a stock.
std::string instrument_key(const Instrument& instrument);

}  // namespace condor
