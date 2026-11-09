#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "condor/gateway.h"

namespace condor {

// Gateway that replays a JSON-lines file of CHAIN events (one event per
// line, the format written by strategy/replay.py and stored in fixtures/).
// Used for backtests: the backtest loop owns the concrete MockGateway and
// pumps it with step()/run(); each line is emitted via on_chain.
class MockGateway : public Gateway {
public:
    explicit MockGateway(std::string replay_path);

    // Opens the replay file. Returns false if it can't be read.
    bool connect() override;
    void disconnect() override;
    void subscribe(const std::string& underlying) override;
    // v1 replays market data only: every submit is rejected via
    // on_order_reject, stamped with the replay clock (last emitted ts).
    void submit(const Order& order) override;
    void cancel(const std::string& order_id) override;
    void set_listener(GatewayListener* listener) override;

    // Replay drivers, not part of Gateway. step() parses the next line and
    // emits it via on_chain; returns false once the file is exhausted.
    // Throws std::runtime_error (with file:line context) on a malformed
    // line, and std::logic_error if no listener is set.
    bool step();
    // step() until the file is exhausted.
    void run();

    const std::vector<std::string>& subscriptions() const { return subscriptions_; }

private:
    std::string replay_path_;
    std::ifstream file_;
    GatewayListener* listener_ = nullptr;
    std::vector<std::string> subscriptions_;
    int line_no_ = 0;
    std::int64_t last_ts_ = 0;
};

}  // namespace condor
