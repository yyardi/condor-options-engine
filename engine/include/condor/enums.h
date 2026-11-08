#pragma once

#include <optional>
#include <string_view>

namespace condor {

// enums from interface.md part 4
enum class OrderState {
    NEW, SENT, ACKED, PARTIAL, FILLED, CANCEL_REQUESTED, CANCELLED, REJECTED, RISK_REJECTED

};
std::string_view to_string(OrderState s);
std::optional<OrderState> parse_order_state(std::string_view text);
bool is_terminal(OrderState s);


enum class RiskReason {
    KILL_SWITCH, MARKET_CLOSED, UNDEFINED_RISK, MAX_LOSS, MAX_EXPOSURE, BAD_PRICE, DUPLICATE_ID
};
std::string_view to_string(RiskReason r);
std::optional<RiskReason> parse_risk_reason(std::string_view text);

enum class Right {
    PUT, CALL
};
std::string_view to_string(Right r);
std::optional<Right> parse_right(std::string_view text);

enum class OrderType {
    LIMIT
};

std::string_view to_string(OrderType t);
std::optional<OrderType> parse_order_type(std::string_view text);

enum class Tif {
    DAY
};

std::string_view to_string(Tif t);
std::optional<Tif> parse_tif(std::string_view text);

enum class PriceType {
    CREDIT, DEBIT
};

std::string_view to_string(PriceType t);
std::optional<PriceType> parse_price_type(std::string_view text);

enum class Side {
    SELL, BUY
};

std::string_view to_string(Side s);
std::optional<Side> parse_side(std::string_view text);


} // namespace condor



