-- Condor storage schema: orders, fills, positions, events.
-- Written in portable SQL (runs on SQLite and Postgres).
-- Prices are stored as integer cents and timestamps as UTC epoch milliseconds
-- so the C++ engine and the Python layer never disagree on rounding or time zones.

-- One row per order the engine sends to the broker (or the backtest simulator).
-- An iron condor entry is four orders that share a strategy_id.
CREATE TABLE orders (
    order_id        TEXT    PRIMARY KEY,               -- engine-generated id
    strategy_id     TEXT    NOT NULL,                  -- groups the legs of one condor
    symbol          TEXT    NOT NULL,                  -- OCC option symbol, e.g. SPX   261120P05800000
    underlying      TEXT    NOT NULL,                  -- e.g. SPX
    option_type     TEXT    NOT NULL CHECK (option_type IN ('C', 'P')),
    strike_cents    INTEGER NOT NULL,
    expiry          TEXT    NOT NULL,                  -- YYYY-MM-DD
    side            TEXT    NOT NULL CHECK (side IN ('BUY', 'SELL')),
    quantity        INTEGER NOT NULL CHECK (quantity > 0),
    order_type      TEXT    NOT NULL CHECK (order_type IN ('LIMIT', 'MARKET')),
    limit_cents     INTEGER,                           -- NULL for market orders
    status          TEXT    NOT NULL CHECK (status IN
                        ('NEW', 'ACKED', 'PARTIALLY_FILLED', 'FILLED', 'CANCELED', 'REJECTED')),
    mode            TEXT    NOT NULL CHECK (mode IN ('BACKTEST', 'PAPER', 'LIVE')),
    created_ms      INTEGER NOT NULL,
    updated_ms      INTEGER NOT NULL
);

CREATE INDEX idx_orders_strategy ON orders (strategy_id);
CREATE INDEX idx_orders_status   ON orders (status);

-- One row per execution report. An order can have several partial fills.
CREATE TABLE fills (
    fill_id         TEXT    PRIMARY KEY,
    order_id        TEXT    NOT NULL REFERENCES orders (order_id),
    quantity        INTEGER NOT NULL CHECK (quantity > 0),
    price_cents     INTEGER NOT NULL,
    fee_cents       INTEGER NOT NULL DEFAULT 0,        -- commissions and exchange fees
    filled_ms       INTEGER NOT NULL
);

CREATE INDEX idx_fills_order ON fills (order_id);

-- Current net holding per option contract. Rebuilt from fills, so it can
-- always be checked against the fills table.
-- quantity is signed: positive = long, negative = short.
CREATE TABLE positions (
    symbol              TEXT    PRIMARY KEY,
    strategy_id         TEXT    NOT NULL,
    underlying          TEXT    NOT NULL,
    option_type         TEXT    NOT NULL CHECK (option_type IN ('C', 'P')),
    strike_cents        INTEGER NOT NULL,
    expiry              TEXT    NOT NULL,
    quantity            INTEGER NOT NULL,
    avg_price_cents     INTEGER NOT NULL,
    mark_cents          INTEGER,                       -- last mark price, NULL until marked
    realized_pnl_cents  INTEGER NOT NULL DEFAULT 0,
    updated_ms          INTEGER NOT NULL
);

CREATE INDEX idx_positions_strategy ON positions (strategy_id);

-- Append-only log of everything the engine does: market data snapshots,
-- signals, risk check results, order state changes, errors.
-- The dashboard reads this as a timeline.
CREATE TABLE events (
    event_id        INTEGER PRIMARY KEY,               -- auto-increment
    ts_ms           INTEGER NOT NULL,
    source          TEXT    NOT NULL,                  -- 'engine', 'strategy', 'risk', 'broker'
    event_type      TEXT    NOT NULL,                  -- e.g. 'SIGNAL', 'RISK_REJECT', 'ORDER_UPDATE'
    severity        TEXT    NOT NULL DEFAULT 'INFO' CHECK (severity IN ('DEBUG', 'INFO', 'WARN', 'ERROR')),
    strategy_id     TEXT,
    order_id        TEXT    REFERENCES orders (order_id),
    payload         TEXT                               -- JSON blob with event details
);

CREATE INDEX idx_events_ts   ON events (ts_ms);
CREATE INDEX idx_events_type ON events (event_type);
