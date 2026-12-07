#include "condor/mock_gateway.h"

#include <gtest/gtest.h>

#include <cstdio>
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

// ---- fill simulation --------------------------------------------------------

Instrument opt(const std::string& expiry, double strike, Right right) {
    Instrument i;
    i.underlying = "SPY";
    i.expiry = expiry;
    i.right = right;
    i.strike = Money::from_double(strike);
    return i;
}

OrderLeg make_leg(const std::string& expiry, double strike, Right right, Side side,
                  int32_t ratio = 1) {
    OrderLeg leg;
    leg.instrument = opt(expiry, strike, right);
    leg.side = side;
    leg.ratio = ratio;
    return leg;
}

// SELL P650 / BUY P645 / SELL C675 / BUY C680, strikes present in the chains
// the tests write below (and in line 1 of the SPY fixture).
Order condor_order(const std::string& order_id, int32_t qty = 1,
                   const std::string& expiry = "2025-10-17") {
    Order order;
    order.order_id = order_id;
    order.client_order_id = "condor-001";
    order.strategy_id = "condor";
    order.qty = qty;
    order.legs = {
        make_leg(expiry, 650.0, Right::PUT, Side::SELL),
        make_leg(expiry, 645.0, Right::PUT, Side::BUY),
        make_leg(expiry, 675.0, Right::CALL, Side::SELL),
        make_leg(expiry, 680.0, Right::CALL, Side::BUY),
    };
    return order;
}

std::string opt_row(double strike, const char* right, double bid, double ask) {
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  R"({"strike": %.4f, "right": "%s", "bid": %.4f, "ask": %.4f, )"
                  R"("iv": null, "delta": null, "gamma": null, "vega": null, "theta": null})",
                  strike, right, bid, ask);
    return buf;
}

std::string chain_line(long long ts, const std::string& expiry,
                       const std::vector<std::string>& rows) {
    std::string line = R"({"v": 1, "ts": )" + std::to_string(ts) +
                       R"(, "underlying": "SPY", "expiry": ")" + expiry +
                       R"(", "spot": 663.0, "dte": 4, "iv_rank": null, "options": [)";
    for (size_t i = 0; i < rows.size(); ++i) {
        if (i) line += ", ";
        line += rows[i];
    }
    return line + "]}\n";
}

// Every strike condor_order() needs, at the quotes the fill tests assert on.
std::vector<std::string> condor_rows() {
    return {
        opt_row(650.0, "P", 1.31, 1.33),  // mid 1.32
        opt_row(645.0, "P", 0.87, 0.89),  // mid 0.88
        opt_row(675.0, "C", 0.39, 0.40),  // mid 0.395
        opt_row(680.0, "C", 0.08, 0.09),  // mid 0.085
    };
}

TEST(MockGatewayTest, SubmitAcksImmediately) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());
    ASSERT_TRUE(gw.step());

    gw.submit(condor_order("E-1"));

    ASSERT_EQ(listener.acks.size(), 1u);
    EXPECT_EQ(listener.acks[0].order_id, "E-1");
    EXPECT_EQ(listener.acks[0].broker_order_id, "MOCK-1");
    EXPECT_EQ(listener.acks[0].ts, listener.chains.at(0).ts);
    EXPECT_TRUE(listener.rejects.empty());
}

TEST(MockGatewayTest, BrokerOrderIdsIncrement) {
    RecordingListener listener;
    MockGateway gw(sample_path());
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1"));
    gw.submit(condor_order("E-2"));

    ASSERT_EQ(listener.acks.size(), 2u);
    EXPECT_EQ(listener.acks[0].broker_order_id, "MOCK-1");
    EXPECT_EQ(listener.acks[1].broker_order_id, "MOCK-2");
}

TEST(MockGatewayTest, SubmitWithoutListenerThrows) {
    MockGateway gw(sample_path());
    ASSERT_TRUE(gw.connect());
    EXPECT_THROW(gw.submit(condor_order("E-1")), std::logic_error);
}

