-- Condor storage schema (PostgreSQL 16): orders, order_legs, fills, positions,
-- strategy_pnl, strategy_pnl_history, closed_trades, events.
-- Follows interface.md (Condor Interface Spec v1).
-- Applied automatically by dashboard/docker-compose.yml on first start.
--
-- Conventions (interface.md section 1):
--   * Every ts column is BIGINT nanoseconds since the Unix epoch, UTC.
--   * Every price column is a BIGINT in units of $0.0001, the same int64
--     representation the engine uses internally, so money math never uses floats.
--     (JSON messages use decimals; convert at the edge: 1.15 -> 11500.)
--   * qty is an integer number of contracts (1 contract = 100 shares).
--   * An option is identified by (underlying, expiry, right, strike).
--     A stock/ETF has only underlying; expiry, right and strike are NULL.

-- One row per order. A multi-leg order (e.g. an iron condor) is ONE order,
-- matching CREATE_ORDER, with its legs in order_legs.
-- The dashboard subscriber creates rows from EXECUTION messages, which carry
-- state/fill info but not the original order terms, so qty, limit_price and
-- price_type are nullable and filled in by whoever knows them (engine or strategy).
CREATE TABLE orders (
    order_id         TEXT    PRIMARY KEY,                 -- assigned by the engine, e.g. 'E-42'
    client_order_id  TEXT    NOT NULL,                    -- created by the strategy, e.g. 'condor-001'
    strategy_id      TEXT    NOT NULL,                    -- e.g. 'condor'
    broker_order_id  TEXT,                                -- set on ORDER_ACK
    type             TEXT    NOT NULL DEFAULT 'LIMIT' CHECK (type IN ('LIMIT')),   -- v1: LIMIT only
    tif              TEXT    NOT NULL DEFAULT 'DAY'   CHECK (tif IN ('DAY')),      -- v1: DAY only
    qty              INTEGER CHECK (qty > 0),
    limit_price      BIGINT  CHECK (limit_price >= 0 AND limit_price % 100 = 0),   -- multiple of $0.01
    price_type       TEXT    CHECK (price_type IN ('CREDIT', 'DEBIT')),
    state            TEXT    NOT NULL CHECK (state IN (
                         'NEW', 'RISK_REJECTED', 'SENT', 'REJECTED', 'ACKED',
                         'PARTIAL', 'FILLED', 'CANCEL_REQUESTED', 'CANCELLED')),
    filled_qty       INTEGER NOT NULL DEFAULT 0,
    avg_price        BIGINT,                              -- NULL until the first fill
    reason           TEXT,                                -- risk code (KILL_SWITCH, MAX_LOSS, ...) or broker reason
    created_ts       BIGINT  NOT NULL,
    updated_ts       BIGINT  NOT NULL,
    UNIQUE (strategy_id, client_order_id)                 -- enforces the DUPLICATE_ID rule
);

CREATE INDEX idx_orders_state ON orders (state);
CREATE INDEX idx_orders_updated ON orders (updated_ts DESC);

-- The legs of each order, in the order they appear in CREATE_ORDER.legs.
CREATE TABLE order_legs (
    order_id    TEXT    NOT NULL REFERENCES orders (order_id) ON DELETE CASCADE,
    leg_index   INTEGER NOT NULL,
    underlying  TEXT    NOT NULL,
    expiry      DATE,
    "right"     TEXT    CHECK ("right" IN ('C', 'P')),
    strike      BIGINT,                                   -- units of $0.0001 (670.0 -> 6700000)
    side        TEXT    NOT NULL CHECK (side IN ('BUY', 'SELL')),
    ratio       INTEGER NOT NULL DEFAULT 1 CHECK (ratio > 0),
    PRIMARY KEY (order_id, leg_index)
);

