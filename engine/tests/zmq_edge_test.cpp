#include "condor/zmq_edge.h"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <variant>
#include <zmq.hpp>

namespace condor {
namespace {

using nlohmann::json;

template <typename T>
T expect_parsed(std::string_view topic, std::string_view payload) {
    ParsedCommand cmd = parse_command(topic, payload);
    if (auto* value = std::get_if<T>(&cmd)) return *value;
    if (auto* err = std::get_if<CommandError>(&cmd)) {
        ADD_FAILURE() << "parse_command(" << topic << ") returned error: " << err->message;
    } else {
        ADD_FAILURE() << "parse_command(" << topic << ") returned the wrong alternative";
    }
    return T{};
}

std::string expect_error(std::string_view topic, std::string_view payload) {
    ParsedCommand cmd = parse_command(topic, payload);
    auto* err = std::get_if<CommandError>(&cmd);
    if (!err) {
        ADD_FAILURE() << "parse_command(" << topic << ") did not return CommandError";
        return {};
    }
    return err->message;
}

// ---- inbound: interface.md section 3.4 payloads, verbatim --------------------

TEST(ZmqEdgeTest, ParsesSubscribe) {
    auto cmd = expect_parsed<SubscribeCommand>(
        "SUBSCRIBE",
        R"({ "v": 1, "ts": 0, "strategy_id": "condor", "underlying": "SPY", "data": ["TICK", "CHAIN"] })");
    EXPECT_EQ(cmd.strategy_id, "condor");
    EXPECT_EQ(cmd.underlying, "SPY");
    EXPECT_EQ(cmd.data, (std::vector<std::string>{"TICK", "CHAIN"}));
    EXPECT_EQ(cmd.ts, 0);
}

constexpr std::string_view kCreateOrderPayload = R"({ "v": 1, "ts": 0, "strategy_id": "condor",
  "client_order_id": "condor-001",
  "type": "LIMIT", "tif": "DAY",
  "qty": 1,
  "limit_price": 0.40,
  "price_type": "CREDIT",
  "legs": [
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 630.0 }, "side": "SELL", "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 628.0 }, "side": "BUY",  "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "C", "strike": 670.0 }, "side": "SELL", "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "C", "strike": 672.0 }, "side": "BUY",  "ratio": 1 }
  ] })";

TEST(ZmqEdgeTest, ParsesCreateOrderCondor) {
    auto cmd = expect_parsed<CreateOrderCommand>("CREATE_ORDER", kCreateOrderPayload);
    const Order& order = cmd.order;
    EXPECT_EQ(order.strategy_id, "condor");
    EXPECT_EQ(order.client_order_id, "condor-001");
    EXPECT_EQ(order.type, OrderType::LIMIT);
    EXPECT_EQ(order.tif, Tif::DAY);
    EXPECT_EQ(order.qty, 1);
    EXPECT_EQ(order.limit_price, Money::from_double(0.40));
    EXPECT_EQ(order.price_type, PriceType::CREDIT);
    ASSERT_EQ(order.legs.size(), 4u);

    const OrderLeg& first = order.legs[0];
    EXPECT_EQ(first.instrument.underlying, "SPY");
    EXPECT_EQ(first.instrument.expiry, "2026-11-06");
    EXPECT_EQ(first.instrument.right, Right::PUT);
    EXPECT_EQ(first.instrument.strike, Money::from_double(630.0));
    EXPECT_EQ(first.side, Side::SELL);
    EXPECT_EQ(first.ratio, 1);
    EXPECT_EQ(order.legs[1].side, Side::BUY);
    EXPECT_EQ(order.legs[2].instrument.right, Right::CALL);
    EXPECT_EQ(order.legs[3].instrument.strike, Money::from_double(672.0));

    // engine-owned fields start at their defaults
    EXPECT_EQ(order.state, OrderState::NEW);
    EXPECT_EQ(order.filled_qty, 0);
    EXPECT_TRUE(order.order_id.empty());
}

