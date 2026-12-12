#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "condor/engine.h"
#include "condor/mock_gateway.h"

namespace condor {

// Steps a replay file through the engine and ends each trading day.
//
// A replay file holds one snapshot per expiry per day, taken at the close.
// An order sent after day D's snapshot can first fill on day D+1's. If it is
// still unfilled when day D+1 is over it is cancelled, which is what a broker
// does to a DAY order at the close.
class ReplayDriver {
public:
    ReplayDriver(MockGateway& gateway, Engine& engine, const std::string& replay_path);

    // Emits the next chain and lets the engine handle it. At end of file it
    // cancels whatever is still working and returns false.
    bool step();

private:
    void end_day();

    MockGateway& gateway_;
    Engine& engine_;
    std::vector<std::int64_t> days_;    // UTC day number of each chain, in file order
    std::size_t next_ = 0;
    std::vector<std::string> carried_;  // order ids that were working when today began
};

}  // namespace condor
