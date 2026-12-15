"""Replay the strategy over a fixture and report the trades.

Usage:
    python scripts/backtest_report.py fixtures/SPY_2025.jsonl
    python scripts/backtest_report.py fixtures/SPY_2025.jsonl --min-iv-rank 0.3 --no-delta-exit
    python scripts/backtest_report.py fixtures/SPY_2025.jsonl --preset put_spread --slippage 0.5 --commission 0.65

Writes docs/backtest/<fixture name>[_<label>].json and prints a table.
By default every order fills at its limit price (mid), which is optimistic.
--slippage moves each fill that fraction of the way from mid to the worst
quoted price (0.5 = halfway), and --commission charges that many dollars per
leg per contract on every order.
"""

import argparse
import datetime
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from strategy.client import PRESETS, CondorStrategy
from strategy.replay import read_jsonl


def run(events, slippage=0.0, commission=0.0, gate=None, **params):
    """Replay events through the strategy, filling each order on the chain that
    produced it. gate(chain) -> bool, if given, can veto new entries."""
    s = CondorStrategy(**params)
    if gate is not None:
        enter = s._try_enter
        s._try_enter = lambda chain: enter(chain) if gate(chain) else None
    entry_fee = {}
    for ev in events:
        quotes = {(o["strike"], o["right"]): o for o in ev["options"]}
        for order in s.on_chain(ev):
            half_spread = 0.0
            for leg in order["legs"]:
                q = quotes.get((leg["instrument"]["strike"], leg["instrument"]["right"]))
                half_spread += (q["ask"] - q["bid"]) / 2 if q else 0.0
            worse = -1 if order["price_type"] == "CREDIT" else 1
            price = order["limit_price"] + worse * slippage * half_spread
            fee = commission * len(order["legs"]) * order["qty"]
            expiry = order["legs"][0]["instrument"]["expiry"]
            closed_before = len(s.closed)
            s.on_execution({"client_order_id": order["client_order_id"], "state": "FILLED",
                            "filled_qty": order["qty"], "avg_price": price,
                            "ts": ev["ts"], "order_id": "sim", "reason": None})
            if order["price_type"] == "CREDIT":
                entry_fee[expiry] = fee
            elif len(s.closed) > closed_before:
                s.closed[-1]["pnl"] -= fee + entry_fee.pop(expiry, 0.0)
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
    parser.add_argument("--preset", choices=sorted(PRESETS), default=None,
                        help="use a named parameter set from strategy/client.py; the rule flags above are ignored")
    parser.add_argument("--slippage", type=float, default=0.0)
    parser.add_argument("--commission", type=float, default=0.0)
    parser.add_argument("--equity", type=float, default=100000.0)
    parser.add_argument("--risk-pct", type=float, default=0.0,
                        help="percent of --equity one position may lose at worst; 0 trades one contract")
    args = parser.parse_args()

    params = {"min_iv_rank": args.min_iv_rank, "max_short_delta": args.max_short_delta,
              "wing_width": args.wing_width, "enter_on_falling_rank": args.falling_rank,
              "max_positions": args.max_positions, "time_exit_dte": args.time_exit_dte,
              "call_delta": args.call_delta, "put_only": args.put_only}
    if args.no_delta_exit:
        params["max_short_delta"] = 1.0  # never fires
    if args.preset:
        params = dict(PRESETS[args.preset])
        args.label = args.label or args.preset
    if args.risk_pct > 0:
        params["risk_per_trade"] = args.equity * args.risk_pct / 100
    events = read_jsonl(args.fixture)
    s = run(events, args.slippage, args.commission, **params)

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
        "params": params,
        "preset": args.preset,
        "slippage": args.slippage,
        "commission": args.commission,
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

    print(f"{report['fixture']}  {args.preset or 'flags'}  {params}  slippage={args.slippage}  commission={args.commission}")
    print(f"{'opened':12}{'closed':12}{'expiry':12}{'credit':>7}{'debit':>7}{'pnl':>8}  reason")
    for t in trades:
        print(f"{t['opened']:12}{t['closed']:12}{t['expiry']:12}{t['credit']:7.2f}{t['debit']:7.2f}{t['pnl']:8.0f}  {t['reason']}")
    print(json.dumps(summary, indent=2))
    print(f"-> {out}")


if __name__ == "__main__":
    main()