TEST(ZmqEdgeTest, ParsesCancel) {
    auto cmd = expect_parsed<CancelOrderCommand>(
        "CANCEL", R"({ "v": 1, "ts": 7, "strategy_id": "condor", "client_order_id": "condor-001" })");
    EXPECT_EQ(cmd.strategy_id, "condor");
    EXPECT_EQ(cmd.client_order_id, "condor-001");
    EXPECT_EQ(cmd.ts, 7);
}

TEST(ZmqEdgeTest, ParsesKill) {
    auto cmd = expect_parsed<KillCommand>(
        "KILL", R"({ "v": 1, "ts": 0, "strategy_id": "dashboard", "reason": "manual" })");
    EXPECT_EQ(cmd.reason, "manual");
    EXPECT_EQ(cmd.ts, 0);
}

TEST(ZmqEdgeTest, StockLegParsesWithoutOptionFields) {
    auto cmd = expect_parsed<CreateOrderCommand>(
        "CREATE_ORDER",
        R"({ "v": 1, "ts": 0, "strategy_id": "condor", "client_order_id": "c-2",
             "type": "LIMIT", "tif": "DAY", "qty": 1, "limit_price": 1.0, "price_type": "DEBIT",
             "legs": [ { "instrument": { "underlying": "SPY" }, "side": "BUY", "ratio": 1 } ] })");
    const Instrument& instrument = cmd.order.legs.at(0).instrument;
    EXPECT_EQ(instrument.underlying, "SPY");
    EXPECT_FALSE(instrument.expiry.has_value());
    EXPECT_FALSE(instrument.right.has_value());
    EXPECT_FALSE(instrument.strike.has_value());
}

// ---- inbound: bad input never throws, always CommandError --------------------

TEST(ZmqEdgeTest, MalformedJsonIsError) {
    expect_error("CREATE_ORDER", "this is not json");
}

TEST(ZmqEdgeTest, NonObjectPayloadIsError) {
    expect_error("CANCEL", "[1, 2]");
}

TEST(ZmqEdgeTest, UnknownTopicIsError) {
    std::string message = expect_error("NUKE", R"({ "v": 1, "ts": 0 })");
    EXPECT_NE(message.find("NUKE"), std::string::npos);
}

TEST(ZmqEdgeTest, MissingFieldIsError) {
    expect_error("CREATE_ORDER",
                 R"({ "v": 1, "ts": 0, "strategy_id": "condor", "client_order_id": "c-1",
                      "type": "LIMIT", "tif": "DAY", "qty": 1, "limit_price": 0.4,
                      "price_type": "CREDIT" })");  // no legs
}

TEST(ZmqEdgeTest, RejectsUnsupportedOrderType) {
    json payload = json::parse(kCreateOrderPayload);
    payload["type"] = "MARKET";
    expect_error("CREATE_ORDER", payload.dump());
}

TEST(ZmqEdgeTest, BadSideIsError) {
    json payload = json::parse(kCreateOrderPayload);
    payload["legs"][0]["side"] = "HOLD";
    expect_error("CREATE_ORDER", payload.dump());
}

// ---- outbound: interface.md section 3.3 shapes --------------------------------

TEST(ZmqEdgeTest, SerializesExecution) {
    ExecutionReport report;
    report.ts = 1761436800000000000LL;
    report.order.strategy_id = "condor";
    report.order.client_order_id = "condor-001";
    report.order.order_id = "E-42";
    report.order.state = OrderState::FILLED;
    report.order.filled_qty = 1;
    report.order.avg_price = Money::from_double(0.40);

    ZmqMessage msg = serialize(report);
    EXPECT_EQ(msg.topic, "EXECUTION.condor");
    json j = json::parse(msg.payload_json);
    EXPECT_EQ(j.at("v"), 1);
    EXPECT_EQ(j.at("ts"), 1761436800000000000LL);
    EXPECT_EQ(j.at("client_order_id"), "condor-001");
    EXPECT_EQ(j.at("order_id"), "E-42");
    EXPECT_EQ(j.at("state"), "FILLED");
    EXPECT_EQ(j.at("filled_qty"), 1);
    EXPECT_DOUBLE_EQ(j.at("avg_price").get<double>(), 0.40);
    EXPECT_TRUE(j.at("reason").is_null());
}

