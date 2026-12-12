"""Stress test a strategy preset on 19 years the option data does not cover.

We only have real option quotes for 2024 and 2025, both strong up years. This
builds weekly option chains for 2008 to 2026 from two public series, the SPY
weekly close and the VIX weekly close, and replays the strategy over them.

How a chain is built for one week:
  - implied vol for a strike = VIX x a ratio that depends on how far the strike
    is from the price. The ratio curve is fitted once, on the real 2024-25
    quotes, separately for puts and calls.
  - option price and delta = Black-Scholes at that vol.
  - quotes are mid +/- $0.01, like the real fixtures.
Each year is rescaled to start at 600 so $1 strikes, wing widths and per
contract costs mean the same thing in 2009 as in 2025. Every year starts flat.

What is real and what is assumed: the level of implied vol each week is real
(it is the VIX), and so is the path of the index. The shape of the skew is
assumed constant, and decisions are weekly, not daily.

Usage:
    python scripts/stress_test.py                       # standard, skewed_condor, put_spread
    python scripts/stress_test.py --presets put_spread --slippage 1.0
"""

import argparse
import calendar
import csv
import datetime
import math
import os
import random
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "scripts"))

from backtest_report import run, summarize  # noqa: E402
from strategy.client import PRESETS  # noqa: E402
from strategy.replay import read_jsonl  # noqa: E402

RATE = 0.04           # same flat rate the fixtures' greeks were computed with
START_PRICE = 600.0
HALF_SPREAD = 0.01


def norm_cdf(x):
    return 0.5 * (1.0 + math.erf(x / math.sqrt(2.0)))


def black_scholes(spot, strike, years, vol, right):
    """(price, delta) of a European option."""
    d1 = (math.log(spot / strike) + (RATE + vol * vol / 2) * years) / (vol * math.sqrt(years))
    d2 = d1 - vol * math.sqrt(years)
    if right == "C":
        return spot * norm_cdf(d1) - strike * math.exp(-RATE * years) * norm_cdf(d2), norm_cdf(d1)
    return strike * math.exp(-RATE * years) * norm_cdf(-d2) - spot * norm_cdf(-d1), norm_cdf(d1) - 1.0


def features(moneyness, log_vix, years):
    return [1.0, moneyness, moneyness * moneyness, log_vix, moneyness * log_vix, math.sqrt(years)]


def fit_skew():
    """Least-squares fit of iv / VIX on the real fixtures, one curve per right.
    moneyness is log(strike / spot) in units of VIX-implied standard deviations."""
    vix = {}
    with open(os.path.join(ROOT, "fixtures", "VIX_daily_2024_2025.csv")) as f:
        for row in csv.DictReader(f):
            vix[row["date"]] = float(row["vix_close"]) / 100
    rows = {"P": ([], []), "C": ([], [])}
    for year in (2024, 2025):
        for ev in read_jsonl(os.path.join(ROOT, "fixtures", f"SPY_{year}.jsonl")):
            date = datetime.datetime.fromtimestamp(ev["ts"] / 1e9, datetime.timezone.utc).strftime("%Y-%m-%d")
            if date not in vix or not 15 <= ev["dte"] <= 60:
                continue
            v, years = vix[date], ev["dte"] / 365
            for o in ev["options"]:
                if o["iv"] is None or o["delta"] is None or not 0.03 < abs(o["delta"]) < 0.55:
                    continue
                m = math.log(o["strike"] / ev["spot"]) / (v * math.sqrt(years))
                rows[o["right"]][0].append(features(m, math.log(v / 0.18), years))
                rows[o["right"]][1].append(o["iv"] / v)
    return {right: np.linalg.lstsq(np.array(x), np.array(y), rcond=None)[0] for right, (x, y) in rows.items()}


def load_weekly():
    weeks = {}
    with open(os.path.join(ROOT, "fixtures", "SPY_VIX_weekly.csv")) as f:
        for row in csv.DictReader(f):
            weeks[datetime.date.fromisoformat(row["week_ending"])] = (float(row["spy_close"]), float(row["vix_close"]))
    return weeks


def third_friday(year, month):
    fridays = [d for week in calendar.Calendar().monthdatescalendar(year, month)
               for d in week if d.weekday() == 4 and d.month == month]
    return fridays[2]


def vix_rank(weeks):
    """Where this week's VIX sits in the range of the previous 52 weeks."""
    dates, out = sorted(weeks), {}
    for i, d in enumerate(dates):
        past = [weeks[x][1] for x in dates[max(0, i - 52):i]]
        if len(past) >= 40 and max(past) > min(past):
            out[d] = min(max((weeks[d][1] - min(past)) / (max(past) - min(past)), 0.0), 1.0)
    return out


