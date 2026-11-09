#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "condor/enums.h"
#include "condor/money.h"

namespace condor {

// interface.md section 1: an option is (underlying, expiry, right, strike);
// a stock/ETF is just the underlying with the other three fields absent.
struct Instrument {
    std::string underlying;
    std::optional<std::string> expiry;  // "YYYY-MM-DD"
    std::optional<Right> right;
    std::optional<Money> strike;

    bool operator==(const Instrument&) const = default;
};

// Engine events from interface.md section 2. Timestamps are integer
// nanoseconds since the Unix epoch, UTC.

struct TickEvent {
    Instrument instrument;
    Money bid;
    Money ask;
    std::int64_t bid_size = 0;
    std::int64_t ask_size = 0;
    Money last;
    std::int64_t ts = 0;
};

// One row of a CHAIN snapshot. The replay file sets all five analytics
// fields to null when the mid is outside no-arbitrage bounds, so they are
// optional here (agreed 2026-11-08, see strategy/replay.py).
struct OptionQuote {
    Money strike;
    Right right = Right::CALL;
    Money bid;
    Money ask;
    std::optional<double> iv;
    std::optional<double> delta;
    std::optional<double> gamma;
    std::optional<double> vega;
    std::optional<double> theta;
};

struct ChainEvent {
    std::int64_t ts = 0;
    std::string underlying;
    std::string expiry;  // "YYYY-MM-DD"
    Money spot;
    int dte = 0;
    std::optional<double> iv_rank;  // null until ~a year of history is loaded
    std::vector<OptionQuote> options;
};

struct OrderAckEvent {
    std::string order_id;
    std::string broker_order_id;
    std::int64_t ts = 0;
};

struct LegFill {
    Instrument instrument;
    Side side = Side::BUY;
    int qty = 0;
    Money price;
};

struct FillEvent {
    std::string order_id;
    std::vector<LegFill> legs;
    std::int64_t ts = 0;
};

struct OrderRejectEvent {
    std::string order_id;
    std::string reason;
    std::int64_t ts = 0;
};

struct CancelAckEvent {
    std::string order_id;
    std::int64_t ts = 0;
};

struct OrderLeg {
    Instrument instrument;
    Side side = Side::BUY;
    int ratio = 1;
};

// A whole multi-leg order (interface.md section 3.4). order_id is assigned
// by the engine before the order reaches a gateway; client_order_id comes
// from the strategy.
struct Order {
    std::string order_id;
    std::string client_order_id;
    std::string strategy_id;
    OrderType type = OrderType::LIMIT;
    Tif tif = Tif::DAY;
    int qty = 0;
    Money limit_price;
    PriceType price_type = PriceType::CREDIT;
    std::vector<OrderLeg> legs;
};

}  // namespace condor