-- One row per fill of an order: every EXECUTION message that raises filled_qty.
-- The engine reports fills in order terms (Engine::handle(FillEvent) turns the
-- leg fills into units of the whole order at a net price), so that is what the
-- dashboard can record exactly: qty is order units filled, price is the net
-- price per unit (credit or debit per the order's price_type). The legs are in
-- order_legs; leg quantity is qty times the leg's ratio.
CREATE TABLE fills (
    fill_id     BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    order_id    TEXT    NOT NULL REFERENCES orders (order_id) ON DELETE CASCADE,
    qty         INTEGER NOT NULL CHECK (qty > 0),
    price       BIGINT  NOT NULL,                         -- net price per unit, $0.0001
    filled_qty  INTEGER NOT NULL,                         -- order's total filled_qty after this fill
    ts          BIGINT  NOT NULL,
    UNIQUE (order_id, filled_qty)                         -- the same fill can't be recorded twice
);

CREATE INDEX idx_fills_order ON fills (order_id);

-- Net holding per strategy per instrument: the rows of the latest
-- POSITION.<strategy_id> message. qty is signed: positive = long, negative = short.
CREATE TABLE positions (
    position_id   BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    strategy_id   TEXT    NOT NULL,
    underlying    TEXT    NOT NULL,
    expiry        DATE,
    "right"       TEXT    CHECK ("right" IN ('C', 'P')),
    strike        BIGINT,
    qty           INTEGER NOT NULL,
    avg_price     BIGINT  NOT NULL,
    updated_ts    BIGINT  NOT NULL,
    CHECK ((expiry IS NULL AND "right" IS NULL AND strike IS NULL)
        OR (expiry IS NOT NULL AND "right" IS NOT NULL AND strike IS NOT NULL)),
    UNIQUE NULLS NOT DISTINCT (strategy_id, underlying, expiry, "right", strike)
);

CREATE INDEX idx_positions_strategy ON positions (strategy_id);

-- POSITION.realized_pnl is one number per strategy, so it lives here
-- rather than on each position row.
CREATE TABLE strategy_pnl (
    strategy_id   TEXT    PRIMARY KEY,
    realized_pnl  BIGINT  NOT NULL DEFAULT 0,
    updated_ts    BIGINT  NOT NULL                        -- ts of the last POSITION message applied
);

-- realized_pnl after every POSITION message, for the cumulative P&L curve.
CREATE TABLE strategy_pnl_history (
    strategy_id   TEXT    NOT NULL,
    ts            BIGINT  NOT NULL,
    realized_pnl  BIGINT  NOT NULL,
    PRIMARY KEY (strategy_id, ts)
);

-- One row per position close: a POSITION message that moved realized_pnl.
-- The engine publishes POSITION after every fill, so each row is one closing
-- order (for the condor strategy, one condor). legs are the positions that
-- shrank, with the average price they were opened at.
CREATE TABLE closed_trades (
    trade_id      BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    strategy_id   TEXT    NOT NULL,
    underlying    TEXT,                                   -- NULL if the closed legs span underlyings
    expiry        DATE,                                   -- NULL if they span expiries
    legs          JSONB   NOT NULL,                       -- [{underlying, expiry, right, strike, qty, avg_price}]; qty as held (short < 0), prices as decimals
    qty           INTEGER NOT NULL,                       -- contracts closed (smallest leg)
    entry_credit  BIGINT  NOT NULL,                       -- premium collected (+) or paid (-) opening those legs, dollars in $0.0001
    realized_pnl  BIGINT  NOT NULL,                       -- change in realized_pnl, dollars in $0.0001
    closed_ts     BIGINT  NOT NULL
);

CREATE INDEX idx_closed_trades_strategy ON closed_trades (strategy_id, closed_ts DESC);

-- Append-only log of the engine queue (interface.md section 2), so a run can be
-- inspected or replayed. payload is the event as JSON.
-- The dashboard writes it from what it can see: each EXECUTION message under the
-- event that caused it (ACKED -> ORDER_ACK, PARTIAL/FILLED -> FILL,
-- REJECTED -> ORDER_REJECT, CANCELLED -> CANCEL_ACK, the rest -> COMMAND), and
-- each KILL it sends as a COMMAND. payload.topic holds the ZeroMQ topic.
CREATE TABLE events (
    event_id    BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,   -- preserves queue order
    ts          BIGINT  NOT NULL,
    type        TEXT    NOT NULL CHECK (type IN (
                    'TICK', 'CHAIN', 'ORDER_ACK', 'FILL', 'ORDER_REJECT',
                    'CANCEL_ACK', 'COMMAND', 'TIMER')),
    order_id    TEXT,                                     -- set for order-related events
    payload     JSONB   NOT NULL
);

CREATE INDEX idx_events_ts   ON events (ts);
CREATE INDEX idx_events_type ON events (type);
-- Condor storage schema (PostgreSQL 16): orders, order_legs, fills, positions,
-- strategy_pnl, events. Follows interface.md (Condor Interface Spec v1).
-- Applied automatically by dashboard/docker-compose.yml on first start.
--
-- Conventions (interface.md section 1):
--   * Every ts column is BIGINT nanoseconds since the Unix epoch, UTC.
--   * Every price column is a BIGINT in units of $0.0001, the same int64
--     representation the engine uses internally, so money math never uses floats.
--     (JSON messages use decimals; convert at the edge: 1.15 -> 11500.)
--   * qty is an integer number of contracts (1 contract = 100 shares).
--   * An option is identified by (underlying, expiry, right, strike).
--     A stock/ETF has only underlying; expiry, right and strike are NULL.

-- One row per order. A multi-leg order (e.g. an iron condor) is ONE order,
-- matching CREATE_ORDER, with its legs in order_legs.
-- The dashboard subscriber creates rows from EXECUTION messages, which carry
-- state/fill info but not the original order terms, so qty, limit_price and
-- price_type are nullable and filled in by whoever knows them (engine or strategy).
CREATE TABLE orders (
    order_id         TEXT    PRIMARY KEY,                 -- assigned by the engine, e.g. 'E-42'
    client_order_id  TEXT    NOT NULL,                    -- created by the strategy, e.g. 'condor-001'
    strategy_id      TEXT    NOT NULL,                    -- e.g. 'condor'
    broker_order_id  TEXT,                                -- set on ORDER_ACK
    type             TEXT    NOT NULL DEFAULT 'LIMIT' CHECK (type IN ('LIMIT')),   -- v1: LIMIT only
    tif              TEXT    NOT NULL DEFAULT 'DAY'   CHECK (tif IN ('DAY')),      -- v1: DAY only
    qty              INTEGER CHECK (qty > 0),
    limit_price      BIGINT  CHECK (limit_price >= 0 AND limit_price % 100 = 0),   -- multiple of $0.01
    price_type       TEXT    CHECK (price_type IN ('CREDIT', 'DEBIT')),
    state            TEXT    NOT NULL CHECK (state IN (
                         'NEW', 'RISK_REJECTED', 'SENT', 'REJECTED', 'ACKED',
                         'PARTIAL', 'FILLED', 'CANCEL_REQUESTED', 'CANCELLED')),
    filled_qty       INTEGER NOT NULL DEFAULT 0,
    avg_price        BIGINT,                              -- NULL until the first fill
    reason           TEXT,                                -- risk code (KILL_SWITCH, MAX_LOSS, ...) or broker reason
    created_ts       BIGINT  NOT NULL,
    updated_ts       BIGINT  NOT NULL,
    UNIQUE (strategy_id, client_order_id)                 -- enforces the DUPLICATE_ID rule
);

CREATE INDEX idx_orders_state ON orders (state);
CREATE INDEX idx_orders_updated ON orders (updated_ts DESC);

-- The legs of each order, in the order they appear in CREATE_ORDER.legs.
CREATE TABLE order_legs (
    order_id    TEXT    NOT NULL REFERENCES orders (order_id) ON DELETE CASCADE,
    leg_index   INTEGER NOT NULL,
    underlying  TEXT    NOT NULL,
    expiry      DATE,
    "right"     TEXT    CHECK ("right" IN ('C', 'P')),
    strike      BIGINT,                                   -- units of $0.0001 (670.0 -> 6700000)
    side        TEXT    NOT NULL CHECK (side IN ('BUY', 'SELL')),
    ratio       INTEGER NOT NULL DEFAULT 1 CHECK (ratio > 0),
    PRIMARY KEY (order_id, leg_index)
);

-- One row per leg fill reported in a FILL event.
CREATE TABLE fills (
    fill_id     BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    order_id    TEXT    NOT NULL REFERENCES orders (order_id) ON DELETE CASCADE,
    underlying  TEXT    NOT NULL,
    expiry      DATE,
    "right"     TEXT    CHECK ("right" IN ('C', 'P')),
    strike      BIGINT,
    side        TEXT    NOT NULL CHECK (side IN ('BUY', 'SELL')),
    qty         INTEGER NOT NULL CHECK (qty > 0),
    price       BIGINT  NOT NULL,
    ts          BIGINT  NOT NULL
);

CREATE INDEX idx_fills_order ON fills (order_id);

-- Net holding per strategy per instrument: the rows of the latest
-- POSITION.<strategy_id> message. qty is signed: positive = long, negative = short.
CREATE TABLE positions (
    position_id   BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    strategy_id   TEXT    NOT NULL,
    underlying    TEXT    NOT NULL,
    expiry        DATE,
    "right"       TEXT    CHECK ("right" IN ('C', 'P')),
    strike        BIGINT,
    qty           INTEGER NOT NULL,
    avg_price     BIGINT  NOT NULL,
    updated_ts    BIGINT  NOT NULL,
    CHECK ((expiry IS NULL AND "right" IS NULL AND strike IS NULL)
        OR (expiry IS NOT NULL AND "right" IS NOT NULL AND strike IS NOT NULL)),
    UNIQUE NULLS NOT DISTINCT (strategy_id, underlying, expiry, "right", strike)
);

CREATE INDEX idx_positions_strategy ON positions (strategy_id);

-- POSITION.realized_pnl is one number per strategy, so it lives here
-- rather than on each position row.
CREATE TABLE strategy_pnl (
    strategy_id   TEXT    PRIMARY KEY,
    realized_pnl  BIGINT  NOT NULL DEFAULT 0,
    updated_ts    BIGINT  NOT NULL                        -- ts of the last POSITION message applied
);

-- Append-only log of the engine queue (interface.md section 2), so a run can be
-- inspected or replayed. payload is the event as JSON.
CREATE TABLE events (
    event_id    BIGINT  GENERATED ALWAYS AS IDENTITY PRIMARY KEY,   -- preserves queue order
    ts          BIGINT  NOT NULL,
    type        TEXT    NOT NULL CHECK (type IN (
                    'TICK', 'CHAIN', 'ORDER_ACK', 'FILL', 'ORDER_REJECT',
                    'CANCEL_ACK', 'COMMAND', 'TIMER')),
    order_id    TEXT,                                     -- set for order-related events
    payload     JSONB   NOT NULL
);

CREATE INDEX idx_events_ts   ON events (ts);
CREATE INDEX idx_events_type ON events (type);
