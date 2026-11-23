#include <gtest/gtest.h>

#include "condor/positions.h"

using namespace condor;

namespace {

Money usd(const char* text) { return Money::parse(text).value(); }

Instrument put630() { return Instrument{"SPY", "2026-11-06", Right::PUT, usd("630")}; }
Instrument put628() { return Instrument{"SPY", "2026-11-06", Right::PUT, usd("628")}; }

}  // namespace

TEST(PositionBook, SellOpensShortAtFillPrice) {
    PositionBook book;
    book.apply_fill("condor", put630(), Side::SELL, 1, usd("1.10"));

    const auto pos = book.positions("condor");
    ASSERT_EQ(pos.size(), 1u);
    EXPECT_EQ(pos[0].qty, -1);
    EXPECT_EQ(pos[0].avg_price, usd("1.10"));
    EXPECT_EQ(book.realized_pnl("condor"), usd("0"));
}

TEST(PositionBook, AddingToAPositionAveragesThePrice) {
    PositionBook book;
    book.apply_fill("condor", put630(), Side::SELL, 1, usd("1.00"));
    book.apply_fill("condor", put630(), Side::SELL, 3, usd("1.20"));

    const auto pos = book.positions("condor");
    EXPECT_EQ(pos[0].qty, -4);
    EXPECT_EQ(pos[0].avg_price, usd("1.15"));
}

TEST(PositionBook, BuyingBackAShortRealizesTheDifference) {
    PositionBook book;
    book.apply_fill("condor", put630(), Side::SELL, 1, usd("1.10"));
    book.apply_fill("condor", put630(), Side::BUY, 1, usd("0.50"));

    // Sold at 1.10, bought back at 0.50: 0.60 * 100 = $60.
    EXPECT_EQ(book.realized_pnl("condor"), usd("60"));
    EXPECT_TRUE(book.positions("condor").empty());
}

TEST(PositionBook, SellingALongRealizesTheDifference) {
    PositionBook book;
    book.apply_fill("condor", put628(), Side::BUY, 2, usd("0.90"));
    book.apply_fill("condor", put628(), Side::SELL, 1, usd("0.40"));

    // Bought at 0.90, sold one at 0.40: -0.50 * 100 = -$50. One contract stays long.
    EXPECT_EQ(book.realized_pnl("condor"), usd("-50"));
    const auto pos = book.positions("condor");
    ASSERT_EQ(pos.size(), 1u);
    EXPECT_EQ(pos[0].qty, 1);
    EXPECT_EQ(pos[0].avg_price, usd("0.90"));
}

TEST(PositionBook, FlippingThroughZeroReopensAtTheFillPrice) {
    PositionBook book;
    book.apply_fill("condor", put630(), Side::SELL, 1, usd("1.00"));
    book.apply_fill("condor", put630(), Side::BUY, 3, usd("0.80"));

    EXPECT_EQ(book.realized_pnl("condor"), usd("20"));
    const auto pos = book.positions("condor");
    EXPECT_EQ(pos[0].qty, 2);
    EXPECT_EQ(pos[0].avg_price, usd("0.80"));
}

TEST(PositionBook, StrategiesAreKeptApart) {
    PositionBook book;
    book.apply_fill("a", put630(), Side::SELL, 1, usd("1.10"));
    book.apply_fill("b", put630(), Side::BUY, 1, usd("1.10"));

    EXPECT_EQ(book.positions("a")[0].qty, -1);
    EXPECT_EQ(book.positions("b")[0].qty, 1);
    EXPECT_TRUE(book.positions("nobody").empty());
}

TEST(PositionBook, NetLegsCombineStrategiesAndDropFlatInstruments) {
    PositionBook book;
    book.apply_fill("a", put630(), Side::SELL, 2, usd("1.10"));
    book.apply_fill("b", put630(), Side::BUY, 2, usd("1.10"));  // nets to zero
    book.apply_fill("a", put628(), Side::BUY, 3, usd("0.90"));

    const auto legs = book.net_legs("SPY");
    ASSERT_EQ(legs.size(), 1u);
    EXPECT_EQ(legs[0].instrument, put628());
    EXPECT_EQ(legs[0].side, Side::BUY);
    EXPECT_EQ(legs[0].ratio, 3);

    EXPECT_TRUE(book.net_legs("QQQ").empty());
}

TEST(InstrumentKey, OptionAndStockAreDistinct) {
    EXPECT_EQ(instrument_key(Instrument{.underlying = "SPY"}), "SPY");
    EXPECT_EQ(instrument_key(put630()), "SPY|2026-11-06|P|6300000");
    EXPECT_NE(instrument_key(put630()), instrument_key(put628()));
}
