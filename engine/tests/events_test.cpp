#include <gtest/gtest.h>

#include "condor/events.h"

using namespace condor;

static Instrument spy_option(Right right, const char* strike) {
    return Instrument{"SPY", "2026-11-06", right, Money::parse(strike).value()};
}

TEST(TimerEvent, EqualityComparesNameAndTs) {
    TimerEvent a{"market_open", 1761436800000000000LL};
    TimerEvent b{"market_open", 1761436800000000000LL};
    EXPECT_EQ(a, b);

    b.name = "market_close";
    EXPECT_NE(a, b);
}

TEST(CommandEvent, CarriesTopicAndRawPayload) {
    // The event loop routes on topic; the payload is parsed later by the
    // command handler, so it stays a string here.
    CommandEvent cmd{"CANCEL", R"({"v": 1, "client_order_id": "condor-001"})", 0};
    EXPECT_EQ(cmd.topic, "CANCEL");
    EXPECT_NE(cmd.payload_json.find("condor-001"), std::string::npos);
}

TEST(FillEvent, TwoLegFillsCompareFieldwise) {
    LegFill sell{spy_option(Right::PUT, "630"), Side::SELL, 1, Money::parse("1.10").value()};
    LegFill buy{spy_option(Right::PUT, "628"), Side::BUY, 1, Money::parse("0.70").value()};

    FillEvent a{"E-42", {sell, buy}, 1761436800000000000LL};
    FillEvent b{"E-42", {sell, buy}, 1761436800000000000LL};
    EXPECT_EQ(a, b);

    b.legs[1].price = Money::parse("0.71").value();
    EXPECT_NE(a, b);
}

TEST(TickEvent, StockTickHasNoOptionFields) {
    TickEvent tick{
        .instrument = Instrument{.underlying = "SPY"},
        .bid = Money::parse("650.12").value(),
        .ask = Money::parse("650.14").value(),
        .bid_size = 300,
        .ask_size = 200,
        .last = Money::parse("650.13").value(),
        .ts = 1761436800000000000LL,
    };
    EXPECT_FALSE(tick.instrument.strike.has_value());
    EXPECT_LT(tick.bid, tick.ask);
}

TEST(ChainEvent, GreeksAreEmptyUntilSet) {
    OptionQuote q{.strike = Money::parse("630").value(),
                  .right = Right::PUT,
                  .bid = Money::parse("1.08").value(),
                  .ask = Money::parse("1.12").value()};
    EXPECT_FALSE(q.iv.has_value());
    EXPECT_FALSE(q.delta.has_value());

    q.delta = -0.16;
    ASSERT_TRUE(q.delta.has_value());
    EXPECT_DOUBLE_EQ(*q.delta, -0.16);
}
