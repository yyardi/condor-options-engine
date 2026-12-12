import { describe, expect, it } from "vitest";
import { accountValue, daysToExpiry, isExpired, maxDrawdown, percent, tradeStats } from "../account.js";

const leg = (expiry) => ({ instrument: { underlying: "SPY", expiry, right: "P", strike: 500 }, qty: -1, avg_price: 1 });
const DEC_22_2025 = 1766437200000000000; // 2025-12-22 21:00 UTC, in nanoseconds

describe("account", () => {
  it("adds realized P&L to starting equity and reports the return", () => {
    const a = accountValue(2824, 100000);
    expect(a.value).toBe(102824);
    expect(a.returnPct).toBeCloseTo(2.824);
    expect(percent(2.824)).toBe("+2.82%");
    expect(percent(-0.5)).toBe("−0.50%");
    expect(percent(0)).toBe("0.00%");
  });

  it("summarizes closed trades", () => {
    const s = tradeStats([{ realized_pnl: 300 }, { realized_pnl: 100 }, { realized_pnl: -100 }]);
    expect(s).toMatchObject({ count: 3, wins: 2, losses: 1, avgWin: 200, avgLoss: -100, profitFactor: 4 });
    expect(s.winRate).toBeCloseTo(2 / 3);
  });

  it("has no profit factor without a loss, and no rates without trades", () => {
    expect(tradeStats([{ realized_pnl: 50 }]).profitFactor).toBeNull();
    expect(tradeStats([])).toMatchObject({ winRate: null, avgWin: null, avgLoss: null });
  });

  it("measures the largest fall from an earlier high", () => {
    const history = [0, 400, 300, 700, 100, 900].map((realized_pnl) => ({ realized_pnl }));
    const dd = maxDrawdown(history, 100000);
    expect(dd.dollars).toBe(-600);
    expect(dd.pct).toBeCloseTo((-600 / 100700) * 100);
    expect(maxDrawdown([{ realized_pnl: 0 }, { realized_pnl: 10 }], 100000).dollars).toBe(0);
  });

  it("treats a leg as expired once the engine's day is past its expiry", () => {
    expect(isExpired(leg("2025-06-20"), DEC_22_2025)).toBe(true);
    expect(isExpired(leg("2025-12-22"), DEC_22_2025)).toBe(false);
    expect(isExpired(leg("2026-01-16"), DEC_22_2025)).toBe(false);
    expect(isExpired(leg("2025-06-20"), 0)).toBe(false);
    expect(daysToExpiry("2026-01-16", DEC_22_2025)).toBe(25);
  });
});
