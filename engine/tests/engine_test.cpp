#include <gtest/gtest.h>

#include <string>
#include <thread>
#include <vector>

#include "condor/engine.h"
#include "condor/mock_gateway.h"

using namespace condor;

namespace {

Money usd(const char* text) { return Money::parse(text).value(); }

Instrument opt(Right right, const char* strike) {
    return Instrument{"SPY", "2026-11-06", right, usd(strike)};
}

// The condor from interface.md section 3.4.
Order condor_order(const char* client_order_id = "condor-001", int32_t qty = 1) {
    return Order{
        .client_order_id = client_order_id,
        .strategy_id = "condor",
        .type = OrderType::LIMIT,
        .tif = Tif::DAY,
        .qty = qty,
        .limit_price = usd("0.40"),
        .price_type = PriceType::CREDIT,
        .legs = {
            OrderLeg{opt(Right::PUT, "630"), Side::SELL, 1},
            OrderLeg{opt(Right::PUT, "628"), Side::BUY, 1},
            OrderLeg{opt(Right::CALL, "670"), Side::SELL, 1},
            OrderLeg{opt(Right::CALL, "672"), Side::BUY, 1},
        },
    };
}

// The opposite trade: buy back the shorts, sell the longs, pay a debit.
Order closing_order(const char* client_order_id, const char* debit) {
    Order o = condor_order(client_order_id);
    o.price_type = PriceType::DEBIT;
    o.limit_price = usd(debit);
    for (OrderLeg& leg : o.legs) leg.side = leg.side == Side::SELL ? Side::BUY : Side::SELL;
    return o;
}

// Leg prices that net to a 0.40 credit: 1.10 - 0.90 + 0.95 - 0.75.
FillEvent open_fill(const std::string& order_id, int32_t qty = 1) {
    return FillEvent{order_id,
                     {LegFill{opt(Right::PUT, "630"), Side::SELL, qty, usd("1.10")},
                      LegFill{opt(Right::PUT, "628"), Side::BUY, qty, usd("0.90")},
                      LegFill{opt(Right::CALL, "670"), Side::SELL, qty, usd("0.95")},
                      LegFill{opt(Right::CALL, "672"), Side::BUY, qty, usd("0.75")}},
                     0};
}

// Leg prices that net to a 0.20 debit: 0.55 - 0.45 + 0.50 - 0.40.
FillEvent close_fill(const std::string& order_id) {
    return FillEvent{order_id,
                     {LegFill{opt(Right::PUT, "630"), Side::BUY, 1, usd("0.55")},
                      LegFill{opt(Right::PUT, "628"), Side::SELL, 1, usd("0.45")},
                      LegFill{opt(Right::CALL, "670"), Side::BUY, 1, usd("0.50")},
                      LegFill{opt(Right::CALL, "672"), Side::SELL, 1, usd("0.40")}},
                     0};
}

struct FakeGateway : Gateway {
    std::vector<Order> submitted;
    std::vector<std::string> cancelled;

    bool connect() override { return true; }
    void disconnect() override {}
    void subscribe(const std::string&) override {}
    void submit(const Order& order) override { submitted.push_back(order); }
    void cancel(const std::string& order_id) override { cancelled.push_back(order_id); }
    void set_listener(GatewayListener*) override {}
};

struct Recorder : EngineListener {
    std::vector<ExecutionReport> executions;
    std::vector<PositionReport> positions;
    std::vector<ChainEvent> chains;
    std::vector<TickEvent> ticks;

    void on_execution(const ExecutionReport& r) override { executions.push_back(r); }
    void on_position(const PositionReport& r) override { positions.push_back(r); }
    void on_chain(const ChainEvent& e) override { chains.push_back(e); }
    void on_tick(const TickEvent& e) override { ticks.push_back(e); }

    std::vector<OrderState> states() const {
        std::vector<OrderState> out;
        for (const auto& r : executions) out.push_back(r.order.state);
        return out;
    }
};

// One engine with everything it talks to, on a $10,000 account.
struct Rig {
    FakeGateway gateway;
    Recorder out;
    ManualClock clock;
    Engine engine;

    explicit Rig(EngineConfig config = default_config())
        : engine(std::move(config), gateway, out, clock) {
        clock.value = 1000;
    }

    static EngineConfig default_config() {
        EngineConfig c;
        c.account_equity = Money::parse("10000").value();
        return c;
    }

    void send(Event e) {
        engine.post(std::move(e));
        engine.run_until_idle();
    }

    // Creates an order and walks it to ACKED. Returns its engine order id.
    std::string open_acked(const Order& order) {
        send(CreateOrderCommand{order, 0});
        const std::string id = gateway.submitted.back().order_id;
        send(OrderAckEvent{id, "B-1", 0});
        return id;
    }
};

using S = OrderState;

}  // namespace

