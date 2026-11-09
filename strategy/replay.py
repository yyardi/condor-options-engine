"""Convert a loaded chain into CHAIN events for backtest replay.

One CHAIN event per (quote_date, expiry), shaped like the CHAIN topic in
docs/interface.md, with iv and Greeks filled in from analytics/black_scholes.

Units (agreed 2026-11-08): iv is a decimal (0.18 = 18%), delta and gamma are
raw, vega is dollars per 1 vol point (black_scholes vega / 100), theta is
dollars per calendar day (black_scholes theta / 365). All five are null when
the mid is outside no-arbitrage bounds, so parsers must accept null.

ThetaData's free tier doesn't give us the underlying price, so spot is backed
out of put-call parity at the strike where the call and put are closest in
price:  S = K + C - P  (ignoring the small e^{-rT} discount on K).

iv_rank is the position of today's ~30-dte ATM IV inside the range of that IV
over the trailing year (up to 252 prior trading days). Only days before today
are used, so there is no lookahead. With less than 20 prior days it's left null.
"""

import json
import math

import pandas as pd

from analytics.black_scholes import implied_vol, delta, gamma, vega, theta


RATE = 0.04  # flat risk-free rate for now
IV_RANK_LOOKBACK = 252
IV_RANK_MIN_DAYS = 20


def spot_from_parity(exp_chain):
    """Estimate the underlying price from one expiry's calls and puts."""
    calls = exp_chain[exp_chain["right"] == "C"].set_index("strike")["mid"]
    puts = exp_chain[exp_chain["right"] == "P"].set_index("strike")["mid"]
    both = pd.concat([calls, puts], axis=1, keys=["c", "p"]).dropna()
    if both.empty:
        return None
    gap = (both["c"] - both["p"]).abs()
    k = gap.idxmin()
    return float(k + both.loc[k, "c"] - both.loc[k, "p"])


def add_greeks(exp_chain, spot):
    """Return a list of option dicts with iv/delta/gamma/vega/theta filled in."""
    out = []
    for _, row in exp_chain.iterrows():
        T = row["dte"] / 365.0
        kind = "call" if row["right"] == "C" else "put"
        rec = {
            "strike": float(row["strike"]),
            "right": row["right"],
            "bid": float(row["bid"]),
            "ask": float(row["ask"]),
            "iv": None, "delta": None, "gamma": None, "vega": None, "theta": None,
        }
        if T > 0:
            try:
                iv = implied_vol(row["mid"], spot, row["strike"], T, RATE, kind)
                rec["iv"] = round(iv, 6)
                rec["delta"] = round(delta(spot, row["strike"], T, RATE, iv, kind), 6)
                rec["gamma"] = round(gamma(spot, row["strike"], T, RATE, iv), 6)
                rec["vega"] = round(vega(spot, row["strike"], T, RATE, iv) / 100.0, 6)  # per 1 vol point
                rec["theta"] = round(theta(spot, row["strike"], T, RATE, iv, kind) / 365.0, 6)  # per calendar day
            except ValueError:
                pass  # mid outside no-arb bounds, leave Greeks empty
        out.append(rec)
    return out


def atm_iv(options, spot):
    """IV of the call closest to spot, or None."""
    calls = [o for o in options if o["right"] == "C" and o["iv"] is not None]
    if not calls:
        return None
    return min(calls, key=lambda o: abs(o["strike"] - spot))["iv"]


def build_events(chain):
    """Turn a loaded chain DataFrame into a list of CHAIN event dicts."""
    events = []
    for (qd, exp), grp in chain.groupby(["quote_date", "expiry"], sort=True):
        spot = spot_from_parity(grp)
        if spot is None:
            continue
        options = add_greeks(grp, spot)
        ts = int(pd.Timestamp(qd).tz_localize("America/New_York").replace(hour=16).timestamp() * 1e9)
        events.append({
            "v": 1,
            "ts": ts,
            "underlying": grp["underlying"].iloc[0],
            "expiry": exp.strftime("%Y-%m-%d"),
            "spot": round(spot, 4),
            "dte": int(grp["dte"].iloc[0]),
            "iv_rank": None,
            "options": options,
        })

    # iv_rank: today's ~30-dte ATM IV vs the trailing year of that IV (prior days only)
    daily = {}
    for ev in events:
        if 20 <= ev["dte"] <= 45:
            iv = atm_iv(ev["options"], ev["spot"])
            if iv is not None:
                daily.setdefault(ev["ts"], []).append(iv)
    days = sorted(daily)
    series = [sum(daily[d]) / len(daily[d]) for d in days]
    rank_by_day = {}
    for i, d in enumerate(days):
        window = series[max(0, i - IV_RANK_LOOKBACK):i]
        if len(window) >= IV_RANK_MIN_DAYS:
            lo, hi = min(window), max(window)
            if hi > lo:
                rank_by_day[d] = round((series[i] - lo) / (hi - lo), 4)
    for ev in events:
        ev["iv_rank"] = rank_by_day.get(ev["ts"])

    return events


def write_jsonl(events, path):
    with open(path, "w") as f:
        for ev in events:
            f.write(json.dumps(ev) + "\n")


def read_jsonl(path):
    """Read CHAIN events back from a JSON-lines file, in file order."""
    events = []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if line:
                events.append(json.loads(line))
    return events
