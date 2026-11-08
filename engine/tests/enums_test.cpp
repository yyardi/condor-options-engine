#include <gtest/gtest.h>

#include <string_view>

#include "condor/enums.h"

using namespace condor;

// ---- OrderState -------------------------------------------------------------

TEST(OrderStateEnum, RoundTripsEveryValue) {
    const OrderState all[] = {
        OrderState::NEW, OrderState::SENT, OrderState::ACKED, OrderState::PARTIAL,
        OrderState::FILLED, OrderState::CANCEL_REQUESTED, OrderState::CANCELLED,
        OrderState::REJECTED, OrderState::RISK_REJECTED};
    for (OrderState s : all) {
        auto back = parse_order_state(to_string(s));
        ASSERT_TRUE(back.has_value()) << to_string(s);
        EXPECT_EQ(*back, s);
    }
}

TEST(OrderStateEnum, WireNamesMatchSpec) {
    EXPECT_EQ(to_string(OrderState::RISK_REJECTED), "RISK_REJECTED");
    EXPECT_EQ(to_string(OrderState::CANCEL_REQUESTED), "CANCEL_REQUESTED");
}

TEST(OrderStateEnum, RejectsUnknownText) {
    for (std::string_view bad : {"", "FILLD", "filled", "Filled", " FILLED"}) {
        EXPECT_FALSE(parse_order_state(bad).has_value()) << "accepted '" << bad << "'";
    }
}

TEST(OrderStateEnum, ExactlyFourStatesAreTerminal) {
    EXPECT_TRUE(is_terminal(OrderState::FILLED));
    EXPECT_TRUE(is_terminal(OrderState::CANCELLED));
    EXPECT_TRUE(is_terminal(OrderState::REJECTED));
    EXPECT_TRUE(is_terminal(OrderState::RISK_REJECTED));
    EXPECT_FALSE(is_terminal(OrderState::NEW));
    EXPECT_FALSE(is_terminal(OrderState::SENT));
    EXPECT_FALSE(is_terminal(OrderState::ACKED));
    EXPECT_FALSE(is_terminal(OrderState::PARTIAL));
    EXPECT_FALSE(is_terminal(OrderState::CANCEL_REQUESTED));
}

// ---- RiskReason -------------------------------------------------------------

TEST(RiskReasonEnum, RoundTripsEveryValue) {
    const RiskReason all[] = {
        RiskReason::KILL_SWITCH, RiskReason::MARKET_CLOSED, RiskReason::UNDEFINED_RISK,
        RiskReason::MAX_LOSS, RiskReason::MAX_EXPOSURE, RiskReason::BAD_PRICE,
        RiskReason::DUPLICATE_ID};
    for (RiskReason r : all) {
        auto back = parse_risk_reason(to_string(r));
        ASSERT_TRUE(back.has_value()) << to_string(r);
        EXPECT_EQ(*back, r);
    }
    EXPECT_FALSE(parse_risk_reason("NOT_A_REASON").has_value());
}

// ---- Right ------------------------------------------------------------------

TEST(RightEnum, WireFormatIsSingleLetter) {
    EXPECT_EQ(to_string(Right::CALL), "C");
    EXPECT_EQ(to_string(Right::PUT), "P");
    EXPECT_EQ(parse_right("C"), Right::CALL);
    EXPECT_EQ(parse_right("P"), Right::PUT);
    EXPECT_FALSE(parse_right("CALL").has_value());
    EXPECT_FALSE(parse_right("c").has_value());
    EXPECT_FALSE(parse_right("").has_value());
}

// ---- OrderType, Tif, PriceType, Side ----------------------------------------

TEST(OrderTypeEnum, RoundTrips) {
    EXPECT_EQ(parse_order_type(to_string(OrderType::LIMIT)), OrderType::LIMIT);
    EXPECT_FALSE(parse_order_type("MARKET").has_value());
}

TEST(TifEnum, RoundTrips) {
    EXPECT_EQ(parse_tif(to_string(Tif::DAY)), Tif::DAY);
    EXPECT_FALSE(parse_tif("GTC").has_value());
}

TEST(PriceTypeEnum, RoundTrips) {
    EXPECT_EQ(parse_price_type(to_string(PriceType::CREDIT)), PriceType::CREDIT);
    EXPECT_EQ(parse_price_type(to_string(PriceType::DEBIT)), PriceType::DEBIT);
    EXPECT_FALSE(parse_price_type("NET").has_value());
}

TEST(SideEnum, RoundTrips) {
    EXPECT_EQ(parse_side(to_string(Side::BUY)), Side::BUY);
    EXPECT_EQ(parse_side(to_string(Side::SELL)), Side::SELL);
    EXPECT_FALSE(parse_side("buy").has_value());
    EXPECT_FALSE(parse_side("").has_value());
}