// ---- order lifecycle --------------------------------------------------------

TEST(Engine, CreateOrderPublishesNewThenSentAndSubmits) {
    Rig rig;
    rig.send(CreateOrderCommand{condor_order(), 0});

    EXPECT_EQ(rig.out.states(), (std::vector<S>{S::NEW, S::SENT}));
    ASSERT_EQ(rig.gateway.submitted.size(), 1u);
    EXPECT_EQ(rig.gateway.submitted[0].order_id, "E-1");
    EXPECT_EQ(rig.gateway.submitted[0].state, S::SENT);

    // Every report carries the order terms, so a subscriber never has to guess.
    const ExecutionReport& first = rig.out.executions[0];
    EXPECT_EQ(first.order.client_order_id, "condor-001");
    EXPECT_EQ(first.order.limit_price, usd("0.40"));
    EXPECT_EQ(first.order.legs.size(), 4u);
    EXPECT_EQ(first.ts, 1000);
    EXPECT_FALSE(first.reason.has_value());
}

TEST(Engine, AckThenFillReachesFilledAtNetCredit) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());
    rig.send(open_fill(id));

    EXPECT_EQ(rig.out.states(), (std::vector<S>{S::NEW, S::SENT, S::ACKED, S::FILLED}));
    const Order& filled = rig.out.executions.back().order;
    EXPECT_EQ(filled.filled_qty, 1);
    EXPECT_EQ(filled.avg_price, usd("0.40"));
}

TEST(Engine, FillPublishesPositions) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());
    rig.send(open_fill(id));

    ASSERT_EQ(rig.out.positions.size(), 1u);
    const PositionReport& report = rig.out.positions[0];
    EXPECT_EQ(report.strategy_id, "condor");
    ASSERT_EQ(report.positions.size(), 4u);
    EXPECT_EQ(report.realized_pnl, usd("0"));

    int shorts = 0, longs = 0;
    for (const Position& p : report.positions) (p.qty < 0 ? shorts : longs) += 1;
    EXPECT_EQ(shorts, 2);
    EXPECT_EQ(longs, 2);
}

TEST(Engine, PartialFillsThenComplete) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order("condor-001", 2));
    rig.send(open_fill(id, 1));
    rig.send(open_fill(id, 1));

    EXPECT_EQ(rig.out.states(),
              (std::vector<S>{S::NEW, S::SENT, S::ACKED, S::PARTIAL, S::FILLED}));
    EXPECT_EQ(rig.out.executions.back().order.filled_qty, 2);
}

TEST(Engine, BrokerRejectCarriesTheReason) {
    Rig rig;
    rig.send(CreateOrderCommand{condor_order(), 0});
    rig.send(OrderRejectEvent{"E-1", "insufficient margin", 0});

    EXPECT_EQ(rig.out.states(), (std::vector<S>{S::NEW, S::SENT, S::REJECTED}));
    EXPECT_EQ(rig.out.executions.back().reason, "insufficient margin");
}

// ---- risk -------------------------------------------------------------------

TEST(Engine, RiskRejectNeverReachesTheGateway) {
    Rig rig;
    Order naked = condor_order();
    naked.legs.pop_back();  // short call left uncovered
    rig.send(CreateOrderCommand{naked, 0});

    EXPECT_EQ(rig.out.states(), (std::vector<S>{S::NEW, S::RISK_REJECTED}));
    EXPECT_EQ(rig.out.executions.back().reason, "UNDEFINED_RISK");
    EXPECT_TRUE(rig.gateway.submitted.empty());
}

TEST(Engine, DuplicateClientOrderIdIsRejectedAndOriginalUntouched) {
    Rig rig;
    rig.send(CreateOrderCommand{condor_order("condor-001"), 0});
    rig.send(CreateOrderCommand{condor_order("condor-001"), 0});

    ASSERT_EQ(rig.out.executions.size(), 3u);
    const ExecutionReport& dup = rig.out.executions[2];
    EXPECT_EQ(dup.order.state, S::RISK_REJECTED);
    EXPECT_EQ(dup.reason, "DUPLICATE_ID");
    EXPECT_TRUE(dup.order.order_id.empty());

    EXPECT_EQ(rig.gateway.submitted.size(), 1u);
    EXPECT_EQ(rig.engine.orders().find("E-1")->state, S::SENT);
    EXPECT_EQ(rig.engine.orders().size(), 1u);
}

TEST(Engine, MarketClosedComesFromConfig) {
    EngineConfig config = Rig::default_config();
    config.market_open = [](Timestamp ts) { return ts >= 5000; };
    Rig rig(config);

    rig.send(CreateOrderCommand{condor_order("early"), 0});
    EXPECT_EQ(rig.out.executions.back().reason, "MARKET_CLOSED");

    rig.clock.value = 5000;
    rig.send(CreateOrderCommand{condor_order("on-time"), 0});
    EXPECT_EQ(rig.out.executions.back().order.state, S::SENT);
}

