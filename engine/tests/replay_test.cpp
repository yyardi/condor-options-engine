#include "condor/replay.h"

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

namespace condor {
namespace {

constexpr std::int64_t kDay = 86'400'000'000'000;
constexpr std::int64_t kClose = 1'760'385'600'000'000'000;  // 2025-10-13 20:00 UTC

struct Recorder : EngineListener {
    std::vector<ExecutionReport> executions;
    void on_execution(const ExecutionReport& r) override { executions.push_back(r); }
    void on_position(const PositionReport&) override {}
    void on_chain(const ChainEvent&) override {}
    void on_tick(const TickEvent&) override {}
};

const std::string kNoGreeks =
    ",\"iv\":null,\"delta\":null,\"gamma\":null,\"vega\":null,\"theta\":null";

// One closing snapshot: the 630 put at short_mid and the 620 put at 0.50.
std::string chain_line(int day, const char* short_mid) {
    return "{\"v\":1,\"ts\":" + std::to_string(kClose + day * kDay) +
           ",\"underlying\":\"SPY\",\"expiry\":\"2025-11-21\",\"spot\":660.0,\"dte\":39,"
           "\"iv_rank\":null,\"options\":["
           "{\"strike\":630.0,\"right\":\"P\",\"bid\":" + short_mid + ",\"ask\":" + short_mid + kNoGreeks + "},"
           "{\"strike\":620.0,\"right\":\"P\",\"bid\":0.50,\"ask\":0.50" + kNoGreeks + "}]}\n";
}

std::string write_temp(const std::string& name, const std::string& content) {
    const std::string path = testing::TempDir() + name;
    std::ofstream(path) << content;
    return path;
}

Order put_spread(const char* client_order_id, const char* credit) {
    const auto leg = [](const char* strike, Side side) {
        return OrderLeg{Instrument{"SPY", "2025-11-21", Right::PUT, Money::parse(strike).value()}, side, 1};
    };
    return Order{
        .client_order_id = client_order_id,
        .strategy_id = "condor",
        .type = OrderType::LIMIT,
        .tif = Tif::DAY,
        .qty = 1,
        .limit_price = Money::parse(credit).value(),
        .price_type = PriceType::CREDIT,
        .legs = {leg("630", Side::SELL), leg("620", Side::BUY)},
    };
}

struct Rig {
    MockGateway gateway;
    Recorder out;
    ManualClock clock;
    Engine engine;
    ReplayDriver driver;

    explicit Rig(const std::string& path)
        : gateway(path), engine(config(), gateway, out, clock), driver(gateway, engine, path) {
        gateway.set_listener(&engine);
        EXPECT_TRUE(gateway.connect());
    }

    static EngineConfig config() {
        EngineConfig c;
        c.account_equity = Money::parse("100000").value();
        c.time_from_events = true;
        return c;
    }

    OrderState send(const Order& order) {
        engine.post(CreateOrderCommand{order, 0});
        engine.run_until_idle();
        return state(order.client_order_id);
    }

    OrderState state(const std::string& client_order_id) const {
        return engine.orders().find_by_client_order_id("condor", client_order_id)->state;
    }
};

TEST(ReplayDriver, UnfilledDayOrderIsCancelledAfterItsTradingDay) {
    // The spread is worth 0.50 every day, so a 1.00 credit limit never fills.
    Rig rig(write_temp("replay_unfilled.jsonl",
                       chain_line(0, "1.00") + chain_line(1, "1.00") + chain_line(2, "1.00")));

    ASSERT_TRUE(rig.driver.step());  // day 0 close
    ASSERT_EQ(rig.send(put_spread("never", "1.00")), OrderState::ACKED);

    ASSERT_TRUE(rig.driver.step());  // day 1: its one trading day, no fill
    EXPECT_EQ(rig.state("never"), OrderState::ACKED);

    ASSERT_TRUE(rig.driver.step());  // day 2 begins, day 1 is over
    EXPECT_EQ(rig.state("never"), OrderState::CANCELLED);
    // stamped with the close it expired at, not the next day's
    EXPECT_EQ(rig.out.executions.back().ts, kClose + kDay);
    EXPECT_TRUE(rig.engine.working().empty());
    EXPECT_FALSE(rig.driver.step());
}

TEST(ReplayDriver, EndOfFileCancelsWhatIsStillWorking) {
    Rig rig(write_temp("replay_eof.jsonl", chain_line(0, "1.00")));

    ASSERT_TRUE(rig.driver.step());
    ASSERT_EQ(rig.send(put_spread("last", "1.00")), OrderState::ACKED);
    EXPECT_FALSE(rig.driver.step());
    EXPECT_EQ(rig.state("last"), OrderState::CANCELLED);
}

TEST(ReplayDriver, OrderStillFillsOnTheNextDay) {
    // Worth 0.50 on day 0, 1.20 on day 1.
    Rig rig(write_temp("replay_fills.jsonl",
                       chain_line(0, "1.00") + chain_line(1, "1.70") + chain_line(2, "1.00")));

    ASSERT_TRUE(rig.driver.step());
    ASSERT_EQ(rig.send(put_spread("fills", "1.00")), OrderState::ACKED);
    ASSERT_TRUE(rig.driver.step());
    EXPECT_EQ(rig.state("fills"), OrderState::FILLED);
    ASSERT_TRUE(rig.driver.step());
    EXPECT_EQ(rig.state("fills"), OrderState::FILLED);
}

TEST(ReplayDriver, OrderSentTodayOutlivesTodaysClose) {
    // Two expiries snapshot on the same day share a date: no day ends between them.
    Rig rig(write_temp("replay_same_day.jsonl",
                       chain_line(0, "1.00") + chain_line(0, "1.00") + chain_line(1, "1.00")));

    ASSERT_TRUE(rig.driver.step());
    ASSERT_EQ(rig.send(put_spread("today", "1.00")), OrderState::ACKED);
    ASSERT_TRUE(rig.driver.step());
    ASSERT_TRUE(rig.driver.step());  // day 1 begins: sent on day 0, so day 1 is still its day
    EXPECT_EQ(rig.state("today"), OrderState::ACKED);
}

}  // namespace
}  // namespace condor
