"""Iron condor strategy, written against the messages in interface.md.

This is the decision logic only. It takes CHAIN and EXECUTION messages in and
hands CREATE_ORDER messages back. Wiring it to ZeroMQ is a separate step, so
the same code runs against a replay file in tests and against the engine live.

Rules:
  entry  - no open or pending position, iv_rank >= min_iv_rank, 25 <= dte <= 45
           short put at ~16 delta, short call at ~16 delta, wings $2 further out
  exit   - cost to close <= 50% of the credit received (profit target)
           cost to close >= 2x the credit received (stop)
           either short strike's |delta| >= max_short_delta (the market is
           heading for the strike; close before the stop gets gapped through)
           dte <= close_dte, whatever the price (don't ride into expiration)
"""


class CondorStrategy:

    def __init__(self, strategy_id="condor", underlying="SPY",
                 min_iv_rank=0.5, short_delta=0.16, wing_width=2.0,
                 min_dte=25, max_dte=45, close_dte=1, max_short_delta=0.30, qty=1):
        self.strategy_id = strategy_id
        self.underlying = underlying
        self.min_iv_rank = min_iv_rank
        self.short_delta = short_delta
        self.wing_width = wing_width
        self.min_dte = min_dte
        self.max_dte = max_dte
        self.close_dte = close_dte
        self.max_short_delta = max_short_delta
        self.qty = qty

        self.position = None       # dict once an entry is FILLED
        self.pending = None        # client_order_id of an order we're waiting on
        self.pending_kind = None   # "open" or "close"
        self.pending_order = None  # the CREATE_ORDER we sent, kept until it fills
        self.closed = []           # finished trades, for the backtester
        self._order_count = 0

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

    # ---- entry -------------------------------------------------------------

    def pick_strikes(self, chain):
        """Return (short_put, long_put, short_call, long_call) option dicts, or None."""
        opts = chain["options"]
        sp = self._closest_delta(opts, "P", self.short_delta)
        sc = self._closest_delta(opts, "C", self.short_delta)
        if sp is None or sc is None:
            return None
        if sp["strike"] >= chain["spot"] or sc["strike"] <= chain["spot"]:
            return None  # chain too thin to find real OTM strikes
        puts = self._by_strike(opts, "P")
        calls = self._by_strike(opts, "C")
        lp = puts.get(round(sp["strike"] - self.wing_width, 2))
        lc = calls.get(round(sc["strike"] + self.wing_width, 2))
        if lp is None or lc is None:
            return None
        return sp, lp, sc, lc

    def _try_enter(self, chain):
        if chain["iv_rank"] is None or chain["iv_rank"] < self.min_iv_rank:
            return None
        if not (self.min_dte <= chain["dte"] <= self.max_dte):
            return None
        picked = self.pick_strikes(chain)
        if picked is None:
            return None
        sp, lp, sc, lc = picked
        credit = self._mid(sp) + self._mid(sc) - self._mid(lp) - self._mid(lc)
        if credit <= 0.05:
            return None
        exp = chain["expiry"]
        legs = [
            self._leg(exp, "P", sp["strike"], "SELL"),
            self._leg(exp, "P", lp["strike"], "BUY"),
            self._leg(exp, "C", sc["strike"], "SELL"),
            self._leg(exp, "C", lc["strike"], "BUY"),
        ]
        order = self._order(chain["ts"], legs, credit, "CREDIT")
        self.pending = order["client_order_id"]
        self.pending_kind = "open"
        self.pending_order = order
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

    def cost_to_close(self, chain):
        """What it costs (debit, per share) to buy back the open condor at mids."""
        pos = self.position
        spot = chain["spot"]
        puts = {o["strike"]: o for o in chain["options"] if o["right"] == "P"}
        calls = {o["strike"]: o for o in chain["options"] if o["right"] == "C"}
        legs = [
            self._leg_mid(puts, pos["short_put"], "P", spot),
            self._leg_mid(puts, pos["long_put"], "P", spot),
            self._leg_mid(calls, pos["short_call"], "C", spot),
            self._leg_mid(calls, pos["long_call"], "C", spot),
        ]
        if any(m is None for m in legs):
            return None
        sp, lp, sc, lc = legs
        return sp + sc - lp - lc

    def _short_delta_breached(self, chain):
        pos = self.position
        for o in chain["options"]:
            if o["delta"] is None:
                continue
            if (o["right"] == "P" and o["strike"] == pos["short_put"]) or \
               (o["right"] == "C" and o["strike"] == pos["short_call"]):
                if abs(o["delta"]) >= self.max_short_delta:
                    return True
        return False

    def _try_exit(self, chain):
        pos = self.position
        if chain["expiry"] != pos["expiry"]:
            return None
        cost = self.cost_to_close(chain)
        if cost is None:
            return None
        if cost <= 0.5 * pos["credit"]:
            reason = "profit_target"
        elif cost >= 2.0 * pos["credit"]:
            reason = "stop_loss"
        elif self._short_delta_breached(chain):
            reason = "delta_breach"
        elif chain["dte"] <= self.close_dte:
            reason = "expiry"
        else:
            return None
        exp = pos["expiry"]
        legs = [
            self._leg(exp, "P", pos["short_put"], "BUY"),
            self._leg(exp, "P", pos["long_put"], "SELL"),
            self._leg(exp, "C", pos["short_call"], "BUY"),
            self._leg(exp, "C", pos["long_call"], "SELL"),
        ]
        order = self._order(chain["ts"], legs, max(cost, 0.01), "DEBIT")
        self.pending = order["client_order_id"]
        self.pending_kind = "close"
        self.pending_order = order
        self._exit_reason = reason
        return order

    # ---- message handlers --------------------------------------------------

    def on_chain(self, chain):
        """Handle one CHAIN message. Returns a list of commands to send (0 or 1)."""
        if chain["underlying"] != self.underlying:
            return []
        if self.pending is not None:
            return []
        if self.position is None:
            order = self._try_enter(chain)
        else:
            order = self._try_exit(chain)
        return [order] if order else []

    def on_execution(self, msg):
        """Handle one EXECUTION message for this strategy."""
        if msg["client_order_id"] != self.pending:
            return
        state = msg["state"]
        if state in ("RISK_REJECTED", "REJECTED", "CANCELLED"):
            self._clear_pending()
        elif state == "FILLED":
            if self.pending_kind == "open":
                o = self.pending_order
                self.position = {
                    "expiry": o["legs"][0]["instrument"]["expiry"],
                    "short_put": o["legs"][0]["instrument"]["strike"],
                    "long_put": o["legs"][1]["instrument"]["strike"],
                    "short_call": o["legs"][2]["instrument"]["strike"],
                    "long_call": o["legs"][3]["instrument"]["strike"],
                    "credit": msg["avg_price"],
                    "opened_ts": msg["ts"],
                }
            else:
                self.closed.append({
                    **self.position,
                    "debit": msg["avg_price"],
                    "pnl": (self.position["credit"] - msg["avg_price"]) * 100 * self.qty,
                    "closed_ts": msg["ts"],
                    "reason": self._exit_reason,
                })
                self.position = None
            self._clear_pending()
        # SENT / ACKED / PARTIAL: keep waiting

    def _clear_pending(self):
        self.pending = None
        self.pending_kind = None
        self.pending_order = None
