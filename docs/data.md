# Historical options data

What the backtester needs, what ThetaData actually gives us on the free tier, and how raw files get into the strategy code.

## What the strategy needs

For every trading day in the backtest window, for SPY (later QQQ and XSP):

- every listed expiration and strike, calls and puts, **including contracts that have since expired**
- end-of-day **bid and ask**, not just last trade. Most strikes don't trade every day, so "last" is stale.
- enough to pick strikes by delta: either vendor Greeks or the inputs to compute them ourselves with `analytics/black_scholes.py`
- no large gaps, and ideally one stress period

## ThetaData: what we found

Account created, free tier, tested 2026-10-26.

**Access.** Their `thetadata` Python library (`pip install thetadata`, needs Python 3.12+) talks to their servers directly over gRPC. No Theta Terminal needed. Auth is an API key from the portal, read from a `.env` file at the repo root (gitignored).

**Free tier, what works.** `option_history_eod()` returns one row per contract per day with open/high/low/close, volume, and the closing NBBO bid/ask with sizes. Confirmed working for:

| window | rows (SPY, max 60 dte) | rows with bid = 0 |
|---|---|---|
| 2025-10-13 to 10-17 | 23,238 | 1,985 (8.5%) |
| 2024-10-13 to 10-17 | 18,166 | 2,517 (13.9%) |
| 2023-10-13 to 10-17 | 12,932 | 1,840 (14.2%) |

So the free tier goes back at least three years. Near the money it's clean: for Oct 2025, strikes 640 to 700 had 547 of 8,962 rows with no bid (6%), and those are almost all deep OTM or 0-dte contracts we wouldn't trade anyway.

**Free tier, what doesn't work.** Requesting 2020-03-16 to 03-20 fails with `PERMISSION_DENIED: Requesting options history requiring a VALUE subscription`. So March 2020 is paid-only. The docs page marks the endpoint "Free" but the server gates by date range.

This answers the open question in `docs/interface.md`: yes, ThetaData has expired contracts with closing bid/ask, so `CHAIN` events can be built from it in backtest mode.

**Greeks.** `option_history_greeks_eod()` exists but we haven't tested whether it's on the free tier. Current plan is to compute IV and Greeks ourselves from `mid` and the underlying close using Sumanth's `implied_vol()`, which keeps us on the free tier regardless.

**Upgrade option.** Value tier is $40/month, 6 years of history (covers March 2020), cancel anytime. If we decide the backtest needs a stress period, one month of Value during the backtest phase is the cheapest route. Decision deferred until the strategy is far enough along to need it.

## Open questions

- [ ] How far back exactly does free go? Binary search between 2020 and 2023.
- [ ] Is `option_history_greeks_eod()` free? Try it once.
- [ ] Rate limits: four 5-day pulls in a row worked with no throttling. Haven't tried a full year yet.
- [ ] Underlying price for computing Greeks: need SPY close per day, probably `stock_history_eod()`.

## Raw file format

`scripts/pull_chain.py START END [--symbol SPY] [--max-dte 60]` writes `data/raw/<symbol>_<start>_<end>.csv` (gitignored). Columns straight from the API:

```
symbol, expiration, strike, right, created, last_trade,
open, high, low, close, volume, count,
bid_size, bid_exchange, bid, bid_condition,
ask_size, ask_exchange, ask, ask_condition
```

- `strike` is in dollars
- `right` is `CALL` or `PUT`
- `created` is the timestamp the EOD report was built (17:15 ET), so its date is the quote date
- `bid = 0` means no bid on the close

`strategy/tests/data/spy_sample.csv` is 90 real rows from the Oct 2025 pull (two quote dates, two expirations, strikes 640 to 690 in steps of 5), plus two deep-OTM rows with `bid = 0` so the filtering gets tested.

## Loader

`strategy/loader.py`:

| raw | loaded | change |
|---|---|---|
| `created` | `quote_date` | date part only |
| `expiration` | `expiry` | parsed to datetime |
| `symbol` | `underlying` | rename, to match `docs/interface.md` |
| `right` | `right` | `CALL` / `PUT` → `C` / `P`, to match `docs/interface.md` |
| — | `mid` | `(bid + ask) / 2` |
| — | `spread` | `ask - bid` |
| — | `dte` | days from `quote_date` to `expiry` |

Rows with `bid = 0` or `bid > ask` are dropped. Exchange and condition columns are not kept. `chain_on(df, date, expiry)` filters to one day / one expiry.

Run the tests from the repo root:

```
python -m pytest strategy
```

## Replay file format (agreed with Yash 2026-11-08; Sumanth confirms when MockGateway parses it)

`scripts/chain_to_replay.py RAW.csv OUT.jsonl` turns a raw pull into one JSON object per line, one per `(quote_date, expiry)`, shaped like the `CHAIN` topic payload in `docs/interface.md`:

```json
{"v": 1, "ts": 1760385600000000000, "underlying": "SPY", "expiry": "2025-11-21",
 "spot": 661.42, "dte": 39, "iv_rank": 0.31,
 "options": [{"strike": 640.0, "right": "C", "bid": 23.83, "ask": 23.96,
              "iv": 0.1812, "delta": 0.7341, "gamma": 0.0112, "vega": 0.9173, "theta": -0.2201}, ...]}
```

- `ts` is 16:00 ET on the quote date, in nanoseconds, per interface.md.
- `spot` is backed out of put-call parity (`S = K + C - P` at the strike where call and put mids are closest), because the free tier doesn't return the underlying. Checked against SPY's actual close for Oct 2025: within about $1.
- `iv`, `delta`, `gamma`, `vega`, `theta` come from `analytics/black_scholes.py` with a flat 4% rate.
  **Units:** `iv` is a decimal (0.18 = 18%), `delta` and `gamma` are raw, `vega` is dollars per 1 vol point (`black_scholes.vega / 100`), `theta` is dollars per calendar day (`black_scholes.theta / 365`).
  Contracts whose mid is outside no-arbitrage bounds get `null` for all five instead of crashing, so every parser must accept `null` there.
- `iv_rank` is today's ~30-dte ATM IV ranked within the loaded history. With a one-week file it's close to meaningless; it needs a year of daily pulls to be real.
- `dte` is extra (not in interface.md) so the strategy doesn't have to recompute it.

The engine's `MockGateway` would read this file and emit one `CHAIN` event per line in `ts` order. Format is JSON lines, decided 2026-11-08: the engine needs a JSON parser for ZeroMQ anyway, so one parser covers both.

## Year-long replay fixture

`scripts/build_fixture.py 2025` pulls SPY week by week (cached under `data/raw/`), keeps monthly expirations 20 to 60 days out with strikes within 10% of spot, and writes `fixtures/SPY_2025.jsonl`. That filter is what keeps the file a few MB instead of hundreds; the strategy only ever looks at ~30-45 dte monthlies near the money.

`iv_rank` in that file is computed against the trailing 252 trading days only (never future days), and is `null` until there are 20 prior days of history, so the first month of any fixture has no rank and the strategy won't enter.

## Strategy client

`strategy/client.py` is the iron condor logic with no networking. `on_chain(event)` returns a list of `CREATE_ORDER` dicts (usually empty), `on_execution(msg)` updates position state. Entry: iv_rank >= 0.5, 25 to 45 dte, short strikes at ~16 delta, $2 wings. Exit: buy back at 50% of credit (profit target) or 2x credit (stop). Tests run from either the repo root or inside `strategy/` (`python -m pytest`); the year-long replay test skips until `fixtures/SPY_2025.jsonl` exists.
