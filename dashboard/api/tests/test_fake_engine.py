"""The fake engine's session, received by the real subscriber over ZeroMQ, and a
KILL sent the same way POST /kill sends it."""

import threading
import time

import zmq

from fake_engine import FakeEngine
from main import send_command
from subscriber import run

SESSION_EXECUTIONS = 16  # E-42: 4, E-43: 1, E-44: 4, E-45: 4, E-46: 3 (see the fake_engine docstring)
SESSION_POSITIONS = 3  # one after each fill
SESSION_MESSAGES = SESSION_EXECUTIONS + SESSION_POSITIONS
KILL_MESSAGES = 2  # E-46: CANCEL_REQUESTED, CANCELLED


def test_session_and_kill_end_to_end(empty_db):
    ctx = zmq.Context()
    engine = FakeEngine("tcp://127.0.0.1:*", "tcp://127.0.0.1:*", ctx)
    pub_addr = engine.pub.getsockopt_string(zmq.LAST_ENDPOINT)
    cmd_addr = engine.pull.getsockopt_string(zmq.LAST_ENDPOINT)
    sub = threading.Thread(target=run, kwargs={"pub_addr": pub_addr, "ctx": ctx,
                                               "max_messages": SESSION_MESSAGES + KILL_MESSAGES})
    sub.start()
    time.sleep(0.5)  # let the SUB connect; PUB drops messages sent before that
    engine.play_session(pause=0)

    server = threading.Thread(target=engine.serve, kwargs={"until": time.monotonic() + 3})
    server.start()
    send_command(cmd_addr, "KILL", {"v": 1, "ts": time.time_ns(), "strategy_id": "dashboard", "reason": "test"})
    server.join()
    sub.join(timeout=5)
    engine.close()
    ctx.term()
    assert not sub.is_alive(), "subscriber did not get every message"

    states = dict(empty_db.execute("SELECT order_id, state FROM orders").fetchall())
    assert states == {"E-42": "FILLED", "E-43": "RISK_REJECTED", "E-44": "FILLED",
                      "E-45": "FILLED", "E-46": "CANCELLED"}
    assert engine.kill_switch

    # Dec 18 condor still open, Nov 6 condor closed for +$25.
    assert empty_db.execute("SELECT count(*), min(expiry)::text FROM positions").fetchone() == (4, "2026-12-18")
    assert empty_db.execute("SELECT realized_pnl, qty, entry_credit FROM closed_trades").fetchall() == [(250000, 1, 400000)]
    assert empty_db.execute("SELECT realized_pnl FROM strategy_pnl").fetchone()[0] == 250000
    assert [r[0] for r in empty_db.execute(
        "SELECT price FROM fills ORDER BY fill_id").fetchall()] == [4000, 1500, 5200]
    # Every EXECUTION is logged; POSITION snapshots are not engine queue events.
    assert empty_db.execute("SELECT count(*) FROM events").fetchone()[0] == SESSION_EXECUTIONS + KILL_MESSAGES
