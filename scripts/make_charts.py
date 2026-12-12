"""Account-level results and the charts in docs/img.

Runs each preset on a $100,000 account with every position sized to a fixed
share of the account, values open positions at the mid price at every date,
and compares the account's path with holding SPY.

    python scripts/make_charts.py            # tables + charts
    python scripts/make_charts.py --no-charts

Real option prices cover 2024 and 2025 (daily). 2008 to 2026 uses the option
prices built in stress_test.py (weekly), and every chart from them says so.
"""

import argparse
import datetime
import os
import statistics
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "scripts"))

import stress_test  # noqa: E402
from strategy.client import PRESETS, CondorStrategy  # noqa: E402
from strategy.replay import read_jsonl  # noqa: E402

EQUITY = 100000.0
SLIPPAGE = 0.5
COMMISSION = 0.65
NAMES = {"standard": "Symmetric condor", "skewed_condor": "Skewed condor", "put_spread": "Put spread"}


def day_of(ts):
    return datetime.datetime.fromtimestamp(ts / 1e9, datetime.timezone.utc).date()


def account_curve(events, preset, risk_pct, **overrides):
    """[(date, profit so far)] with open positions valued at the mid price."""
    params = {**PRESETS[preset], **overrides}
    s = CondorStrategy(**params, risk_per_trade=EQUITY * risk_pct / 100)
    realized, cost_now, points, today = 0.0, {}, [], None

    def value():
        return realized + sum((p["credit"] - cost_now.get(exp, p["credit"])) * 100 * p["qty"]
                              for exp, p in s.positions.items())

    for ev in events:
        date = day_of(ev["ts"])
        if today is not None and date != today:
            points.append((today, value()))
        today = date
        quotes = {(o["strike"], o["right"]): o for o in ev["options"]}

        def mid(strike, right):
            q = quotes.get((strike, right))
            return (q["bid"] + q["ask"]) / 2 if q else None

        pos = s.positions.get(ev["expiry"])
        if pos:
            legs = [mid(pos["short_put"], "P"), mid(pos["long_put"], "P")]
            if pos["short_call"] is not None:
                legs += [mid(pos["short_call"], "C"), mid(pos["long_call"], "C")]
            else:
                legs += [0.0, 0.0]
            if None not in legs:
                cost_now[ev["expiry"]] = legs[0] - legs[1] + legs[2] - legs[3]

        for order in s.on_chain(ev):
            half_spread = sum((quotes[k]["ask"] - quotes[k]["bid"]) / 2
                              for k in ((leg["instrument"]["strike"], leg["instrument"]["right"]) for leg in order["legs"])
                              if k in quotes)
            worse = -1 if order["price_type"] == "CREDIT" else 1
            price = order["limit_price"] + worse * SLIPPAGE * half_spread
            closed_before = len(s.closed)
            s.on_execution({"client_order_id": order["client_order_id"], "state": "FILLED",
                            "filled_qty": order["qty"], "avg_price": price, "ts": ev["ts"],
                            "order_id": "sim", "reason": None})
            realized -= COMMISSION * len(order["legs"]) * order["qty"]
            if len(s.closed) > closed_before:
                realized += s.closed[-1]["pnl"]
                cost_now.pop(ev["expiry"], None)
            elif order["price_type"] == "CREDIT":
                cost_now[ev["expiry"]] = price
    points.append((today, value()))
    return points


def drawdowns(values):
    peak, out = values[0], []
    for v in values:
        peak = max(peak, v)
        out.append(v / peak - 1)
    return out


def volatility(values, periods_per_year):
    changes = [b / a - 1 for a, b in zip(values, values[1:])]
    return statistics.pstdev(changes) * periods_per_year ** 0.5


def real_year(year):
    events = read_jsonl(os.path.join(ROOT, "fixtures", f"SPY_{year}.jsonl"))
    spot = {}
    for ev in events:
        spot[day_of(ev["ts"])] = ev["spot"]
    return events, sorted(spot), [spot[d] for d in sorted(spot)]


