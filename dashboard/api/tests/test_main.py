from fastapi.testclient import TestClient

from main import app

client = TestClient(app)


def test_health_reports_db_ok(db):
    response = client.get("/health")
    assert response.status_code == 200
    assert response.json() == {"status": "ok", "db": "ok"}


def test_cors_allows_vite_dev_server(db):
    response = client.get("/health", headers={"Origin": "http://localhost:5173"})
    assert response.headers.get("access-control-allow-origin") == "http://localhost:5173"


# ---------- /positions ----------

def test_positions_matches_position_message_format(db):
    # Shape of POSITION.<strategy_id> in interface.md section 3.3.
    data = client.get("/positions").json()
    assert data["v"] == 1
    assert data["strategy_id"] == "condor"
    assert len(str(data["ts"])) == 19  # nanoseconds
    assert len(data["positions"]) == 4
    for pos in data["positions"]:
        assert set(pos.keys()) == {"instrument", "qty", "avg_price"}
        assert set(pos["instrument"].keys()) == {"underlying", "expiry", "right", "strike"}


def test_positions_converts_stored_ints_back_to_decimals(db):
    data = client.get("/positions").json()
    short_put = next(p for p in data["positions"] if p["qty"] == -1 and p["instrument"]["right"] == "P")
    assert short_put["instrument"] == {"underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 630.0}
    assert short_put["avg_price"] == 1.10
    assert data["realized_pnl"] == 12.50


def test_seeded_positions_are_a_defined_risk_iron_condor(db):
    positions = client.get("/positions").json()["positions"]
    shorts = [p for p in positions if p["qty"] < 0]
    longs = [p for p in positions if p["qty"] > 0]
    assert len(shorts) == 2 and len(longs) == 2
    # UNDEFINED_RISK rule: every short must be covered by a long of the same right and expiry.
    for s in shorts:
        assert any(l["instrument"]["right"] == s["instrument"]["right"]
                   and l["instrument"]["expiry"] == s["instrument"]["expiry"] for l in longs)


def test_positions_for_unknown_strategy_is_empty(db):
    data = client.get("/positions", params={"strategy_id": "nobody"}).json()
    assert data == {"v": 1, "ts": 0, "strategy_id": "nobody", "positions": [], "realized_pnl": 0.0}


# ---------- /orders ----------

def test_orders_newest_first(db):
    data = client.get("/orders").json()
    assert [o["order_id"] for o in data] == ["E-43", "E-42", "E-50"]


def test_orders_converts_prices_and_keeps_reason(db):
    by_id = {o["order_id"]: o for o in client.get("/orders").json()}
    assert by_id["E-42"]["limit_price"] == 0.40
    assert by_id["E-42"]["avg_price"] == 0.40
    assert by_id["E-43"]["state"] == "RISK_REJECTED"
    assert by_id["E-43"]["reason"] == "MAX_EXPOSURE"
    assert by_id["E-43"]["avg_price"] is None


def test_orders_filter_by_strategy_and_state(db):
    assert [o["order_id"] for o in client.get("/orders", params={"strategy_id": "other"}).json()] == ["E-50"]
    assert [o["order_id"] for o in client.get("/orders", params={"state": "FILLED"}).json()] == ["E-42"]


def test_orders_rejects_unknown_state(db):
    assert client.get("/orders", params={"state": "DONE"}).status_code == 422


def test_orders_limit(db):
    assert len(client.get("/orders", params={"limit": 1}).json()) == 1
