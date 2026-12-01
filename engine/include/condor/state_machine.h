#pragma once

#include <optional> 

#include "enums.h"


namespace condor
{


enum class Transition {
    RISK_FAIL, RISK_PASS, BROKER_REJECT, ACK, FILL_PARTIAL, FILL_COMPLETE, CANCEL_REQUEST, CANCEL_ACK
};

std::optional<OrderState> next_state(OrderState from, Transition t);
    

} // namespace condor

