# Condor

Condor is an options trading engine for iron condors on SPY. A C++ engine takes market data from a broker or from a recorded file, checks every order against risk limits, tracks orders and positions, and publishes what happened. A Python strategy decides what to trade. A web dashboard shows orders, positions and P&L while it runs.

It runs in two modes with the same engine code:

- **Replay.** A year of recorded SPY option quotes is played through the engine and a simulated broker fills the orders. This is how we backtest.
- **Paper trading.** The engine connects to Interactive Brokers' Trader Workstation, streams live option chains, and sends orders to a paper account.

We built it because retail tools for this either backtest or trade, with different code for each, so a backtest says little about what the live system will do. Here the strategy, the risk checks and the order handling are the same program in both modes. Only the gateway changes.

CS222 team project, Fall 2026.

## Architecture

```mermaid
flowchart LR
    subgraph Sources
        F[Recorded quotes<br/>fixtures/*.jsonl]
        T[IBKR Trader Workstation<br/>paper account]
    end
    subgraph Engine [Engine, C++]
        MG[MockGateway]
        IG[IbkrGateway]
        Q[Event queue]
        R[Risk checks]
        OB[Order book and<br/>state machine]
        P[Positions and P&L]
        Z[ZeroMQ edge]
    end
    S[Strategy, Python]
    subgraph Dashboard
        SUB[Subscriber]
        DB[(Postgres)]
        API[FastAPI]
        WEB[React app]
    end
    F --> MG --> Q
    T <--> IG --> Q
    Q --> R --> OB --> P --> Z
    OB -- orders --> MG
    OB -- orders --> IG
    Z -- "PUB 5555: CHAIN, EXECUTION, POSITION" --> S
    S -- "PUSH 5556: CREATE_ORDER, CANCEL" --> Z
    Z -- PUB 5555 --> SUB --> DB --> API --> WEB
    API -- "KILL, 5556" --> Z
```

Every message between the parts is defined in [interface.md](interface.md). That file is the contract: each of us built against it before the other parts existed.

| Component | What it does | Talks to | Built with | Owner |
|---|---|---|---|---|
| Engine core (`engine/`) | One thread reads one event queue. Runs risk checks on each new order (max loss, total exposure, kill switch, market hours), moves orders through a state machine, and keeps positions and realized P&L. Money is integer math in units of $0.0001. | Gets events from a gateway and commands from the ZeroMQ edge. Sends orders to the gateway and reports to the edge. | C++20, CMake, GoogleTest | Yash |
| Gateways (`engine/src/mock_gateway.cpp`, `ibkr_gateway.cpp`) | `MockGateway` replays a recorded file and fills orders at the quote mid when the limit is met. `IbkrGateway` connects to TWS, streams SPY and one option expiry, and sends a condor as a single combo order. | Push ticks, chains, acks and fills onto the engine queue. Receive orders and cancels from the engine. | C++20, IBKR TWS API, protobuf | Sumanth |
| ZeroMQ edge (`engine/src/zmq_edge.cpp`) | Turns engine reports into JSON messages and incoming JSON into engine commands. | Publishes on port 5555, receives on 5556. | libzmq, cppzmq, nlohmann/json | Sumanth |
| Strategy (`strategy/`) | Picks strikes by delta from each chain, sends the opening order, and closes at a profit target or a set number of days before expiry. Parameter sets are named presets. | Subscribes to chains and execution reports, pushes orders. | Python, pyzmq | Shri |
| Data and backtest (`scripts/`, `fixtures/`, `analytics/`) | Pulls end-of-day option quotes from ThetaData, computes implied vol and greeks, and writes the replay files. Backtest and stress test scripts replay the strategy without the engine. | Produces the files `MockGateway` and the strategy read. | Python, NumPy | Shri, Sumanth (Black-Scholes) |
| Dashboard (`dashboard/`) | A subscriber stores every execution and position message. The API serves orders, positions, fills and P&L, and has a kill switch that cancels every open order. The web app shows them, refreshing every 2 seconds. | Subscribes to the engine on 5555, sends `KILL` on 5556. | Python, FastAPI, Postgres, React, Vite, Docker | Saadi |

## Install and run

