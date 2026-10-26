"""Condor dashboard API.

Serves engine state to the web dashboard. /positions returns the same shape as
the POSITION.<strategy_id> message in interface.md section 3.3. For now the data
is fake, so the frontend can be built before the engine is publishing.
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
    ts: int  # nanoseconds since Unix epoch, UTC
    strategy_id: str
    positions: list[Position]
    realized_pnl: float


def _leg(right: str, strike: float, qty: int, avg_price: float) -> Position:
    return Position(
        instrument=Instrument(underlying="SPY", expiry="2026-11-06", right=right, strike=strike),
        qty=qty,
        avg_price=avg_price,
    )


# The SPY iron condor from the CREATE_ORDER example in interface.md:
# short 630P / long 628P, short 670C / long 672C.
FAKE_POSITIONS = PositionMessage(
    ts=1761436800000000000,
    strategy_id="condor",
    positions=[
        _leg("P", 628.0, 1, 0.80),
        _leg("P", 630.0, -1, 1.10),
        _leg("C", 670.0, -1, 0.65),
        _leg("C", 672.0, 1, 0.55),
    ],
    realized_pnl=0.0,
)


@app.get("/health")
def health() -> dict[str, str]:
    return {"status": "ok"}


@app.get("/positions", response_model=PositionMessage)
def positions() -> PositionMessage:
    return FAKE_POSITIONS
