#include "condor/replay.h"

#include <fstream>

#include <nlohmann/json.hpp>

namespace condor {
namespace {

constexpr std::int64_t kNanosPerDay = 86'400'000'000'000;

// MockGateway owns the file and reads it one line per step, so the only way to
// know a day is over before its successor is emitted is to read the dates first.
std::vector<std::int64_t> read_days(const std::string& path) {
    std::vector<std::int64_t> days;
    std::ifstream file(path);
    for (std::string line; std::getline(file, line);) {
        if (line.empty()) continue;
        try {
            days.push_back(nlohmann::json::parse(line).at("ts").get<std::int64_t>() / kNanosPerDay);
        } catch (const std::exception&) {
            // MockGateway reports the bad line with its line number when it gets there.
            days.push_back(days.empty() ? 0 : days.back());
        }
    }
    return days;
}

}  // namespace

ReplayDriver::ReplayDriver(MockGateway& gateway, Engine& engine, const std::string& replay_path)
    : gateway_(gateway), engine_(engine), days_(read_days(replay_path)) {}

bool ReplayDriver::step() {
    if (next_ > 0 && next_ < days_.size() && days_[next_] != days_[next_ - 1]) end_day();
    if (!gateway_.step()) {
        // Out of data: nothing still working can ever fill.
        engine_.post(TimerEvent{"market_close", 0});
        engine_.run_until_idle();
        return false;
    }
    ++next_;
    engine_.run_until_idle();
    return true;
}

void ReplayDriver::end_day() {
    for (const std::string& id : carried_) {
        const Order* order = engine_.orders().find(id);
        if (!order) continue;
        if (order->state != OrderState::ACKED && order->state != OrderState::PARTIAL) continue;
        engine_.post(CancelOrderCommand{order->strategy_id, order->client_order_id, 0});
    }
    engine_.run_until_idle();
    carried_ = engine_.working();
}

}  // namespace condor
