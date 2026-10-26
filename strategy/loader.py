"""Load option chain CSVs (ThetaData option_history_eod export) into pandas.

The raw files come straight from scripts/pull_chain.py. Columns we care about:
symbol, expiration, strike, right, created, bid, ask, bid_size, ask_size,
open, high, low, close, volume. Strike is already in dollars and right is
"CALL" or "PUT". `created` is when ThetaData built the EOD report (17:15 ET),
so its date is the quote date.

Output column names follow docs/interface.md: an option is identified by
underlying, expiry, right ("C" / "P"), strike.
"""

import pandas as pd


KEEP = [
    "underlying", "quote_date", "expiry", "strike", "right",
    "bid", "ask", "bid_size", "ask_size", "mid", "spread", "dte",
    "open", "high", "low", "close", "volume",
]


def load_chain(path):
    """Read one chain CSV and return a cleaned DataFrame.

    Rows with no bid (bid == 0) or a crossed market (bid > ask) are dropped,
    because the strategy can't price anything off of them.
    """
    df = pd.read_csv(path)

    df["underlying"] = df["symbol"]
    df["quote_date"] = pd.to_datetime(df["created"].str[:10])
    df["expiry"] = pd.to_datetime(df["expiration"])
    df["right"] = df["right"].map({"CALL": "C", "PUT": "P"})

    df["mid"] = (df["bid"] + df["ask"]) / 2.0
    df["spread"] = df["ask"] - df["bid"]
    df["dte"] = (df["expiry"] - df["quote_date"]).dt.days

    bad = (df["bid"] <= 0) | (df["bid"] > df["ask"])
    df = df[~bad]

    df = df[KEEP]
    df = df.sort_values(["quote_date", "expiry", "strike", "right"])
    return df.reset_index(drop=True)


def chain_on(df, quote_date, expiry=None):
    """Filter a loaded chain down to one quote date (and optionally one expiry)."""
    out = df[df["quote_date"] == pd.Timestamp(quote_date)]
    if expiry is not None:
        out = out[out["expiry"] == pd.Timestamp(expiry)]
    return out.reset_index(drop=True)