TEST(MockGatewayTest, FillsAllLegsAtMidOnNextMatchingChain) {
    std::string path =
        write_temp("fill_basic.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1", /*qty=*/2));
    ASSERT_EQ(listener.acks.size(), 1u);
    EXPECT_TRUE(listener.fills.empty());  // nothing fills until a chain replays

    ASSERT_TRUE(gw.step());
    ASSERT_EQ(listener.chains.size(), 1u);
    ASSERT_EQ(listener.fills.size(), 1u);

    const FillEvent& fill = listener.fills[0];
    EXPECT_EQ(fill.order_id, "E-1");
    EXPECT_EQ(fill.ts, 100);
    ASSERT_EQ(fill.legs.size(), 4u);
    for (size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(fill.legs[i].instrument, condor_order("E-1").legs[i].instrument);
        EXPECT_EQ(fill.legs[i].side, condor_order("E-1").legs[i].side);
        EXPECT_EQ(fill.legs[i].qty, 2);  // order qty * ratio 1
    }
    EXPECT_EQ(fill.legs[0].price, Money::from_double(1.32));
    EXPECT_EQ(fill.legs[1].price, Money::from_double(0.88));
    EXPECT_EQ(fill.legs[2].price, Money::from_double(0.395));
    EXPECT_EQ(fill.legs[3].price, Money::from_double(0.085));
}

