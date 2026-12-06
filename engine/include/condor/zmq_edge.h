#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "condor/engine.h"

namespace condor {

// The ZeroMQ edge (interface.md section 3). Inbound, it turns the two frames
// of a command message (topic + JSON payload, section 3.4) into the typed
// structs the engine queue takes; the engine never sees JSON. Outbound, it
// turns what the engine publishes into topic + payload (section 3.3).
// The codec below is pure (no sockets), so it tests without any transport.

// SUBSCRIBE is handled at the edge (it configures the gateway), so it has no
// engine-queue struct in engine.h; it gets its typed form here.
struct SubscribeCommand {
    std::string strategy_id;
    std::string underlying;
    std::vector<std::string> data;  // e.g. {"TICK", "CHAIN"}
    Timestamp ts = 0;
};

// What a bad message becomes. Bad JSON never crashes the edge and never
// reaches the engine: it is reported and dropped.
struct CommandError {
    std::string message;
};

using ParsedCommand = std::variant<SubscribeCommand, CreateOrderCommand, CancelOrderCommand,
                                   KillCommand, CommandError>;

// topic = frame 1, payload_json = frame 2. Never throws: every failure
// (malformed JSON, non-object payload, unknown topic, missing field, enum
// value v1 doesn't support) comes back as CommandError.
ParsedCommand parse_command(std::string_view topic, std::string_view payload_json);

// One outbound message: two ZeroMQ frames (interface.md section 3.2).
struct ZmqMessage {
    std::string topic;
    std::string payload_json;
};

ZmqMessage serialize(const ExecutionReport& report);  // "EXECUTION.<strategy_id>"
ZmqMessage serialize(const PositionReport& report);   // "POSITION.<strategy_id>"
ZmqMessage serialize(const ChainEvent& event);        // "CHAIN.<underlying>"
ZmqMessage serialize(const TickEvent& event);         // "TICK.<underlying>"
ZmqMessage serialize_heartbeat(std::string_view mode, Timestamp ts);  // "HEARTBEAT"

// Binds the PUB socket (interface.md section 3.1, port 5555) and publishes
// everything the engine emits, two frames per message. Not thread safe: call
// it from one thread (the engine's EngineListener callbacks already all run
// on the event loop thread). zmq stays out of this header via pimpl.
class ZmqPublisher : public EngineListener {
public:
    explicit ZmqPublisher(const std::string& endpoint = "tcp://127.0.0.1:5555");
    ~ZmqPublisher() override;
    ZmqPublisher(const ZmqPublisher&) = delete;
    ZmqPublisher& operator=(const ZmqPublisher&) = delete;

    void on_execution(const ExecutionReport& report) override;
    void on_position(const PositionReport& report) override;
    void on_chain(const ChainEvent& event) override;
    void on_tick(const TickEvent& event) override;
    // Called by the engine owner every second (interface.md section 3.3).
    void heartbeat(std::string_view mode, Timestamp ts);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Binds the PULL socket (interface.md section 3.1, port 5556) and hands back
// one parsed command per poll() call. Not thread safe.
class ZmqCommandPull {
public:
    explicit ZmqCommandPull(const std::string& endpoint = "tcp://127.0.0.1:5556");
    ~ZmqCommandPull();
    ZmqCommandPull(const ZmqCommandPull&) = delete;
    ZmqCommandPull& operator=(const ZmqCommandPull&) = delete;

    // Waits up to timeout_ms for a message (0 = don't wait). nullopt when
    // nothing arrived; a message with the wrong frame count or a bad payload
    // comes back as CommandError, never a throw.
    std::optional<ParsedCommand> poll(int timeout_ms = 0);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace condor
