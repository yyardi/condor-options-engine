#pragma once
#include <cstdint>
#include <cmath>
#include <compare>
#include <optional>
#include <string>
#include <string_view>


namespace condor {

struct Money {
    int64_t units;
    static constexpr int64_t kUnitsPerDollar = 10000;
    static constexpr int64_t kUnitsPerCent = 100;


    Money() : units(0) {}

    explicit Money(int64_t u) : units(u) {}
    
    static Money from_cents(int64_t cents) { return Money{cents*kUnitsPerCent}; }

    static Money from_double(double d) { return Money{std::llround(d*kUnitsPerDollar)}; }

    static std::optional<Money> parse(std::string_view text);

    double to_double() const { return static_cast<double>(units) / kUnitsPerDollar; }
    std::string to_string() const;  // always four decimals, "1.1500"

    bool is_cent_multiple() const { return units % kUnitsPerCent == 0; }

    Money operator+(const Money& o) const { return Money{units + o.units}; }
    Money operator-(const Money& o) const { return Money{units - o.units}; }
    Money operator-() const { return Money{-units}; }
    Money operator*(int64_t qty) const { return Money{units * qty}; }

    bool operator==(const Money&) const = default;
    auto operator<=>(const Money&) const = default;


};



}