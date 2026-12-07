// Built only with -DCONDOR_WITH_IBKR=ON. These tests run without TWS: they
// cover what is checkable offline (connection refusal, offline order
// rejection, and that the Intel decimal library actually linked and works).
#include "condor/ibkr_gateway.h"

#include <gtest/gtest.h>

#include "Decimal.h"  // TWS API; validates the libbid link on this platform

namespace condor {
namespace {

struct RecordingListener : GatewayListener {
    std::vector<OrderAckEvent> acks;
    std::vector<OrderRejectEvent> rejects;
    std::vector<std::string> disconnects;

    void on_tick(const TickEvent&) override {}
    void on_chain(const ChainEvent&) override {}
    void on_order_ack(const OrderAckEvent& e) override { acks.push_back(e); }
    void on_fill(const FillEvent&) override {}
    void on_order_reject(const OrderRejectEvent& e) override { rejects.push_back(e); }
    void on_cancel_ack(const CancelAckEvent&) override {}
    void on_disconnect(const std::string& reason) override { disconnects.push_back(reason); }
};

TEST(IbkrGatewayTest, ConnectFailsWhenNoTwsListening) {
    IbkrConfig config;
    config.host = "127.0.0.1";
    config.port = 1;  // nothing listens here
    IbkrGateway gw(config);
    EXPECT_FALSE(gw.connect());
}

TEST(IbkrGatewayTest, SubmitWhileDisconnectedRejects) {
    RecordingListener listener;
    IbkrGateway gw({});
    gw.set_listener(&listener);

    Order order;
    order.order_id = "E-1";
    gw.submit(order);

    ASSERT_EQ(listener.rejects.size(), 1u);
    EXPECT_EQ(listener.rejects[0].order_id, "E-1");
    EXPECT_FALSE(listener.rejects[0].reason.empty());
    EXPECT_TRUE(listener.acks.empty());
}

TEST(IbkrGatewayTest, DecimalRoundTripsThroughIntelLib) {
    const Decimal d = DecimalFunctions::doubleToDecimal(1.25);
    EXPECT_DOUBLE_EQ(DecimalFunctions::decimalToDouble(d), 1.25);
    EXPECT_FALSE(d.isUnset());
}

}  // namespace
}  // namespace condor
