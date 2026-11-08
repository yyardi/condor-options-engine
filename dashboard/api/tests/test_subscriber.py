import json
import threading
import time

import pytest
import zmq

from db import connect, int_to_price, price_to_int
from subscriber import BadMessage, handle_message, process, run

TS = 1761436800000000000


def execution(**overrides):
    msg = {"v": 1, "ts": TS, "client_order_id": "condor-009", "order_id": "E-99",
           "state": "NEW", "filled_qty": 0, "avg_price": None, "reason": None}
    return {**msg, **overrides}


def position_msg(ts=TS, positions=None, realized_pnl=0.0):
    if positions is None:
        positions = [{"instrument": {"underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 630.0},
                      "qty": -1, "avg_price": 1.10}]
    return {"v": 1, "ts": ts, "positions": positions, "realized_pnl": realized_pnl}


def test_price_conversion_round_trips_without_float_error():
    assert price_to_int(1.15) == 11500
    assert price_to_int(0.07) == 700  # naive int(0.07 * 10000) gives 699
    assert int_to_price(11500) == 1.15
    assert price_to_int(None) is None


# ---------- EXECUTION ----------

def test_execution_creates_then_updates_order(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution())
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 5, state="FILLED", filled_qty=1, avg_price=0.40))
    row = empty_db.execute(
        "SELECT strategy_id, state, filled_qty, avg_price, created_ts, updated_ts FROM orders WHERE order_id='E-99'"
    ).fetchone()
    assert row == ("condor", "FILLED", 1, 4000, TS, TS + 5)


def test_execution_older_than_stored_is_ignored(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 10, state="ACKED"))
    result = handle_message(empty_db, "EXECUTION.condor", execution(ts=TS, state="SENT"))
    assert "stale" in result
    state = empty_db.execute("SELECT state FROM orders WHERE order_id='E-99'").fetchone()[0]
    assert state == "ACKED"


def test_execution_keeps_reject_reason(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution(state="RISK_REJECTED", reason="BAD_PRICE"))
    assert empty_db.execute("SELECT reason FROM orders").fetchone()[0] == "BAD_PRICE"


@pytest.mark.parametrize("topic,msg,match", [
    ("EXECUTION", execution(), "strategy_id"),
    ("EXECUTION.condor", execution(v=2), "version"),
    ("EXECUTION.condor", execution(ts=1.5), "ts"),
    ("EXECUTION.condor", execution(state="DONE"), "state"),
    ("EXECUTION.condor", execution(order_id=None), "order_id"),
    ("HEARTBEAT.condor", {"v": 1, "ts": TS}, "topic"),
])
def test_bad_messages_raise(empty_db, topic, msg, match):
    with pytest.raises(BadMessage, match=match):
        handle_message(empty_db, topic, msg)


def test_duplicate_client_order_id_is_skipped_not_fatal(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution())
    # Same client_order_id under a different engine order_id violates DUPLICATE_ID.
    frames = [b"EXECUTION.condor", json.dumps(execution(order_id="E-100")).encode()]
    assert process(empty_db, frames) is None
    # Connection still usable afterwards.
    assert empty_db.execute("SELECT count(*) FROM orders").fetchone()[0] == 1


def test_process_skips_invalid_json(empty_db):
    assert process(empty_db, [b"EXECUTION.condor", b"not json"]) is None
    assert process(empty_db, [b"only one frame"]) is None


# ---------- POSITION ----------

def test_position_snapshot_replaces_previous_rows(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg())
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=[], realized_pnl=42.5))
    assert empty_db.execute("SELECT count(*) FROM positions").fetchone()[0] == 0
    assert empty_db.execute("SELECT realized_pnl FROM strategy_pnl").fetchone()[0] == 425000


def test_position_stores_ints(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg())
    row = empty_db.execute('SELECT strike, avg_price, qty, "right" FROM positions').fetchone()
    assert row == (6300000, 11000, -1, "P")


def test_stale_position_snapshot_is_ignored(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 10))
    result = handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=[]))
    assert "stale" in result
    assert empty_db.execute("SELECT count(*) FROM positions").fetchone()[0] == 1


def test_repeated_snapshots_on_the_subscribers_own_connection(empty_db):
    # The subscriber's connection uses dict rows; the second snapshot reads strategy_pnl back.
    with connect() as conn:
        handle_message(conn, "POSITION.condor", position_msg())
        result = handle_message(conn, "POSITION.condor", position_msg(ts=TS + 1, positions=[]))
    assert result == "positions for condor: 0 rows"
    assert empty_db.execute("SELECT count(*) FROM positions").fetchone()[0] == 0


def test_position_snapshots_are_per_strategy(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg())
    handle_message(empty_db, "POSITION.other", position_msg(positions=[]))
    assert empty_db.execute("SELECT count(*) FROM positions WHERE strategy_id='condor'").fetchone()[0] == 1


def test_bad_position_rolls_back_whole_snapshot(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg())
    bad = position_msg(ts=TS + 1, positions=[{"instrument": {}, "qty": 1, "avg_price": 1.0}])
    with pytest.raises(BadMessage):
        handle_message(empty_db, "POSITION.condor", bad)
    # The earlier snapshot is still there: the delete was rolled back with the failed insert.
    assert empty_db.execute("SELECT count(*) FROM positions").fetchone()[0] == 1


# ---------- end to end over ZeroMQ ----------

def test_subscriber_receives_over_zeromq(empty_db):
    ctx = zmq.Context()
    pub = ctx.socket(zmq.PUB)
    port = pub.bind_to_random_port("tcp://127.0.0.1")
    t = threading.Thread(target=run, kwargs={"pub_addr": f"tcp://127.0.0.1:{port}", "max_messages": 2, "ctx": ctx})
    t.start()
    time.sleep(0.5)  # let the SUB connect; PUB drops messages sent before that
    pub.send_multipart([b"TICK.SPY", b"{}"])  # not subscribed, must be filtered out
    pub.send_multipart([b"EXECUTION.condor", json.dumps(execution(state="FILLED", filled_qty=1)).encode()])
    pub.send_multipart([b"POSITION.condor", json.dumps(position_msg()).encode()])
    t.join(timeout=5)
    pub.close(linger=0)
    ctx.term()
    assert not t.is_alive()
    assert empty_db.execute("SELECT state FROM orders").fetchone()[0] == "FILLED"
    assert empty_db.execute("SELECT count(*) FROM positions").fetchone()[0] == 1
