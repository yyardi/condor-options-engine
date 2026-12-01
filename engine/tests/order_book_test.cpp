#include <gtest/gtest.h>

#include "condor/order_book.h"

using namespace condor;

namespace {

Money usd(const char* text) { return Money::parse(text).value(); }

Instrument opt(Right right, const char* strike) {
    return Instrument{"SPY", "2026-11-06", right, usd(strike)};
}

Order condor_order(const char* client_order_id = "condor-001", int32_t qty = 1) {
    return Order{
        .client_order_id = client_order_id,
        .strategy_id = "condor",
        .type = OrderType::LIMIT,
        .tif = Tif::DAY,
        .qty = qty,
        .limit_price = usd("0.40"),
        .price_type = PriceType::CREDIT,
        .legs = {
            OrderLeg{opt(Right::PUT, "630"), Side::SELL, 1},
            OrderLeg{opt(Right::PUT, "628"), Side::BUY, 1},
            OrderLeg{opt(Right::CALL, "670"), Side::SELL, 1},
            OrderLeg{opt(Right::CALL, "672"), Side::BUY, 1},
        },
    };
}

// Adds an order and walks it to ACKED, where fills become legal.
std::string add_acked(OrderBook& book, const char* client_order_id = "condor-001",
                      int32_t qty = 1) {
    const Order* o = book.add(condor_order(client_order_id, qty));
    const std::string id = o->order_id;
    book.apply(id, Transition::RISK_PASS);
    book.apply(id, Transition::ACK);
    return id;
}

}  // namespace

// ---- add / find ------------------------------------------------------------

TEST(OrderBook, AddAssignsIdAndStartsNew) {
    OrderBook book;
    const Order* o = book.add(condor_order());
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(o->order_id, "E-1");
    EXPECT_EQ(o->state, OrderState::NEW);
    EXPECT_EQ(o->filled_qty, 0);
    EXPECT_FALSE(o->avg_price.has_value());
    EXPECT_EQ(o->legs.size(), 4u);
    EXPECT_EQ(book.size(), 1u);
}

TEST(OrderBook, IdsAreSequentialAndUnique) {
    OrderBook book;
    EXPECT_EQ(book.add(condor_order("a"))->order_id, "E-1");
    EXPECT_EQ(book.add(condor_order("b"))->order_id, "E-2");
    EXPECT_EQ(book.add(condor_order("c"))->order_id, "E-3");
}

TEST(OrderBook, AddIgnoresStateTheCallerSmuggledIn) {
    // Whatever arrives from the edge, a new order starts clean.
    Order o = condor_order();
    o.order_id = "HACK";
    o.state = OrderState::FILLED;
    o.filled_qty = 1;
    o.avg_price = usd("9.99");

    OrderBook book;
    const Order* stored = book.add(o);
    EXPECT_EQ(stored->order_id, "E-1");
    EXPECT_EQ(stored->state, OrderState::NEW);
    EXPECT_EQ(stored->filled_qty, 0);
    EXPECT_FALSE(stored->avg_price.has_value());
}

TEST(OrderBook, DuplicateClientOrderIdIsRefused) {
    OrderBook book;
    ASSERT_NE(book.add(condor_order("condor-001")), nullptr);
    EXPECT_EQ(book.add(condor_order("condor-001")), nullptr);
    EXPECT_EQ(book.size(), 1u);
}

TEST(OrderBook, SameClientOrderIdFromAnotherStrategyIsFine) {
    OrderBook book;
    Order a = condor_order("001");
    Order b = condor_order("001");
    b.strategy_id = "other";
    EXPECT_NE(book.add(a), nullptr);
    EXPECT_NE(book.add(b), nullptr);

    EXPECT_TRUE(book.has_client_order_id("condor", "001"));
    EXPECT_TRUE(book.has_client_order_id("other", "001"));
    EXPECT_FALSE(book.has_client_order_id("other", "002"));
}

