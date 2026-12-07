#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "condor/events.h"

namespace condor {

// The pure order-flow logic of the IBKR gateway, kept free of IB headers so
// it builds and unit-tests in the default build (no TWS API needed).

// One leg of a working combo order, as the fill aggregator needs it.
struct IbkrLegPlan {
    int conid = 0;
    Instrument instrument;
    Side side = Side::BUY;
    int32_t total_qty = 0;  // order qty * leg ratio
};

// IB reports combo fills one leg execution at a time (plus a BAG-level row
// the caller filters out by secType). The engine accepts only a single
// FillEvent carrying every leg at equal units (engine.cpp, handle(FillEvent)),
// so this collects leg executions per order and emits exactly one event once
// every leg is completely filled.
class IbkrFillAggregator {
public:
    void start_order(const std::string& order_id, std::vector<IbkrLegPlan> legs);

    // One leg execution. Returns the complete FillEvent exactly once, when
    // the last leg completes; its ts is this execution's ts. Duplicate exec
    // ids, unknown conids and unknown orders are ignored. Each leg's price
    // is the quantity-weighted average of its executions.
    std::optional<FillEvent> on_execution(const std::string& order_id, int conid,
                                          const std::string& exec_id, int32_t qty, double price,
                                          Timestamp ts);

private:
    struct LegState {
        IbkrLegPlan plan;
        int32_t filled = 0;
        double notional = 0.0;  // sum of qty * price
    };
    struct OrderState {
        std::vector<LegState> legs;
        std::set<std::string> exec_ids;
        bool emitted = false;
    };
    std::map<std::string, OrderState> orders_;
};

// Maps TWS order callbacks to at most one engine event each, with the
// bookkeeping the state machine needs: exactly one ack, terminal states only
// from statuses or real rejections, benign error codes ignored.
class IbkrOrderTracker {
public:
    enum class Action { None, Ack, CancelAck, Reject };

    Action on_status(const std::string& status);
    // An execution implies the order was accepted even if no "Submitted"
    // status arrived first.
    Action on_execution();
    // 202 (cancel confirmation), 161 (cancel not possible), 399 (warning)
    // and the 2000-2999 informational range never reject; anything else
    // rejects a live order once.
    Action on_error(int code);

    bool acked() const { return acked_; }
    bool terminal() const { return terminal_; }

private:
    Action ack_once();
    bool acked_ = false;
    bool terminal_ = false;
};

}  // namespace condor