Needs: a C++20 compiler, CMake 3.14+, Python 3.10+, Node 18+, Docker. Tested on macOS. CMake downloads the C++ dependencies on the first build.

```bash
git clone https://github.com/yyardi/condor-options-engine.git && cd condor-options-engine
```

```bash
cmake -S engine -B engine/build && cmake --build engine/build -j8
```

```bash
cd dashboard/api && python3 -m venv .venv && .venv/bin/pip install -r requirements.txt && cd ../..
```

```bash
cd dashboard/web && npm install && cd ../..
```

Run a year of replay with the dashboard. Each command stays running, so use one terminal per command:

```bash
cd dashboard && docker compose up -d
```

```bash
cd dashboard/api && .venv/bin/python subscriber.py
```

```bash
cd dashboard/api && .venv/bin/uvicorn main:app --port 8000
```

```bash
cd dashboard/web && npm run dev
```

```bash
./engine/build/engine --replay fixtures/SPY_2025.jsonl
```

```bash
dashboard/api/.venv/bin/python -m strategy.runner
```

Open http://localhost:5173. The engine waits for the strategy, replays 475 chains, and prints `replay done`.

[docs/running.md](docs/running.md) has the rest: paper trading against IBKR, wiping the database, ports, and what to do when a port is taken.

## Tests

```bash
ctest --test-dir engine/build --output-on-failure
```

```bash
python3 -m pytest strategy
```

The engine has 178 tests and the strategy has 50. The dashboard has its own tests and an end-to-end script, described in [dashboard/README.md](dashboard/README.md).

## Backtest results

Dollars per one contract of each leg, on real 2024 and 2025 SPY option quotes, after trading costs:

| Strategy preset | 2024 | 2025 |
|---|---|---|
| `standard`: symmetric condor, 16 delta both sides | -$347 | -$702 |
| `skewed_condor`: 16 delta put, 5 delta call (the default) | +$473 | +$284 |
| `put_spread`: the put side only | +$588 | +$311 |

![Result as the call moves away from the price](docs/img/call_side.png)

The condor we first specified lost money. Most of the loss was on the call side, because the index drifts up and a call the same distance away as the put gets hit more often. The default now sells the call much further out. [docs/strategy_research.md](docs/strategy_research.md) has the method, a 19-year stress test, and the limits of these numbers. In short: two up years are not proof, and over 19 simulated years only the put spread stays positive.

Sized to a $100,000 account (each position's worst-case loss is 4% of it), the account moves far less than the index:

| | 2024 return | 2024 max drawdown | 2025 return | 2025 max drawdown |
|---|---|---|---|---|
| SPY | +24.0% | -8.1% | +16.6% | -18.7% |
| Skewed condor | +1.9% | -1.1% | +1.1% | -0.9% |
| Put spread | +2.4% | -1.2% | +1.2% | -3.0% |

![Account value against SPY](docs/img/account_vs_spy_real.png)

Only about 12% of the account is at risk at any time, which is where most of the stability comes from. The research note has the same comparison for 2008 to 2026.

## Current state and limits

- Replay mode works end to end: engine, strategy, dashboard.
- IBKR mode connects, streams delayed option chains with greeks, and the strategy builds an order from them. Sending that order to the paper account has not been run yet.
- The paper account has no real-time data subscription, so live quotes are 15 minutes delayed.
- Live chains carry no IV rank, since that needs a year of stored history. The live strategy runs without that filter.
- The simulated broker fills at the mid price and does not settle options at expiry. The strategy closes every position before expiry, so this only matters for positions still open when a replay file ends.
- The engine does not reconnect to IBKR on its own if TWS drops.
- The dashboard's orders page shows quantity and limit price as blank. The execution message does not carry them yet.

## Team

| Name | NetID | Role |
|---|---|---|
| Yash Yardi | yyard | Team lead. Engine core: event loop, risk checks, order state machine, positions, the engine binary. Interface spec. |
| Sumanth Kalluru | kalluru2 | Gateways (replay and IBKR), ZeroMQ edge, Black-Scholes analytics. |
| Shrishant Hattarki | shatt | Strategy, ThetaData pipeline and replay fixtures, backtest. |
| Sadkrith Malladi | sm168 | Dashboard: database, subscriber, API, web app, CI. |
