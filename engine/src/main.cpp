#include "condor/engine.h"
#include "condor/mock_gateway.h"
#include "condor/replay.h"
#include "condor/version.h"
#include "condor/zmq_edge.h"
#ifdef CONDOR_WITH_IBKR
#include "condor/ibkr_gateway.h"
#endif

#include <atomic>
#include <chrono>
#include <csignal>
#include <exception>
#include <iostream>
#include <set>
#include <string>
#include <variant>

using namespace condor;

namespace {

std::atomic<bool> g_stop{false};
void on_signal(int) { g_stop = true; }

struct Options {
    std::string replay_path;
    bool ibkr = false;
    int ibkr_port = 7497;
    int ibkr_dte = 45;
    int delay_ms = 50;
    bool wait_for_strategy = true;
    double equity = 100000.0;
    std::string pub_addr = "tcp://127.0.0.1:5555";
    std::string cmd_addr = "tcp://127.0.0.1:5556";
};

int usage() {
    std::cerr << "condor engine " << version() << "\n"
              << "  engine --replay <file.jsonl> [--delay-ms 50] [--no-wait]\n"
              << "  engine --ibkr [--port 7497] [--dte 45]\n"
              << "  common: [--equity 100000] [--pub tcp://127.0.0.1:5555] "
                 "[--cmd tcp://127.0.0.1:5556]\n";
    return 2;
}

bool parse_args(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        bool has_value = i + 1 < argc;
        if (arg == "--no-wait") opt.wait_for_strategy = false;
        else if (arg == "--ibkr") opt.ibkr = true;
        else if (!has_value) return false;
        else if (arg == "--replay") opt.replay_path = argv[++i];
        else if (arg == "--port") opt.ibkr_port = std::stoi(argv[++i]);
        else if (arg == "--dte") opt.ibkr_dte = std::stoi(argv[++i]);
        else if (arg == "--delay-ms") opt.delay_ms = std::stoi(argv[++i]);
        else if (arg == "--equity") opt.equity = std::stod(argv[++i]);
        else if (arg == "--pub") opt.pub_addr = argv[++i];
        else if (arg == "--cmd") opt.cmd_addr = argv[++i];
        else return false;
    }
    return opt.ibkr != !opt.replay_path.empty();
}

Timestamp wall_clock() { return SystemClock{}.now(); }

template <class... Ts>
struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
overloaded(Ts...) -> overloaded<Ts...>;

// Everything the engine process owns besides the gateway. The gateway's
// thread (IBKR) only ever calls engine.post(); this thread is the one that
// drains the queue, so it is also the only one that uses the sockets.
struct Node {
    Gateway& gateway;
    ZmqPublisher pub;
    ZmqCommandPull pull;
    Engine engine;
    std::set<std::string> subscribed;

    Node(const Options& opt, EngineConfig config, Gateway& gw, const Clock& clock)
        : gateway(gw), pub(opt.pub_addr), pull(opt.cmd_addr), engine(config, gw, pub, clock) {
        gateway.set_listener(&engine);
    }

    void route(const ParsedCommand& cmd) {
        std::visit(overloaded{
                       [&](const SubscribeCommand& c) {
                           if (subscribed.insert(c.underlying).second) {
                               gateway.subscribe(c.underlying);
                           }
                       },
                       [&](const CommandError& e) {
                           std::cerr << "dropped command: " << e.message << "\n";
                       },
                       [&](const auto& c) { engine.post(c); },
                   },
                   cmd);
    }

    // Waits up to wait_ms for the first command, takes any others already
    // queued, then lets the engine handle everything it has.
    void pump(int wait_ms) {
        for (auto cmd = pull.poll(wait_ms); cmd; cmd = pull.poll(0)) route(*cmd);
        engine.run_until_idle();
    }
};

int run_replay(const Options& opt) {
    MockGateway gateway(opt.replay_path);
    ManualClock clock;
    EngineConfig config;
    config.account_equity = Money::from_double(opt.equity);
    config.time_from_events = true;
    Node node(opt, config, gateway, clock);

    if (!gateway.connect()) {
        std::cerr << "cannot read " << opt.replay_path << "\n";
        return 1;
    }

    // A PUB socket drops whatever it sends before a subscriber attaches, so
    // hold the replay until a strategy has sent SUBSCRIBE.
    while (opt.wait_for_strategy && node.subscribed.empty() && !g_stop) {
        node.pub.heartbeat("BACKTEST", wall_clock());
        node.pump(100);
    }

    ReplayDriver driver(gateway, node.engine, opt.replay_path);
    int chains = 0;
    while (!g_stop && driver.step()) {
        ++chains;
        node.pub.heartbeat("BACKTEST", wall_clock());
        node.pump(opt.delay_ms);
    }
    node.pump(200);

    std::cout << "replay done: " << chains << " chains, " << node.engine.orders().size()
              << " orders\n";
    return 0;
}

#ifdef CONDOR_WITH_IBKR
int run_ibkr(const Options& opt) {
    using namespace std::chrono;

    IbkrConfig ibkr;
    ibkr.port = opt.ibkr_port;
    // One expiry near the strategy's entry window, $5 strikes out to about
    // 14% either side of the price, which leaves room for a $10 wing below a
    // 16 delta put. That is 80 contracts, under TWS's limit of 100 market
    // data lines.
    ibkr.target_dte = opt.ibkr_dte;
    ibkr.strike_step = 5;
    ibkr.strikes_each_side = 20;
    IbkrGateway gateway(ibkr);
    SystemClock clock;
    EngineConfig config;
    config.account_equity = Money::from_double(opt.equity);
    Node node(opt, config, gateway, clock);

    if (!gateway.connect()) {
        std::cerr << "nothing is accepting API connections on port " << opt.ibkr_port << "\n";
        return 1;
    }
    std::cout << "connected to TWS on port " << opt.ibkr_port << "\n";

    auto last_beat = steady_clock::now() - seconds(1);
    while (!g_stop) {
        node.pump(20);
        if (steady_clock::now() - last_beat >= seconds(1)) {
            node.pub.heartbeat("PAPER", clock.now());
            last_beat = steady_clock::now();
        }
    }

    gateway.disconnect();
    node.engine.run_until_idle();
    return 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    try {
        if (!parse_args(argc, argv, opt)) return usage();
    } catch (const std::exception&) {
        return usage();
    }

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    try {
        if (!opt.ibkr) return run_replay(opt);
#ifdef CONDOR_WITH_IBKR
        return run_ibkr(opt);
#else
        std::cerr << "this binary was built without IBKR; rebuild with -DCONDOR_WITH_IBKR=ON\n";
        return 2;
#endif
    } catch (const std::exception& e) {
        // Ctrl-C interrupts a blocked socket read, which surfaces as an exception.
        if (g_stop) return 0;
        std::cerr << "fatal: " << e.what() << "\n";
        return 1;
    }
}
