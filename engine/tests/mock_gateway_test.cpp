#include "condor/mock_gateway.h"

#include <gtest/gtest.h>

#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace condor {
namespace {

// Fake listener that records every callback it receives.
struct RecordingListener : GatewayListener {
    std::vector<TickEvent> ticks;
    std::vector<ChainEvent> chains;
    std::vector<OrderAckEvent> acks;
    std::vector<FillEvent> fills;
    std::vector<OrderRejectEvent> rejects;
    std::vector<CancelAckEvent> cancel_acks;
    std::vector<std::string> disconnects;

    void on_tick(const TickEvent& e) override { ticks.push_back(e); }
    void on_chain(const ChainEvent& e) override { chains.push_back(e); }
    void on_order_ack(const OrderAckEvent& e) override { acks.push_back(e); }
    void on_fill(const FillEvent& e) override { fills.push_back(e); }
    void on_order_reject(const OrderRejectEvent& e) override { rejects.push_back(e); }
    void on_cancel_ack(const CancelAckEvent& e) override { cancel_acks.push_back(e); }
    void on_disconnect(const std::string& reason) override { disconnects.push_back(reason); }
};

// Four real CHAIN events (two quote dates x two expiries, 22 options each),
// taken from the SPY fixture.
std::string sample_path() {
    return std::string(CONDOR_TEST_DATA_DIR) + "/spy_sample.jsonl";
}

std::string write_temp(const std::string& name, const std::string& content) {
    std::string path = testing::TempDir() + name;
    std::ofstream out(path);
    out << content;
    return path;
}

TEST(MockGatewayTest, ConnectFailsWhenFileMissing) {
    MockGateway gw("no/such/file.jsonl");
    EXPECT_FALSE(gw.connect());
}

TEST(MockGatewayTest, ConnectOpensReplayFile) {
    MockGateway gw(sample_path());
    EXPECT_TRUE(gw.connect());
}

TEST(MockGatewayTest, StepBeforeConnectReturnsFalse) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    EXPECT_FALSE(gw.step());
    EXPECT_TRUE(listener.chains.empty());
}

TEST(MockGatewayTest, StepEmitsOneChainPerLineThenStops) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    EXPECT_TRUE(gw.step());
    EXPECT_EQ(listener.chains.size(), 1u);
    EXPECT_TRUE(gw.step());
    EXPECT_TRUE(gw.step());
    EXPECT_TRUE(gw.step());
    EXPECT_EQ(listener.chains.size(), 4u);

    EXPECT_FALSE(gw.step());
    EXPECT_EQ(listener.chains.size(), 4u);

    // lines arrive in file order
    EXPECT_EQ(listener.chains[0].expiry, "2025-10-17");
    EXPECT_EQ(listener.chains[1].expiry, "2025-11-21");
    EXPECT_EQ(listener.chains[2].expiry, "2025-10-17");
    EXPECT_EQ(listener.chains[3].expiry, "2025-11-21");
}

TEST(MockGatewayTest, RunEmitsEveryLine) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.run();

    EXPECT_EQ(listener.chains.size(), 4u);
    // only chains: no other callback fires during replay
    EXPECT_TRUE(listener.ticks.empty());
    EXPECT_TRUE(listener.rejects.empty());
    EXPECT_TRUE(listener.disconnects.empty());
}

