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


# ---------- events log ----------

@pytest.mark.parametrize("state,event_type", [
    ("NEW", "COMMAND"), ("SENT", "COMMAND"), ("RISK_REJECTED", "COMMAND"), ("CANCEL_REQUESTED", "COMMAND"),
    ("ACKED", "ORDER_ACK"), ("PARTIAL", "FILL"), ("FILLED", "FILL"),
    ("REJECTED", "ORDER_REJECT"), ("CANCELLED", "CANCEL_ACK"),
])
def test_every_execution_is_logged_as_its_engine_event(empty_db, state, event_type):
    filled = 1 if state in ("PARTIAL", "FILLED") else 0
    handle_message(empty_db, "EXECUTION.condor", execution(state=state, filled_qty=filled,
                                                            avg_price=0.40 if filled else None))
    row = empty_db.execute("SELECT type, order_id, ts, payload FROM events").fetchone()
    assert row[:3] == (event_type, "E-99", TS)
    assert row[3]["topic"] == "EXECUTION.condor"
    assert row[3]["state"] == state


def test_stale_execution_is_still_logged(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 10, state="ACKED"))
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS, state="SENT"))
    assert [r[0] for r in empty_db.execute("SELECT type FROM events ORDER BY event_id")] == ["ORDER_ACK", "COMMAND"]


def test_bad_execution_writes_nothing(empty_db):
    assert process(empty_db, [b"EXECUTION.condor", json.dumps(execution(state="DONE")).encode()]) is None
    assert empty_db.execute("SELECT count(*) FROM events").fetchone()[0] == 0
    assert empty_db.execute("SELECT count(*) FROM orders").fetchone()[0] == 0


# ---------- fills ----------

def fills(conn):
    return conn.execute("SELECT order_id, qty, price, filled_qty, ts FROM fills ORDER BY fill_id").fetchall()


def test_filled_order_records_one_fill_at_the_net_price(empty_db):
    for i, state in enumerate(["NEW", "SENT", "ACKED"]):
        handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + i, state=state))
    assert fills(empty_db) == []
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 3, state="FILLED", filled_qty=1, avg_price=0.40))
    assert fills(empty_db) == [("E-99", 1, 4000, 1, TS + 3)]


def test_partial_fills_recover_each_fills_price_from_the_average(empty_db):
    # 2 units at 0.40, then 1 more at 0.70: average 0.50 over 3.
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 1, state="PARTIAL", filled_qty=2, avg_price=0.40))
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 2, state="FILLED", filled_qty=3, avg_price=0.50))
    assert fills(empty_db) == [("E-99", 2, 4000, 2, TS + 1), ("E-99", 1, 7000, 3, TS + 2)]


def test_repeated_or_stale_messages_do_not_add_fills(empty_db):
    filled = execution(ts=TS + 5, state="FILLED", filled_qty=1, avg_price=0.40)
    handle_message(empty_db, "EXECUTION.condor", filled)
    handle_message(empty_db, "EXECUTION.condor", filled)                                  # same message again
    handle_message(empty_db, "EXECUTION.condor", execution(ts=TS + 1, state="ACKED"))     # older message
    assert len(fills(empty_db)) == 1


def test_fill_without_avg_price_is_skipped_but_order_updates(empty_db):
    handle_message(empty_db, "EXECUTION.condor", execution(state="PARTIAL", filled_qty=1, avg_price=None))
    assert fills(empty_db) == []
    assert empty_db.execute("SELECT filled_qty FROM orders").fetchone()[0] == 1


def test_negative_filled_qty_is_rejected(empty_db):
    with pytest.raises(BadMessage, match="filled_qty"):
        handle_message(empty_db, "EXECUTION.condor", execution(filled_qty=-1))


# ---------- P&L history and closed trades ----------

def leg(right, strike, qty, avg, expiry="2026-11-06"):
    return {"instrument": {"underlying": "SPY", "expiry": expiry, "right": right, "strike": strike},
            "qty": qty, "avg_price": avg}


