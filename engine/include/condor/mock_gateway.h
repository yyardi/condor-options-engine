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
    // Fill simulation: submit acks immediately (broker id "MOCK-<n>", stamped
    // with the replay clock) and the order becomes pending. The next replayed
    // CHAIN that quotes every leg (same underlying and expiry, a row at each
    // leg's strike and right) fills all legs at the quote mid, stamped with
    // the chain's ts - but only if the net mid respects the limit (at least
    // limit_price collected for CREDIT, at most limit_price paid for DEBIT);
    // otherwise the order stays pending for a better chain. No partial fills
    // in v1: a chain missing any leg fills nothing.
    void submit(const Order& order) override;
    // Acks and removes a pending order. Unknown ids (never submitted, or
    // already filled) are ignored: the engine's state machine handles a fill
    // that wins the race against a cancel.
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
    std::vector<Order> pending_;  // submitted, acked, not yet filled or cancelled
    int next_broker_id_ = 1;
    int line_no_ = 0;
    std::int64_t last_ts_ = 0;
};

}  // namespace condor
