#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "condor/types.h"

namespace condor {

// Engine events from interface.md section 2. Timestamps are integer
// nanoseconds since the Unix epoch, UTC.

struct TickEvent {
    Instrument instrument;
    Money bid;
    Money ask;
    int32_t bid_size = 0;
    int32_t ask_size = 0;
    Money last;
    Timestamp ts = 0;

    bool operator==(const TickEvent&) const = default;
};

// One row of a CHAIN snapshot. The replay file sets all five analytics
// fields to null when the mid is outside no-arbitrage bounds, so they are
// optional here (agreed 2026-11-08, see strategy/replay.py).
struct OptionQuote {
    Money strike;
    Right right;
    Money bid;
    Money ask;
    std::optional<double> iv;
    std::optional<double> delta;
    std::optional<double> gamma;
    std::optional<double> vega;
    std::optional<double> theta;

    bool operator==(const OptionQuote&) const = default;
};

struct ChainEvent {
    Timestamp ts = 0;
    std::string underlying;
    std::string expiry;  // "YYYY-MM-DD"
    Money spot;
    int dte = 0;
    std::optional<double> iv_rank;  // null until ~a year of history is loaded
    std::vector<OptionQuote> options;

    bool operator==(const ChainEvent&) const = default;
};

struct OrderAckEvent {
    std::string order_id;
    std::string broker_order_id;
    Timestamp ts = 0;

    bool operator==(const OrderAckEvent&) const = default;
};

struct LegFill {
    Instrument instrument;
    Side side;
    int32_t qty = 0;
    Money price;

    bool operator==(const LegFill&) const = default;
};

struct FillEvent {
    std::string order_id;
    std::vector<LegFill> legs;
    Timestamp ts = 0;

    bool operator==(const FillEvent&) const = default;
};

struct OrderRejectEvent {
    std::string order_id;
    std::string reason;
    Timestamp ts = 0;

    bool operator==(const OrderRejectEvent&) const = default;
};

struct CancelAckEvent {
    std::string order_id;
    Timestamp ts = 0;

    bool operator==(const CancelAckEvent&) const = default;
};

// interface.md section 2, TIMER row: fired by the engine clock.
struct TimerEvent {
    std::string name;   // "market_open", "market_close", "heartbeat", ...
    Timestamp ts = 0;

    bool operator==(const TimerEvent&) const = default;
};

// interface.md section 2, COMMAND row: one message off the PULL socket.
// The command handler parses payload_json according to topic (section 3.4).
struct CommandEvent {
    std::string topic;          // "SUBSCRIBE", "CREATE_ORDER", "CANCEL", "KILL"
    std::string payload_json;
    Timestamp ts = 0;

    bool operator==(const CommandEvent&) const = default;
};

}  // namespace condor
