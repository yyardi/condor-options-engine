"""Condor dashboard API.

Reads engine state from Postgres (written by subscriber.py) and serves it to the
web dashboard. /positions returns the same shape as the POSITION.<strategy_id>
message in interface.md section 3.3; /orders returns the latest state of each order.
POST /kill is the one write: it sends KILL to the engine's command socket.
"""

import json
import os
import time
from collections.abc import Iterator
from typing import Any, Literal

import psycopg
import zmq
from fastapi import Depends, FastAPI, HTTPException, Query
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

from db import connect, int_to_price
from subscriber import log_event

app = FastAPI(title="Condor Dashboard API", version="0.3.0")

DEFAULT_CMD_ADDR = "tcp://127.0.0.1:5556"
KILL_SEND_TIMEOUT_MS = 1500

# The Vite dev server runs on a different port, so the browser needs CORS.
# DASHBOARD_ORIGINS (comma separated) overrides the default if the web app runs elsewhere.
app.add_middleware(
    CORSMiddleware,
    allow_origins=os.environ.get("DASHBOARD_ORIGINS", "http://localhost:5173,http://127.0.0.1:5173").split(","),
    allow_methods=["GET", "POST"],
    allow_headers=["*"],
)

OrderState = Literal[
    "NEW", "RISK_REJECTED", "SENT", "REJECTED", "ACKED",
    "PARTIAL", "FILLED", "CANCEL_REQUESTED", "CANCELLED",
]


def get_conn() -> Iterator[psycopg.Connection]:
    try:
        conn = connect()
    except psycopg.OperationalError as e:
        raise HTTPException(status_code=503, detail=f"database unavailable: {e}") from e
    try:
        yield conn
    finally:
        conn.close()


class Instrument(BaseModel):
    """An option is underlying + expiry + right + strike. A stock is underlying only."""

    underlying: str
    expiry: str | None = None
    right: Literal["C", "P"] | None = None
    strike: float | None = None


class Position(BaseModel):
    instrument: Instrument
    qty: int  # contracts; positive = long, negative = short
    avg_price: float


class PositionMessage(BaseModel):
    v: int = 1
    ts: int  # nanoseconds since Unix epoch, UTC; 0 if nothing received yet
    strategy_id: str
    positions: list[Position]
    realized_pnl: float


class Order(BaseModel):
    order_id: str
    client_order_id: str
    strategy_id: str
    state: OrderState
    qty: int | None
    filled_qty: int
    limit_price: float | None
    price_type: Literal["CREDIT", "DEBIT"] | None
    avg_price: float | None
    reason: str | None
    created_ts: int
    updated_ts: int


@app.get("/health")
def health() -> dict[str, str]:
    try:
        with connect() as conn:
            conn.execute("SELECT 1")
        db = "ok"
    except psycopg.OperationalError:
        db = "unavailable"
    return {"status": "ok", "db": db}


@app.get("/positions", response_model=PositionMessage)
def positions(
    strategy_id: str = "condor",
    conn: psycopg.Connection = Depends(get_conn),
) -> PositionMessage:
    rows = conn.execute(
        """
        SELECT underlying, to_char(expiry, 'YYYY-MM-DD') AS expiry, "right", strike,
               qty, avg_price, updated_ts
        FROM positions
        WHERE strategy_id = %s
        ORDER BY underlying, expiry NULLS FIRST, "right", strike
        """,
        (strategy_id,),
    ).fetchall()
    pnl = conn.execute(
        "SELECT realized_pnl, updated_ts FROM strategy_pnl WHERE strategy_id = %s",
        (strategy_id,),
    ).fetchone()

    return PositionMessage(
        ts=pnl["updated_ts"] if pnl else 0,
        strategy_id=strategy_id,
        positions=[
            Position(
                instrument=Instrument(
                    underlying=r["underlying"],
                    expiry=r["expiry"],
                    right=r["right"],
                    strike=int_to_price(r["strike"]),
                ),
                qty=r["qty"],
                avg_price=int_to_price(r["avg_price"]),
            )
            for r in rows
        ],
        realized_pnl=int_to_price(pnl["realized_pnl"]) if pnl else 0.0,
    )