TEST(Engine, ExposureCountsWorkingOrdersAndHeldPositions) {
    // $2,000 account: 5% is $100 per order, 20% is $400 on the underlying.
    // A 1.20 credit on $2 wings risks $80 per condor.
    EngineConfig config = Rig::default_config();
    config.account_equity = usd("2000");
    Rig rig(config);

    auto rich_condor = [](const char* id) {
        Order o = condor_order(id);
        o.limit_price = usd("1.20");
        return o;
    };
    for (const char* id : {"a", "b", "c", "d", "e"}) {
        rig.send(CreateOrderCommand{rich_condor(id), 0});
        EXPECT_EQ(rig.out.executions.back().order.state, S::SENT) << id;
    }
    // Five working orders hold $400. A sixth would make $480.
    rig.send(CreateOrderCommand{rich_condor("f"), 0});
    EXPECT_EQ(rig.out.executions.back().reason, "MAX_EXPOSURE");
}

// ---- cancel, kill, close ----------------------------------------------------

TEST(Engine, CancelFlow) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());
    rig.send(CancelOrderCommand{"condor", "condor-001", 0});

    EXPECT_EQ(rig.gateway.cancelled, (std::vector<std::string>{id}));
    EXPECT_EQ(rig.out.states().back(), S::CANCEL_REQUESTED);

    rig.send(CancelAckEvent{id, 0});
    EXPECT_EQ(rig.out.states().back(), S::CANCELLED);
}

TEST(Engine, FillCanBeatTheCancel) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());
    rig.send(CancelOrderCommand{"condor", "condor-001", 0});
    rig.send(open_fill(id));
    rig.send(CancelAckEvent{id, 0});  // arrives too late

    EXPECT_EQ(rig.out.states().back(), S::FILLED);
    EXPECT_EQ(rig.engine.error_count(), 1);
}

TEST(Engine, KillCancelsWorkingOrdersAndBlocksNewOnes) {
    Rig rig;
    const std::string a = rig.open_acked(condor_order("a"));
    const std::string b = rig.open_acked(condor_order("b"));

    rig.send(KillCommand{"manual", 0});
    EXPECT_TRUE(rig.engine.kill_switch());
    EXPECT_EQ(rig.gateway.cancelled, (std::vector<std::string>{a, b}));

    rig.send(CreateOrderCommand{condor_order("c"), 0});
    EXPECT_EQ(rig.out.executions.back().reason, "KILL_SWITCH");
    EXPECT_EQ(rig.gateway.submitted.size(), 2u);
}

TEST(Engine, MarketCloseTimerCancelsUnfilledDayOrders) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());

    rig.send(TimerEvent{"heartbeat", 0});
    EXPECT_TRUE(rig.gateway.cancelled.empty());

    rig.send(TimerEvent{"market_close", 0});
    EXPECT_EQ(rig.gateway.cancelled, (std::vector<std::string>{id}));
}

TEST(Engine, NoNewOrdersWhileGatewayIsDisconnected) {
    Rig rig;
    rig.engine.on_disconnect("socket closed");
    rig.send(CreateOrderCommand{condor_order("a"), 0});
    EXPECT_EQ(rig.out.executions.back().order.state, S::RISK_REJECTED);
    EXPECT_EQ(rig.out.executions.back().reason, "GATEWAY_DISCONNECTED");
    EXPECT_TRUE(rig.gateway.submitted.empty());

    rig.engine.on_reconnect();
    rig.send(CreateOrderCommand{condor_order("b"), 0});
    EXPECT_EQ(rig.out.executions.back().order.state, S::SENT);
}

// ---- bad input never corrupts state -----------------------------------------

TEST(Engine, EventsForUnknownOrdersAreCountedNotPublished) {
    Rig rig;
    rig.send(OrderAckEvent{"E-404", "B-1", 0});
    rig.send(open_fill("E-404"));
    rig.send(CancelAckEvent{"E-404", 0});
    rig.send(CancelOrderCommand{"condor", "nope", 0});

    EXPECT_TRUE(rig.out.executions.empty());
    EXPECT_EQ(rig.engine.error_count(), 4);
}

TEST(Engine, MalformedFillIsRefused) {
    Rig rig;
    const std::string id = rig.open_acked(condor_order());

    FillEvent missing_leg = open_fill(id);
    missing_leg.legs.pop_back();
    rig.send(missing_leg);

    FillEvent wrong_side = open_fill(id);
    wrong_side.legs[0].side = Side::BUY;
    rig.send(wrong_side);

    FillEvent overfill = open_fill(id, 2);
    rig.send(overfill);

    EXPECT_EQ(rig.engine.error_count(), 3);
    EXPECT_EQ(rig.engine.orders().find(id)->state, S::ACKED);
    EXPECT_TRUE(rig.out.positions.empty());
}

