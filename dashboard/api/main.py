"""Condor dashboard API.

Serves engine state to the web dashboard. For now /positions returns fake
data shaped like the positions table in docs/schema.sql, so the frontend
can be built before the engine writes to a real database.
"""

from typing import Literal

from fastapi import FastAPI
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel

app = FastAPI(title="Condor Dashboard API", version="0.1.0")

# The Vite dev server runs on a different port, so the browser needs CORS.
app.add_middleware(
    CORSMiddleware,
    allow_origins=["http://localhost:5173", "http://127.0.0.1:5173"],
    allow_methods=["GET"],
    allow_headers=["*"],
)


class Position(BaseModel):
    symbol: str
    strategy_id: str
    underlying: str
    option_type: Literal["C", "P"]
    strike_cents: int
    expiry: str
    quantity: int  # positive = long, negative = short
    avg_price_cents: int
    mark_cents: int | None
    realized_pnl_cents: int
    updated_ms: int


# One SPX iron condor: short 5800/6200 strangle, long 5750/6250 wings.
FAKE_POSITIONS: list[Position] = [
    Position(
        symbol="SPX   261120P05750000", strategy_id="ic-0001", underlying="SPX",
        option_type="P", strike_cents=575000, expiry="2026-11-20", quantity=1,
        avg_price_cents=410, mark_cents=355, realized_pnl_cents=0, updated_ms=1792540800000,
    ),
    Position(
        symbol="SPX   261120P05800000", strategy_id="ic-0001", underlying="SPX",
        option_type="P", strike_cents=580000, expiry="2026-11-20", quantity=-1,
        avg_price_cents=620, mark_cents=540, realized_pnl_cents=0, updated_ms=1792540800000,
    ),
    Position(
        symbol="SPX   261120C06200000", strategy_id="ic-0001", underlying="SPX",
        option_type="C", strike_cents=620000, expiry="2026-11-20", quantity=-1,
        avg_price_cents=580, mark_cents=495, realized_pnl_cents=0, updated_ms=1792540800000,
    ),
    Position(
        symbol="SPX   261120C06250000", strategy_id="ic-0001", underlying="SPX",
        option_type="C", strike_cents=625000, expiry="2026-11-20", quantity=1,
        avg_price_cents=390, mark_cents=330, realized_pnl_cents=0, updated_ms=1792540800000,
    ),
]


@app.get("/health")
def health() -> dict[str, str]:
    return {"status": "ok"}


@app.get("/positions", response_model=list[Position])
def positions() -> list[Position]:
    return FAKE_POSITIONS