TEST(MockGatewayTest, FillLegQtyScalesWithRatio) {
    std::string path =
        write_temp("fill_ratio.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    Order order = condor_order("E-1", /*qty=*/3);
    order.legs[1].ratio = 2;
    order.price_type = PriceType::DEBIT;      // doubling the long put makes this
    order.limit_price = Money::from_double(1.00);  // a net debit (~0.13 per unit)
    gw.submit(order);
    ASSERT_TRUE(gw.step());

    ASSERT_EQ(listener.fills.size(), 1u);
    EXPECT_EQ(listener.fills[0].legs.at(0).qty, 3);
    EXPECT_EQ(listener.fills[0].legs.at(1).qty, 6);
}

TEST(MockGatewayTest, FillPriceIsMidOfQuote) {
    // mid truncates toward zero when bid+ask is an odd number of $0.0001 units
    std::string path = write_temp(
        "fill_mid.jsonl",
        chain_line(100, "2025-10-17",
                   {opt_row(650.0, "C", 1.08, 1.12), opt_row(655.0, "C", 1.08, 1.1101)}));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    Order order;
    order.order_id = "E-1";
    order.qty = 1;
    order.price_type = PriceType::DEBIT;
    order.limit_price = Money::from_double(3.00);  // net mid debit ~2.195, so it fills
    order.legs = {make_leg("2025-10-17", 650.0, Right::CALL, Side::BUY),
                  make_leg("2025-10-17", 655.0, Right::CALL, Side::BUY)};
    gw.submit(order);
    ASSERT_TRUE(gw.step());

    ASSERT_EQ(listener.fills.size(), 1u);
    EXPECT_EQ(listener.fills[0].legs.at(0).price, Money::from_double(1.10));
    EXPECT_EQ(listener.fills[0].legs.at(1).price, Money{(10800 + 11101) / 2});
}

TEST(MockGatewayTest, ChainMissingALegFillsNothing) {
    std::vector<std::string> incomplete = condor_rows();
    incomplete.pop_back();  // drop the 680 C row
    std::string path = write_temp("fill_partial_chain.jsonl",
                                  chain_line(100, "2025-10-17", incomplete) +
                                      chain_line(200, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1"));
    ASSERT_TRUE(gw.step());
    EXPECT_TRUE(listener.fills.empty());  // no partial fills: all legs or nothing

    ASSERT_TRUE(gw.step());
    ASSERT_EQ(listener.fills.size(), 1u);
    EXPECT_EQ(listener.fills[0].ts, 200);
}

TEST(MockGatewayTest, WrongExpiryChainFillsNothing) {
    std::string path = write_temp("fill_wrong_expiry.jsonl",
                                  chain_line(100, "2025-11-21", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1", 1, "2025-10-17"));
    ASSERT_TRUE(gw.step());
    EXPECT_TRUE(listener.fills.empty());
}

TEST(MockGatewayTest, OrderFillsOnlyOnce) {
    std::string path = write_temp("fill_once.jsonl",
                                  chain_line(100, "2025-10-17", condor_rows()) +
                                      chain_line(200, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1"));
    ASSERT_TRUE(gw.step());
    ASSERT_TRUE(gw.step());
    EXPECT_EQ(listener.fills.size(), 1u);
}

TEST(MockGatewayTest, CancelPendingAcksAndRemoves) {
    std::string path =
        write_temp("fill_cancel.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1"));
    gw.cancel("E-1");

    ASSERT_EQ(listener.cancel_acks.size(), 1u);
    EXPECT_EQ(listener.cancel_acks[0].order_id, "E-1");
    EXPECT_EQ(listener.cancel_acks[0].ts, 0);  // replay clock before any step

    ASSERT_TRUE(gw.step());
    EXPECT_TRUE(listener.fills.empty());
}

TEST(MockGatewayTest, CancelUnknownIdDoesNothing) {
    std::string path =
        write_temp("fill_cancel_unknown.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.cancel("nope");
    EXPECT_TRUE(listener.cancel_acks.empty());

    // after the fill the order is no longer pending, so a late cancel is ignored
    gw.submit(condor_order("E-1"));
    ASSERT_TRUE(gw.step());
    ASSERT_EQ(listener.fills.size(), 1u);
    gw.cancel("E-1");
    EXPECT_TRUE(listener.cancel_acks.empty());
}

// net mid credit of condor_order() at condor_rows() quotes:
// 1.32 - 0.88 + 0.395 - 0.085 = 0.75 per unit
TEST(MockGatewayTest, CreditOrderBelowLimitMidStaysPending) {
    std::string path =
        write_temp("fill_limit_credit.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    Order order = condor_order("E-1");
    order.price_type = PriceType::CREDIT;
    order.limit_price = Money::from_double(1.00);  // asks for more credit than mid gives
    gw.submit(order);
    ASSERT_TRUE(gw.step());

    EXPECT_TRUE(listener.fills.empty());  // a limit order never fills through its limit
}

TEST(MockGatewayTest, CreditOrderFillsWhenMidMeetsLimit) {
    std::string path =
        write_temp("fill_limit_credit_ok.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    Order order = condor_order("E-1");
    order.price_type = PriceType::CREDIT;
    order.limit_price = Money::from_double(0.75);  // exactly the net mid credit
    gw.submit(order);
    ASSERT_TRUE(gw.step());

    EXPECT_EQ(listener.fills.size(), 1u);
}

TEST(MockGatewayTest, DebitOrderFillsOnlyAtOrBelowLimit) {
    // reversed condor: BUY 650P / SELL 645P / BUY 675C / SELL 680C costs 0.75 at mid
    auto reversed = [] {
        Order order = condor_order("E-1");
        for (OrderLeg& leg : order.legs)
            leg.side = leg.side == Side::SELL ? Side::BUY : Side::SELL;
        order.price_type = PriceType::DEBIT;
        return order;
    };

    std::string path =
        write_temp("fill_limit_debit.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener too_cheap;
    MockGateway gw1(path);
    gw1.set_listener(&too_cheap);
    ASSERT_TRUE(gw1.connect());
    Order order = reversed();
    order.limit_price = Money::from_double(0.50);  // won't pay the 0.75 mid
    gw1.submit(order);
    ASSERT_TRUE(gw1.step());
    EXPECT_TRUE(too_cheap.fills.empty());

    RecordingListener pays_mid;
    MockGateway gw2(path);
    gw2.set_listener(&pays_mid);
    ASSERT_TRUE(gw2.connect());
    Order ok = reversed();
    ok.limit_price = Money::from_double(0.75);
    gw2.submit(ok);
    ASSERT_TRUE(gw2.step());
    EXPECT_EQ(pays_mid.fills.size(), 1u);
}

TEST(MockGatewayTest, FillsTwoPendingOrdersInSubmitOrder) {
    std::string path =
        write_temp("fill_two.jsonl", chain_line(100, "2025-10-17", condor_rows()));

    RecordingListener listener;
    MockGateway gw(path);
    gw.set_listener(&listener);
    ASSERT_TRUE(gw.connect());

    gw.submit(condor_order("E-1"));
    gw.submit(condor_order("E-2"));
    ASSERT_TRUE(gw.step());

    ASSERT_EQ(listener.fills.size(), 2u);
    EXPECT_EQ(listener.fills[0].order_id, "E-1");
    EXPECT_EQ(listener.fills[1].order_id, "E-2");
}

TEST(MockGatewayTest, SubscribeIsRecorded) {
    MockGateway gw(sample_path());
    gw.subscribe("SPY");
    gw.subscribe("QQQ");
    EXPECT_EQ(gw.subscriptions(), (std::vector<std::string>{"SPY", "QQQ"}));
}

}  // namespace
}  // namespace condor
