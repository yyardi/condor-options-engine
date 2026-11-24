"""Iron condor strategy, written against the messages in interface.md.

This is the decision logic only. It takes CHAIN and EXECUTION messages in and
hands CREATE_ORDER messages back. Wiring it to ZeroMQ is in runner.py, so the
same code runs against a replay file in tests and against the engine live.

Rules:
  entry  - iv_rank >= min_iv_rank (and falling from yesterday, if enabled),
           min_dte <= dte <= max_dte, no position or pending order on that
           expiry already, fewer than max_positions open
           short put at ~short_delta, short call at ~short_delta, wings
           wing_width further out
  exit   - cost to close <= 50% of the credit received (profit target)
           cost to close >= 2x the credit received (stop)
           either short strike's |delta| >= max_short_delta (the market is
           heading for the strike; close before the stop gets gapped through)
           dte <= time_exit_dte, if set (don't sit through the gamma weeks)
           dte <= close_dte, whatever the price (don't ride into expiration)

Positions are tracked per expiry. With max_positions=1 (the default) this
behaves exactly like the single-position version.
"""


class CondorStrategy:

    def __init__(self, strategy_id="condor", underlying="SPY",
                 min_iv_rank=0.5, short_delta=0.16, wing_width=2.0,
                 min_dte=25, max_dte=45, close_dte=1, max_short_delta=0.30,
                 enter_on_falling_rank=False, max_positions=1, time_exit_dte=None,
                 call_delta=None, put_only=False, qty=1):
        self.strategy_id = strategy_id
        self.underlying = underlying
        self.min_iv_rank = min_iv_rank
        self.short_delta = short_delta
        self.wing_width = wing_width
        self.min_dte = min_dte
        self.max_dte = max_dte
        self.close_dte = close_dte
        self.max_short_delta = max_short_delta
        self.enter_on_falling_rank = enter_on_falling_rank
        self.max_positions = max_positions
        self.time_exit_dte = time_exit_dte
        self.call_delta = short_delta if call_delta is None else call_delta  # skew: calls can sit further out
        self.put_only = put_only  # bull put spread instead of a condor
        self.qty = qty

        self.positions = {}        # expiry -> position dict, once an entry is FILLED
        self.pending = {}          # client_order_id -> {"kind": "open"/"close", "order": ..., "expiry": ..., "reason": ...}
        self.closed = []           # finished trades, for the backtester
        self._order_count = 0
        self._rank_today = None    # (ts, iv_rank) of the current day
        self._rank_prev = None     # (ts, iv_rank) of the previous day seen

    # ---- compatibility with the single-position interface -------------------

    @property
    def position(self):
        """The one open position, or None. Only meaningful with max_positions=1."""
        if not self.positions:
            return None
        return next(iter(self.positions.values()))

    # ---- helpers -----------------------------------------------------------

    def _next_id(self):
        self._order_count += 1
        return f"{self.strategy_id}-{self._order_count:03d}"

    def _by_strike(self, options, right):
        return {o["strike"]: o for o in options if o["right"] == right and o["iv"] is not None}

    def _closest_delta(self, options, right, target):
        best = None
        for o in options:
            if o["right"] != right or o["delta"] is None:
                continue
            if best is None or abs(abs(o["delta"]) - target) < abs(abs(best["delta"]) - target):
                best = o
        return best

    def _mid(self, o):
        return (o["bid"] + o["ask"]) / 2.0

    def _leg(self, expiry, right, strike, side):
        return {
            "instrument": {"underlying": self.underlying, "expiry": expiry, "right": right, "strike": strike},
            "side": side,
            "ratio": 1,
        }

    def _order(self, ts, legs, limit_price, price_type):
        cid = self._next_id()
        return {
            "v": 1, "ts": ts, "strategy_id": self.strategy_id,
            "client_order_id": cid,
            "type": "LIMIT", "tif": "DAY",
            "qty": self.qty,
            "limit_price": round(limit_price, 2),
            "price_type": price_type,
            "legs": legs,
        }

    def _pending_for(self, expiry):
        return any(p["expiry"] == expiry for p in self.pending.values())

    def _note_rank(self, chain):
        """Remember today's and yesterday's iv_rank (all chains on a day share one)."""
        if chain["iv_rank"] is None:
            return
        if self._rank_today is None or chain["ts"] != self._rank_today[0]:
            self._rank_prev = self._rank_today
            self._rank_today = (chain["ts"], chain["iv_rank"])

    def _rank_is_falling(self):
        return (self._rank_prev is not None and self._rank_today is not None
                and self._rank_today[1] < self._rank_prev[1])

    # ---- entry -------------------------------------------------------------

    def pick_strikes(self, chain):
        """Return (short_put, long_put, short_call, long_call) option dicts, or None."""
        opts = chain["options"]
        sp = self._closest_delta(opts, "P", self.short_delta)
        if sp is None or sp["strike"] >= chain["spot"]:
            return None  # chain too thin to find a real OTM strike
        puts = self._by_strike(opts, "P")
        lp = puts.get(round(sp["strike"] - self.wing_width, 2))
        if lp is None:
            return None
        if self.put_only:
            return sp, lp, None, None
        sc = self._closest_delta(opts, "C", self.call_delta)
        if sc is None or sc["strike"] <= chain["spot"]:
            return None
        calls = self._by_strike(opts, "C")
        lc = calls.get(round(sc["strike"] + self.wing_width, 2))
        if lc is None:
            return None
        return sp, lp, sc, lc

    def _try_enter(self, chain):
        if len(self.positions) + sum(1 for p in self.pending.values() if p["kind"] == "open") >= self.max_positions:
            return None
        if chain["iv_rank"] is None or chain["iv_rank"] < self.min_iv_rank:
            return None
        if self.enter_on_falling_rank and not self._rank_is_falling():
            return None
        if not (self.min_dte <= chain["dte"] <= self.max_dte):
            return None
        picked = self.pick_strikes(chain)
        if picked is None:
            return None
        sp, lp, sc, lc = picked
        credit = self._mid(sp) - self._mid(lp)
        if sc is not None:
            credit += self._mid(sc) - self._mid(lc)
        if credit <= 0.05:
            return None
        exp = chain["expiry"]
        legs = [
            self._leg(exp, "P", sp["strike"], "SELL"),
            self._leg(exp, "P", lp["strike"], "BUY"),
        ]
        if sc is not None:
            legs += [
                self._leg(exp, "C", sc["strike"], "SELL"),
                self._leg(exp, "C", lc["strike"], "BUY"),
            ]
        order = self._order(chain["ts"], legs, credit, "CREDIT")
        self.pending[order["client_order_id"]] = {"kind": "open", "order": order, "expiry": exp, "reason": None}
        return order

    # ---- exit --------------------------------------------------------------

    def _leg_mid(self, table, strike, right, spot):
        """Mid for one leg. A leg missing from the chain is treated as worth 0 if
        it's out of the money (far OTM strikes drop out of replay files when the
        underlying moves a lot); a missing in-the-money leg can't be priced."""
        o = table.get(strike)
        if o is not None:
            return self._mid(o)
        otm = strike < spot if right == "P" else strike > spot
        return 0.0 if otm else None

    def cost_to_close(self, chain, pos=None):
        """What it costs (debit, per share) to buy back a condor at mids."""
        pos = pos or self.positions.get(chain["expiry"])
        if pos is None:
            return None
        spot = chain["spot"]
        puts = {o["strike"]: o for o in chain["options"] if o["right"] == "P"}
        calls = {o["strike"]: o for o in chain["options"] if o["right"] == "C"}
        legs = [
            self._leg_mid(puts, pos["short_put"], "P", spot),
            self._leg_mid(puts, pos["long_put"], "P", spot),
        ]
        if pos["short_call"] is not None:
            legs += [
                self._leg_mid(calls, pos["short_call"], "C", spot),
                self._leg_mid(calls, pos["long_call"], "C", spot),
            ]
        if any(m is None for m in legs):
            return None
        cost = legs[0] - legs[1]
        if len(legs) == 4:
            cost += legs[2] - legs[3]
        return cost

    def _short_delta_breached(self, chain, pos):
        for o in chain["options"]:
            if o["delta"] is None:
                continue
            if (o["right"] == "P" and o["strike"] == pos["short_put"]) or \
               (o["right"] == "C" and o["strike"] == pos["short_call"]):
                if abs(o["delta"]) >= self.max_short_delta:
                    return True
        return False

    def _try_exit(self, chain, pos):
        cost = self.cost_to_close(chain, pos)
        if cost is None:
            return None
        if cost <= 0.5 * pos["credit"]:
            reason = "profit_target"
        elif cost >= 2.0 * pos["credit"]:
            reason = "stop_loss"
        elif self._short_delta_breached(chain, pos):
            reason = "delta_breach"
        elif self.time_exit_dte is not None and chain["dte"] <= self.time_exit_dte:
            reason = "time_exit"
        elif chain["dte"] <= self.close_dte:
            reason = "expiry"
        else:
            return None
        exp = pos["expiry"]
        legs = [
            self._leg(exp, "P", pos["short_put"], "BUY"),
            self._leg(exp, "P", pos["long_put"], "SELL"),
        ]
        if pos["short_call"] is not None:
            legs += [
                self._leg(exp, "C", pos["short_call"], "BUY"),
                self._leg(exp, "C", pos["long_call"], "SELL"),
            ]
        order = self._order(chain["ts"], legs, max(cost, 0.01), "DEBIT")
        self.pending[order["client_order_id"]] = {"kind": "close", "order": order, "expiry": exp, "reason": reason}
        return order

    # ---- message handlers --------------------------------------------------

    def on_chain(self, chain):
        """Handle one CHAIN message. Returns a list of commands to send (0 or 1)."""
        if chain["underlying"] != self.underlying:
            return []
        self._note_rank(chain)
        exp = chain["expiry"]
        if self._pending_for(exp):
            return []
        if exp in self.positions:
            order = self._try_exit(chain, self.positions[exp])
        else:
            order = self._try_enter(chain)
        return [order] if order else []

    def on_execution(self, msg):
        """Handle one EXECUTION message for this strategy."""
        p = self.pending.get(msg["client_order_id"])
        if p is None:
            return
        state = msg["state"]
        if state in ("RISK_REJECTED", "REJECTED", "CANCELLED"):
            del self.pending[msg["client_order_id"]]
        elif state == "FILLED":
            o = p["order"]
            if p["kind"] == "open":
                legs = o["legs"]
                self.positions[p["expiry"]] = {
                    "expiry": p["expiry"],
                    "short_put": legs[0]["instrument"]["strike"],
                    "long_put": legs[1]["instrument"]["strike"],
                    "short_call": legs[2]["instrument"]["strike"] if len(legs) == 4 else None,
                    "long_call": legs[3]["instrument"]["strike"] if len(legs) == 4 else None,
                    "credit": msg["avg_price"],
                    "opened_ts": msg["ts"],
                }
            else:
                pos = self.positions.pop(p["expiry"])
                self.closed.append({
                    **pos,
                    "debit": msg["avg_price"],
                    "pnl": (pos["credit"] - msg["avg_price"]) * 100 * self.qty,
                    "closed_ts": msg["ts"],
                    "reason": p["reason"],
                })
            del self.pending[msg["client_order_id"]]
        # SENT / ACKED / PARTIAL: keep waiting
