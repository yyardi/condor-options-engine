# Condor Interface Spec (v1)

This is the contract between the engine, strategies, gateways, and the dashboard. 

---

## 1. Conventions

| Thing | Rule |
|---|---|
| Timestamps | `ts` = integer nanoseconds since Unix epoch, UTC |
| Prices in JSON | decimal numbers, e.g. `1.15`. The engine converts to `int64` in units of $0.0001 internally so money math never uses floats |
| Quantities | integer number of contracts (1 contract = 100 shares) |
| IDs | `client_order_id` is a string the strategy creates, unique per strategy (e.g. `"condor-001"`). `order_id` is assigned by the engine. `strategy_id` identifies the strategy process |
| Unknown fields | receivers ignore fields they don't recognize, so adding a field is never a breaking change |

### Instruments

An option contract is always identified by these four fields:

```json
{ "underlying": "SPY", "expiry": "2026-11-06", "right": "C", "strike": 670.0 }
```

`right` is `"C"` or `"P"`. A stock/ETF is `{ "underlying": "SPY" }` with no other fields.

---

## 2. Engine Events (internal, C++)

Everything that happens inside the engine is one of these events on a single queue. Gateways and the command socket only ever push events onto the queue. They never call engine logic directly.

| Event | Produced by | Key fields |
|---|---|---|
| `TICK` | gateway | instrument, bid, ask, bid_size, ask_size, last, ts |
| `CHAIN` | gateway, enriched by analytics | underlying, expiry, list of {strike, right, bid, ask, iv, delta, gamma, vega, theta}, ts |
| `ORDER_ACK` | gateway | order_id, broker_order_id, ts |
| `FILL` | gateway | order_id, leg fills {instrument, side, qty, price}, ts |
| `ORDER_REJECT` | gateway | order_id, reason, ts |
| `CANCEL_ACK` | gateway | order_id, ts |
| `COMMAND` | ZeroMQ command socket | one of the commands in Section 3.3 |
| `TIMER` | engine clock | name (e.g. `"market_open"`, `"heartbeat"`), ts |

Why one queue: one thread processes events in order, so engine state never needs locks, and replaying the same events in a backtest gives the same result every time.

---

## 3. ZeroMQ Messaging

### 3.1 Sockets

| Direction | Engine socket | Strategy / dashboard socket | Address |
|---|---|---|---|
| Engine to everyone (market data, order updates) | `PUB` | `SUB` | `tcp://127.0.0.1:5555` |
| Strategies to engine (commands) | `PULL` | `PUSH` | `tcp://127.0.0.1:5556` |

Why PUSH/PULL for commands instead of PUB/SUB: a PUB socket silently drops messages if the subscriber isn't connected yet. Losing a market tick is fine. Losing an order command is not.

### 3.2 Message format

Every message is two ZeroMQ frames:

```
frame 1: topic string      e.g. "TICK.SPY"
frame 2: JSON payload       always includes "v": 1 and "ts"
```

Subscribers filter by topic prefix, so a strategy subscribing to `"EXECUTION.condor"` only receives its own order updates.

### 3.3 Topics the engine publishes (port 5555)

**`TICK.<underlying>`**
```json
{ "v": 1, "ts": 1761436800000000000,
  "instrument": { "underlying": "SPY" },
  "bid": 650.12, "ask": 650.14, "bid_size": 300, "ask_size": 200, "last": 650.13 }
```

**`CHAIN.<underlying>`**: one snapshot of an expiry, with analytics filled in
```json
{ "v": 1, "ts": 1761436800000000000,
  "underlying": "SPY", "expiry": "2026-11-06", "spot": 650.13,
  "iv_rank": 0.62,
  "options": [
    { "strike": 630.0, "right": "P", "bid": 1.08, "ask": 1.12,
      "iv": 0.171, "delta": -0.16, "gamma": 0.011, "vega": 0.21, "theta": -0.19 }
  ] }
```

**`EXECUTION.<strategy_id>`**: every order state change for that strategy
```json
{ "v": 1, "ts": 1761436800000000000,
  "client_order_id": "condor-001", "order_id": "E-42",
  "state": "FILLED",
  "filled_qty": 1, "avg_price": 0.40,
  "reason": null }
```
`state` is one of the order states in Section 4. `reason` is set when the state is `RISK_REJECTED` or `REJECTED`.

**`POSITION.<strategy_id>`**: published after every fill, used by the dashboard
```json
{ "v": 1, "ts": 1761436800000000000,
  "positions": [
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 630.0 },
      "qty": -1, "avg_price": 1.10 }
  ],
  "realized_pnl": 0.0 }
```

**`HEARTBEAT`**: every second, so clients can tell the engine is alive
```json
{ "v": 1, "ts": 1761436800000000000, "mode": "PAPER" }
```
`mode` is `"BACKTEST"` or `"PAPER"`.

### 3.4 Commands the engine accepts (port 5556)

Topic frame is the command name.