// ---- a full round trip ------------------------------------------------------

TEST(Engine, OpenThenCloseRealizesPnlAndFreesExposure) {
    Rig rig;
    const std::string open_id = rig.open_acked(condor_order("open"));
    rig.send(open_fill(open_id));

    const std::string close_id = rig.open_acked(closing_order("close", "0.20"));
    rig.send(close_fill(close_id));

    // Collected 0.40, paid 0.20: 0.20 * 100 = $20.
    const PositionReport& last = rig.out.positions.back();
    EXPECT_EQ(last.realized_pnl, usd("20"));
    EXPECT_TRUE(last.positions.empty());
    EXPECT_EQ(rig.out.executions.back().order.avg_price, usd("0.20"));
    EXPECT_TRUE(rig.engine.positions().net_legs("SPY").empty());
}

// ---- market data and time ---------------------------------------------------

TEST(Engine, MarketDataIsForwarded) {
    Rig rig;
    ChainEvent chain;
    chain.underlying = "SPY";
    chain.ts = 42;
    rig.send(chain);
    rig.send(TickEvent{.instrument = Instrument{.underlying = "SPY"}, .ts = 43});

    ASSERT_EQ(rig.out.chains.size(), 1u);
    EXPECT_EQ(rig.out.chains[0].ts, 42);
    EXPECT_EQ(rig.out.ticks.size(), 1u);
}

TEST(Engine, BacktestStampsReportsWithEventTime) {
    EngineConfig config = Rig::default_config();
    config.time_from_events = true;
    Rig rig(config);
    rig.clock.value = 999999;  // must be ignored

    ChainEvent chain;
    chain.ts = 1760385600000000000LL;
    rig.send(chain);
    rig.send(CreateOrderCommand{condor_order(), 0});

    EXPECT_EQ(rig.out.executions.back().ts, 1760385600000000000LL);
}

TEST(Engine, SameEventsInGiveSameReportsOut) {
    auto run_once = [] {
        Rig rig;
        const std::string id = rig.open_acked(condor_order("open"));
        rig.send(open_fill(id));
        rig.send(CreateOrderCommand{condor_order("open"), 0});  // duplicate
        const std::string close_id = rig.open_acked(closing_order("close", "0.20"));
        rig.send(close_fill(close_id));
        return std::make_pair(rig.out.executions, rig.out.positions);
    };
    const auto first = run_once();
    const auto second = run_once();
    EXPECT_EQ(first.first, second.first);
    EXPECT_EQ(first.second, second.second);
    EXPECT_EQ(first.first.size(), 9u);
}

// ---- threading --------------------------------------------------------------

TEST(Engine, RunConsumesEventsPostedFromAnotherThread) {
    Rig rig;
    std::thread loop([&] { rig.engine.run(); });

    for (int i = 0; i < 50; ++i) {
        rig.engine.post(CreateOrderCommand{condor_order(("o" + std::to_string(i)).c_str()), 0});
    }
    rig.engine.stop();  // run() drains what is queued, then returns
    loop.join();

    // 50 orders, NEW then either SENT or RISK_REJECTED each: 100 reports, in order.
    ASSERT_EQ(rig.out.executions.size(), 100u);
    for (std::size_t i = 0; i < 100; i += 2) {
        EXPECT_EQ(rig.out.executions[i].order.state, S::NEW);
        EXPECT_EQ(rig.out.executions[i].order.client_order_id,
                  rig.out.executions[i + 1].order.client_order_id);
    }
    EXPECT_EQ(rig.engine.orders().size(), 50u);
}

// ---- with the real MockGateway ----------------------------------------------

TEST(Engine, ReplayFileFlowsThroughMockGatewayToTheListener) {
    MockGateway gateway(std::string(CONDOR_TEST_DATA_DIR) + "/spy_sample.jsonl");
    Recorder out;
    ManualClock clock;
    EngineConfig config = Rig::default_config();
    config.time_from_events = true;
    Engine engine(config, gateway, out, clock);

    gateway.set_listener(&engine);
    ASSERT_TRUE(gateway.connect());
    while (gateway.step()) engine.run_until_idle();

    ASSERT_EQ(out.chains.size(), 4u);
    EXPECT_EQ(out.chains[0].underlying, "SPY");
    EXPECT_EQ(out.chains[0].options.size(), 22u);
    for (std::size_t i = 1; i < out.chains.size(); ++i) {
        EXPECT_GE(out.chains[i].ts, out.chains[i - 1].ts);
    }
}