CONDOR = [leg("P", 628.0, 1, 0.80), leg("P", 630.0, -1, 1.10), leg("C", 670.0, -1, 0.65), leg("C", 672.0, 1, 0.55)]


def test_every_snapshot_adds_a_point_to_the_pnl_curve(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=CONDOR, realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=[], realized_pnl=25.0))
    rows = empty_db.execute("SELECT ts, realized_pnl FROM strategy_pnl_history ORDER BY ts").fetchall()
    assert rows == [(TS, 0), (TS + 1, 250000)]


def test_closing_a_condor_records_one_trade_with_its_pnl(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=CONDOR, realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=[], realized_pnl=25.0))
    row = empty_db.execute(
        "SELECT strategy_id, underlying, to_char(expiry, 'YYYY-MM-DD'), qty, entry_credit, realized_pnl, closed_ts, legs"
        " FROM closed_trades"
    ).fetchone()
    assert row[:7] == ("condor", "SPY", "2026-11-06", 1, 400000, 250000, TS + 1)  # $40 credit in, $25 kept
    assert sorted((l["right"], l["strike"], l["qty"], l["avg_price"]) for l in row[7]) == [
        ("C", 670.0, -1, 0.65), ("C", 672.0, 1, 0.55), ("P", 628.0, 1, 0.8), ("P", 630.0, -1, 1.1)]


def test_opening_a_position_records_no_trade(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=[], realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=CONDOR, realized_pnl=0.0))
    assert empty_db.execute("SELECT count(*) FROM closed_trades").fetchone()[0] == 0


def test_closing_one_condor_leaves_the_other_out_of_the_trade(empty_db):
    december = [leg("P", 625.0, -1, 1.30, "2026-12-18"), leg("P", 623.0, 1, 1.05, "2026-12-18")]
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=CONDOR + december, realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=december, realized_pnl=-12.0))
    row = empty_db.execute("SELECT to_char(expiry, 'YYYY-MM-DD'), realized_pnl, jsonb_array_length(legs) FROM closed_trades").fetchone()
    assert row == ("2026-11-06", -120000, 4)


def test_partial_close_records_the_closed_quantity(empty_db):
    two = [{**l, "qty": l["qty"] * 2} for l in CONDOR]
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=two, realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 1, positions=CONDOR, realized_pnl=10.0))
    qty, credit = empty_db.execute("SELECT qty, entry_credit FROM closed_trades").fetchone()
    assert (qty, credit) == (1, 400000)


def test_first_snapshot_seen_records_no_trade(empty_db):
    # Subscriber started after the engine had already realized P&L: nothing to compare against.
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=CONDOR, realized_pnl=50.0))
    assert empty_db.execute("SELECT count(*) FROM closed_trades").fetchone()[0] == 0
    assert empty_db.execute("SELECT count(*) FROM strategy_pnl_history").fetchone()[0] == 1


def test_stale_snapshot_adds_nothing(empty_db):
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + 10, positions=CONDOR, realized_pnl=0.0))
    handle_message(empty_db, "POSITION.condor", position_msg(ts=TS, positions=[], realized_pnl=25.0))
    assert empty_db.execute("SELECT count(*) FROM closed_trades").fetchone()[0] == 0
    assert empty_db.execute("SELECT count(*) FROM strategy_pnl_history").fetchone()[0] == 1


def test_trades_sum_to_the_realized_pnl(empty_db):
    snapshots = [(CONDOR, 0.0), ([], 25.0), (CONDOR, 25.0), ([], -35.0)]
    for i, (positions, pnl) in enumerate(snapshots):
        handle_message(empty_db, "POSITION.condor", position_msg(ts=TS + i, positions=positions, realized_pnl=pnl))
    total = empty_db.execute("SELECT sum(realized_pnl) FROM closed_trades").fetchone()[0]
    assert total == price_to_int(-35.0)