**`SUBSCRIBE`**
```json
{ "v": 1, "ts": 0, "strategy_id": "condor", "underlying": "SPY", "data": ["TICK", "CHAIN"] }
```

**`CREATE_ORDER`**: one message for a whole multi-leg order
```json
{ "v": 1, "ts": 0, "strategy_id": "condor",
  "client_order_id": "condor-001",
  "type": "LIMIT", "tif": "DAY",
  "qty": 1,
  "limit_price": 0.40,
  "price_type": "CREDIT",
  "legs": [
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 630.0 }, "side": "SELL", "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "P", "strike": 628.0 }, "side": "BUY",  "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "C", "strike": 670.0 }, "side": "SELL", "ratio": 1 },
    { "instrument": { "underlying": "SPY", "expiry": "2026-11-06", "right": "C", "strike": 672.0 }, "side": "BUY",  "ratio": 1 }
  ] }
```
v1 supports `LIMIT` orders only, `DAY` time in force only. `price_type` says whether `limit_price` is a net credit received or a net debit paid.

**`CANCEL`**
```json
{ "v": 1, "ts": 0, "strategy_id": "condor", "client_order_id": "condor-001" }
```

**`KILL`**: cancel every open order and block all new orders until restart
```json
{ "v": 1, "ts": 0, "strategy_id": "dashboard", "reason": "manual" }
```

---

## 4. Order State Machine

```
NEW ──risk fail──> RISK_REJECTED (terminal)
 │
 risk pass
 v
SENT ──broker reject──> REJECTED (terminal)
 │
 v
ACKED ──fill──> PARTIAL ──fill──> FILLED (terminal)
 │                │
 └──cancel────────┴──> CANCEL_REQUESTED ──> CANCELLED (terminal)
```

| From | Allowed to |
|---|---|
| NEW | RISK_REJECTED, SENT |
| SENT | ACKED, REJECTED |
| ACKED | PARTIAL, FILLED, CANCEL_REQUESTED |
| PARTIAL | PARTIAL, FILLED, CANCEL_REQUESTED |
| CANCEL_REQUESTED | CANCELLED, FILLED (a fill can arrive before the cancel lands) |

Any other transition is a bug. The engine logs it as an error and does not apply it. Every transition is published on `EXECUTION.<strategy_id>`.

---

## 5. Risk Checks

Run on every `CREATE_ORDER` before it reaches a gateway. The first failing check rejects the order with this `reason` code:

| Reason | Rule |
|---|---|
| `KILL_SWITCH` | kill switch is active |
| `MARKET_CLOSED` | outside 9:30 to 16:00 ET on a trading day (skipped in backtest replay, which uses its own clock) |
| `UNDEFINED_RISK` | legs don't form a defined-risk structure (every short option must be covered by a long of the same right and expiry) |
| `MAX_LOSS` | order's max possible loss is greater than `max_loss_pct` of account equity (default 5%) |
| `MAX_EXPOSURE` | total max loss across open positions on this underlying is greater than `max_underlying_pct` (default 20%) |
| `BAD_PRICE` | limit price is negative or not a multiple of $0.01 |
| `DUPLICATE_ID` | `client_order_id` already used by this strategy |

Limits come from the engine config file, not from strategies.

---

## 6. Gateway Interface (C++)

The engine only talks to brokers through this interface. `MockGateway` (replays history) and `IbkrGateway` (paper/live) both implement it, so the rest of the engine can't tell which one is running.

```cpp
struct GatewayListener {
    virtual void on_tick(const TickEvent&) = 0;
    virtual void on_chain(const ChainEvent&) = 0;
    virtual void on_order_ack(const OrderAckEvent&) = 0;
    virtual void on_fill(const FillEvent&) = 0;
    virtual void on_order_reject(const OrderRejectEvent&) = 0;
    virtual void on_cancel_ack(const CancelAckEvent&) = 0;
    virtual void on_disconnect(const std::string& reason) = 0;
    virtual ~GatewayListener() = default;
};

class Gateway {
public:
    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual void subscribe(const std::string& underlying) = 0;
    virtual void submit(const Order& order) = 0;
    virtual void cancel(const std::string& order_id) = 0;
    virtual void set_listener(GatewayListener* listener) = 0;
    virtual ~Gateway() = default;
};
```

Rules for implementers:
- Callbacks may run on the gateway's own thread. A callback must only convert the data into an event and push it onto the engine queue. No engine logic inside callbacks.
- `submit()` returns immediately. The result arrives later as `on_order_ack`, `on_fill`, or `on_order_reject`.
- After `on_disconnect`, the gateway tries to reconnect. The engine blocks new orders while disconnected.

---

## 7. Open Questions


- Does IBKR's paper account accept 4-leg combo orders through the API?
- Does ThetaData include expired contracts and bid/ask? This for `CHAIN` fields we can fill in backtesting.
- Do we need `MARKET` orders at all?
- JSON is fine for now. Revisit a binary format only if we measure that serialization is a bottleneck.