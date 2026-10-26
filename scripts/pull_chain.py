"""Pull SPY option chains from ThetaData and save them as CSV.

Usage:
    python scripts/pull_chain.py 2020-03-16 2020-03-20
    python scripts/pull_chain.py 2024-03-11 2024-03-15 --symbol QQQ

Needs THETADATA_API_KEY in a .env file at the repo root (gitignored).
Output goes to data/raw/<symbol>_<start>_<end>.csv (also gitignored).
"""

import argparse
import os
from datetime import date

from thetadata import ThetaClient


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("start")
    parser.add_argument("end")
    parser.add_argument("--symbol", default="SPY")
    parser.add_argument("--max-dte", type=int, default=60)
    args = parser.parse_args()

    start = date.fromisoformat(args.start)
    end = date.fromisoformat(args.end)

    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    client = ThetaClient(dataframe_type="pandas", dotenv_path=os.path.join(here, ".env"))

    df = client.option_history_eod(
        symbol=args.symbol,
        expiration="*",
        strike="*",
        right="both",
        start_date=start,
        end_date=end,
        max_dte=args.max_dte,
    )

    os.makedirs("data/raw", exist_ok=True)
    out = f"data/raw/{args.symbol}_{args.start}_{args.end}.csv"
    df.to_csv(out, index=False)

    print(f"{len(df)} rows -> {out}")
    print(df.head(10).to_string())
    print()
    print("columns:", list(df.columns))
    print("dates:", df["created"].min(), "to", df["created"].max())
    print("expirations:", sorted(df["expiration"].unique())[:10])
    print("rows with bid == 0:", int((df["bid"] == 0).sum()))


if __name__ == "__main__":
    main()
