# Condor Dashboard

Web dashboard for watching the engine. Four pieces, all following `interface.md`:

| Piece | What it does |
|-------|--------------|
| `docker-compose.yml` | Postgres 16 with [`docs/schema.sql`](../docs/schema.sql) applied on first start |
| `api/subscriber.py` | ZeroMQ `SUB` on the engine's PUB socket (`tcp://127.0.0.1:5555`); writes `EXECUTION.*` and `POSITION.*` messages to Postgres |
| `api/main.py` | FastAPI app serving `/health`, `/positions`, `/orders` from Postgres |
| `web/` | Vite + React dashboard: Overview (summary, payoff chart), Positions and Orders pages, refreshing every 2 seconds |

`api/fake_engine.py` publishes sample messages (one iron condor filled, one order risk-rejected) so the whole thing can be tried before the C++ engine publishes for real.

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
python fake_engine.py            # terminal 3 (optional): sample messages
```

Check http://localhost:8000/health, http://localhost:8000/positions and http://localhost:8000/orders. Interactive docs are at http://localhost:8000/docs.

| Variable | Default |
|----------|---------|
| `POSTGRES_PORT` | `5432` (used to build the default `DATABASE_URL`) |
| `DATABASE_URL` | `postgresql://condor:condor@localhost:$POSTGRES_PORT/condor` |
| `ENGINE_PUB_ADDR` | `tcp://127.0.0.1:5555` |

## 3. Web

```bash
cd dashboard/web
npm install
npm run dev
```

Open http://localhost:5173. Set `VITE_API_URL` if the API is not on `http://localhost:8000`.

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

Vitest + Testing Library, one test file per page plus the payoff math. The API is mocked, so no servers are needed.

## CI

`.github/workflows/ci.yml` runs on every pull request and every push to `main`: the engine (cmake + ctest), `strategy/`, `analytics/` and `data/` (pytest, from inside each folder), the dashboard API against a Postgres service container, and the dashboard web tests and build.

## Endpoints

| Method | Path | Returns |
|--------|------|---------|
| GET | `/health` | `{"status": "ok", "db": "ok" \| "unavailable"}` |
| GET | `/positions?strategy_id=condor` | Latest `POSITION` snapshot: `v`, `ts`, `strategy_id`, `positions`, `realized_pnl` |
| GET | `/orders?strategy_id=&state=&limit=100` | Latest state of each order, newest first. Prices as decimals |

## How messages are stored

- **`EXECUTION.<strategy_id>`** upserts one `orders` row by `order_id`. A message older than the stored `updated_ts` is ignored, so out-of-order delivery can't move an order backwards.
- **`POSITION.<strategy_id>`** is a full snapshot: the strategy's `positions` rows are replaced in one transaction and `realized_pnl` goes to `strategy_pnl`. Stale snapshots are ignored.
- Prices are converted to integer $0.0001 units on the way in and back to decimals on the way out.
- A malformed message is logged and skipped; it never stops the subscriber.

## Next steps

- `/fills` and `/events` endpoints once the engine writes those tables
- Kill switch button that sends `KILL` on the command socket (port 5556)
