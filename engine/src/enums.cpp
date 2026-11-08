#include "condor/enums.h"

namespace condor {

std::string_view to_string(OrderState s) {
    switch (s) {
        case OrderState::NEW: return "NEW";
        case OrderState::SENT: return "SENT";
        case OrderState::ACKED: return "ACKED";
        case OrderState::CANCEL_REQUESTED: return "CANCEL_REQUESTED";
        case OrderState::CANCELLED: return "CANCELLED";
        case OrderState::FILLED: return "FILLED";
        case OrderState::PARTIAL: return "PARTIAL";
        case OrderState::REJECTED: return "REJECTED";
        case OrderState::RISK_REJECTED: return "RISK_REJECTED";
    }
    return "?";
}
std::optional<OrderState> parse_order_state(std::string_view text) {
    if (text == "NEW") return OrderState::NEW;
    if (text == "SENT") return OrderState::SENT;
    if (text == "ACKED") return OrderState::ACKED;
    if (text == "PARTIAL") return OrderState::PARTIAL;
    if (text == "FILLED") return OrderState::FILLED;
    if (text == "CANCEL_REQUESTED") return OrderState::CANCEL_REQUESTED;
    if (text == "CANCELLED") return OrderState::CANCELLED;
    if (text == "REJECTED") return OrderState::REJECTED;
    if (text == "RISK_REJECTED") return OrderState::RISK_REJECTED;
    return std::nullopt;
}

bool is_terminal(OrderState s) {
    switch (s) {
        case OrderState::FILLED:
        case OrderState::CANCELLED:
        case OrderState::REJECTED:
        case OrderState::RISK_REJECTED:
            return true;
        case OrderState::NEW:
        case OrderState::SENT:
        case OrderState::ACKED:
        case OrderState::PARTIAL:
        case OrderState::CANCEL_REQUESTED:
            return false;
    }
    return false;
}

std::string_view to_string(RiskReason r) {
    switch (r) {
        case RiskReason::KILL_SWITCH: return "KILL_SWITCH";
        case RiskReason::MARKET_CLOSED: return "MARKET_CLOSED";
        case RiskReason::UNDEFINED_RISK: return "UNDEFINED_RISK";
        case RiskReason::MAX_LOSS: return "MAX_LOSS";
        case RiskReason::MAX_EXPOSURE: return "MAX_EXPOSURE";
        case RiskReason::BAD_PRICE: return "BAD_PRICE";
        case RiskReason::DUPLICATE_ID: return "DUPLICATE_ID";
    }
    return "?";
}

std::optional<RiskReason> parse_risk_reason(std::string_view text) {
    if (text == "KILL_SWITCH") return RiskReason::KILL_SWITCH;
    if (text == "MARKET_CLOSED") return RiskReason::MARKET_CLOSED;
    if (text == "UNDEFINED_RISK") return RiskReason::UNDEFINED_RISK;
    if (text == "MAX_LOSS") return RiskReason::MAX_LOSS;
    if (text == "MAX_EXPOSURE") return RiskReason::MAX_EXPOSURE;
    if (text == "BAD_PRICE") return RiskReason::BAD_PRICE;
    if (text == "DUPLICATE_ID") return RiskReason::DUPLICATE_ID;
    return std::nullopt;
}

// ---- Right: wire format is the single letter "C" / "P" ----------------------

std::string_view to_string(Right r) {
    switch (r) {
        case Right::CALL: return "C";
        case Right::PUT: return "P";
    }
    return "?";
}

std::optional<Right> parse_right(std::string_view text) {
    if (text == "C") return Right::CALL;
    if (text == "P") return Right::PUT;
    return std::nullopt;
}

// ---- OrderType --------------------------------------------------------------

std::string_view to_string(OrderType t) {
    switch (t) {
        case OrderType::LIMIT: return "LIMIT";
    }
    return "?";
}

std::optional<OrderType> parse_order_type(std::string_view text) {
    if (text == "LIMIT") return OrderType::LIMIT;
    return std::nullopt;
}

// ---- Tif --------------------------------------------------------------------

std::string_view to_string(Tif t) {
    switch (t) {
        case Tif::DAY: return "DAY";
    }
    return "?";
}

std::optional<Tif> parse_tif(std::string_view text) {
    if (text == "DAY") return Tif::DAY;
    return std::nullopt;
}

// ---- PriceType --------------------------------------------------------------

std::string_view to_string(PriceType t) {
    switch (t) {
        case PriceType::CREDIT: return "CREDIT";
        case PriceType::DEBIT: return "DEBIT";
    }
    return "?";
}

std::optional<PriceType> parse_price_type(std::string_view text) {
    if (text == "CREDIT") return PriceType::CREDIT;
    if (text == "DEBIT") return PriceType::DEBIT;
    return std::nullopt;
}

// ---- Side -------------------------------------------------------------------

std::string_view to_string(Side s) {
    switch (s) {
        case Side::BUY: return "BUY";
        case Side::SELL: return "SELL";
    }
    return "?";
}

std::optional<Side> parse_side(std::string_view text) {
    if (text == "BUY") return Side::BUY;
    if (text == "SELL") return Side::SELL;
    return std::nullopt;
}




}