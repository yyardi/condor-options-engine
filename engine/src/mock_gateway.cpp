#include "condor/mock_gateway.h"

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>

namespace condor {
namespace {

// Greeks (and iv_rank) are written as null by strategy/replay.py when the
// mid is outside no-arbitrage bounds.
std::optional<double> optional_double(const nlohmann::json& j, const char* key) {
    const auto& value = j.at(key);
    if (value.is_null()) return std::nullopt;
    return value.get<double>();
}

ChainEvent parse_chain(const nlohmann::json& j) {
    ChainEvent ev;
    ev.ts = j.at("ts").get<std::int64_t>();
    ev.underlying = j.at("underlying").get<std::string>();
    ev.expiry = j.at("expiry").get<std::string>();
    ev.spot = Money::from_double(j.at("spot").get<double>());
    ev.dte = j.at("dte").get<int>();
    ev.iv_rank = optional_double(j, "iv_rank");

    const auto& options = j.at("options");
    ev.options.reserve(options.size());
    for (const auto& o : options) {
        OptionQuote q;
        q.strike = Money::from_double(o.at("strike").get<double>());
        const auto right_text = o.at("right").get<std::string>();
        const auto right = parse_right(right_text);
        if (!right) throw std::runtime_error("unknown right \"" + right_text + "\"");
        q.right = *right;
        q.bid = Money::from_double(o.at("bid").get<double>());
        q.ask = Money::from_double(o.at("ask").get<double>());
        q.iv = optional_double(o, "iv");
        q.delta = optional_double(o, "delta");
        q.gamma = optional_double(o, "gamma");
        q.vega = optional_double(o, "vega");
        q.theta = optional_double(o, "theta");
        ev.options.push_back(std::move(q));
    }
    return ev;
}

}  // namespace

MockGateway::MockGateway(std::string replay_path)
    : replay_path_(std::move(replay_path)) {}

bool MockGateway::connect() {
    file_.open(replay_path_);
    line_no_ = 0;
    return file_.is_open();
}

void MockGateway::disconnect() { file_.close(); }

void MockGateway::subscribe(const std::string& underlying) {
    subscriptions_.push_back(underlying);
}

void MockGateway::submit(const Order& order) {
    if (!listener_) throw std::logic_error("MockGateway: no listener set");
    listener_->on_order_reject(
        {order.order_id, "MockGateway does not simulate fills yet", last_ts_});
}

void MockGateway::cancel(const std::string&) {
    // nothing to cancel: every order was rejected at submit
}

void MockGateway::set_listener(GatewayListener* listener) { listener_ = listener; }

bool MockGateway::step() {
    if (!file_.is_open()) return false;

    std::string line;
    while (std::getline(file_, line)) {
        ++line_no_;
        if (line.empty()) continue;
        if (!listener_) throw std::logic_error("MockGateway: no listener set");

        ChainEvent ev;
        try {
            ev = parse_chain(nlohmann::json::parse(line));
        } catch (const std::exception& e) {
            throw std::runtime_error(replay_path_ + ":" + std::to_string(line_no_) +
                                     ": " + e.what());
        }
        last_ts_ = ev.ts;
        listener_->on_chain(ev);
        return true;
    }
    return false;
}

void MockGateway::run() {
    while (step()) {
    }
}

}  // namespace condor
