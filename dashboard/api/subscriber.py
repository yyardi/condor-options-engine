"""ZeroMQ subscriber: writes the engine's EXECUTION and POSITION messages to Postgres.

Connects a SUB socket to the engine's PUB socket (interface.md section 3.1) and
subscribes to the EXECUTION.* and POSITION.* topics (section 3.3).

What each message writes (docs/schema.sql has the tables):
    EXECUTION   orders (upsert), fills (when filled_qty goes up), events (always)
    POSITION    positions (full snapshot), strategy_pnl, strategy_pnl_history,
                closed_trades (when realized_pnl moved)
Everything one message writes happens in one transaction.

Run from dashboard/api:
    python subscriber.py
Environment:
    DATABASE_URL       default postgresql://condor:condor@localhost:$POSTGRES_PORT/condor
    ENGINE_PUB_ADDR    default tcp://127.0.0.1:5555
"""

import json
import logging
import os
from decimal import ROUND_HALF_UP, Decimal

import psycopg
import zmq
from psycopg.rows import tuple_row
from psycopg.types.json import Jsonb

from db import connect, int_to_price, price_to_int

log = logging.getLogger("subscriber")

DEFAULT_PUB_ADDR = "tcp://127.0.0.1:5555"
TOPICS = ("EXECUTION.", "POSITION.")
ORDER_STATES = {
    "NEW", "RISK_REJECTED", "SENT", "REJECTED", "ACKED",
    "PARTIAL", "FILLED", "CANCEL_REQUESTED", "CANCELLED",
}

# The engine queue event (interface.md section 2) behind each EXECUTION state.
# NEW, SENT and RISK_REJECTED come out of handling CREATE_ORDER, and
# CANCEL_REQUESTED out of CANCEL or KILL, so those are COMMAND.
EVENT_TYPE = {
    "NEW": "COMMAND",
    "SENT": "COMMAND",
    "RISK_REJECTED": "COMMAND",
    "CANCEL_REQUESTED": "COMMAND",
    "ACKED": "ORDER_ACK",
    "PARTIAL": "FILL",
    "FILLED": "FILL",
    "REJECTED": "ORDER_REJECT",
    "CANCELLED": "CANCEL_ACK",
}

CONTRACT_MULTIPLIER = 100  # one option contract is 100 shares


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
        return _apply_execution(conn, topic, strategy_id, payload)
    if kind == "POSITION":
        return _apply_position(conn, strategy_id, payload)
    raise BadMessage(f"unhandled topic: {topic!r}")


def log_event(conn: psycopg.Connection, event_type: str, ts: int, topic: str,
              payload: dict, order_id: str | None = None) -> None:
    """Append one row to the events table. payload keeps the message as received, plus its topic."""
    conn.execute(
        "INSERT INTO events (ts, type, order_id, payload) VALUES (%s, %s, %s, %s)",
        (ts, event_type, order_id, Jsonb({"topic": topic, **payload})),
    )


def fill_price(prev_filled: int, prev_avg: int | None, filled: int, avg: int) -> int:
    """Net price of the units filled since the last message, from the running average.

    avg_price is quantity-weighted over all fills (the engine's OrderBook), so the
    new units cost avg*filled - prev_avg*prev_filled. Exact for a first fill;
    later fills can be off by the engine's rounding of the average.
    """
    total = Decimal(avg) * filled - Decimal(prev_avg or 0) * prev_filled
    return int((total / (filled - prev_filled)).to_integral_value(ROUND_HALF_UP))


def _apply_execution(conn: psycopg.Connection, topic: str, strategy_id: str, msg: dict) -> str:
    for field in ("order_id", "client_order_id", "state"):
        if not msg.get(field):
            raise BadMessage(f"EXECUTION missing {field}")
    if msg["state"] not in ORDER_STATES:
        raise BadMessage(f"unknown order state: {msg['state']!r}")
    filled = msg.get("filled_qty") or 0
    if not isinstance(filled, int) or filled < 0:
        raise BadMessage("filled_qty must be a non-negative integer")
    avg = price_to_int(msg.get("avg_price"))

    with conn.transaction():
        prev = conn.cursor(row_factory=tuple_row).execute(
            "SELECT filled_qty, avg_price FROM orders WHERE order_id = %s FOR UPDATE",
            (msg["order_id"],),
        ).fetchone()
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
                "filled_qty": filled,
                "avg_price": avg,
                "reason": msg.get("reason"),
                "ts": msg["ts"],
            },
        ).fetchone()

        # The event log keeps every valid message, stale or not: it is what arrived.
        log_event(conn, EVENT_TYPE[msg["state"]], msg["ts"], topic, msg, msg["order_id"])

        prev_filled, prev_avg = prev if prev else (0, None)
        new_fill = row is not None and filled > prev_filled
        if new_fill and avg is None:
            log.warning("order %s filled_qty went up without an avg_price; fill not recorded", msg["order_id"])
        elif new_fill:
            conn.execute(
                """
                INSERT INTO fills (order_id, qty, price, filled_qty, ts)
                VALUES (%s, %s, %s, %s, %s)
                ON CONFLICT (order_id, filled_qty) DO NOTHING
                """,
                (msg["order_id"], filled - prev_filled, fill_price(prev_filled, prev_avg, filled, avg), filled, msg["ts"]),
            )
    return f"order {msg['order_id']} -> {msg['state']}" if row else f"order {msg['order_id']} stale, skipped"


