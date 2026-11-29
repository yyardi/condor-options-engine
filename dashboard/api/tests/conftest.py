"""Test fixtures: a fresh condor_test database with docs/schema.sql applied,
truncated and re-seeded before every test.

Needs the Postgres from docker-compose.yml running. If it isn't reachable the
database tests are skipped with a message, unless REQUIRE_DB=1 is set (CI sets
it), in which case they fail so a broken database can't pass as a skip.

Override the server with TEST_DATABASE_URL (default
postgresql://condor:condor@localhost:$POSTGRES_PORT/condor_test, port 5432 if unset).
"""

import os
from pathlib import Path

import psycopg
import pytest

TEST_DB = "condor_test"
TEST_URL = os.environ.get(
    "TEST_DATABASE_URL",
    f"postgresql://condor:condor@localhost:{os.environ.get('POSTGRES_PORT', '5432')}/{TEST_DB}",
)
SCHEMA = Path(__file__).resolve().parents[3] / "docs" / "schema.sql"

# Every test's DATABASE_URL points at the test database, never the real one.
os.environ["DATABASE_URL"] = TEST_URL

TABLES = "orders, order_legs, fills, positions, strategy_pnl, strategy_pnl_history, closed_trades, events"

# One strategy with a filled iron condor and a rejected order; a second strategy
# so tests can check filtering. Prices in $0.0001 units, ts in nanoseconds.
SEED_SQL = """
INSERT INTO orders (order_id, client_order_id, strategy_id, qty, limit_price, price_type,
                    state, filled_qty, avg_price, reason, created_ts, updated_ts) VALUES
  ('E-42', 'condor-001', 'condor', 1, 4000, 'CREDIT', 'FILLED', 1, 4000, NULL,
   1761436800000000000, 1761436805000000000),
  ('E-43', 'condor-002', 'condor', 1, 3500, 'CREDIT', 'RISK_REJECTED', 0, NULL, 'MAX_EXPOSURE',
   1761436900000000000, 1761436900000000000),
  ('E-50', 'other-001', 'other', 2, 2500, 'DEBIT', 'ACKED', 0, NULL, NULL,
   1761436700000000000, 1761436700000000000);

INSERT INTO positions (strategy_id, underlying, expiry, "right", strike, qty, avg_price, updated_ts) VALUES
  ('condor', 'SPY', '2026-11-06', 'P', 6280000,  1,  8000, 1761436805000000000),
  ('condor', 'SPY', '2026-11-06', 'P', 6300000, -1, 11000, 1761436805000000000),
  ('condor', 'SPY', '2026-11-06', 'C', 6700000, -1,  6500, 1761436805000000000),
  ('condor', 'SPY', '2026-11-06', 'C', 6720000,  1,  5500, 1761436805000000000);

INSERT INTO strategy_pnl (strategy_id, realized_pnl, updated_ts) VALUES
  ('condor', 125000, 1761436805000000000);
"""


def _server_url(url: str) -> str:
    """Same server, but the always-present 'postgres' maintenance database."""
    return url.rsplit("/", 1)[0] + "/postgres"


@pytest.fixture(scope="session")
def test_database() -> str:
    try:
        admin = psycopg.connect(_server_url(TEST_URL), autocommit=True, connect_timeout=3)
    except psycopg.OperationalError as e:
        message = f"Postgres not reachable at {_server_url(TEST_URL)} (start it with `docker compose up -d`): {e}"
        if os.environ.get("REQUIRE_DB") == "1":
            pytest.fail(message)
        pytest.skip(message)
    with admin:
        admin.execute(f"DROP DATABASE IF EXISTS {TEST_DB} WITH (FORCE)")
        admin.execute(f"CREATE DATABASE {TEST_DB}")
    with psycopg.connect(TEST_URL, autocommit=True) as conn:
        conn.execute(SCHEMA.read_text())
    return TEST_URL


@pytest.fixture
def db(test_database):
    """Empty every table and load the seed rows. Yields an open connection."""
    with psycopg.connect(test_database, autocommit=True) as conn:
        conn.execute(f"TRUNCATE {TABLES} RESTART IDENTITY CASCADE")
        conn.execute(SEED_SQL)
        yield conn


@pytest.fixture
def empty_db(test_database):
    with psycopg.connect(test_database, autocommit=True) as conn:
        conn.execute(f"TRUNCATE {TABLES} RESTART IDENTITY CASCADE")
        yield conn