TEST(OrderBook, FindByEitherId) {
    OrderBook book;
    book.add(condor_order("condor-001"));

    ASSERT_NE(book.find("E-1"), nullptr);
    EXPECT_EQ(book.find("E-1")->client_order_id, "condor-001");
    EXPECT_EQ(book.find("E-99"), nullptr);

    ASSERT_NE(book.find_by_client_order_id("condor", "condor-001"), nullptr);
    EXPECT_EQ(book.find_by_client_order_id("condor", "condor-001")->order_id, "E-1");
    EXPECT_EQ(book.find_by_client_order_id("condor", "nope"), nullptr);
}

// ---- apply -----------------------------------------------------------------

TEST(OrderBook, ApplyWalksTheStateMachine) {
    OrderBook book;
    const std::string id = book.add(condor_order())->order_id;

    EXPECT_EQ(book.apply(id, Transition::RISK_PASS), OrderState::SENT);
    EXPECT_EQ(book.apply(id, Transition::ACK), OrderState::ACKED);
    EXPECT_EQ(book.find(id)->state, OrderState::ACKED);
}

TEST(OrderBook, IllegalTransitionLeavesOrderUntouched) {
    OrderBook book;
    const std::string id = book.add(condor_order())->order_id;

    // NEW cannot be acked: it has not been sent.
    EXPECT_FALSE(book.apply(id, Transition::ACK).has_value());
    EXPECT_EQ(book.find(id)->state, OrderState::NEW);
}

TEST(OrderBook, UnknownOrderIsRefused) {
    OrderBook book;
    EXPECT_FALSE(book.apply("E-404", Transition::RISK_PASS).has_value());
    EXPECT_FALSE(book.apply_fill("E-404", 1, usd("0.40")).has_value());
}

TEST(OrderBook, RiskRejectIsTerminal) {
    OrderBook book;
    const std::string id = book.add(condor_order())->order_id;
    EXPECT_EQ(book.apply(id, Transition::RISK_FAIL), OrderState::RISK_REJECTED);
    EXPECT_FALSE(book.apply(id, Transition::RISK_PASS).has_value());
    EXPECT_EQ(book.find(id)->state, OrderState::RISK_REJECTED);
}

TEST(OrderBook, FillTransitionsMustGoThroughApplyFill) {
    OrderBook book;
    const std::string id = add_acked(book);
    EXPECT_FALSE(book.apply(id, Transition::FILL_COMPLETE).has_value());
    EXPECT_FALSE(book.apply(id, Transition::FILL_PARTIAL).has_value());
    EXPECT_EQ(book.find(id)->state, OrderState::ACKED);
    EXPECT_EQ(book.find(id)->filled_qty, 0);
}

// ---- apply_fill ------------------------------------------------------------

TEST(OrderBook, CompleteFillInOneGo) {
    OrderBook book;
    const std::string id = add_acked(book);

    EXPECT_EQ(book.apply_fill(id, 1, usd("0.40")), OrderState::FILLED);
    const Order* o = book.find(id);
    EXPECT_EQ(o->filled_qty, 1);
    EXPECT_EQ(o->avg_price, usd("0.40"));
    EXPECT_TRUE(is_terminal(o->state));
}

TEST(OrderBook, PartialFillsAverageByQuantity) {
    OrderBook book;
    const std::string id = add_acked(book, "condor-001", 4);

    EXPECT_EQ(book.apply_fill(id, 1, usd("0.40")), OrderState::PARTIAL);
    EXPECT_EQ(book.find(id)->filled_qty, 1);
    EXPECT_EQ(book.find(id)->avg_price, usd("0.40"));

    // 1 @ 0.40 + 3 @ 0.44 = 1.72 over 4 = 0.43
    EXPECT_EQ(book.apply_fill(id, 3, usd("0.44")), OrderState::FILLED);
    EXPECT_EQ(book.find(id)->filled_qty, 4);
    EXPECT_EQ(book.find(id)->avg_price, usd("0.43"));
}