TEST(ZmqEdgeTest, ExecutionSerializesNullsWhenUnset) {
    ExecutionReport report;
    report.order.strategy_id = "condor";
    report.order.state = OrderState::SENT;

    json j = json::parse(serialize(report).payload_json);
    EXPECT_TRUE(j.at("avg_price").is_null());
    EXPECT_TRUE(j.at("reason").is_null());
}

TEST(ZmqEdgeTest, SerializesExecutionReason) {
    ExecutionReport report;
    report.order.strategy_id = "condor";
    report.order.state = OrderState::RISK_REJECTED;
    report.reason = "MAX_LOSS";

    json j = json::parse(serialize(report).payload_json);
    EXPECT_EQ(j.at("state"), "RISK_REJECTED");
    EXPECT_EQ(j.at("reason"), "MAX_LOSS");
}

TEST(ZmqEdgeTest, SerializeSurvivesInvalidUtf8) {
    // broker reject reasons pass through verbatim and may not be valid UTF-8;
    // serialization must never throw into the engine's event loop
    ExecutionReport report;
    report.order.strategy_id = "condor";
    report.order.state = OrderState::REJECTED;
    report.reason = std::string("bad \xFF byte");

    ZmqMessage msg;
    EXPECT_NO_THROW(msg = serialize(report));
    EXPECT_NO_THROW({ const json parsed = json::parse(msg.payload_json); (void)parsed; });
}

TEST(ZmqEdgeTest, SerializesPosition) {
    PositionReport report;
    report.ts = 42;
    report.strategy_id = "condor";
    Position position;
    position.instrument.underlying = "SPY";
    position.instrument.expiry = "2026-11-06";
    position.instrument.right = Right::PUT;
    position.instrument.strike = Money::from_double(630.0);
    position.qty = -1;
    position.avg_price = Money::from_double(1.10);
    report.positions = {position};
    report.realized_pnl = Money::from_double(0.0);

    ZmqMessage msg = serialize(report);
    EXPECT_EQ(msg.topic, "POSITION.condor");
    json j = json::parse(msg.payload_json);
    EXPECT_EQ(j.at("v"), 1);
    EXPECT_EQ(j.at("ts"), 42);
    ASSERT_EQ(j.at("positions").size(), 1u);
    const json& row = j.at("positions").at(0);
    EXPECT_EQ(row.at("instrument").at("underlying"), "SPY");
    EXPECT_EQ(row.at("instrument").at("expiry"), "2026-11-06");
    EXPECT_EQ(row.at("instrument").at("right"), "P");
    EXPECT_DOUBLE_EQ(row.at("instrument").at("strike").get<double>(), 630.0);
    EXPECT_EQ(row.at("qty"), -1);
    EXPECT_DOUBLE_EQ(row.at("avg_price").get<double>(), 1.10);
    EXPECT_DOUBLE_EQ(j.at("realized_pnl").get<double>(), 0.0);
}

TEST(ZmqEdgeTest, SerializesChain) {
    ChainEvent ev;
    ev.ts = 9;
    ev.underlying = "SPY";
    ev.expiry = "2026-11-06";
    ev.spot = Money::from_double(650.13);
    ev.dte = 4;
    ev.iv_rank = 0.62;
    OptionQuote quote;
    quote.strike = Money::from_double(630.0);
    quote.right = Right::PUT;
    quote.bid = Money::from_double(1.08);
    quote.ask = Money::from_double(1.12);
    quote.iv = 0.171;
    quote.delta = -0.16;
    // gamma/vega/theta stay null
    ev.options = {quote};

    ZmqMessage msg = serialize(ev);
    EXPECT_EQ(msg.topic, "CHAIN.SPY");
    json j = json::parse(msg.payload_json);
    EXPECT_EQ(j.at("v"), 1);
    EXPECT_EQ(j.at("underlying"), "SPY");
    EXPECT_EQ(j.at("expiry"), "2026-11-06");
    EXPECT_DOUBLE_EQ(j.at("spot").get<double>(), 650.13);
    EXPECT_EQ(j.at("dte"), 4);
    EXPECT_DOUBLE_EQ(j.at("iv_rank").get<double>(), 0.62);
    ASSERT_EQ(j.at("options").size(), 1u);
    const json& row = j.at("options").at(0);
    EXPECT_DOUBLE_EQ(row.at("strike").get<double>(), 630.0);
    EXPECT_EQ(row.at("right"), "P");
    EXPECT_DOUBLE_EQ(row.at("bid").get<double>(), 1.08);
    EXPECT_DOUBLE_EQ(row.at("ask").get<double>(), 1.12);
    EXPECT_DOUBLE_EQ(row.at("iv").get<double>(), 0.171);
    EXPECT_DOUBLE_EQ(row.at("delta").get<double>(), -0.16);
    EXPECT_TRUE(row.at("gamma").is_null());
    EXPECT_TRUE(row.at("vega").is_null());
    EXPECT_TRUE(row.at("theta").is_null());
}

