"""ZeroMQ subscriber: writes the engine's EXECUTION and POSITION messages to Postgres.

Connects a SUB socket to the engine's PUB socket (interface.md section 3.1) and
subscribes to the EXECUTION.* and POSITION.* topics (section 3.3).

Run from dashboard/api:
    python subscriber.py
Environment:
    DATABASE_URL       default postgresql://condor:condor@localhost:$POSTGRES_PORT/condor
    ENGINE_PUB_ADDR    default tcp://127.0.0.1:5555
"""

import json
import logging
import os

import psycopg
import zmq
from psycopg.rows import tuple_row

from db import connect, price_to_int

log = logging.getLogger("subscriber")

DEFAULT_PUB_ADDR = "tcp://127.0.0.1:5555"
TOPICS = ("EXECUTION.", "POSITION.")
ORDER_STATES = {
    "NEW", "RISK_REJECTED", "SENT", "REJECTED", "ACKED",
    "PARTIAL", "FILLED", "CANCEL_REQUESTED", "CANCELLED",
}


class BadMessage(ValueError):
    """A message we can't apply. Logged and skipped so one bad message never stops the subscriber."""


def handle_message(conn: psycopg.Connection, topic: str, payload: dict) -> str:
    """Apply one message to the database. Returns what was done, for logging and tests."""
    kind, _, strategy_id = topic.partition(".")
    if not strategy_id:
        raise BadMessage(f"topic has no strategy_id: {topic!r}")
    if payload.get("v") != 1:
        raise BadMessage(f"unsupported message version: {payload.get('v')!r}")
    if not isinstance(payload.get("ts"), int):
        raise BadMessage("ts must be integer nanoseconds")

    if kind == "EXECUTION":
        return _apply_execution(conn, strategy_id, payload)
    if kind == "POSITION":
        return _apply_position(conn, strategy_id, payload)
    raise BadMessage(f"unhandled topic: {topic!r}")


def _apply_execution(conn: psycopg.Connection, strategy_id: str, msg: dict) -> str:
    for field in ("order_id", "client_order_id", "state"):
        if not msg.get(field):
            raise BadMessage(f"EXECUTION missing {field}")
    if msg["state"] not in ORDER_STATES:
        raise BadMessage(f"unknown order state: {msg['state']!r}")

    with conn.transaction():
        row = conn.execute(
            """
            INSERT INTO orders (order_id, client_order_id, strategy_id, state,
                                filled_qty, avg_price, reason, created_ts, updated_ts)
            VALUES (%(order_id)s, %(client_order_id)s, %(strategy_id)s, %(state)s,
                    %(filled_qty)s, %(avg_price)s, %(reason)s, %(ts)s, %(ts)s)
            ON CONFLICT (order_id) DO UPDATE SET
                state      = EXCLUDED.state,
                filled_qty = EXCLUDED.filled_qty,
                avg_price  = EXCLUDED.avg_price,
                reason     = EXCLUDED.reason,
                updated_ts = EXCLUDED.updated_ts
            -- Ignore a message older than what is already stored (out-of-order delivery).
            WHERE orders.updated_ts <= EXCLUDED.updated_ts
            RETURNING order_id
            """,
            {
                "order_id": msg["order_id"],
                "client_order_id": msg["client_order_id"],
                "strategy_id": strategy_id,
                "state": msg["state"],
                "filled_qty": msg.get("filled_qty") or 0,
                "avg_price": price_to_int(msg.get("avg_price")),
                "reason": msg.get("reason"),
                "ts": msg["ts"],
            },
        ).fetchone()
    return f"order {msg['order_id']} -> {msg['state']}" if row else f"order {msg['order_id']} stale, skipped"


def _apply_position(conn: psycopg.Connection, strategy_id: str, msg: dict) -> str:
    positions = msg.get("positions")
    if not isinstance(positions, list):
        raise BadMessage("POSITION missing positions list")
    ts = msg["ts"]

    with conn.transaction():
        # Lock this strategy's pnl row so two writers can't interleave a snapshot.
        # tuple_row so this works whatever row factory the connection uses.
        current = conn.cursor(row_factory=tuple_row).execute(
            "SELECT updated_ts FROM strategy_pnl WHERE strategy_id = %s FOR UPDATE",
            (strategy_id,),
        ).fetchone()
        if current and current[0] > ts:
            return f"positions for {strategy_id} stale, skipped"

        # A POSITION message is a full snapshot, so replace the strategy's rows.
        conn.execute("DELETE FROM positions WHERE strategy_id = %s", (strategy_id,))
        for p in positions:
            inst = p.get("instrument") or {}
            if not inst.get("underlying"):
                raise BadMessage("position instrument missing underlying")
            conn.execute(
                """
                INSERT INTO positions (strategy_id, underlying, expiry, "right", strike,
                                       qty, avg_price, updated_ts)
                VALUES (%s, %s, %s, %s, %s, %s, %s, %s)
                """,
                (
                    strategy_id,
                    inst["underlying"],
                    inst.get("expiry"),
                    inst.get("right"),
                    price_to_int(inst.get("strike")),
                    int(p["qty"]),
                    price_to_int(p["avg_price"]),
                    ts,
                ),
            )
        conn.execute(
            """
            INSERT INTO strategy_pnl (strategy_id, realized_pnl, updated_ts)
            VALUES (%s, %s, %s)
            ON CONFLICT (strategy_id) DO UPDATE
                SET realized_pnl = EXCLUDED.realized_pnl, updated_ts = EXCLUDED.updated_ts
            """,
            (strategy_id, price_to_int(msg.get("realized_pnl") or 0), ts),
        )
    return f"positions for {strategy_id}: {len(positions)} rows"


def process(conn: psycopg.Connection, frames: list[bytes]) -> str | None:
    """Decode a two-frame message and apply it. Bad messages are logged, not raised."""
    try:
        if len(frames) != 2:
            raise BadMessage(f"expected 2 frames, got {len(frames)}")
        topic = frames[0].decode()
        payload = json.loads(frames[1])
        return handle_message(conn, topic, payload)
    except (BadMessage, ValueError, KeyError, TypeError, psycopg.DataError, psycopg.IntegrityError) as e:
        log.warning("skipping message: %s", e)
        return None


def run(pub_addr: str | None = None, max_messages: int | None = None,
        ctx: zmq.Context | None = None) -> None:
    """Receive forever (or max_messages, for tests) and write each message to Postgres."""
    ctx = ctx or zmq.Context.instance()
    sock = ctx.socket(zmq.SUB)
    sock.connect(pub_addr or os.environ.get("ENGINE_PUB_ADDR", DEFAULT_PUB_ADDR))
    for t in TOPICS:
        sock.setsockopt_string(zmq.SUBSCRIBE, t)

    conn = connect()
    log.info("subscribed to %s", ", ".join(TOPICS))
    seen = 0
    try:
        while max_messages is None or seen < max_messages:
            result = process(conn, sock.recv_multipart())
            if result:
                log.info(result)
            seen += 1
    finally:
        conn.close()
        sock.close(linger=0)


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    run()
