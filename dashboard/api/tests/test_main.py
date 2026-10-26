from fastapi.testclient import TestClient

from main import app

client = TestClient(app)


def test_health_returns_ok():
    response = client.get("/health")
    assert response.status_code == 200
    assert response.json() == {"status": "ok"}


def test_positions_matches_position_message_format():
    # Shape of POSITION.<strategy_id> in interface.md section 3.3.
    response = client.get("/positions")
    assert response.status_code == 200
    data = response.json()
    assert data["v"] == 1
    assert isinstance(data["ts"], int)
    assert isinstance(data["realized_pnl"], float)
    assert len(data["positions"]) > 0
    for pos in data["positions"]:
        assert set(pos.keys()) == {"instrument", "qty", "avg_price"}
        assert isinstance(pos["qty"], int)
        inst = pos["instrument"]
        assert set(inst.keys()) == {"underlying", "expiry", "right", "strike"}
        assert inst["right"] in ("C", "P")


def test_timestamp_is_nanoseconds():
    ts = client.get("/positions").json()["ts"]
    # Nanoseconds since 1970 are 19 digits for any date between 2001 and 2286.
    assert len(str(ts)) == 19


def test_fake_positions_are_a_defined_risk_iron_condor():
    positions = client.get("/positions").json()["positions"]
    shorts = [p for p in positions if p["qty"] < 0]
    longs = [p for p in positions if p["qty"] > 0]
    assert len(shorts) == 2 and len(longs) == 2
    assert sum(p["qty"] for p in positions) == 0
    # UNDEFINED_RISK rule: every short must be covered by a long of the same right and expiry.
    for s in shorts:
        assert any(
            l["instrument"]["right"] == s["instrument"]["right"]
            and l["instrument"]["expiry"] == s["instrument"]["expiry"]
            for l in longs
        )


def test_cors_allows_vite_dev_server():
    response = client.get("/health", headers={"Origin": "http://localhost:5173"})
    assert response.headers.get("access-control-allow-origin") == "http://localhost:5173"