TEST(MockGatewayTest, ParsesChainFields) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());
    ASSERT_TRUE(gw.step());

    const ChainEvent& ev = listener.chains.at(0);
    EXPECT_EQ(ev.ts, 1760385600000000000LL);
    EXPECT_EQ(ev.underlying, "SPY");
    EXPECT_EQ(ev.expiry, "2025-10-17");
    EXPECT_EQ(ev.spot, Money::from_double(663.265));
    EXPECT_EQ(ev.dte, 4);
    EXPECT_FALSE(ev.iv_rank.has_value());
    ASSERT_EQ(ev.options.size(), 22u);

    const OptionQuote& q = ev.options.at(0);
    EXPECT_EQ(q.strike, Money::from_double(640.0));
    EXPECT_EQ(q.right, Right::CALL);
    EXPECT_EQ(q.bid, Money::from_double(23.83));
    EXPECT_EQ(q.ask, Money::from_double(23.96));
    ASSERT_TRUE(q.iv.has_value());
    EXPECT_DOUBLE_EQ(*q.iv, 0.216784);
    ASSERT_TRUE(q.delta.has_value());
    EXPECT_DOUBLE_EQ(*q.delta, 0.945649);
    ASSERT_TRUE(q.gamma.has_value());
    EXPECT_DOUBLE_EQ(*q.gamma, 0.007321);
    ASSERT_TRUE(q.vega.has_value());
    EXPECT_DOUBLE_EQ(*q.vega, 0.076518);
    ASSERT_TRUE(q.theta.has_value());
    EXPECT_DOUBLE_EQ(*q.theta, -0.273467);

    // puts parse too
    const OptionQuote& p = ev.options.at(1);
    EXPECT_EQ(p.right, Right::PUT);
    ASSERT_TRUE(p.delta.has_value());
    EXPECT_LT(*p.delta, 0.0);
}

TEST(MockGatewayTest, NullGreeksParseAsNullopt) {
    // replay.py writes all five analytics fields as null when the mid is
    // outside no-arbitrage bounds
    std::string path = write_temp(
        "null_greeks.jsonl",
        R"({"v": 1, "ts": 1760385600000000000, "underlying": "SPY", "expiry": "2025-10-17", "spot": 663.0, "dte": 4, "iv_rank": null, "options": [{"strike": 640.0, "right": "P", "bid": 0.01, "ask": 0.02, "iv": null, "delta": null, "gamma": null, "vega": null, "theta": null}]})"
        "\n");

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());
    ASSERT_TRUE(gw.step());

    ASSERT_EQ(listener.chains.size(), 1u);
    ASSERT_EQ(listener.chains[0].options.size(), 1u);
    const OptionQuote& q = listener.chains[0].options[0];
    EXPECT_FALSE(q.iv.has_value());
    EXPECT_FALSE(q.delta.has_value());
    EXPECT_FALSE(q.gamma.has_value());
    EXPECT_FALSE(q.vega.has_value());
    EXPECT_FALSE(q.theta.has_value());
    EXPECT_EQ(q.bid, Money::from_double(0.01));
}

TEST(MockGatewayTest, TrailingBlankLineIsNotAnEvent) {
    std::string path = write_temp(
        "blank_line.jsonl",
        R"({"v": 1, "ts": 1, "underlying": "SPY", "expiry": "2025-10-17", "spot": 663.0, "dte": 4, "iv_rank": null, "options": []})"
        "\n\n");

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    EXPECT_TRUE(gw.step());
    EXPECT_FALSE(gw.step());
    EXPECT_EQ(listener.chains.size(), 1u);
}

TEST(MockGatewayTest, MalformedLineThrowsWithContext) {
    std::string path = write_temp("malformed.jsonl", "this is not json\n");

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    EXPECT_THROW(gw.step(), std::runtime_error);
}

TEST(MockGatewayTest, StepWithoutListenerThrows) {
    MockGateway gw(sample_path());
    ASSERT_TRUE(gw.connect());
    EXPECT_THROW(gw.step(), std::logic_error);
}

TEST(MockGatewayTest, SubmitRejectsAtReplayClock) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());
    ASSERT_TRUE(gw.step());

    Order order;
    order.order_id = "E-1";
    order.client_order_id = "condor-001";
    order.strategy_id = "condor";
    gw.submit(order);

    ASSERT_EQ(listener.rejects.size(), 1u);
    EXPECT_EQ(listener.rejects[0].order_id, "E-1");
    EXPECT_FALSE(listener.rejects[0].reason.empty());
    EXPECT_EQ(listener.rejects[0].ts, listener.chains.at(0).ts);
}

TEST(MockGatewayTest, SubscribeIsRecorded) {
    MockGateway gw(sample_path());
    gw.subscribe("SPY");
    gw.subscribe("QQQ");
    EXPECT_EQ(gw.subscriptions(), (std::vector<std::string>{"SPY", "QQQ"}));
}

}  // namespace
}  // namespace condor
