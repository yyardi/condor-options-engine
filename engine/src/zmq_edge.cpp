#include "condor/zmq_edge.h"

#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <zmq.hpp>

namespace condor {
namespace {

using nlohmann::json;

// dump() throws on invalid UTF-8; broker strings (reject reasons) pass
// through verbatim, so replace bad bytes instead of throwing into the
// engine's event loop.
std::string dump(const json& j) {
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

// ---- inbound ------------------------------------------------------------------

template <typename T>
T parse_enum(const json& j, const char* key, std::optional<T> (*parse)(std::string_view)) {
    const auto text = j.at(key).get<std::string>();
    const auto value = parse(text);
    if (!value) throw std::runtime_error(std::string("bad ") + key + " \"" + text + "\"");
    return *value;
}

Instrument parse_instrument(const json& j) {
    Instrument instrument;
    instrument.underlying = j.at("underlying").get<std::string>();
    if (j.contains("expiry")) instrument.expiry = j.at("expiry").get<std::string>();
    if (j.contains("right")) instrument.right = parse_enum(j, "right", parse_right);
    if (j.contains("strike")) instrument.strike = Money::from_double(j.at("strike").get<double>());
    return instrument;
}

SubscribeCommand parse_subscribe(const json& j) {
    SubscribeCommand cmd;
    cmd.strategy_id = j.at("strategy_id").get<std::string>();
    cmd.underlying = j.at("underlying").get<std::string>();
    cmd.data = j.at("data").get<std::vector<std::string>>();
    cmd.ts = j.at("ts").get<Timestamp>();
    return cmd;
}

CreateOrderCommand parse_create_order(const json& j) {
    CreateOrderCommand cmd;
    Order& order = cmd.order;
    order.strategy_id = j.at("strategy_id").get<std::string>();
    order.client_order_id = j.at("client_order_id").get<std::string>();
    order.type = parse_enum(j, "type", parse_order_type);
    order.tif = parse_enum(j, "tif", parse_tif);
    order.qty = j.at("qty").get<int32_t>();
    order.limit_price = Money::from_double(j.at("limit_price").get<double>());
    order.price_type = parse_enum(j, "price_type", parse_price_type);
    for (const json& leg_json : j.at("legs")) {
        OrderLeg leg;
        leg.instrument = parse_instrument(leg_json.at("instrument"));
        leg.side = parse_enum(leg_json, "side", parse_side);
        leg.ratio = leg_json.at("ratio").get<int32_t>();
        order.legs.push_back(std::move(leg));
    }
    cmd.ts = j.at("ts").get<Timestamp>();
    return cmd;
}

CancelOrderCommand parse_cancel(const json& j) {
    CancelOrderCommand cmd;
    cmd.strategy_id = j.at("strategy_id").get<std::string>();
    cmd.client_order_id = j.at("client_order_id").get<std::string>();
    cmd.ts = j.at("ts").get<Timestamp>();
    return cmd;
}

KillCommand parse_kill(const json& j) {
    KillCommand cmd;
    cmd.reason = j.at("reason").get<std::string>();
    cmd.ts = j.at("ts").get<Timestamp>();
    return cmd;
}

// ---- outbound -------------------------------------------------------------------

json to_json(Money money) { return money.to_double(); }

json to_json(const std::optional<double>& value) {
    return value ? json(*value) : json(nullptr);
}

json to_json(const Instrument& instrument) {
    json j{{"underlying", instrument.underlying}};
    if (instrument.expiry) j["expiry"] = *instrument.expiry;
    if (instrument.right) j["right"] = std::string(to_string(*instrument.right));
    if (instrument.strike) j["strike"] = to_json(*instrument.strike);
    return j;
}

}  // namespace

ParsedCommand parse_command(std::string_view topic, std::string_view payload_json) {
    try {
        const json j = json::parse(payload_json);
        if (!j.is_object()) throw std::runtime_error("payload is not a JSON object");
        if (topic == "SUBSCRIBE") return parse_subscribe(j);
        if (topic == "CREATE_ORDER") return parse_create_order(j);
        if (topic == "CANCEL") return parse_cancel(j);
        if (topic == "KILL") return parse_kill(j);
        throw std::runtime_error("unknown topic");
    } catch (const std::exception& e) {
        return CommandError{std::string(topic) + ": " + e.what()};
    }
}

ZmqMessage serialize(const ExecutionReport& report) {
    const Order& order = report.order;
    json j{
        {"v", 1},
        {"ts", report.ts},
        {"client_order_id", order.client_order_id},
        {"order_id", order.order_id},
        {"state", std::string(to_string(order.state))},
        {"filled_qty", order.filled_qty},
        {"avg_price", order.avg_price ? json(order.avg_price->to_double()) : json(nullptr)},
        {"reason", report.reason ? json(*report.reason) : json(nullptr)},
    };
    return {"EXECUTION." + order.strategy_id, dump(j)};
}

ZmqMessage serialize(const PositionReport& report) {
    json rows = json::array();
    for (const Position& position : report.positions) {
        rows.push_back({{"instrument", to_json(position.instrument)},
                        {"qty", position.qty},
                        {"avg_price", to_json(position.avg_price)}});
    }
    json j{
        {"v", 1},
        {"ts", report.ts},
        {"positions", std::move(rows)},
        {"realized_pnl", to_json(report.realized_pnl)},
    };
    return {"POSITION." + report.strategy_id, dump(j)};
}

ZmqMessage serialize(const ChainEvent& event) {
    json rows = json::array();
    for (const OptionQuote& quote : event.options) {
        rows.push_back({{"strike", to_json(quote.strike)},
                        {"right", std::string(to_string(quote.right))},
                        {"bid", to_json(quote.bid)},
                        {"ask", to_json(quote.ask)},
                        {"iv", to_json(quote.iv)},
                        {"delta", to_json(quote.delta)},
                        {"gamma", to_json(quote.gamma)},
                        {"vega", to_json(quote.vega)},
                        {"theta", to_json(quote.theta)}});
    }
    json j{
        {"v", 1},
        {"ts", event.ts},
        {"underlying", event.underlying},
        {"expiry", event.expiry},
        {"spot", to_json(event.spot)},
        {"dte", event.dte},
        {"iv_rank", to_json(event.iv_rank)},
        {"options", std::move(rows)},
    };
    return {"CHAIN." + event.underlying, dump(j)};
}

ZmqMessage serialize(const TickEvent& event) {
    json j{
        {"v", 1},
        {"ts", event.ts},
        {"instrument", to_json(event.instrument)},
        {"bid", to_json(event.bid)},
        {"ask", to_json(event.ask)},
        {"bid_size", event.bid_size},
        {"ask_size", event.ask_size},
        {"last", to_json(event.last)},
    };
    return {"TICK." + event.instrument.underlying, dump(j)};
}

ZmqMessage serialize_heartbeat(std::string_view mode, Timestamp ts) {
    json j{
        {"v", 1},
        {"ts", ts},
        {"mode", std::string(mode)},
    };
    return {"HEARTBEAT", dump(j)};
}

// ---- sockets ------------------------------------------------------------------

namespace {

struct BoundSocket {
    zmq::context_t context;
    zmq::socket_t socket;

