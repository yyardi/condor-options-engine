#include "condor/ibkr_order_flow.h"

#include <gtest/gtest.h>

namespace condor {
namespace {

IbkrLegPlan plan(int conid, double strike, Right right, Side side, int32_t total_qty) {
    IbkrLegPlan leg;
    leg.conid = conid;
    leg.instrument.underlying = "SPY";
    leg.instrument.expiry = "2026-11-06";
    leg.instrument.right = right;
    leg.instrument.strike = Money::from_double(strike);
    leg.side = side;
    leg.total_qty = total_qty;
    return leg;
}

// two-leg spread, 2 combo units: each leg must fill 2 contracts
IbkrFillAggregator two_leg_order() {
    IbkrFillAggregator agg;
    agg.start_order("E-1", {plan(11, 630.0, Right::PUT, Side::SELL, 2),
                            plan(12, 628.0, Right::PUT, Side::BUY, 2)});
    return agg;
}

TEST(IbkrFillAggregatorTest, EmitsOneEventWhenEveryLegCompletes) {
    IbkrFillAggregator agg = two_leg_order();

    EXPECT_FALSE(agg.on_execution("E-1", 11, "x1", 2, 1.10, 100).has_value());
    const auto event = agg.on_execution("E-1", 12, "x2", 2, 0.55, 200);

    ASSERT_TRUE(event.has_value());
    EXPECT_EQ(event->order_id, "E-1");
    EXPECT_EQ(event->ts, 200);
    ASSERT_EQ(event->legs.size(), 2u);
    EXPECT_EQ(event->legs[0].qty, 2);
    EXPECT_EQ(event->legs[0].side, Side::SELL);
    EXPECT_EQ(event->legs[0].price, Money::from_double(1.10));
    EXPECT_EQ(event->legs[1].qty, 2);
    EXPECT_EQ(event->legs[1].price, Money::from_double(0.55));
    EXPECT_EQ(event->legs[0].instrument.strike, Money::from_double(630.0));
}

TEST(IbkrFillAggregatorTest, PartialLegExecutionsAccumulateAtWeightedAverage) {
    IbkrFillAggregator agg = two_leg_order();

    EXPECT_FALSE(agg.on_execution("E-1", 11, "x1", 1, 1.00, 100).has_value());
    EXPECT_FALSE(agg.on_execution("E-1", 11, "x2", 1, 1.20, 110).has_value());
    const auto event = agg.on_execution("E-1", 12, "x3", 2, 0.55, 120);

    ASSERT_TRUE(event.has_value());
    EXPECT_EQ(event->legs[0].price, Money::from_double(1.10));  // (1.00 + 1.20) / 2
    EXPECT_EQ(event->legs[0].qty, 2);
}

TEST(IbkrFillAggregatorTest, DuplicateExecIdIsIgnored) {
    IbkrFillAggregator agg = two_leg_order();

    EXPECT_FALSE(agg.on_execution("E-1", 11, "x1", 2, 1.10, 100).has_value());
    EXPECT_FALSE(agg.on_execution("E-1", 11, "x1", 2, 1.10, 100).has_value());  // resend
    const auto event = agg.on_execution("E-1", 12, "x2", 2, 0.55, 200);

    ASSERT_TRUE(event.has_value());
    EXPECT_EQ(event->legs[0].qty, 2);  // not 4
}

TEST(IbkrFillAggregatorTest, UnknownConidAndUnknownOrderAreIgnored) {
    IbkrFillAggregator agg = two_leg_order();
    EXPECT_FALSE(agg.on_execution("E-1", 99, "x1", 2, 5.0, 100).has_value());
    EXPECT_FALSE(agg.on_execution("E-9", 11, "x2", 2, 5.0, 100).has_value());
    // state unchanged: completing both legs still emits
    EXPECT_FALSE(agg.on_execution("E-1", 11, "x3", 2, 1.10, 100).has_value());
    EXPECT_TRUE(agg.on_execution("E-1", 12, "x4", 2, 0.55, 200).has_value());
}

TEST(IbkrFillAggregatorTest, EmitsOnlyOnce) {
    IbkrFillAggregator agg = two_leg_order();
    (void)agg.on_execution("E-1", 11, "x1", 2, 1.10, 100);
    ASSERT_TRUE(agg.on_execution("E-1", 12, "x2", 2, 0.55, 200).has_value());
    EXPECT_FALSE(agg.on_execution("E-1", 12, "x3", 2, 0.55, 300).has_value());
}

using Action = IbkrOrderTracker::Action;

TEST(IbkrOrderTrackerTest, AcksOnFirstSubmittedOnly) {
    IbkrOrderTracker tracker;
    EXPECT_EQ(tracker.on_status("PreSubmitted"), Action::Ack);
    EXPECT_EQ(tracker.on_status("Submitted"), Action::None);
    EXPECT_TRUE(tracker.acked());
    EXPECT_FALSE(tracker.terminal());
}

TEST(IbkrOrderTrackerTest, FilledWithoutPriorStatusStillAcks) {
    IbkrOrderTracker tracker;
    EXPECT_EQ(tracker.on_status("Filled"), Action::Ack);
    EXPECT_TRUE(tracker.acked());
    EXPECT_TRUE(tracker.terminal());
}

TEST(IbkrOrderTrackerTest, ExecutionBeforeAnyStatusAcks) {
    IbkrOrderTracker tracker;
    EXPECT_EQ(tracker.on_execution(), Action::Ack);
    EXPECT_EQ(tracker.on_execution(), Action::None);
}

TEST(IbkrOrderTrackerTest, CancelledAcksCancelOnce) {
    IbkrOrderTracker tracker;
    (void)tracker.on_status("Submitted");
    EXPECT_EQ(tracker.on_status("Cancelled"), Action::CancelAck);
    EXPECT_EQ(tracker.on_status("Cancelled"), Action::None);
    EXPECT_TRUE(tracker.terminal());
}

TEST(IbkrOrderTrackerTest, ApiCancelledAcksCancel) {
    IbkrOrderTracker tracker;
    EXPECT_EQ(tracker.on_status("ApiCancelled"), Action::CancelAck);
}

TEST(IbkrOrderTrackerTest, InactiveRejects) {
    IbkrOrderTracker tracker;
    EXPECT_EQ(tracker.on_status("Inactive"), Action::Reject);
    EXPECT_TRUE(tracker.terminal());
}

TEST(IbkrOrderTrackerTest, BenignErrorCodesAreIgnored) {
    IbkrOrderTracker tracker;
    (void)tracker.on_status("Submitted");
    EXPECT_EQ(tracker.on_error(202), Action::None);  // "Order Canceled" confirmation
    EXPECT_EQ(tracker.on_error(161), Action::None);  // cancel not possible
    EXPECT_EQ(tracker.on_error(399), Action::None);  // order warning
    EXPECT_EQ(tracker.on_error(2104), Action::None);  // market data info
    EXPECT_FALSE(tracker.terminal());
    // the real cancel confirmation still lands afterwards
    EXPECT_EQ(tracker.on_status("Cancelled"), Action::CancelAck);
}

TEST(IbkrOrderTrackerTest, RealErrorRejectsOnceAndLaterStatusIsIgnored) {
    IbkrOrderTracker tracker;
    (void)tracker.on_status("Submitted");
    EXPECT_EQ(tracker.on_error(201), Action::Reject);  // order rejected
    EXPECT_TRUE(tracker.terminal());
    EXPECT_EQ(tracker.on_error(201), Action::None);
    EXPECT_EQ(tracker.on_status("Cancelled"), Action::None);
}

}  // namespace
}  // namespace condor
