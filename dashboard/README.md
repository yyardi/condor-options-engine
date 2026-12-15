# Condor Dashboard

Web dashboard for watching the engine. Four pieces, all following `interface.md`:

| Piece | What it does |
|-------|--------------|
| `docker-compose.yml` | Postgres 16 with [`docs/schema.sql`](../docs/schema.sql) applied on first start |
| `api/subscriber.py` | ZeroMQ `SUB` on the engine's PUB socket (`tcp://127.0.0.1:5555`); writes `EXECUTION.*` and `POSITION.*` messages to Postgres |
| `api/main.py` | FastAPI app serving orders, positions, fills, events and P&L from Postgres, and `POST /kill`, which sends `KILL` to the engine's command socket (`tcp://127.0.0.1:5556`) |
| `web/` | Vite + React dashboard: Overview (account value, return, win rate, capital at risk, payoff chart), Positions, Orders and P&L pages, refreshing every 2 seconds, and a kill switch in the top bar |

`api/fake_engine.py` stands in for the engine's ZeroMQ edge so the whole thing can be tried before the C++ engine publishes for real. It plays one session (open the interface.md condor, a risk rejection, close it for +$25, open a second condor, leave one order resting) and answers `KILL` like the engine does: every open order goes to `CANCEL_REQUESTED`, then `CANCELLED`.

## Requirements

- Docker (for Postgres)
- Python 3.10+
- Node.js 18+

## 1. Database

```bash
cd dashboard
docker compose up -d
```

The schema is applied only when the volume is first created. After changing `docs/schema.sql`:

```bash
docker compose down -v && docker compose up -d
```

Port 5432 already taken on your machine? Pick another one with `POSTGRES_PORT`, and set the same value in every terminal you run the API, subscriber or tests from:

```bash
export POSTGRES_PORT=5433
docker compose up -d
```

## 2. API and subscriber

```bash
cd dashboard/api
python3 -m venv .venv
source .venv/bin/activate        # Windows: .venv\Scripts\activate
pip install -r requirements.txt

python subscriber.py             # terminal 1: engine messages -> Postgres
uvicorn main:app --reload --port 8000   # terminal 2: the API
python fake_engine.py            # terminal 3 (optional): sample session, answers KILL
```

Check http://localhost:8000/health, http://localhost:8000/orders and http://localhost:8000/pnl. Interactive docs are at http://localhost:8000/docs.

| Variable | Default |
|----------|---------|
| `POSTGRES_PORT` | `5432` (used to build the default `DATABASE_URL`) |
| `DATABASE_URL` | `postgresql://condor:condor@localhost:$POSTGRES_PORT/condor` |
| `ENGINE_PUB_ADDR` | `tcp://127.0.0.1:5555` (subscriber, fake engine) |
| `ENGINE_CMD_ADDR` | `tcp://127.0.0.1:5556` (`POST /kill`, fake engine) |
| `DASHBOARD_ORIGINS` | `http://localhost:5173,http://127.0.0.1:5173` (CORS: where the web app runs) |

## 3. Web

```bash
cd dashboard/web
npm install
npm run dev
```

Open http://localhost:5173. Set `VITE_API_URL` if the API is not on `http://localhost:8000`.

Account value is starting equity plus realized P&L. Starting equity is `VITE_ACCOUNT_EQUITY` (default 100000); give the engine and the runner the same number with `--equity`. Open positions are not marked to market, because the dashboard stores no quotes.

The page shows the strategy `condor`. To view another one, add `?strategy=<id>` to the URL.

The simulated broker does not settle expiries, so a position that was never closed stays in the book after it expires. The dashboard marks those legs as expired and leaves them out of the payoff chart and capital at risk.

## Tests

**API** (with Postgres running), from `dashboard/api`:

```bash
pytest
```

The tests create a separate `condor_test` database, apply `docs/schema.sql`, and re-seed it before every test, so they never touch the real data. They follow `POSTGRES_PORT`, or set `TEST_DATABASE_URL` to use another server. If Postgres isn't reachable the database tests are skipped with a message; with `REQUIRE_DB=1` (as in CI) they fail instead.

