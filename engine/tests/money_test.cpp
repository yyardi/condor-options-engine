#include <gtest/gtest.h>

#include <cstdint>
#include <initializer_list>
#include <string_view>

#include "condor/money.h"

using condor::Money;

namespace {

// Parses and fails the test if parsing didn't succeed.
int64_t units_of(std::string_view text) {
    auto m = Money::parse(text);
    EXPECT_TRUE(m.has_value()) << "failed to parse '" << text << "'";
    return m ? m->units : INT64_MIN;
}

}  // namespace

TEST(MoneyParse, ParsesDecimalStrings) {
    EXPECT_EQ(units_of("1.15"), 11500);
    EXPECT_EQ(units_of("0.40"), 4000);
    EXPECT_EQ(units_of("650.12"), 6501200);
    EXPECT_EQ(units_of("650"), 6500000);
    EXPECT_EQ(units_of("0"), 0);
    EXPECT_EQ(units_of("0.0001"), 1);
    EXPECT_EQ(units_of("0.5"), 5000);
}

TEST(MoneyParse, ParsesNegative) {
    EXPECT_EQ(units_of("-1.15"), -11500);
    EXPECT_EQ(units_of("-0.40"), -4000);
}

TEST(MoneyParse, RejectsMalformed) {
    for (const char* bad : {"", "-", "abc", "1.", ".5", "1e3", "1.15.0",
                            "1.12345", "1,15", " 1.15", "+1.15",
                            "123456789012345"}) {
        EXPECT_FALSE(Money::parse(bad).has_value()) << "accepted '" << bad << "'";
    }
}

TEST(MoneyFromDouble, RoundsInsteadOfTruncating) {
    EXPECT_EQ(Money::from_double(1.15).units, 11500);
    EXPECT_EQ(Money::from_double(0.1 + 0.2).units, 3000);
    EXPECT_EQ(Money::from_double(-0.40).units, -4000);
}

TEST(MoneyFromCents, ScalesBy100) {
    EXPECT_EQ(Money::from_cents(115).units, 11500);
    EXPECT_EQ(Money::from_cents(0).units, 0);
}

TEST(MoneyToString, AlwaysFourDecimals) {
    EXPECT_EQ(Money{11500}.to_string(), "1.1500");
    EXPECT_EQ(Money{-4000}.to_string(), "-0.4000");
    EXPECT_EQ(Money{0}.to_string(), "0.0000");
    EXPECT_EQ(Money{1}.to_string(), "0.0001");
    EXPECT_EQ(Money{6501200}.to_string(), "650.1200");
}

TEST(MoneyToString, RoundTripsWithParse) {
    for (const char* s : {"1.1500", "-0.4000", "0.0000", "650.1200"}) {
        EXPECT_EQ(Money::parse(s)->to_string(), s);
    }
}

TEST(MoneyToDouble, ConvertsBackToDollars) {
    EXPECT_DOUBLE_EQ(Money{11500}.to_double(), 1.15);
    EXPECT_DOUBLE_EQ(Money{-4000}.to_double(), -0.40);
}

TEST(MoneyTick, IsCentMultiple) {
    EXPECT_TRUE(Money{11500}.is_cent_multiple());
    EXPECT_TRUE(Money{0}.is_cent_multiple());
    EXPECT_TRUE(Money{-4000}.is_cent_multiple());
    EXPECT_FALSE(Money{11550}.is_cent_multiple());
    EXPECT_FALSE(Money{1}.is_cent_multiple());
}

TEST(MoneyArithmetic, OperatorsWorkOnUnits) {
    const Money a{11500};
    const Money b{4000};
    EXPECT_EQ(a + b, Money{15500});
    EXPECT_EQ(a - b, Money{7500});
    EXPECT_EQ(-a, Money{-11500});
    EXPECT_EQ(b * 3, Money{12000});
    EXPECT_TRUE(b < a);
    EXPECT_TRUE(a >= b);
    EXPECT_TRUE(a == Money{11500});
    EXPECT_TRUE(a != b);
}