def simulated_run(preset, risk_pct, built, years, **overrides):
    """One continuous account across all years. Returns (dates, account values, profit by year)."""
    dates, values, by_year, carried = [], [], [], 0.0
    for year in years:
        curve = account_curve(built[year][0], preset, risk_pct, **overrides)
        dates += [d for d, _ in curve]
        values += [EQUITY + carried + v for _, v in curve]
        by_year.append(curve[-1][1])
        carried += curve[-1][1]
    return dates, values, by_year


def print_tables(risk_levels, built, years, weeks):
    print(f"$100,000 account, after costs (slippage {SLIPPAGE}, ${COMMISSION}/leg), open positions valued at mid\n")
    print("REAL option prices")
    print(f"{'':32}{'2024 ret':>9}{'2024 DD':>9}{'2025 ret':>9}{'2025 DD':>9}")
    real = {y: real_year(y) for y in (2024, 2025)}
    row = "".join(f"{(real[y][2][-1] / real[y][2][0] - 1) * 100:+8.1f}%{min(drawdowns(real[y][2])) * 100:8.1f}%" for y in real)
    print(f"{'SPY':32}{row}")
    for risk, positions in risk_levels:
        for preset in ("skewed_condor", "put_spread"):
            row = ""
            for y in real:
                curve = account_curve(real[y][0], preset, risk, max_positions=positions)
                values = [EQUITY + v for _, v in curve]
                row += f"{(values[-1] / EQUITY - 1) * 100:+8.2f}%{min(drawdowns(values)) * 100:8.2f}%"
            print(f"{NAMES[preset] + f', {risk:g}% x {positions}':32}{row}")

    sim_dates = [d for d in sorted(weeks) if d.year >= years[0]]
    spy = [weeks[d][0] for d in sim_dates]
    n_years = len(sim_dates) / 52
    print("\nSIMULATED option prices, 2008 to 2026, one continuous run")
    print(f"{'':32}{'per year':>9}{'max DD':>9}{'vol':>8}{'worst yr':>10}{'yrs up':>8}")
    print(f"{'SPY':32}{((spy[-1] / spy[0]) ** (1 / n_years) - 1) * 100:+8.1f}%{min(drawdowns(spy)) * 100:8.1f}%"
          f"{volatility(spy, 52) * 100:7.1f}%{min(built[y][1] for y in years) * 100:+9.1f}%"
          f"{sum(built[y][1] > 0 for y in years):5}/{len(years)}")
    for risk, positions in risk_levels:
        for preset in ("skewed_condor", "put_spread"):
            _, values, by_year = simulated_run(preset, risk, built, years, max_positions=positions)
            print(f"{NAMES[preset] + f', {risk:g}% x {positions}':32}"
                  f"{((values[-1] / EQUITY) ** (1 / n_years) - 1) * 100:+8.2f}%{min(drawdowns(values)) * 100:8.2f}%"
                  f"{volatility(values, 52) * 100:7.2f}%{min(by_year) / EQUITY * 100:+9.2f}%"
                  f"{sum(v > 0 for v in by_year):5}/{len(years)}")


# ---- charts -----------------------------------------------------------------

INK, MUTED, GRID = "#191919", "#666666", "#e6e6e6"
COLOR = {"SPY": "#257de0", "skewed_condor": "#f47230", "put_spread": "#00b894"}


def style(ax):
    for side in ("top", "right", "left"):
        ax.spines[side].set_visible(False)
    ax.spines["bottom"].set_color(GRID)
    ax.grid(axis="y", color=GRID, linewidth=0.8)
    ax.set_axisbelow(True)
    ax.tick_params(colors=MUTED, length=0, labelsize=10)


def end_label(ax, x, y, text, color, dy=0):
    ax.plot([x], [y], marker="o", markersize=5, color=color, zorder=5)
    ax.annotate(text, (x, y), xytext=(8, dy), textcoords="offset points", va="center",
                fontsize=10.5, color=INK, annotation_clip=False)