def build_year(year, weeks, skew, rank):
    """CHAIN-shaped events for one year: each Friday, each monthly expiry within 60 days."""
    dates = [d for d in sorted(weeks) if d.year == year]
    scale = START_PRICE / weeks[dates[0]][0]
    expiries = [third_friday(y, m) for y in (year, year + 1) for m in range(1, 13)]
    events = []
    for d in dates:
        spot, v = weeks[d][0] * scale, weeks[d][1] / 100
        ts = int(datetime.datetime(d.year, d.month, d.day, 21, tzinfo=datetime.timezone.utc).timestamp() * 1e9)
        for expiry in expiries:
            dte = (expiry - d).days
            if not 0 <= dte <= 60:
                continue
            years = max(dte, 0.5) / 365
            options = []
            for strike in range(int(spot * 0.80), int(spot * 1.20) + 1):
                m = math.log(strike / spot) / (v * math.sqrt(years))
                x = features(max(min(m, 3.0), -4.0), math.log(v / 0.18), years)
                for right in ("P", "C"):
                    vol = v * max(0.3, float(np.dot(skew[right], x)))
                    price, delta = black_scholes(spot, strike, years, vol, right)
                    options.append({"strike": float(strike), "right": right,
                                    "bid": round(max(price - HALF_SPREAD, 0.0), 2), "ask": round(price + HALF_SPREAD, 2),
                                    "iv": vol, "delta": delta, "gamma": None, "vega": None, "theta": None})
            events.append({"v": 1, "ts": ts, "underlying": "SPY", "expiry": expiry.isoformat(), "spot": spot,
                           "dte": dte, "iv_rank": rank.get(d), "options": options})
    return events, weeks[dates[-1]][0] / weeks[dates[0]][0] - 1


def bootstrap(per_year, draws=4000):
    """Resample whole years with replacement. Returns the 2.5% and 97.5% totals
    and the share of draws that end above zero."""
    rng = random.Random(1)
    totals = sorted(sum(rng.choice(per_year) for _ in per_year) for _ in range(draws))
    return totals[int(draws * 0.025)], totals[int(draws * 0.975)], sum(t > 0 for t in totals) / draws


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--presets", nargs="+", choices=sorted(PRESETS), default=["standard", "skewed_condor", "put_spread"])
    parser.add_argument("--slippage", type=float, default=0.5)
    parser.add_argument("--commission", type=float, default=0.65)
    parser.add_argument("--first-year", type=int, default=2008)
    parser.add_argument("--last-year", type=int, default=2026)
    args = parser.parse_args()

    weeks = load_weekly()
    skew, rank = fit_skew(), vix_rank(weeks)
    results = {p: {} for p in args.presets}
    market = {}
    for year in range(args.first_year, args.last_year + 1):
        events, market[year] = build_year(year, weeks, skew, rank)
        for preset in args.presets:
            s = run(events, args.slippage, args.commission, **PRESETS[preset])
            results[preset][year] = summarize(s.closed), [t["pnl"] for t in s.closed]

    print(f"P&L per contract by year, slippage {args.slippage}, commission ${args.commission}/leg")
    print(f"{'year':6}{'SPY':>8}" + "".join(f"{p:>16}" for p in args.presets))
    for year in sorted(market):
        print(f"{year:<6}{market[year] * 100:+7.1f}%" + "".join(
            f"{results[p][year][0]['total_pnl']:+11.0f} ({results[p][year][0]['trades']:2})" for p in args.presets))
    for preset in args.presets:
        per_year = [results[preset][y][0]["total_pnl"] for y in sorted(market)]
        pnls = [x for y in sorted(market) for x in results[preset][y][1]]
        mean = sum(pnls) / len(pnls)
        sd = (sum((x - mean) ** 2 for x in pnls) / (len(pnls) - 1)) ** 0.5
        low, high, above = bootstrap(per_year)
        print(f"\n{preset}: total {sum(per_year):+.0f} over {len(pnls)} trades, {mean:+.1f} per trade "
              f"(t = {mean / (sd / len(pnls) ** 0.5):.2f})")
        print(f"  {sum(v > 0 for v in per_year)} of {len(per_year)} years positive, worst year {min(per_year):+.0f}, "
              f"worst trade {min(pnls):+.0f}")
        print(f"  resampling years: 95% of totals fall in [{low:+.0f}, {high:+.0f}], {above * 100:.0f}% are above zero")


if __name__ == "__main__":
    main()