TEST(OrderBook, AveragePriceRoundsToNearestUnit) {
    OrderBook book;
    const std::string id = add_acked(book, "condor-001", 3);
    book.apply_fill(id, 1, usd("0.40"));
    book.apply_fill(id, 1, usd("0.40"));
    // (0.40 + 0.40 + 0.41) / 3 = 0.40333..., nearest $0.0001 is 0.4033
    book.apply_fill(id, 1, usd("0.41"));
    EXPECT_EQ(book.find(id)->avg_price, usd("0.4033"));
}

TEST(OrderBook, OverfillIsRefusedAndChangesNothing) {
    OrderBook book;
    const std::string id = add_acked(book, "condor-001", 2);
    book.apply_fill(id, 1, usd("0.40"));

    EXPECT_FALSE(book.apply_fill(id, 2, usd("0.40")).has_value());
    EXPECT_EQ(book.find(id)->filled_qty, 1);
    EXPECT_EQ(book.find(id)->state, OrderState::PARTIAL);
}

TEST(OrderBook, NonPositiveFillQtyIsRefused) {
    OrderBook book;
    const std::string id = add_acked(book);
    EXPECT_FALSE(book.apply_fill(id, 0, usd("0.40")).has_value());
    EXPECT_FALSE(book.apply_fill(id, -1, usd("0.40")).has_value());
    EXPECT_EQ(book.find(id)->state, OrderState::ACKED);
}

TEST(OrderBook, FillBeforeAckIsRefused) {
    OrderBook book;
    const std::string id = book.add(condor_order())->order_id;
    book.apply(id, Transition::RISK_PASS);  // SENT, not yet ACKED

    EXPECT_FALSE(book.apply_fill(id, 1, usd("0.40")).has_value());
    EXPECT_EQ(book.find(id)->filled_qty, 0);
    EXPECT_FALSE(book.find(id)->avg_price.has_value());
}

TEST(OrderBook, FillAfterFilledIsRefused) {
    OrderBook book;
    const std::string id = add_acked(book);
    book.apply_fill(id, 1, usd("0.40"));
    EXPECT_FALSE(book.apply_fill(id, 1, usd("0.40")).has_value());
    EXPECT_EQ(book.find(id)->filled_qty, 1);
}

// ---- cancel ----------------------------------------------------------------

TEST(OrderBook, CancelPath) {
    OrderBook book;
    const std::string id = add_acked(book);
    EXPECT_EQ(book.apply(id, Transition::CANCEL_REQUEST), OrderState::CANCEL_REQUESTED);
    EXPECT_EQ(book.apply(id, Transition::CANCEL_ACK), OrderState::CANCELLED);
    EXPECT_FALSE(book.apply_fill(id, 1, usd("0.40")).has_value());
}

TEST(OrderBook, CompleteFillCanBeatTheCancel) {
    OrderBook book;
    const std::string id = add_acked(book);
    book.apply(id, Transition::CANCEL_REQUEST);

    EXPECT_EQ(book.apply_fill(id, 1, usd("0.40")), OrderState::FILLED);
    // The late cancel ack is now illegal and must not undo the fill.
    EXPECT_FALSE(book.apply(id, Transition::CANCEL_ACK).has_value());
    EXPECT_EQ(book.find(id)->state, OrderState::FILLED);
}

TEST(OrderBook, PartialFillAfterCancelRequestIsRefusedPerSpec) {
    // Section 4 only allows CANCELLED or FILLED out of CANCEL_REQUESTED.
    OrderBook book;
    const std::string id = add_acked(book, "condor-001", 2);
    book.apply(id, Transition::CANCEL_REQUEST);

    EXPECT_FALSE(book.apply_fill(id, 1, usd("0.40")).has_value());
    EXPECT_EQ(book.find(id)->filled_qty, 0);
    EXPECT_EQ(book.find(id)->state, OrderState::CANCEL_REQUESTED);
}
