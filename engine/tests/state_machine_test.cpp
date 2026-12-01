#include <gtest/gtest.h>

#include "condor/state_machine.h"

using namespace condor;

namespace {

struct Row {
    OrderState from;
    Transition t;
    OrderState to;
};

// The From / Allowed-to table in interface.md section 4, one row per arrow.
const Row kAllowed[] = {
    {OrderState::NEW, Transition::RISK_FAIL, OrderState::RISK_REJECTED},
    {OrderState::NEW, Transition::RISK_PASS, OrderState::SENT},
    {OrderState::SENT, Transition::ACK, OrderState::ACKED},
    {OrderState::SENT, Transition::BROKER_REJECT, OrderState::REJECTED},
    {OrderState::ACKED, Transition::FILL_PARTIAL, OrderState::PARTIAL},
    {OrderState::ACKED, Transition::FILL_COMPLETE, OrderState::FILLED},
    {OrderState::ACKED, Transition::CANCEL_REQUEST, OrderState::CANCEL_REQUESTED},
    {OrderState::PARTIAL, Transition::FILL_PARTIAL, OrderState::PARTIAL},
    {OrderState::PARTIAL, Transition::FILL_COMPLETE, OrderState::FILLED},
    {OrderState::PARTIAL, Transition::CANCEL_REQUEST, OrderState::CANCEL_REQUESTED},
    {OrderState::CANCEL_REQUESTED, Transition::CANCEL_ACK, OrderState::CANCELLED},
    {OrderState::CANCEL_REQUESTED, Transition::FILL_COMPLETE, OrderState::FILLED},
};

const OrderState kAllStates[] = {
    OrderState::NEW, OrderState::SENT, OrderState::ACKED, OrderState::PARTIAL,
    OrderState::FILLED, OrderState::CANCEL_REQUESTED, OrderState::CANCELLED,
    OrderState::REJECTED, OrderState::RISK_REJECTED};

const Transition kAllTransitions[] = {
    Transition::RISK_FAIL, Transition::RISK_PASS, Transition::BROKER_REJECT,
    Transition::ACK, Transition::FILL_PARTIAL, Transition::FILL_COMPLETE,
    Transition::CANCEL_REQUEST, Transition::CANCEL_ACK};

bool is_allowed(OrderState from, Transition t) {
    for (const Row& r : kAllowed) {
        if (r.from == from && r.t == t) return true;
    }
    return false;
}

}  // namespace

TEST(StateMachine, EveryAllowedTransitionLandsWhereTheSpecSays) {
    for (const Row& r : kAllowed) {
        auto got = next_state(r.from, r.t);
        ASSERT_TRUE(got.has_value())
            << to_string(r.from) << " + transition " << static_cast<int>(r.t);
        EXPECT_EQ(*got, r.to) << "from " << to_string(r.from);
    }
}

// 9 states x 8 transitions = 72 pairs. 12 are allowed; the other 60 must be
// refused, so a typo in the switch can't quietly open a new path.
TEST(StateMachine, EveryOtherPairIsRefused) {
    int refused = 0;
    for (OrderState from : kAllStates) {
        for (Transition t : kAllTransitions) {
            if (is_allowed(from, t)) continue;
            EXPECT_FALSE(next_state(from, t).has_value())
                << to_string(from) << " + transition " << static_cast<int>(t);
            ++refused;
        }
    }
    EXPECT_EQ(refused, 60);
}

TEST(StateMachine, TerminalStatesNeverMove) {
    for (OrderState from : kAllStates) {
        if (!is_terminal(from)) continue;
        for (Transition t : kAllTransitions) {
            EXPECT_FALSE(next_state(from, t).has_value()) << to_string(from);
        }
    }
}

// The one race the spec calls out: a fill can arrive before the cancel lands.
TEST(StateMachine, FillCanBeatTheCancel) {
    EXPECT_EQ(next_state(OrderState::CANCEL_REQUESTED, Transition::FILL_COMPLETE),
              OrderState::FILLED);
}

// A full happy path, walked one step at a time like the event loop will.
TEST(StateMachine, HappyPathNewToFilled) {
    OrderState s = OrderState::NEW;
    for (Transition t : {Transition::RISK_PASS, Transition::ACK,
                         Transition::FILL_PARTIAL, Transition::FILL_COMPLETE}) {
        auto next = next_state(s, t);
        ASSERT_TRUE(next.has_value());
        s = *next;
    }
    EXPECT_EQ(s, OrderState::FILLED);
    EXPECT_TRUE(is_terminal(s));
}