@app.get("/orders", response_model=list[Order])
def orders(
    strategy_id: str | None = None,
    state: OrderState | None = None,
    limit: int = Query(100, ge=1, le=1000),
    conn: psycopg.Connection = Depends(get_conn),
) -> list[Order]:
    rows = conn.execute(
        """
        SELECT order_id, client_order_id, strategy_id, state, qty, filled_qty,
               limit_price, price_type, avg_price, reason, created_ts, updated_ts
        FROM orders
        WHERE (%(strategy_id)s::text IS NULL OR strategy_id = %(strategy_id)s)
          AND (%(state)s::text IS NULL OR state = %(state)s)
        ORDER BY updated_ts DESC, order_id
        LIMIT %(limit)s
        """,
        {"strategy_id": strategy_id, "state": state, "limit": limit},
    ).fetchall()
    return [
        Order(**{**r, "limit_price": int_to_price(r["limit_price"]), "avg_price": int_to_price(r["avg_price"])})
        for r in rows
    ]


# ---------- fills and events ----------


class Fill(BaseModel):
    fill_id: int
    order_id: str
    client_order_id: str
    strategy_id: str
    qty: int  # units of the order filled
    price: float  # net price per unit
    price_type: Literal["CREDIT", "DEBIT"] | None
    filled_qty: int  # order's total filled after this fill
    ts: int


@app.get("/fills", response_model=list[Fill])
def fills(
    strategy_id: str | None = None,
    order_id: str | None = None,
    limit: int = Query(100, ge=1, le=1000),
    conn: psycopg.Connection = Depends(get_conn),
) -> list[Fill]:
    rows = conn.execute(
        """
        SELECT f.fill_id, f.order_id, o.client_order_id, o.strategy_id, f.qty, f.price,
               o.price_type, f.filled_qty, f.ts
        FROM fills f JOIN orders o USING (order_id)
        WHERE (%(strategy_id)s::text IS NULL OR o.strategy_id = %(strategy_id)s)
          AND (%(order_id)s::text IS NULL OR f.order_id = %(order_id)s)
        ORDER BY f.ts DESC, f.fill_id DESC
        LIMIT %(limit)s
        """,
        {"strategy_id": strategy_id, "order_id": order_id, "limit": limit},
    ).fetchall()
    return [Fill(**{**r, "price": int_to_price(r["price"])}) for r in rows]


EventType = Literal["TICK", "CHAIN", "ORDER_ACK", "FILL", "ORDER_REJECT", "CANCEL_ACK", "COMMAND", "TIMER"]


class Event(BaseModel):
    event_id: int
    ts: int
    type: EventType
    order_id: str | None
    payload: dict[str, Any]


@app.get("/events", response_model=list[Event])
def events(
    type: EventType | None = None,
    order_id: str | None = None,
    limit: int = Query(100, ge=1, le=1000),
    conn: psycopg.Connection = Depends(get_conn),
) -> list[Event]:
    rows = conn.execute(
        """
        SELECT event_id, ts, type, order_id, payload FROM events
        WHERE (%(type)s::text IS NULL OR type = %(type)s)
          AND (%(order_id)s::text IS NULL OR order_id = %(order_id)s)
        ORDER BY event_id DESC
        LIMIT %(limit)s
        """,
        {"type": type, "order_id": order_id, "limit": limit},
    ).fetchall()
    return [Event(**r) for r in rows]


# ---------- P&L ----------


class PnlPoint(BaseModel):
    ts: int
    realized_pnl: float


class ClosedLeg(BaseModel):
    underlying: str
    expiry: str | None
    right: Literal["C", "P"] | None
    strike: float | None
    qty: int  # closed amount, signed as it was held (short < 0)
    avg_price: float  # price it was opened at


