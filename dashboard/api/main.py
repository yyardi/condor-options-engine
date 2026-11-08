"""Condor dashboard API.

Reads engine state from Postgres (written by subscriber.py) and serves it to the
web dashboard. /positions returns the same shape as the POSITION.<strategy_id>
message in interface.md section 3.3; /orders returns the latest state of each order.
"""

from collections.abc import Iterator
from typing import Literal

import psycopg
from fastapi import Depends, FastAPI, HTTPException, Query
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

from db import connect, int_to_price

app = FastAPI(title="Condor Dashboard API", version="0.2.0")

# The Vite dev server runs on a different port, so the browser needs CORS.
app.add_middleware(
    CORSMiddleware,
    allow_origins=["http://localhost:5173", "http://127.0.0.1:5173"],
    allow_methods=["GET"],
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