    BoundSocket(zmq::socket_type type, const std::string& endpoint)
        : context(1), socket(context, type) {
        socket.set(zmq::sockopt::linger, 0);  // never block teardown on unsent data
        socket.bind(endpoint);
    }
};

}  // namespace

struct ZmqPublisher::Impl : BoundSocket {
    explicit Impl(const std::string& endpoint) : BoundSocket(zmq::socket_type::pub, endpoint) {}

    void send(const ZmqMessage& message) {
        socket.send(zmq::buffer(message.topic), zmq::send_flags::sndmore);
        socket.send(zmq::buffer(message.payload_json), zmq::send_flags::none);
    }
};

ZmqPublisher::ZmqPublisher(const std::string& endpoint) : impl_(std::make_unique<Impl>(endpoint)) {}
ZmqPublisher::~ZmqPublisher() = default;

void ZmqPublisher::on_execution(const ExecutionReport& report) { impl_->send(serialize(report)); }
void ZmqPublisher::on_position(const PositionReport& report) { impl_->send(serialize(report)); }
void ZmqPublisher::on_chain(const ChainEvent& event) { impl_->send(serialize(event)); }
void ZmqPublisher::on_tick(const TickEvent& event) { impl_->send(serialize(event)); }
void ZmqPublisher::heartbeat(std::string_view mode, Timestamp ts) {
    impl_->send(serialize_heartbeat(mode, ts));
}

struct ZmqCommandPull::Impl : BoundSocket {
    explicit Impl(const std::string& endpoint) : BoundSocket(zmq::socket_type::pull, endpoint) {}
};

ZmqCommandPull::ZmqCommandPull(const std::string& endpoint)
    : impl_(std::make_unique<Impl>(endpoint)) {}
ZmqCommandPull::~ZmqCommandPull() = default;

std::optional<ParsedCommand> ZmqCommandPull::poll(int timeout_ms) {
    zmq::socket_t& socket = impl_->socket;
    socket.set(zmq::sockopt::rcvtimeo, timeout_ms);

    zmq::message_t topic;
    if (!socket.recv(topic, zmq::recv_flags::none)) return std::nullopt;  // timed out
    if (!topic.more()) {
        return ParsedCommand{
            CommandError{topic.to_string() + ": message had 1 frame, expected 2"}};
    }

    // the rest of a multipart message is already queued, so these never block
    zmq::message_t payload;
    if (!socket.recv(payload, zmq::recv_flags::none)) {
        return ParsedCommand{CommandError{topic.to_string() + ": payload frame missing"}};
    }
    bool had_extra_frames = false;
    zmq::message_t sink;
    for (bool more = payload.more(); more; more = sink.more()) {
        had_extra_frames = true;
        if (!socket.recv(sink, zmq::recv_flags::none)) break;
    }
    if (had_extra_frames) {
        return ParsedCommand{
            CommandError{topic.to_string() + ": message had more than 2 frames"}};
    }

    return parse_command(topic.to_string(), payload.to_string());
}

}  // namespace condor
