# Condor Dashboard

Web dashboard for watching the engine. Four pieces, all following `interface.md`:

| Piece | What it does |
|-------|--------------|
| `docker-compose.yml` | Postgres 16 with [`docs/schema.sql`](../docs/schema.sql) applied on first start |
| `api/subscriber.py` | ZeroMQ `SUB` on the engine's PUB socket (`tcp://127.0.0.1:5555`); writes `EXECUTION.*` and `POSITION.*` messages to Postgres |
| `api/main.py` | FastAPI app serving `/health`, `/positions`, `/orders` from Postgres |
| `web/` | Vite + React page with Positions and Orders tabs, refreshing every 2 seconds |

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
| `DATABASE_URL` | `postgresql://condor:condor@localhost:5432/condor` |
| `ENGINE_PUB_ADDR` | `tcp://127.0.0.1:5555` |

## 3. Web

```bash
cd dashboard/web
npm install
npm run dev
```

Open http://localhost:5173. Set `VITE_API_URL` if the API is not on `http://localhost:8000`.

## Tests

With Postgres running, from `dashboard/api`:

```bash
pytest
```

The tests create a separate `condor_test` database, apply `docs/schema.sql`, and re-seed it before every test, so they never touch the real data. Set `TEST_DATABASE_URL` to use another server. If Postgres isn't reachable the database tests are skipped with a message.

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