def chart_real(path, risk):
    import matplotlib.pyplot as plt
    fig, axes = plt.subplots(1, 2, figsize=(11, 4.6), sharey=True)
    for ax, year in zip(axes, (2024, 2025)):
        events, dates, spy = real_year(year)
        style(ax)
        spy_idx = [v / spy[0] * 100 for v in spy]
        ax.plot(dates, spy_idx, color=COLOR["SPY"], linewidth=2)
        end_label(ax, dates[-1], spy_idx[-1], f"SPY {spy_idx[-1] - 100:+.1f}%", COLOR["SPY"])
        ends = {}
        for preset in ("skewed_condor", "put_spread"):
            curve = account_curve(events, preset, risk)
            xs, ys = [d for d, _ in curve], [(EQUITY + v) / EQUITY * 100 for _, v in curve]
            ax.plot(xs, ys, color=COLOR[preset], linewidth=2)
            ends[preset] = (xs[-1], ys[-1])
        # the two strategy lines end within a point of each other: spread the labels
        hi, lo = sorted(ends, key=lambda p: -ends[p][1])
        end_label(ax, *ends[hi], f"{NAMES[hi]} {ends[hi][1] - 100:+.1f}%", COLOR[hi], dy=9)
        end_label(ax, *ends[lo], f"{NAMES[lo]} {ends[lo][1] - 100:+.1f}%", COLOR[lo], dy=-9)
        ax.set_title(str(year), loc="left", fontsize=12, color=INK, fontweight="bold")
        ax.xaxis.set_major_locator(plt.matplotlib.dates.MonthLocator(bymonth=(1, 4, 7, 10)))
        ax.xaxis.set_major_formatter(plt.matplotlib.dates.DateFormatter("%b"))
        ax.margins(x=0.02)
    axes[0].set_ylabel("Account value, start of year = 100", color=MUTED, fontsize=10)
    fig.suptitle("The account barely moves while SPY swings", x=0.01, ha="left", fontsize=13, color=INK, fontweight="bold")
    fig.text(0.01, 0.9, f"Real option prices. $100,000 account, {risk:g}% at risk per position, after costs.",
             fontsize=10, color=MUTED)
    fig.subplots_adjust(left=0.07, right=0.8, top=0.8, bottom=0.1, wspace=0.62)
    fig.savefig(path, dpi=200, facecolor="white")
    plt.close(fig)


def chart_drawdown(path, risk, built, years, weeks):
    import matplotlib.pyplot as plt
    fig, ax = plt.subplots(figsize=(11, 4.6))
    style(ax)
    dates = [d for d in sorted(weeks) if d.year >= years[0]]
    spy_dd = [v * 100 for v in drawdowns([weeks[d][0] for d in dates])]
    ax.plot(dates, spy_dd, color=COLOR["SPY"], linewidth=2)
    low = min(range(len(spy_dd)), key=spy_dd.__getitem__)
    ax.annotate(f"SPY {spy_dd[low]:.0f}%", (dates[low], spy_dd[low]), xytext=(10, -2), textcoords="offset points",
                fontsize=10.5, color=INK, va="center")
    for preset, dy in (("skewed_condor", 0), ("put_spread", 8)):
        xs, values, _ = simulated_run(preset, risk, built, years)
        dd = [v * 100 for v in drawdowns(values)]
        ax.plot(xs, dd, color=COLOR[preset], linewidth=2)
        end_label(ax, xs[-1], dd[-1], f"{NAMES[preset]}, worst {min(dd):.1f}%", COLOR[preset], dy=dy)
    ax.set_ylabel("Below the previous high", color=MUTED, fontsize=10)
    ax.yaxis.set_major_formatter(plt.FuncFormatter(lambda v, _: f"{v:.0f}%"))
    ax.margins(x=0.01)
    fig.suptitle("Drawdown, 2008 to 2026: the index fell by half, the put spread account by 5.5%",
                 x=0.01, ha="left", fontsize=13, color=INK, fontweight="bold")
    fig.text(0.01, 0.9, f"Simulated option prices built from real SPY and VIX history. $100,000 account, {risk:g}% at risk per position.",
             fontsize=10, color=MUTED)
    fig.subplots_adjust(left=0.07, right=0.8, top=0.84, bottom=0.09)
    fig.savefig(path, dpi=200, facecolor="white")
    plt.close(fig)


