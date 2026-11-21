#include <gtest/gtest.h>

#include "condor/types.h"

using namespace condor;

static Instrument spy_option(Right right, const char* strike) {
    return Instrument{"SPY", "2026-11-06", right, Money::parse(strike).value()};
}

TEST(Instrument, EqualityComparesAllFields) {
    Instrument a = spy_option(Right::PUT, "630");
    Instrument b = spy_option(Right::PUT, "630");
    EXPECT_EQ(a, b);

    b.strike = Money::parse("628").value();
    EXPECT_NE(a, b);
}

TEST(Instrument, StockHasNoOptionFields) {
    // Only the first field given. The three optionals stay empty.
    Instrument spy{.underlying = "SPY"};
    EXPECT_EQ(spy.underlying, "SPY");
    EXPECT_FALSE(spy.expiry.has_value());
    EXPECT_FALSE(spy.right.has_value());
    EXPECT_FALSE(spy.strike.has_value());
}

TEST(Order, CondorFromSpecHasFourLegsAndStartsNew) {
    // The exact order from interface.md CREATE_ORDER, field by field.
    Order order{
        .client_order_id = "condor-001",
        .strategy_id     = "condor",
        .type            = OrderType::LIMIT,
        .tif             = Tif::DAY,
        .qty             = 1,
        .limit_price     = Money::parse("0.40").value(),
        .price_type      = PriceType::CREDIT,
        .legs            = {
            OrderLeg{spy_option(Right::PUT,  "630"), Side::SELL, 1},
            OrderLeg{spy_option(Right::PUT,  "628"), Side::BUY,  1},
            OrderLeg{spy_option(Right::CALL, "670"), Side::SELL, 1},
            OrderLeg{spy_option(Right::CALL, "672"), Side::BUY,  1},
        },
    };
    // order_id, state, filled_qty, avg_price were not given, so they take defaults.

    EXPECT_EQ(order.legs.size(), 4u);
    EXPECT_EQ(order.legs[0].side, Side::SELL);
    EXPECT_EQ(order.legs[0].instrument.right, Right::PUT);

    EXPECT_EQ(order.state, OrderState::NEW);   // a fresh order is NEW
    EXPECT_EQ(order.filled_qty, 0);
    EXPECT_FALSE(order.avg_price.has_value());  // no fills yet -> no average
    EXPECT_TRUE(order.order_id.empty());        // engine hasn't assigned one
}