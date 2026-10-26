from fastapi.testclient import TestClient

from main import app

client = TestClient(app)


def test_health_returns_ok():
    response = client.get("/health")
    assert response.status_code == 200
    assert response.json() == {"status": "ok"}


def test_positions_returns_list_with_schema_fields():
    response = client.get("/positions")
    assert response.status_code == 200
    data = response.json()
    assert isinstance(data, list)
    assert len(data) > 0
    expected_fields = {
        "symbol", "strategy_id", "underlying", "option_type", "strike_cents",
        "expiry", "quantity", "avg_price_cents", "mark_cents",
        "realized_pnl_cents", "updated_ms",
    }
    for row in data:
        assert set(row.keys()) == expected_fields
        assert row["option_type"] in ("C", "P")


def test_fake_positions_form_a_balanced_iron_condor():
    data = client.get("/positions").json()
    # An iron condor is two short legs and two long legs, so quantities net to zero.
    assert sum(row["quantity"] for row in data) == 0
    assert sum(1 for row in data if row["quantity"] < 0) == 2
    assert sum(1 for row in data if row["quantity"] > 0) == 2


def test_cors_allows_vite_dev_server():
    response = client.get("/health", headers={"Origin": "http://localhost:5173"})
    assert response.headers.get("access-control-allow-origin") == "http://localhost:5173"