def chart_call_side(path):
    """Per-contract result as the short call moves away from the price. Real option prices."""
    import matplotlib.pyplot as plt
    from backtest_report import run
    labels = ["16 delta call\n(symmetric)", "10 delta call", "8 delta call", "5 delta call\n(skewed condor)", "No call\n(put spread)"]
    settings = [{"call_delta": 0.16}, {"call_delta": 0.10}, {"call_delta": 0.08}, {"call_delta": 0.05}, {"put_only": True}]
    base = {k: v for k, v in PRESETS["put_spread"].items() if k != "put_only"}
    totals = {}
    for year in (2024, 2025):
        events = read_jsonl(os.path.join(ROOT, "fixtures", f"SPY_{year}.jsonl"))
        totals[year] = [sum(t["pnl"] for t in run(events, SLIPPAGE, COMMISSION, **base, **s).closed) for s in settings]
    fig, ax = plt.subplots(figsize=(11, 4.4))
    style(ax)
    width = 0.24
    shade = {2024: "#257de0", 2025: "#9ec5f4"}  # one hue, two steps: same measure, two years
    for i, year in enumerate((2024, 2025)):
        xs = [x + (i - 0.5) * (width + 0.04) for x in range(len(labels))]
        ax.bar(xs, totals[year], width=width, color=shade[year], label=str(year))
        for x, v in zip(xs, totals[year]):
            ax.annotate(f"{v:+,.0f}", (x, v), xytext=(0, 4 if v >= 0 else -11), textcoords="offset points",
                        ha="center", fontsize=9.5, color=INK)
    ax.axhline(0, color=MUTED, linewidth=0.8)
    ax.set_ylim(min(min(v) for v in totals.values()) - 90, max(max(v) for v in totals.values()) + 70)
    ax.set_xticks(range(len(labels)), labels, color=INK, fontsize=10)
    ax.set_ylabel("Dollars per contract, after costs", color=MUTED, fontsize=10)
    ax.legend(frameon=False, loc="upper left", fontsize=10, labelcolor=INK)
    fig.suptitle("The call side is what loses: moving it away from the price turns the result positive",
                 x=0.01, ha="left", fontsize=13, color=INK, fontweight="bold")
    fig.text(0.01, 0.9, "Real 2024 and 2025 SPY option prices. Put side fixed at 16 delta, $10 wings.", fontsize=10, color=MUTED)
    fig.subplots_adjust(left=0.08, right=0.98, top=0.84, bottom=0.14)
    fig.savefig(path, dpi=200, facecolor="white")
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--risk-pct", type=float, default=4.0, help="risk per position used in the charts")
    parser.add_argument("--no-charts", action="store_true")
    args = parser.parse_args()

    weeks = stress_test.load_weekly()
    skew, rank = stress_test.fit_skew(), stress_test.vix_rank(weeks)
    years = list(range(2008, 2027))
    built = {y: stress_test.build_year(y, weeks, skew, rank) for y in years}

    # (percent of the account one position may lose, positions open at once).
    # 5% x 4 is the most the engine's own limits allow: 5% an order, 20% on one underlying.
    print_tables([(4.0, 3), (5.0, 4)], built, years, weeks)
    if args.no_charts:
        return
    out = os.path.join(ROOT, "docs", "img")
    os.makedirs(out, exist_ok=True)
    chart_real(os.path.join(out, "account_vs_spy_real.png"), args.risk_pct)
    chart_drawdown(os.path.join(out, "drawdown_2008_2026.png"), args.risk_pct, built, years, weeks)
    chart_call_side(os.path.join(out, "call_side.png"))
    print(f"\ncharts -> {out}")


if __name__ == "__main__":
    main()