TEST(ZmqEdgeTest, ChainSerializesNullIvRank) {
    ChainEvent ev;
    ev.underlying = "SPY";
    json j = json::parse(serialize(ev).payload_json);
    EXPECT_TRUE(j.at("iv_rank").is_null());
}

TEST(ZmqEdgeTest, SerializesTick) {
    TickEvent ev;
    ev.instrument.underlying = "SPY";
    ev.bid = Money::from_double(650.12);
    ev.ask = Money::from_double(650.14);
    ev.bid_size = 300;
    ev.ask_size = 200;
    ev.last = Money::from_double(650.13);
    ev.ts = 5;

    ZmqMessage msg = serialize(ev);
    EXPECT_EQ(msg.topic, "TICK.SPY");
    json j = json::parse(msg.payload_json);
    EXPECT_EQ(j.at("v"), 1);
    EXPECT_EQ(j.at("ts"), 5);
    EXPECT_EQ(j.at("instrument").at("underlying"), "SPY");
    // a stock instrument is underlying-only (interface.md section 1)
    EXPECT_FALSE(j.at("instrument").contains("expiry"));
    EXPECT_FALSE(j.at("instrument").contains("right"));
    EXPECT_FALSE(j.at("instrument").contains("strike"));
    EXPECT_DOUBLE_EQ(j.at("bid").get<double>(), 650.12);
    EXPECT_DOUBLE_EQ(j.at("ask").get<double>(), 650.14);
    EXPECT_EQ(j.at("bid_size"), 300);
    EXPECT_EQ(j.at("ask_size"), 200);
    EXPECT_DOUBLE_EQ(j.at("last").get<double>(), 650.13);
}

TEST(ZmqEdgeTest, SerializesHeartbeat) {
    ZmqMessage msg = serialize_heartbeat("PAPER", 77);
    EXPECT_EQ(msg.topic, "HEARTBEAT");
    json j = json::parse(msg.payload_json);
    EXPECT_EQ(j.at("v"), 1);
    EXPECT_EQ(j.at("ts"), 77);
    EXPECT_EQ(j.at("mode"), "PAPER");
}

// ---- full round trip ----------------------------------------------------------

TEST(ZmqEdgeTest, CreateOrderSurvivesSerializeParse) {
    Order expected;
    expected.strategy_id = "condor";
    expected.client_order_id = "condor-001";
    expected.type = OrderType::LIMIT;
    expected.tif = Tif::DAY;
    expected.qty = 2;
    expected.limit_price = Money::from_double(1.25);
    expected.price_type = PriceType::DEBIT;
    OrderLeg leg;
    leg.instrument.underlying = "SPY";
    leg.instrument.expiry = "2026-11-06";
    leg.instrument.right = Right::CALL;
    leg.instrument.strike = Money::from_double(670.0);
    leg.side = Side::BUY;
    leg.ratio = 2;
    expected.legs = {leg};

    json payload = {
        {"v", 1},
        {"ts", 0},
        {"strategy_id", expected.strategy_id},
        {"client_order_id", expected.client_order_id},
        {"type", "LIMIT"},
        {"tif", "DAY"},
        {"qty", expected.qty},
        {"limit_price", expected.limit_price.to_double()},
        {"price_type", "DEBIT"},
        {"legs",
         {{{"instrument",
            {{"underlying", "SPY"}, {"expiry", "2026-11-06"}, {"right", "C"}, {"strike", 670.0}}},
           {"side", "BUY"},
           {"ratio", 2}}}},
    };

    auto cmd = expect_parsed<CreateOrderCommand>("CREATE_ORDER", payload.dump());
    EXPECT_EQ(cmd.order, expected);
}

