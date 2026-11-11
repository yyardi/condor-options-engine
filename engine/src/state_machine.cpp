
#include "condor/state_machine.h"
namespace condor {


std::optional<OrderState> next_state(OrderState from, Transition t) {
    switch (from) {
        case OrderState::NEW:
            if (t == Transition::RISK_FAIL) return OrderState::RISK_REJECTED;
            if (t == Transition::RISK_PASS) return OrderState::SENT;
            return std::nullopt;

        case OrderState::SENT:
            if (t == Transition::ACK) return OrderState::ACKED;
            if (t == Transition::BROKER_REJECT) return OrderState::REJECTED;
            return std::nullopt;

        case OrderState::ACKED:
        case OrderState::PARTIAL:
            if (t == Transition::FILL_PARTIAL) return OrderState::PARTIAL;
            if (t == Transition::FILL_COMPLETE) return OrderState::FILLED;
            if (t == Transition::CANCEL_REQUEST) return OrderState::CANCEL_REQUESTED;
            return std::nullopt;

        case OrderState::CANCEL_REQUESTED:
            if (t == Transition::CANCEL_ACK) return OrderState::CANCELLED;
            if (t == Transition::FILL_COMPLETE) return OrderState::FILLED;  // fill beat the cancel
            return std::nullopt;

        case OrderState::FILLED:
        case OrderState::CANCELLED:
        case OrderState::REJECTED:
        case OrderState::RISK_REJECTED:
            return std::nullopt;  // terminal
    }
    return std::nullopt;
}

}