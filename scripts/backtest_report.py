"""Replay the strategy over a fixture and report the trades.

Usage:
    python scripts/backtest_report.py fixtures/SPY_2025.jsonl
    python scripts/backtest_report.py fixtures/SPY_2025.jsonl --min-iv-rank 0.3 --no-delta-exit

Writes docs/backtest/<fixture name>[_<label>].json and prints a table.
Every order is assumed to fill at its limit price (mid), so this is
optimistic on slippage; the point is comparing rules, not predicting returns.
"""

import argparse
import datetime
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from strategy.client import CondorStrategy
from strategy.replay import read_jsonl


def run(events, **params):
    s = CondorStrategy(**params)
    for ev in events:
        for order in s.on_chain(ev):
            s.on_execution({"client_order_id": order["client_order_id"], "state": "FILLED",
                            "filled_qty": order["qty"], "avg_price": order["limit_price"],
                            "ts": ev["ts"], "order_id": "sim", "reason": None})
    return s


def day(ts):
    return datetime.datetime.fromtimestamp(ts / 1e9, datetime.timezone.utc).strftime("%Y-%m-%d")


def summarize(trades):
    pnls = [t["pnl"] for t in trades]
    equity, peak, max_dd = 0.0, 0.0, 0.0
    for p in pnls:
        equity += p
        peak = max(peak, equity)
        max_dd = min(max_dd, equity - peak)
    wins = [p for p in pnls if p > 0]
    losses = [p for p in pnls if p <= 0]
    return {
        "trades": len(trades),
        "wins": len(wins),
        "win_rate": round(len(wins) / len(trades), 3) if trades else None,
        "total_pnl": round(sum(pnls), 2),
        "avg_win": round(sum(wins) / len(wins), 2) if wins else None,
        "avg_loss": round(sum(losses) / len(losses), 2) if losses else None,
        "max_drawdown": round(max_dd, 2),
        "exits": {r: sum(1 for t in trades if t["reason"] == r) for r in sorted({t["reason"] for t in trades})},
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("fixture")
    parser.add_argument("--min-iv-rank", type=float, default=0.5)
    parser.add_argument("--no-delta-exit", action="store_true",
                        help="disable the delta-breach exit (the rule set before 2026-11-24)")
    parser.add_argument("--max-short-delta", type=float, default=0.30)
    parser.add_argument("--wing-width", type=float, default=2.0)
    parser.add_argument("--falling-rank", action="store_true",
                        help="only enter once iv_rank has dropped from the previous day")
    parser.add_argument("--max-positions", type=int, default=1)
    parser.add_argument("--time-exit-dte", type=int, default=None)
    parser.add_argument("--call-delta", type=float, default=None, help="short call delta (default: same as put)")
    parser.add_argument("--put-only", action="store_true", help="bull put spread, no call side")
    parser.add_argument("--label", default=None)
    args = parser.parse_args()

    params = {"min_iv_rank": args.min_iv_rank, "max_short_delta": args.max_short_delta,
              "wing_width": args.wing_width, "enter_on_falling_rank": args.falling_rank,
              "max_positions": args.max_positions, "time_exit_dte": args.time_exit_dte,
              "call_delta": args.call_delta, "put_only": args.put_only}
    if args.no_delta_exit:
        params["max_short_delta"] = 1.0  # never fires
    events = read_jsonl(args.fixture)
    s = run(events, **params)

    trades = []
    for t in s.closed:
        trades.append({
            "opened": day(t["opened_ts"]), "closed": day(t["closed_ts"]), "expiry": t["expiry"],
            "short_put": t["short_put"], "long_put": t["long_put"],
            "short_call": t["short_call"], "long_call": t["long_call"],
            "credit": t["credit"], "debit": t["debit"], "pnl": round(t["pnl"], 2), "reason": t["reason"],
        })
    summary = summarize(trades)
    report = {
        "fixture": os.path.basename(args.fixture),
        "params": {"min_iv_rank": args.min_iv_rank, "delta_exit": not args.no_delta_exit,
                   "max_short_delta": params["max_short_delta"], "wing_width": args.wing_width,
                   "falling_rank": args.falling_rank, "max_positions": args.max_positions,
                   "time_exit_dte": args.time_exit_dte, "call_delta": args.call_delta,
                   "put_only": args.put_only},
        "chains": len(events),
        "chains_with_iv_rank": sum(1 for e in events if e["iv_rank"] is not None),
        "summary": summary,
        "trades": trades,
        "still_open": len(s.positions),
    }

    name = os.path.splitext(os.path.basename(args.fixture))[0]
    if args.label:
        name += "_" + args.label
    os.makedirs("docs/backtest", exist_ok=True)
    out = f"docs/backtest/{name}.json"
    with open(out, "w") as f:
        json.dump(report, f, indent=2)

    print(f"{report['fixture']}  min_iv_rank={args.min_iv_rank}  max_short_delta={params['max_short_delta']}  wing={args.wing_width}  falling_rank={args.falling_rank}  max_pos={args.max_positions}  time_exit={args.time_exit_dte}")
    print(f"{'opened':12}{'closed':12}{'expiry':12}{'credit':>7}{'debit':>7}{'pnl':>8}  reason")
    for t in trades:
        print(f"{t['opened']:12}{t['closed']:12}{t['expiry']:12}{t['credit']:7.2f}{t['debit']:7.2f}{t['pnl']:8.0f}  {t['reason']}")
    print(json.dumps(summary, indent=2))
    print(f"-> {out}")


if __name__ == "__main__":
    main()
