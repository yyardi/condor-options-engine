#include "condor/money.h"

namespace condor {

std::optional<Money> Money::parse(std::string_view text) {
    if (text.empty()) return std::nullopt;

    size_t i = 0;
    bool negative = false;
    if (text[i] == '-') {
        negative = true;
        ++i;
    }
    if (i >= text.size()) return std::nullopt;

    // Whole dollars. At least one digit required, so ".5" is rejected.
    int64_t whole = 0;
    size_t whole_digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
        whole = whole * 10 + (text[i] - '0');
        ++whole_digits;
        ++i;
    }
    if (whole_digits == 0) return std::nullopt;
    // 14 digits of dollars times 10^4 stays inside int64. Anything longer overflows.
    if (whole_digits > 14) return std::nullopt;

    // Optional fraction: one to four digits, so "1." and "1.12345" are rejected.
    int64_t frac = 0;
    size_t frac_digits = 0;
    if (i < text.size() && text[i] == '.') {
        ++i;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            frac = frac * 10 + (text[i] - '0');
            ++frac_digits;
            ++i;
        }
        if (frac_digits == 0 || frac_digits > 4) return std::nullopt;
    }

    // Anything left over ("1e3", "1.15.0") is malformed.
    if (i != text.size()) return std::nullopt;

    // Scale the fraction to four places: "4" -> 4000, "40" -> 4000, "0001" -> 1.
    for (size_t d = frac_digits; d < 4; ++d) frac *= 10;

    const int64_t units = whole * kUnitsPerDollar + frac;
    return Money{negative ? -units : units};
}

std::string Money::to_string() const {
    const bool negative = units < 0;
    // Split before negating so INT64_MIN doesn't overflow.
    int64_t whole = units / kUnitsPerDollar;
    int64_t frac = units % kUnitsPerDollar;
    if (negative) {
        whole = -whole;
        frac = -frac;
    }
    std::string frac_str = std::to_string(frac);
    frac_str.insert(0, 4 - frac_str.size(), '0');
    return (negative ? "-" : "") + std::to_string(whole) + "." + frac_str;
}

}  // namespace condor