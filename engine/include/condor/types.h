#pragma once

#include <optional> 
#include <string>
#include "condor/enums.h"
#include "condor/money.h"
#include <cstdint>
#include <vector>

namespace condor {

using Timestamp = int64_t;

struct Instrument {
    std::string underlying;
    std::optional<std::string> expiry; 
    std::optional<Right> right;
    std::optional<Money> strike; 

    bool operator==(const Instrument&) const = default;

};

struct OrderLeg {
    Instrument instrument;
    Side side;
    int32_t ratio = 1;
    bool operator==(const OrderLeg&) const = default;

};

struct Order {
    // from CREATE_ORDER (section 3.4)
    std::string client_order_id;
    std::string strategy_id;
    OrderType type;
    Tif tif;
    int32_t qty = 0;
    Money limit_price;
    PriceType price_type;
    std::vector<OrderLeg> legs;

    // from EXECUTION (section 3.3), the engine fills these in over time
    std::string order_id;
    OrderState state = OrderState::NEW;
    int32_t filled_qty = 0;
    std::optional<Money> avg_price;

    bool operator==(const Order&) const = default;
};





}