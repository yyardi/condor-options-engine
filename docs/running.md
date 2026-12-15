# Running Condor

Every command is run from the repo root unless it says otherwise. Each numbered step that stays running needs its own terminal.

## One-time setup

```bash
cmake -S engine -B engine/build && cmake --build engine/build -j8
```

```bash
cd dashboard/api && python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
```

```bash
cd dashboard/web && npm install
```

For IBKR mode only (downloads the TWS API source, then rebuilds with it):

```bash
scripts/fetch_tws_api.sh
```

```bash
cmake -S engine -B engine/build -DCONDOR_WITH_IBKR=ON && cmake --build engine/build -j8
```

## Tests

```bash
ctest --test-dir engine/build --output-on-failure
```

```bash
python3 -m pytest strategy
```

## Dashboard (needed for both modes)

If port 5432 is already used on your machine, put `POSTGRES_PORT=5433` in front of steps 1 to 3.

1. Database

```bash
cd dashboard && docker compose up -d
```

2. Subscriber (engine messages into Postgres)

```bash
cd dashboard/api && .venv/bin/python subscriber.py
```

3. API

```bash
cd dashboard/api && .venv/bin/uvicorn main:app --port 8000
```

4. Web app, then open http://localhost:5173

```bash
cd dashboard/web && npm run dev
```

To wipe the database and start clean:

```bash
cd dashboard && docker compose down -v && docker compose up -d
```

## Mode A: replay a year of recorded data

5. Engine. It waits for the strategy before it starts replaying.

```bash
./engine/build/engine --replay fixtures/SPY_2025.jsonl
```

6. Strategy

```bash
dashboard/api/.venv/bin/python -m strategy.runner
```

Each position is sized so its worst-case loss is 4% of a $100,000 account, which is 4 contracts. Change it with `--equity` and `--risk-pct` on the runner (`--risk-pct 0` trades one contract), and give the engine the same `--equity`.

The runner's default strategy is `skewed_condor`. `--preset put_spread`, `--preset standard` and `--preset spec` pick the others; `docs/strategy_research.md` compares them.

The engine prints `replay done: 475 chains, N orders` when the file ends. An order that has not filled by the end of the next trading day is cancelled, and the strategy sends a new one. Add `--delay-ms 200` to the engine to slow it down for a recording. `fixtures/SPY_2024.jsonl` is the other year.

## Mode B: live against an IBKR paper account

TWS ([download](https://www.interactivebrokers.com/en/trading/tws.php)) must be open and logged into the paper account, with these set under Global Configuration, API, Settings: "Enable ActiveX and Socket Clients" on, "Read-Only API" off, socket port 7497.

5. Engine. Prints `connected to TWS on port 7497`.

```bash
./engine/build/engine --ibkr --port 7497
```

6. Strategy. This is the step that sends an order.

```bash
dashboard/api/.venv/bin/python -m strategy.runner
```

Orders only fill during market hours (8:30 to 3:00 Central). The engine publishes one expiry, the one closest to 45 days out; change it with `--dte`.

To match a paper account of another size, give both the same `--equity`. For a $1,000,000 account trading 4 contracts:

```bash
./engine/build/engine --ibkr --port 7497 --equity 1000000
```

```bash
dashboard/api/.venv/bin/python -m strategy.runner --equity 1000000 --risk-pct 0.4
```

The dashboard reads its account size from `VITE_ACCOUNT_EQUITY` (see `dashboard/README.md`).

If something goes wrong:

- `code=10197 No market data during competing live session`: the live IBKR login is open somewhere else (phone app, browser, another TWS). Log it out and restart the engine.
- `RISK_REJECTED` with `DUPLICATE_ID` right after starting the strategy: the engine still has orders from an earlier run. Restart the engine, then the strategy.
- The engine does not reconnect if TWS closes. Log back in and restart it.

## Backtest without the engine

Replays the strategy over a fixture and prints the trades. The two cost flags move each fill halfway to the worst quoted price and charge $0.65 per leg.

```bash
python3 scripts/backtest_report.py fixtures/SPY_2025.jsonl --preset skewed_condor --slippage 0.5 --commission 0.65
```

The same strategy over 19 years of option chains built from SPY and VIX history (about a minute):

```bash
python3 scripts/stress_test.py
```

Account-level tables (return and drawdown against SPY) and the charts in `docs/img` (needs matplotlib, about two minutes):

```bash
python3 scripts/make_charts.py
```

## Stopping

Ctrl-C in each terminal. Then:

```bash
cd dashboard && docker compose down
```

## Ports

| Port | Used by |
|---|---|
| 5555 | engine publishes (EXECUTION, POSITION, CHAIN, TICK, HEARTBEAT) |
| 5556 | engine receives commands (SUBSCRIBE, CREATE_ORDER, CANCEL, KILL) |
| 5432 | Postgres |
| 8000 | dashboard API |
| 5173 | dashboard web app |
| 7497 | TWS paper account API |

If the engine says the address is already in use, an old engine is still running. Find it with `pgrep -fl "engine --"` and stop it.
