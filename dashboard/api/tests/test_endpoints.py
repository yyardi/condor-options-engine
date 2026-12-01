"""/fills, /events, /pnl and POST /kill. Data goes in through the subscriber's
handle_message, the same path engine messages take, and comes out through the API."""

import json
import socket

import pytest
import zmq
from fastapi.testclient import TestClient

from main import app
from subscriber import handle_message

client = TestClient(app)
TS = 1761436800000000000


def execution(order_id="E-42", client_order_id="condor-001", **fields):
    return {"v": 1, "ts": TS, "client_order_id": client_order_id, "order_id": order_id,
            "filled_qty": 0, "avg_price": None, "reason": None, **fields}


def leg(right, strike, qty, avg):
    return {"instrument": {"underlying": "SPY", "expiry": "2026-11-06", "right": right, "strike": strike},
            "qty": qty, "avg_price": avg}


CONDOR = [leg("P", 628.0, 1, 0.80), leg("P", 630.0, -1, 1.10), leg("C", 670.0, -1, 0.65), leg("C", 672.0, 1, 0.55)]


def run_session(conn):
    """Open the interface.md condor for 0.40, then buy it back for 0.15."""
    for i, state in enumerate(["NEW", "SENT", "ACKED"]):
        handle_message(conn, "EXECUTION.condor", execution(ts=TS + i, state=state))
    handle_message(conn, "EXECUTION.condor", execution(ts=TS + 3, state="FILLED", filled_qty=1, avg_price=0.40))
    handle_message(conn, "POSITION.condor", {"v": 1, "ts": TS + 3, "positions": CONDOR, "realized_pnl": 0.0})
    handle_message(conn, "EXECUTION.condor", execution("E-44", "condor-003", ts=TS + 10, state="FILLED",
                                                        filled_qty=1, avg_price=0.15))
    handle_message(conn, "POSITION.condor", {"v": 1, "ts": TS + 10, "positions": [], "realized_pnl": 25.0})
    handle_message(conn, "EXECUTION.other", execution("E-50", "other-001", ts=TS + 20, state="FILLED",
                                                       filled_qty=2, avg_price=0.25))


# ---------- /fills ----------

def test_fills_list_each_fill_with_its_order(empty_db):
    run_session(empty_db)
    data = client.get("/fills", params={"strategy_id": "condor"}).json()
    assert [(f["order_id"], f["client_order_id"], f["qty"], f["price"], f["filled_qty"]) for f in data] == [
        ("E-44", "condor-003", 1, 0.15, 1),
        ("E-42", "condor-001", 1, 0.40, 1),
    ]
    assert data[1]["ts"] == TS + 3


def test_fills_filter_by_order(empty_db):
    run_session(empty_db)
    assert [f["order_id"] for f in client.get("/fills", params={"order_id": "E-50"}).json()] == ["E-50"]
    assert len(client.get("/fills").json()) == 3


# ---------- /events ----------

def test_events_newest_first_with_topic_and_type(empty_db):
    run_session(empty_db)
    data = client.get("/events", params={"order_id": "E-42"}).json()
    assert [e["type"] for e in data] == ["FILL", "ORDER_ACK", "COMMAND", "COMMAND"]
    assert data[0]["payload"]["topic"] == "EXECUTION.condor"
    assert data[0]["payload"]["state"] == "FILLED"


def test_events_filter_by_type(empty_db):
    run_session(empty_db)
    fills = client.get("/events", params={"type": "FILL"}).json()
    assert {e["order_id"] for e in fills} == {"E-42", "E-44", "E-50"}
    assert client.get("/events", params={"type": "NOPE"}).status_code == 422


# ---------- /pnl ----------

def test_pnl_reports_curve_and_closed_condor(empty_db):
    run_session(empty_db)
    data = client.get("/pnl").json()
    assert data["strategy_id"] == "condor"
    assert data["realized_pnl"] == 25.0
    assert data["history"] == [{"ts": TS + 3, "realized_pnl": 0.0}, {"ts": TS + 10, "realized_pnl": 25.0}]
    [trade] = data["trades"]
    assert trade["underlying"] == "SPY"
    assert trade["expiry"] == "2026-11-06"
    assert trade["qty"] == 1
    assert trade["entry_credit"] == 40.0
    assert trade["exit_debit"] == 15.0
    assert trade["realized_pnl"] == 25.0
    assert trade["closed_ts"] == TS + 10
    assert {(l["right"], l["strike"], l["qty"]) for l in trade["legs"]} == {
        ("P", 628.0, 1), ("P", 630.0, -1), ("C", 670.0, -1), ("C", 672.0, 1)}


def test_pnl_for_unknown_strategy_is_empty(empty_db):
    assert client.get("/pnl", params={"strategy_id": "nobody"}).json() == {
        "strategy_id": "nobody", "realized_pnl": 0.0, "history": [], "trades": []}


# ---------- POST /kill ----------

@pytest.fixture
def engine_cmd_socket(monkeypatch):
    """A PULL socket standing in for the engine's command socket (interface.md section 3.1)."""
    ctx = zmq.Context()
    pull = ctx.socket(zmq.PULL)
    port = pull.bind_to_random_port("tcp://127.0.0.1")
    monkeypatch.setenv("ENGINE_CMD_ADDR", f"tcp://127.0.0.1:{port}")
    yield pull
    pull.close(linger=0)
    ctx.term()


def receive(pull):
    assert pull.poll(3000), "engine socket received nothing"
    topic, payload = pull.recv_multipart()
    return topic.decode(), json.loads(payload)


def test_kill_pushes_kill_to_the_engine(empty_db, engine_cmd_socket):
    response = client.post("/kill")
    assert response.status_code == 200
    topic, payload = receive(engine_cmd_socket)
    # interface.md section 3.4: topic frame is the command name.
    assert topic == "KILL"
    assert payload["v"] == 1
    assert payload["strategy_id"] == "dashboard"
    assert payload["reason"] == "manual"
    assert len(str(payload["ts"])) == 19
    assert response.json()["sent"] is True
    assert response.json()["message"] == payload


def test_kill_sends_the_given_reason_and_logs_a_command_event(empty_db, engine_cmd_socket):
    client.post("/kill", json={"reason": "drawdown limit"})
    assert receive(engine_cmd_socket)[1]["reason"] == "drawdown limit"
    [event] = client.get("/events", params={"type": "COMMAND"}).json()
    assert event["payload"]["topic"] == "KILL"
    assert event["payload"]["reason"] == "drawdown limit"
    assert event["order_id"] is None


def test_kill_rejects_an_empty_reason(empty_db, engine_cmd_socket):
    assert client.post("/kill", json={"reason": ""}).status_code == 422
    assert not engine_cmd_socket.poll(200)


def test_kill_reports_503_when_no_engine_is_listening(empty_db, monkeypatch):
    with socket.socket() as s:  # a free port nobody listens on
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    monkeypatch.setenv("ENGINE_CMD_ADDR", f"tcp://127.0.0.1:{port}")
    response = client.post("/kill")
    assert response.status_code == 503
    assert "not sent" in response.json()["detail"]
    assert client.get("/events").json() == []  # nothing logged for a KILL that never left


def test_cors_allows_post_from_the_dashboard(db):
    response = client.options("/kill", headers={
        "Origin": "http://localhost:5173", "Access-Control-Request-Method": "POST"})
    assert response.status_code == 200
    assert "POST" in response.headers["access-control-allow-methods"]
