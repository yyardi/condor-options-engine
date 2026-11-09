"""Pull a year of SPY chains from ThetaData and write a replay fixture.

Usage:
    python scripts/build_fixture.py 2025            # calendar year
    python scripts/build_fixture.py 2025 --symbol SPY --out fixtures/SPY_2025.jsonl

Pulls one week at a time (the API is happier with small ranges), keeps only
what the iron condor strategy looks at, converts to CHAIN events, and writes
JSON lines. Raw weekly CSVs are cached in data/raw/ so a rerun is fast.

Filters, to keep the committed file small:
  - expirations 0 to 60 calendar days out (strategy enters around 30-45 but
    has to keep seeing the chain until it exits)
  - monthly expirations only (third Friday)
  - strikes within 15% of the spot backed out of put-call parity (10% was
    too tight: the March 2025 selloff moved a condor's call wings out of range)
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import time
from datetime import date, timedelta

import pandas as pd
from thetadata import ThetaClient

from strategy.loader import load_chain
from strategy.replay import build_events, spot_from_parity, write_jsonl


def third_friday(d):
    first = d.replace(day=1)
    offset = (4 - first.weekday()) % 7
    return first.day + offset + 14 == d.day


def pull_week(client, symbol, start, end):
    path = f"data/raw/{symbol}_{start}_{end}.csv"
    if os.path.exists(path):
        return path
    df = client.option_history_eod(
        symbol=symbol, expiration="*", strike="*", right="both",
        start_date=start, end_date=end, max_dte=60,
    )
    os.makedirs("data/raw", exist_ok=True)
    df.to_csv(path, index=False)
    time.sleep(1)
    return path


def filter_chain(chain):
    chain = chain[(chain["dte"] >= 0) & (chain["dte"] <= 60)]
    chain = chain[chain["expiry"].apply(lambda e: third_friday(e.date()))]
    keep = []
    for (qd, exp), grp in chain.groupby(["quote_date", "expiry"]):
        spot = spot_from_parity(grp)
        if spot is None:
            continue
        lo, hi = spot * 0.85, spot * 1.15
        keep.append(grp[(grp["strike"] >= lo) & (grp["strike"] <= hi)])
    if not keep:
        return chain.iloc[0:0]
    return pd.concat(keep).reset_index(drop=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("year", type=int)
    parser.add_argument("--symbol", default="SPY")
    parser.add_argument("--out", default=None)
    args = parser.parse_args()

    out = args.out or f"fixtures/{args.symbol}_{args.year}.jsonl"
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    client = ThetaClient(dataframe_type="pandas", dotenv_path=os.path.join(here, ".env"))

    start = date(args.year, 1, 1)
    stop = min(date(args.year, 12, 31), date.today() - timedelta(days=1))

    chains = []
    d = start
    while d <= stop:
        end = min(d + timedelta(days=6), stop)
        path = pull_week(client, args.symbol, d, end)
        chain = filter_chain(load_chain(path))
        print(f"{d} .. {end}: {len(chain)} rows kept")
        if len(chain):
            chains.append(chain)
        d = end + timedelta(days=1)

    full = pd.concat(chains).reset_index(drop=True)
    events = build_events(full)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    write_jsonl(events, out)

    ranked = sum(1 for e in events if e["iv_rank"] is not None)
    print(f"\n{len(full)} rows -> {len(events)} CHAIN events -> {out}")
    print(f"days: {full['quote_date'].nunique()}, events with iv_rank: {ranked}")
    print(f"file size: {os.path.getsize(out) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