def _key(underlying: str, expiry: str | None, right: str | None, strike: int | None) -> tuple:
    return (underlying, expiry, right, strike)


def closed_legs(before: dict[tuple, tuple[int, int]], after: dict[tuple, int]) -> list[dict]:
    """Positions that got smaller between two snapshots.

    before maps instrument key -> (qty, avg_price); after maps key -> qty.
    qty in the result is the closed amount, signed as it was held (short < 0).
    """
    legs = []
    for key, (old_qty, avg) in before.items():
        new_qty = after.get(key, 0)
        if old_qty == 0:
            continue
        if new_qty == 0 or (new_qty > 0) != (old_qty > 0):
            closed = old_qty  # fully closed (or flipped through zero)
        elif abs(new_qty) < abs(old_qty):
            closed = old_qty - new_qty
        else:
            continue
        underlying, expiry, right, strike = key
        legs.append({"underlying": underlying, "expiry": expiry, "right": right, "strike": strike,
                     "qty": closed, "avg_price": avg})
    return legs


def _record_closed_trade(conn: psycopg.Connection, strategy_id: str, legs: list[dict],
                         realized_change: int, ts: int) -> None:
    entry_credit = sum(
        -leg["qty"] * leg["avg_price"] * (CONTRACT_MULTIPLIER if leg["right"] else 1) for leg in legs
    )
    underlyings = {leg["underlying"] for leg in legs}
    expiries = {leg["expiry"] for leg in legs}
    conn.execute(
        """
        INSERT INTO closed_trades (strategy_id, underlying, expiry, legs, qty, entry_credit,
                                   realized_pnl, closed_ts)
        VALUES (%s, %s, %s, %s, %s, %s, %s, %s)
        """,
        (
            strategy_id,
            underlyings.pop() if len(underlyings) == 1 else None,
            expiries.pop() if len(expiries) == 1 else None,
            Jsonb([{**leg, "strike": int_to_price(leg["strike"]), "avg_price": int_to_price(leg["avg_price"])}
                   for leg in legs]),
            min((abs(leg["qty"]) for leg in legs), default=0),
            entry_credit,
            realized_change,
            ts,
        ),
    )


def _apply_position(conn: psycopg.Connection, strategy_id: str, msg: dict) -> str:
    positions = msg.get("positions")
    if not isinstance(positions, list):
        raise BadMessage("POSITION missing positions list")
    ts = msg["ts"]
    realized = price_to_int(msg.get("realized_pnl") or 0)

    rows = []
    for p in positions:
        inst = p.get("instrument") or {}
        if not inst.get("underlying"):
            raise BadMessage("position instrument missing underlying")
        rows.append((inst["underlying"], inst.get("expiry"), inst.get("right"),
                     price_to_int(inst.get("strike")), int(p["qty"]), price_to_int(p["avg_price"])))

    with conn.transaction():
        # Lock this strategy's pnl row so two writers can't interleave a snapshot.
        # tuple_row so this works whatever row factory the connection uses.
        cur = conn.cursor(row_factory=tuple_row)
        current = cur.execute(
            "SELECT updated_ts, realized_pnl FROM strategy_pnl WHERE strategy_id = %s FOR UPDATE",
            (strategy_id,),
        ).fetchone()
        if current and current[0] > ts:
            return f"positions for {strategy_id} stale, skipped"

        before = {
            _key(u, e.isoformat() if e else None, r, s): (q, a)
            for u, e, r, s, q, a in cur.execute(
                'SELECT underlying, expiry, "right", strike, qty, avg_price FROM positions WHERE strategy_id = %s',
                (strategy_id,),
            ).fetchall()
        }

        # A POSITION message is a full snapshot, so replace the strategy's rows.
        conn.execute("DELETE FROM positions WHERE strategy_id = %s", (strategy_id,))
        for underlying, expiry, right, strike, qty, avg_price in rows:
            conn.execute(
                """
                INSERT INTO positions (strategy_id, underlying, expiry, "right", strike,
                                       qty, avg_price, updated_ts)
                VALUES (%s, %s, %s, %s, %s, %s, %s, %s)
                """,
                (strategy_id, underlying, expiry, right, strike, qty, avg_price, ts),
            )
        conn.execute(
            """
            INSERT INTO strategy_pnl (strategy_id, realized_pnl, updated_ts)
            VALUES (%s, %s, %s)
            ON CONFLICT (strategy_id) DO UPDATE
                SET realized_pnl = EXCLUDED.realized_pnl, updated_ts = EXCLUDED.updated_ts
            """,
            (strategy_id, realized, ts),
        )
        conn.execute(
            """
            INSERT INTO strategy_pnl_history (strategy_id, ts, realized_pnl) VALUES (%s, %s, %s)
            ON CONFLICT (strategy_id, ts) DO UPDATE SET realized_pnl = EXCLUDED.realized_pnl
            """,
            (strategy_id, ts, realized),
        )

        # realized_pnl only moves when a fill closes something. Without an earlier
        # snapshot (subscriber started mid-run) there is nothing to compare to.
        if current and realized != current[1]:
            after = {_key(u, e, r, s): q for u, e, r, s, q, _ in rows}
            _record_closed_trade(conn, strategy_id, closed_legs(before, after), realized - current[1], ts)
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
