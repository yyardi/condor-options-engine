"""Database helpers shared by the API and the ZeroMQ subscriber."""

import os
from decimal import Decimal

import psycopg
from psycopg.rows import dict_row

DEFAULT_PORT = "5432"

# Prices are stored as int64 in units of $0.0001 (interface.md section 1).
PRICE_SCALE = 10_000


def database_url() -> str:
    """DATABASE_URL if set, else the docker-compose database on POSTGRES_PORT (default 5432)."""
    port = os.environ.get("POSTGRES_PORT", DEFAULT_PORT)
    return os.environ.get("DATABASE_URL", f"postgresql://condor:condor@localhost:{port}/condor")


def connect(url: str | None = None) -> psycopg.Connection:
    # autocommit: reads never leave a transaction open; writes use explicit conn.transaction() blocks.
    return psycopg.connect(url or database_url(), row_factory=dict_row, autocommit=True)


def price_to_int(price: float | int | str | None) -> int | None:
    """1.15 -> 11500. Goes through Decimal(str(x)) so 0.07 does not become 699."""
    if price is None:
        return None
    return int((Decimal(str(price)) * PRICE_SCALE).to_integral_value())


def int_to_price(value: int | None) -> float | None:
    """11500 -> 1.15"""
    if value is None:
        return None
    return float(Decimal(value) / PRICE_SCALE)
