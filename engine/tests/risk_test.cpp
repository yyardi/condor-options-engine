#include <gtest/gtest.h>

#include "condor/risk.h"

using namespace condor;

namespace {

Money usd(const char* text) { return Money::parse(text).value(); }

Instrument opt(Right right, const char* strike, const char* expiry = "2026-11-06") {
    return Instrument{"SPY", expiry, right, usd(strike)};
}

// The four-leg condor from interface.md section 3.4: $2 wings, 0.40 credit.
Order spec_condor() {
    return Order{
        .client_order_id = "condor-001",
        .strategy_id = "condor",
        .type = OrderType::LIMIT,
        .tif = Tif::DAY,
        .qty = 1,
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

// $10,000 account: 5% is $500 per order, 20% is $2,000 per underlying.
RiskContext healthy() {
    RiskContext ctx;
    ctx.account_equity = usd("10000");
    return ctx;
}

const RiskLimits kLimits{};

}  // namespace

// ---- is_defined_risk -------------------------------------------------------

TEST(DefinedRisk, SpecCondorIsCovered) { EXPECT_TRUE(is_defined_risk(spec_condor())); }

TEST(DefinedRisk, NakedShortPutIsNot) {
    Order o = spec_condor();
    o.legs = {OrderLeg{opt(Right::PUT, "630"), Side::SELL, 1}};
    EXPECT_FALSE(is_defined_risk(o));
}

TEST(DefinedRisk, LongOfTheOtherRightDoesNotCover) {
    Order o = spec_condor();
    o.legs = {OrderLeg{opt(Right::PUT, "630"), Side::SELL, 1},
              OrderLeg{opt(Right::CALL, "672"), Side::BUY, 1}};
    EXPECT_FALSE(is_defined_risk(o));
}

TEST(DefinedRisk, LongOfAnotherExpiryDoesNotCover) {
    Order o = spec_condor();
    o.legs = {OrderLeg{opt(Right::PUT, "630"), Side::SELL, 1},
              OrderLeg{opt(Right::PUT, "628", "2026-12-18"), Side::BUY, 1}};
    EXPECT_FALSE(is_defined_risk(o));
}

TEST(DefinedRisk, RatioCountsNotJustLegPresence) {
    // Sell two, buy one: one short put is still naked.
    Order o = spec_condor();
    o.legs = {OrderLeg{opt(Right::PUT, "630"), Side::SELL, 2},
              OrderLeg{opt(Right::PUT, "628"), Side::BUY, 1}};
    EXPECT_FALSE(is_defined_risk(o));

    o.legs[1].ratio = 2;
    EXPECT_TRUE(is_defined_risk(o));
}

TEST(DefinedRisk, EmptyOrderShortStockAndBadRatioAreNot) {
    Order o = spec_condor();
    o.legs.clear();
    EXPECT_FALSE(is_defined_risk(o));

    o.legs = {OrderLeg{Instrument{.underlying = "SPY"}, Side::SELL, 1}};
    EXPECT_FALSE(is_defined_risk(o));

    o = spec_condor();
    o.legs[0].ratio = 0;
    EXPECT_FALSE(is_defined_risk(o));
}

// ---- max_loss --------------------------------------------------------------

TEST(MaxLoss, CondorLosesOneWingMinusCredit) {
    // Only one side can finish in the money: (2.00 - 0.40) * 100 = $160.
    EXPECT_EQ(max_loss(spec_condor()), usd("160"));
}

TEST(MaxLoss, ScalesWithQty) {
    Order o = spec_condor();
    o.qty = 3;
    EXPECT_EQ(max_loss(o), usd("480"));
}

TEST(MaxLoss, DebitSpreadLosesTheDebit) {
    // Buy the 630 put, sell the 628 put for a 0.70 debit: worst case both expire worthless.
    Order o = spec_condor();
    o.price_type = PriceType::DEBIT;
    o.limit_price = usd("0.70");
    o.legs = {OrderLeg{opt(Right::PUT, "630"), Side::BUY, 1},
              OrderLeg{opt(Right::PUT, "628"), Side::SELL, 1}};
    EXPECT_EQ(max_loss(o), usd("70"));
}

TEST(MaxLoss, CreditBiggerThanWingNeverGoesNegative) {
    Order o = spec_condor();
    o.limit_price = usd("2.50");
    EXPECT_EQ(max_loss(o), usd("0"));
}

TEST(MaxLoss, EmptyWhenRiskIsUndefined) {
    Order o = spec_condor();
    o.legs = {OrderLeg{opt(Right::CALL, "670"), Side::SELL, 1}};
    EXPECT_FALSE(max_loss(o).has_value());
}

// ---- check_order -----------------------------------------------------------

TEST(CheckOrder, SpecCondorPasses) {
    EXPECT_FALSE(check_order(spec_condor(), healthy(), kLimits).has_value());
}

TEST(CheckOrder, KillSwitch) {
    RiskContext ctx = healthy();
    ctx.kill_switch = true;
    EXPECT_EQ(check_order(spec_condor(), ctx, kLimits), RiskReason::KILL_SWITCH);
}

TEST(CheckOrder, MarketClosed) {
    RiskContext ctx = healthy();
    ctx.market_open = false;
    EXPECT_EQ(check_order(spec_condor(), ctx, kLimits), RiskReason::MARKET_CLOSED);
}

TEST(CheckOrder, UndefinedRisk) {
    Order o = spec_condor();
    o.legs.pop_back();  // drop the long call: the short call is naked
    EXPECT_EQ(check_order(o, healthy(), kLimits), RiskReason::UNDEFINED_RISK);
}

TEST(CheckOrder, ZeroQtyIsRejected) {
    Order o = spec_condor();
    o.qty = 0;
    EXPECT_EQ(check_order(o, healthy(), kLimits), RiskReason::UNDEFINED_RISK);
}

TEST(CheckOrder, MaxLossIsFivePercentOfEquity) {
    // $160 per condor against a $500 limit: 3 fit ($480), 4 do not ($640).
    Order o = spec_condor();
    o.qty = 3;
    EXPECT_FALSE(check_order(o, healthy(), kLimits).has_value());
    o.qty = 4;
    EXPECT_EQ(check_order(o, healthy(), kLimits), RiskReason::MAX_LOSS);
}

TEST(CheckOrder, MaxExposureCountsOpenPositions) {
    // $2,000 limit on the underlying. $1,840 open + $160 lands exactly on it.
    RiskContext ctx = healthy();
    ctx.open_max_loss = usd("1840");
    EXPECT_FALSE(check_order(spec_condor(), ctx, kLimits).has_value());

    ctx.open_max_loss = usd("1840.01");
    EXPECT_EQ(check_order(spec_condor(), ctx, kLimits), RiskReason::MAX_EXPOSURE);
}

TEST(CheckOrder, BadPrice) {
    Order o = spec_condor();
    o.limit_price = usd("0.405");  // half a cent
    EXPECT_EQ(check_order(o, healthy(), kLimits), RiskReason::BAD_PRICE);

    o.limit_price = usd("-0.40");
    EXPECT_EQ(check_order(o, healthy(), kLimits), RiskReason::BAD_PRICE);
}

TEST(CheckOrder, DuplicateId) {
    RiskContext ctx = healthy();
    ctx.client_order_id_seen = true;
    EXPECT_EQ(check_order(spec_condor(), ctx, kLimits), RiskReason::DUPLICATE_ID);
}

TEST(CheckOrder, FirstFailingCheckWinsInSpecOrder) {
    // Everything wrong at once: the kill switch is first in the table.
    Order o = spec_condor();
    o.legs.pop_back();
    o.limit_price = usd("0.405");
    RiskContext ctx = healthy();
    ctx.kill_switch = true;
    ctx.market_open = false;
    ctx.client_order_id_seen = true;
    EXPECT_EQ(check_order(o, ctx, kLimits), RiskReason::KILL_SWITCH);

    ctx.kill_switch = false;
    EXPECT_EQ(check_order(o, ctx, kLimits), RiskReason::MARKET_CLOSED);

    ctx.market_open = true;
    EXPECT_EQ(check_order(o, ctx, kLimits), RiskReason::UNDEFINED_RISK);
}

TEST(CheckOrder, LimitsComeFromConfig) {
    RiskLimits tight;
    tight.max_loss_pct = 0.01;  // $100 on a $10,000 account
    EXPECT_EQ(check_order(spec_condor(), healthy(), tight), RiskReason::MAX_LOSS);
}