// ---- sockets: PUSH/PULL is deterministic (PUSH queues on connect), so this
// ---- loopback test can't drop messages the way PUB/SUB slow-joiners do.

TEST(ZmqEdgeTest, PullReceivesPushedCommand) {
    ZmqCommandPull pull("tcp://127.0.0.1:5599");
    zmq::context_t ctx;
    zmq::socket_t push(ctx, zmq::socket_type::push);
    push.connect("tcp://127.0.0.1:5599");

    const std::string topic = "CANCEL";
    const std::string payload =
        R"({ "v": 1, "ts": 0, "strategy_id": "condor", "client_order_id": "condor-001" })";
    ASSERT_TRUE(push.send(zmq::buffer(topic), zmq::send_flags::sndmore).has_value());
    ASSERT_TRUE(push.send(zmq::buffer(payload), zmq::send_flags::none).has_value());

    auto cmd = pull.poll(2000);
    ASSERT_TRUE(cmd.has_value());
    auto* cancel = std::get_if<CancelOrderCommand>(&*cmd);
    ASSERT_NE(cancel, nullptr);
    EXPECT_EQ(cancel->client_order_id, "condor-001");
    EXPECT_EQ(cancel->strategy_id, "condor");
}

TEST(ZmqEdgeTest, PollReturnsNulloptWhenIdle) {
    ZmqCommandPull pull("tcp://127.0.0.1:5598");
    EXPECT_FALSE(pull.poll(0).has_value());
}

TEST(ZmqEdgeTest, SingleFrameMessageIsCommandError) {
    ZmqCommandPull pull("tcp://127.0.0.1:5597");
    zmq::context_t ctx;
    zmq::socket_t push(ctx, zmq::socket_type::push);
    push.connect("tcp://127.0.0.1:5597");
    ASSERT_TRUE(push.send(zmq::buffer(std::string("CANCEL")), zmq::send_flags::none).has_value());

    auto cmd = pull.poll(2000);
    ASSERT_TRUE(cmd.has_value());
    EXPECT_NE(std::get_if<CommandError>(&*cmd), nullptr);
}

TEST(ZmqEdgeTest, PublisherSendsTwoFrameMessages) {
    // SUB connects before PUB sends; one retry loop absorbs the slow-joiner
    // handshake without making the test timing-sensitive.
    ZmqPublisher pub("tcp://127.0.0.1:5596");
    zmq::context_t ctx;
    zmq::socket_t sub(ctx, zmq::socket_type::sub);
    sub.set(zmq::sockopt::subscribe, "");
    sub.set(zmq::sockopt::rcvtimeo, 100);
    sub.connect("tcp://127.0.0.1:5596");

    zmq::message_t topic;
    for (int attempt = 0; attempt < 50; ++attempt) {
        pub.heartbeat("PAPER", 77);
        if (sub.recv(topic, zmq::recv_flags::none).has_value()) break;
    }
    ASSERT_GT(topic.size(), 0u) << "subscriber never received a message";
    ASSERT_TRUE(topic.more());
    zmq::message_t payload;
    ASSERT_TRUE(sub.recv(payload, zmq::recv_flags::none).has_value());

    EXPECT_EQ(topic.to_string(), "HEARTBEAT");
    json j = json::parse(payload.to_string());
    EXPECT_EQ(j.at("mode"), "PAPER");
    EXPECT_EQ(j.at("ts"), 77);
}

}  // namespace
}  // namespace condor
