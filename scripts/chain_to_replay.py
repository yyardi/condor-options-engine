"""Convert a raw chain CSV from pull_chain.py into CHAIN events (JSON lines).

Usage:
    python scripts/chain_to_replay.py data/raw/SPY_2025-10-13_2025-10-17.csv data/replay/SPY_2025-10.jsonl
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import sys

from strategy.loader import load_chain
from strategy.replay import build_events, write_jsonl


def main():
    src, dst = sys.argv[1], sys.argv[2]
    chain = load_chain(src)
    events = build_events(chain)
    os.makedirs(os.path.dirname(dst) or ".", exist_ok=True)
    write_jsonl(events, dst)
    print(f"{len(chain)} rows -> {len(events)} CHAIN events -> {dst}")
    for ev in events[:3]:
        n_iv = sum(1 for o in ev["options"] if o["iv"] is not None)
        print(ev["expiry"], "spot", ev["spot"], "dte", ev["dte"], f"iv ok {n_iv}/{len(ev['options'])}", "iv_rank", ev["iv_rank"])


if __name__ == "__main__":
    main()