**Web**, from `dashboard/web`:

```bash
npm test
```

Vitest + Testing Library, one test file per page, the kill switch and the payoff math. The API is mocked, so no servers are needed.

**End to end**, from the repo root:

```bash
python dashboard/e2e.py              # Postgres from docker compose, on its own port and a fresh volume
python dashboard/e2e.py --no-docker  # or a Postgres you already run (E2E_DATABASE_URL)
python dashboard/e2e.py --keep       # leave everything running to click around
```

One command starts Postgres, the subscriber, the API, the web app and the fake engine, then checks that the condor shows up in `/orders`, the positions, fills, events and P&L that follow from the session, that `POST /kill` reaches the engine and cancels the resting order, and that the web app serves. It uses its own ports (Postgres 55432, engine 15555/15556, API 18000, web 15173, each overridable with `E2E_*_PORT`), so it doesn't touch a dev setup. Exit code 0 means every check passed.

## CI

`.github/workflows/ci.yml` runs on every pull request and every push to `main`: the engine (cmake + ctest), `strategy/`, `analytics/` and `data/` (pytest, from inside each folder), the dashboard API against a Postgres service container, the dashboard web tests and build, and `dashboard/e2e.py`.

## Endpoints

| Method | Path | Returns |
|--------|------|---------|
| GET | `/health` | `{"status": "ok", "db": "ok" \| "unavailable"}` |
| GET | `/positions?strategy_id=condor` | Latest `POSITION` snapshot: `v`, `ts`, `strategy_id`, `positions`, `realized_pnl` |
| GET | `/orders?strategy_id=&state=&limit=100` | Latest state of each order, newest first. Prices as decimals |
| GET | `/fills?strategy_id=&order_id=&limit=100` | Each fill: order units filled and the net price per unit, newest first |
| GET | `/events?type=&order_id=&limit=100` | The event log, newest first. `type` is one of the engine event types (interface.md section 2) |
| GET | `/pnl?strategy_id=condor` | Realized P&L, its history (oldest first) and each closed condor (newest first) |
| POST | `/kill` | Body `{"reason": "manual"}` (optional). Sends `KILL` (interface.md section 3.4) and logs it. 503 if no engine is listening on the command socket, in which case nothing was sent |

## How messages are stored

- **`EXECUTION.<strategy_id>`** upserts one `orders` row by `order_id`. A message older than the stored `updated_ts` is ignored, so out-of-order delivery can't move an order backwards.
  - When `filled_qty` goes up, a `fills` row records the units filled and their net price (worked out from the running `avg_price`). The engine reports fills in order terms, not per leg, so that is what the dashboard can record exactly.
  - Every message also goes to `events`, under the engine event that caused it: `ACKED` is `ORDER_ACK`, `PARTIAL`/`FILLED` is `FILL`, `REJECTED` is `ORDER_REJECT`, `CANCELLED` is `CANCEL_ACK`, and the rest come from commands (`COMMAND`).
- **`POSITION.<strategy_id>`** is a full snapshot: the strategy's `positions` rows are replaced in one transaction and `realized_pnl` goes to `strategy_pnl`. Stale snapshots are ignored.
  - Each snapshot adds a point to `strategy_pnl_history` (the P&L curve).
  - When `realized_pnl` moves, the positions that shrank are what closed, so a `closed_trades` row records them with the change in P&L. The engine publishes `POSITION` after every fill, so each row is one closing order, which for the condor strategy is one condor.
- `POST /kill` logs each `KILL` it sends as a `COMMAND` event.
- Prices are converted to integer $0.0001 units on the way in and back to decimals on the way out.
- A malformed message is logged and skipped; it never stops the subscriber.

## Next steps

- Store `qty`, `limit_price`, `price_type` and the legs (`order_legs`) once `EXECUTION` on `NEW` carries them (Yash's spec change)
