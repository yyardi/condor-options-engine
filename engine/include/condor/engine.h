#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "condor/events.h"
#include "condor/gateway.h"
#include "condor/order_book.h"
#include "condor/positions.h"
#include "condor/risk.h"
#include "condor/types.h"

namespace condor {

// ---- Commands ---------------------------------------------------------------
// The typed form of the messages in interface.md section 3.4. The ZeroMQ edge
// parses JSON into these; the engine never sees JSON.

struct CreateOrderCommand {
    Order order;  // client_order_id, strategy_id, terms and legs filled in
    Timestamp ts = 0;
};

struct CancelOrderCommand {
    std::string strategy_id;
    std::string client_order_id;
    Timestamp ts = 0;
};

struct KillCommand {
    std::string reason;
    Timestamp ts = 0;
};

struct DisconnectEvent {
    std::string reason;
};

struct ReconnectEvent {};

// Everything that can sit on the engine queue (interface.md section 2).
using Event = std::variant<TickEvent, ChainEvent, OrderAckEvent, FillEvent, OrderRejectEvent,
                           CancelAckEvent, TimerEvent, CreateOrderCommand, CancelOrderCommand,
                           KillCommand, DisconnectEvent, ReconnectEvent>;

// ---- What the engine publishes ----------------------------------------------

// One EXECUTION message: the order as it stands after a state change.
struct ExecutionReport {
    Timestamp ts = 0;
    Order order;
    std::optional<std::string> reason;  // set for RISK_REJECTED and REJECTED

    bool operator==(const ExecutionReport&) const = default;
};

// One POSITION message, sent after every fill.
struct PositionReport {
    Timestamp ts = 0;
    std::string strategy_id;
    std::vector<Position> positions;
    Money realized_pnl;

    bool operator==(const PositionReport&) const = default;
};

// Where the engine's output goes. The ZeroMQ publisher implements this; tests
// use a recorder. Called on the event loop thread only.
struct EngineListener {
    virtual void on_execution(const ExecutionReport&) = 0;
    virtual void on_position(const PositionReport&) = 0;
    virtual void on_chain(const ChainEvent&) = 0;
    virtual void on_tick(const TickEvent&) = 0;
    virtual ~EngineListener() = default;
};

// ---- Clock ------------------------------------------------------------------

// Injected so a backtest and a live run execute the same engine code.
struct Clock {
    virtual Timestamp now() const = 0;
    virtual ~Clock() = default;
};

struct SystemClock : Clock {
    Timestamp now() const override;
};

struct ManualClock : Clock {
    Timestamp value = 0;
    Timestamp now() const override { return value; }
};

// ---- Config -----------------------------------------------------------------

struct EngineConfig {
    Money account_equity;
    RiskLimits limits;
    // Backtest: stamp reports with the ts of the latest market data event
    // instead of asking the clock, so a replay is deterministic.
    bool time_from_events = false;
    // Decides MARKET_CLOSED. Empty means always open, which is what replay
    // wants (interface.md section 5).
    std::function<bool(Timestamp)> market_open;
};

// ---- Engine -----------------------------------------------------------------

// The single consumer of the single queue. Gateways and the command socket
// push events from any thread; one thread pops them in order and is the only
// one that touches order, position and risk state, so none of it needs locks.
class Engine : public GatewayListener {
public:
    Engine(EngineConfig config, Gateway& gateway, EngineListener& listener, const Clock& clock);

    // Thread safe. Adds an event to the back of the queue.
    void post(Event event);

    // Processes events until stop() is called. Blocks the calling thread.
    void run();
    // Thread safe. Makes run() return once the events already queued are done.
    void stop();
    // Processes everything queued right now, then returns. This is how a
    // backtest drives the engine: step the gateway, drain the queue, repeat.
    void run_until_idle();

    // GatewayListener: each callback only wraps the data and queues it.
    void on_tick(const TickEvent& e) override { post(e); }
    void on_chain(const ChainEvent& e) override { post(e); }
    void on_order_ack(const OrderAckEvent& e) override { post(e); }
    void on_fill(const FillEvent& e) override { post(e); }
    void on_order_reject(const OrderRejectEvent& e) override { post(e); }
    void on_cancel_ack(const CancelAckEvent& e) override { post(e); }
    void on_disconnect(const std::string& reason) override { post(DisconnectEvent{reason}); }

    // The gateway owner calls this when a connection comes back.
    void on_reconnect() { post(ReconnectEvent{}); }

    // Read these only from the event loop thread, or after run() has returned.
    const OrderBook& orders() const { return orders_; }
    const PositionBook& positions() const { return positions_; }
    // Ids of orders sent to the gateway that are not finished yet.
    const std::vector<std::string>& working() const { return working_; }
    bool kill_switch() const { return kill_switch_; }
    // Events that were refused: unknown order, illegal transition, bad fill.
    int error_count() const { return error_count_; }

private:
    void dispatch(const Event& event);
    void handle(const TickEvent& e);
    void handle(const ChainEvent& e);
    void handle(const OrderAckEvent& e);
    void handle(const FillEvent& e);
    void handle(const OrderRejectEvent& e);
    void handle(const CancelAckEvent& e);
    void handle(const TimerEvent& e);
    void handle(const CreateOrderCommand& e);
    void handle(const CancelOrderCommand& e);
    void handle(const KillCommand& e);
    void handle(const DisconnectEvent& e);
    void handle(const ReconnectEvent& e);

    Timestamp now() const;
    void publish(const std::string& order_id, std::optional<std::string> reason = std::nullopt);
    void request_cancel(const std::string& order_id);
    void cancel_all_working();
    Money open_max_loss(const std::string& underlying) const;

    EngineConfig config_;
    Gateway& gateway_;
    EngineListener& listener_;
    const Clock& clock_;

    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Event> queue_;
    bool stopping_ = false;

    // Event loop thread only below this line.
    OrderBook orders_;
    PositionBook positions_;
    std::vector<std::string> working_;  // order ids sent to the gateway and not yet terminal
    bool kill_switch_ = false;
    bool connected_ = true;
    Timestamp event_time_ = 0;
    int error_count_ = 0;
};

}  // namespace condor
