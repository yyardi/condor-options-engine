"""Publishes sample EXECUTION and POSITION messages, so the dashboard can be
tried end to end before the C++ engine publishes for real.

Walks one SPY iron condor (the CREATE_ORDER example in interface.md) through
NEW -> SENT -> ACKED -> FILLED, then publishes the resulting positions.

Run from dashboard/api (with subscriber.py already running):
    python fake_engine.py
"""

import json
import os
import time

import zmq

STRATEGY = "condor"


def now_ns() -> int:
    return time.time_ns()


def leg(right: str, strike: float, qty: int, avg_price: float) -> dict:
    return {
        "instrument": {"underlying": "SPY", "expiry": "2026-11-06", "right": right, "strike": strike},
        "qty": qty,
        "avg_price": avg_price,
    }


def messages():
    base = {"v": 1, "client_order_id": "condor-001", "order_id": "E-42", "reason": None}
    for state, filled, avg in [("NEW", 0, None), ("SENT", 0, None), ("ACKED", 0, None), ("FILLED", 1, 0.40)]:
        yield f"EXECUTION.{STRATEGY}", {**base, "ts": now_ns(), "state": state,
                                        "filled_qty": filled, "avg_price": avg}
    yield f"POSITION.{STRATEGY}", {
        "v": 1,
        "ts": now_ns(),
        "positions": [
            leg("P", 628.0, 1, 0.80),
            leg("P", 630.0, -1, 1.10),
            leg("C", 670.0, -1, 0.65),
            leg("C", 672.0, 1, 0.55),
        ],
        "realized_pnl": 0.0,
    }
    # A second order the risk checks reject, so the orders page shows a rejection.
    yield f"EXECUTION.{STRATEGY}", {"v": 1, "ts": now_ns(), "client_order_id": "condor-002",
                                    "order_id": "E-43", "state": "RISK_REJECTED",
                                    "filled_qty": 0, "avg_price": None, "reason": "MAX_EXPOSURE"}


def main() -> None:
    sock = zmq.Context.instance().socket(zmq.PUB)
    sock.bind(os.environ.get("ENGINE_PUB_ADDR", "tcp://127.0.0.1:5555"))
    time.sleep(1)  # give subscribers time to connect (PUB drops messages sent before that)
    for topic, payload in messages():
        sock.send_multipart([topic.encode(), json.dumps(payload).encode()])
        print("sent", topic, payload.get("state", ""))
        time.sleep(0.5)
    sock.close(linger=1000)


if __name__ == "__main__":
    main()