class ClosedTrade(BaseModel):
    trade_id: int
    underlying: str | None
    expiry: str | None
    legs: list[ClosedLeg]
    qty: int
    entry_credit: float  # collected (+) or paid (-) to open, dollars
    exit_debit: float  # paid (+) or collected (-) to close, dollars
    realized_pnl: float
    closed_ts: int


class PnlReport(BaseModel):
    strategy_id: str
    realized_pnl: float
    history: list[PnlPoint]  # oldest first
    trades: list[ClosedTrade]  # newest first


@app.get("/pnl", response_model=PnlReport)
def pnl(
    strategy_id: str = "condor",
    conn: psycopg.Connection = Depends(get_conn),
) -> PnlReport:
    history = conn.execute(
        "SELECT ts, realized_pnl FROM strategy_pnl_history WHERE strategy_id = %s ORDER BY ts",
        (strategy_id,),
    ).fetchall()
    trades = conn.execute(
        """
        SELECT trade_id, underlying, to_char(expiry, 'YYYY-MM-DD') AS expiry, legs, qty,
               entry_credit, realized_pnl, closed_ts
        FROM closed_trades WHERE strategy_id = %s
        ORDER BY closed_ts DESC, trade_id DESC
        """,
        (strategy_id,),
    ).fetchall()
    latest = conn.execute(
        "SELECT realized_pnl FROM strategy_pnl WHERE strategy_id = %s", (strategy_id,)
    ).fetchone()
    return PnlReport(
        strategy_id=strategy_id,
        realized_pnl=int_to_price(latest["realized_pnl"]) if latest else 0.0,
        history=[PnlPoint(ts=h["ts"], realized_pnl=int_to_price(h["realized_pnl"])) for h in history],
        trades=[
            ClosedTrade(
                **{k: t[k] for k in ("trade_id", "underlying", "expiry", "legs", "qty", "closed_ts")},
                entry_credit=int_to_price(t["entry_credit"]),
                exit_debit=int_to_price(t["entry_credit"] - t["realized_pnl"]),
                realized_pnl=int_to_price(t["realized_pnl"]),
            )
            for t in trades
        ],
    )


# ---------- kill switch ----------


class KillRequest(BaseModel):
    reason: str = Field("manual", min_length=1, max_length=200)


class KillResult(BaseModel):
    sent: bool
    ts: int
    address: str
    message: dict[str, Any]


def send_command(address: str, topic: str, payload: dict) -> None:
    """PUSH one two-frame command to the engine (interface.md section 3.1).

    IMMEDIATE makes the send wait for a connected engine instead of queueing the
    message inside this process, so "sent" means the engine's socket accepted it.
    Raises zmq.Again if nothing is listening within the timeout.
    """
    sock = zmq.Context.instance().socket(zmq.PUSH)
    try:
        sock.setsockopt(zmq.IMMEDIATE, 1)
        sock.setsockopt(zmq.SNDTIMEO, KILL_SEND_TIMEOUT_MS)
        sock.setsockopt(zmq.LINGER, KILL_SEND_TIMEOUT_MS)
        sock.connect(address)
        sock.send_multipart([topic.encode(), json.dumps(payload).encode()])
    finally:
        sock.close()


@app.post("/kill", response_model=KillResult)
def kill(
    body: KillRequest | None = None,
    conn: psycopg.Connection = Depends(get_conn),
) -> KillResult:
    """Send KILL: the engine cancels every open order and blocks new ones until restart."""
    address = os.environ.get("ENGINE_CMD_ADDR", DEFAULT_CMD_ADDR)
    ts = time.time_ns()
    message = {"v": 1, "ts": ts, "strategy_id": "dashboard", "reason": (body or KillRequest()).reason}
    try:
        send_command(address, "KILL", message)
    except zmq.Again as e:
        raise HTTPException(
            status_code=503, detail=f"engine not reachable on {address}; KILL was not sent"
        ) from e
    with conn.transaction():
        log_event(conn, "COMMAND", ts, "KILL", message)
    return KillResult(sent=True, ts=ts, address=address, message=message)
