# Condor

Condor trades iron condors on SPY. A C++ engine takes option quotes from a recorded file or from Interactive Brokers, runs risk checks on every order, tracks orders and positions, and publishes what happened. A Python strategy picks the trades. A web dashboard shows the account while it runs.

The same engine runs in two modes:

- **Replay**: plays a year of recorded SPY option quotes through a simulated broker. This is the backtest.
- **Paper trading**: connects to Interactive Brokers' Trader Workstation (TWS) and sends orders to a paper account.

Most retail tools use one program to backtest and a different one to trade, so the backtest tells you little about the live system. In Condor the strategy, risk checks and order handling are the same code in both modes. Only the gateway is swapped.

CS222 team project, Fall 2026. [Watch the final presentation and demo](https://mediaspace.illinois.edu/media/t/1_f3771ji4) (15 minutes).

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

Every message between the parts is defined in [interface.md](interface.md). We each built against that file before the other parts existed.

| Component | What it does | Talks to | Built with | Owner |
|---|---|---|---|---|
| Engine core (`engine/`) | One thread reads one event queue. Runs risk checks on each new order (max loss, total exposure, kill switch, market hours), moves orders through a state machine, and keeps positions and realized P&L. Money is integer math in units of $0.0001. | Gets events from a gateway and commands from the ZeroMQ edge. Sends orders to the gateway and reports to the edge. | C++20, CMake, GoogleTest | Yash |
| Gateways (`engine/src/mock_gateway.cpp`, `ibkr_gateway.cpp`) | `MockGateway` replays a recorded file and fills orders at the quote mid when the limit is met. `IbkrGateway` connects to TWS, streams SPY and one option expiry, and sends a condor as a single combo order. | Push ticks, chains, acks and fills onto the engine queue. Receive orders and cancels from the engine. | C++20, IBKR TWS API, protobuf | Sumanth |
| ZeroMQ edge (`engine/src/zmq_edge.cpp`) | Turns engine reports into JSON messages and incoming JSON into engine commands. | Publishes on port 5555, receives on 5556. | libzmq, cppzmq, nlohmann/json | Sumanth |
| Strategy (`strategy/`) | Picks strikes by delta from each chain, sends the opening order, and closes at a profit target or a set number of days before expiry. Parameter sets are named presets. | Subscribes to chains and execution reports, pushes orders. | Python, pyzmq | Shri |
| Data and backtest (`scripts/`, `fixtures/`, `analytics/`) | Pulls end-of-day option quotes from ThetaData, computes implied vol and greeks, and writes the replay files. Backtest and stress test scripts replay the strategy without the engine. | Produces the files `MockGateway` and the strategy read. | Python, NumPy | Shri, Sumanth (Black-Scholes) |
| Dashboard (`dashboard/`) | A subscriber stores every execution and position message. The API serves orders, positions, fills and P&L, and has a kill switch that cancels every open order. The web app shows them, refreshing every 2 seconds. | Subscribes to the engine on 5555, sends `KILL` on 5556. | Python, FastAPI, Postgres, React, Vite, Docker | Saadi |

## Setup

You need a C++20 compiler, CMake 3.14+, Python 3.10+, Node 18+ and Docker. Tested on macOS. CMake downloads the C++ libraries on the first build.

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

## Run the replay

Each command stays running, so give each its own terminal. Run them from the repo root, in this order.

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

Open http://localhost:5173. The engine waits for the strategy, replays 475 chains, and prints `replay done`. Add `--delay-ms 150` to the engine to watch it at a slower pace.

## Run against Interactive Brokers (paper)

You need an Interactive Brokers account, which comes with a paper trading login, and the TWS desktop app:

- Download TWS: https://www.interactivebrokers.com/en/trading/tws.php
- TWS API documentation: https://interactivebrokers.github.io/

One-time setup:

1. Open TWS and log in with the **paper** username.
2. In Global Configuration, API, Settings: turn on "Enable ActiveX and Socket Clients", turn off "Read-Only API", and set the socket port to 7497.
3. Download the TWS API source and rebuild the engine with it:

```bash
scripts/fetch_tws_api.sh
```

```bash
cmake -S engine -B engine/build -DCONDOR_WITH_IBKR=ON && cmake --build engine/build -j8
```

Start the dashboard the same way as for the replay (the first four commands above). Then:

```bash
./engine/build/engine --ibkr --port 7497
```

Wait for `connected to TWS on port 7497`, then start the strategy. This is the command that sends an order:

```bash
dashboard/api/.venv/bin/python -m strategy.runner
```

Within about a minute the strategy prints `CREATE_ORDER`, then `NEW`, `SENT` and `ACKED`. The same four-leg order shows up in TWS and on the dashboard.

Things to know:

- Orders only fill during market hours, 8:30 to 3:00 Central.
- Without a market data subscription the quotes are 15 minutes delayed, so the limit price can sit unfilled.
- If the engine prints error 10197, the live IBKR login is open somewhere else (phone app, browser, another TWS). Log that out and restart the engine.
- Restart the engine each time you restart the strategy. The engine does not reconnect if TWS closes.
- Pass the same `--equity` to the engine and the strategy to match your account size. The default is 100000.

[docs/running.md](docs/running.md) has every command in one place, plus ports, wiping the database and the backtest scripts.

## Tests

```bash
ctest --test-dir engine/build --output-on-failure
```

```bash
python3 -m pytest strategy
```

The engine has 178 tests and the strategy has 50. The dashboard API has 56 and the web app has 61; see [dashboard/README.md](dashboard/README.md). CI runs 7 jobs on every pull request, including an end-to-end run.

## Backtest results

Dollars per one contract of each leg, on real 2024 and 2025 SPY option quotes, after trading costs:

| Strategy preset | 2024 | 2025 |
|---|---|---|
| `standard`: symmetric condor, 16 delta both sides | -$347 | -$702 |
| `skewed_condor`: 16 delta put, 5 delta call (the default) | +$473 | +$284 |
| `put_spread`: the put side only | +$588 | +$311 |

![Result as the call moves away from the price](docs/img/call_side.png)

The condor we first specified lost money, mostly on the call side. SPY drifts up, so a call the same distance from the price as the put gets hit more often. The default now sells the call much further out.

Sized to a $100,000 account, with each position's worst-case loss at 4% of it:

| | 2024 return | 2024 max drawdown | 2025 return | 2025 max drawdown |
|---|---|---|---|---|
| SPY | +24.0% | -8.1% | +16.6% | -18.7% |
| Skewed condor | +1.9% | -1.1% | +1.1% | -0.9% |
| Put spread | +2.4% | -1.2% | +1.2% | -3.0% |

![Account value against SPY](docs/img/account_vs_spy_real.png)

The strategy does not beat holding SPY. It makes a small return with a much smaller drawdown, because only about 12% of the account is at risk at a time. Two up years are not proof of anything, so [docs/strategy_research.md](docs/strategy_research.md) also runs 19 simulated years. Over those, only the put spread stays positive.

## What works and what doesn't

Works:

- Replay end to end: engine, strategy, dashboard, kill switch.
- IBKR paper: live option chains with greeks, and an iron condor order sent to the paper account and acknowledged by the broker (first run Dec 14, 2026).

Limits:

- No fill has happened on IBKR yet. The one live order sat at its limit until the close.
- The kill switch has only been run in replay, not against IBKR.
- Live chains have no IV rank, since that needs a year of stored history. The live strategy runs without that filter.
- The simulated broker fills at the mid price and does not settle options at expiry.
- The dashboard's orders page shows quantity and limit price as blank. The execution message does not carry them yet.

## Team

| Name | NetID | Role |
|---|---|---|
| Yash Yardi | yyard | Team lead. Engine core: event loop, risk checks, order state machine, positions, the engine binary. Interface spec. |
| Sumanth Kalluru | kalluru2 | Gateways (replay and IBKR), ZeroMQ edge, Black-Scholes analytics. |
| Shrishant Hattarki | shatt | Strategy, ThetaData pipeline and replay fixtures, backtest. |
| Sadkrith Malladi | sm168 | Dashboard: database, subscriber, API, web app, CI. |
