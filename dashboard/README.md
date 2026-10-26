# Condor Dashboard

Web dashboard for watching the engine. This folder will hold a FastAPI backend (`api/`) and a Vite + React frontend (`web/`). The API is up first; the frontend is next.

Right now `/positions` serves fake data in the same format as the `POSITION.<strategy_id>` message in `interface.md` (section 3.3), so the frontend can be built before the engine is publishing. The storage tables are in [`docs/schema.sql`](../docs/schema.sql) and follow the same spec.

## Requirements

- Python 3.10+

## API (FastAPI)

```bash
cd dashboard/api
python3 -m venv .venv
source .venv/bin/activate        # Windows: .venv\Scripts\activate
pip install -r requirements.txt
uvicorn main:app --reload --port 8000
```

Check it at http://localhost:8000/health and http://localhost:8000/positions. Interactive docs are at http://localhost:8000/docs.

### Tests

From `dashboard/api` with the virtual environment active:

```bash
pytest
```

## Endpoints

| Method | Path         | Returns                               |
|--------|--------------|---------------------------------------|
| GET    | `/health`    | `{"status": "ok"}`                    |
| GET    | `/positions` | `POSITION` message: `v`, `ts`, `strategy_id`, `positions`, `realized_pnl` (fake data for now) |

## Next steps

- `web/`: Vite + React page with a positions table filled from `/positions`
- Subscribe to `POSITION.*` on the engine's ZeroMQ PUB socket (`tcp://127.0.0.1:5555`) instead of returning `FAKE_POSITIONS`
- Add `/orders`, `/fills`, and `/events` endpoints matching the rest of the schema
