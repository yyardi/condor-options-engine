import { describe, expect, it } from "vitest";
import { analyze, netCredit, payoffCurve, pnlAtExpiry } from "../payoff.js";
import { CONDOR } from "./fixtures.js";

const call = (strike, qty, avg) => ({ instrument: { underlying: "SPY", expiry: "2026-11-06", right: "C", strike }, qty, avg_price: avg });
const put = (strike, qty, avg) => ({ instrument: { underlying: "SPY", expiry: "2026-11-06", right: "P", strike }, qty, avg_price: avg });

describe("iron condor from interface.md", () => {
  it("collects a $40 net credit", () => {
    expect(netCredit(CONDOR)).toBeCloseTo(40, 6);
  });

  it("keeps the full credit between the short strikes", () => {
    expect(pnlAtExpiry(CONDOR, 650)).toBeCloseTo(40, 6);
  });

  it("loses the wing width minus the credit past either long strike", () => {
    // $2 wide wings: 2 * 100 - 40 = 160, the number the risk checks use (interface.md section 5).
    expect(pnlAtExpiry(CONDOR, 600)).toBeCloseTo(-160, 6);
    expect(pnlAtExpiry(CONDOR, 700)).toBeCloseTo(-160, 6);
  });

  it("analyze finds max profit, max loss and both breakevens", () => {
    const a = analyze(CONDOR);
    expect(a.strikes).toEqual([628, 630, 670, 672]);
    expect(a.netCredit).toBe(40);
    expect(a.maxProfit).toBe(40);
    expect(a.maxLoss).toBe(-160);
    // short put 630 - 0.40 and short call 670 + 0.40
    expect(a.breakevens).toEqual([629.6, 670.4]);
  });
});

describe("analyze edge cases", () => {
  it("returns null when there are no positions", () => {
    expect(analyze([])).toBeNull();
  });

  it("reports unlimited loss for a naked short call", () => {
    const a = analyze([call(670, -1, 1.0)]);
    expect(a.maxLoss).toBeNull();
    expect(a.maxProfit).toBe(100);
    expect(a.breakevens).toEqual([671]);
  });

  it("reports unlimited profit for a long call", () => {
    const a = analyze([call(670, 1, 2.0)]);
    expect(a.maxProfit).toBeNull();
    expect(a.maxLoss).toBe(-200);
    expect(a.breakevens).toEqual([672]);
  });

  it("prices a put spread correctly on both sides", () => {
    // Bull put spread: short 630 put for 1.10, long 628 put for 0.80, credit 0.30.
    const spread = [put(630, -1, 1.1), put(628, 1, 0.8)];
    expect(analyze(spread)).toMatchObject({ maxProfit: 30, maxLoss: -170, breakevens: [629.7] });
  });

  it("scales by quantity", () => {
    const two = CONDOR.map((p) => ({ ...p, qty: p.qty * 2 }));
    expect(analyze(two)).toMatchObject({ netCredit: 80, maxProfit: 80, maxLoss: -320 });
  });
});

describe("payoffCurve", () => {
  it("spans past both wings and matches pnlAtExpiry at every point", () => {
    const pts = payoffCurve(CONDOR, [628, 630, 670, 672], 40);
    expect(pts).toHaveLength(41);
    expect(pts[0].spot).toBeLessThan(628);
    expect(pts[pts.length - 1].spot).toBeGreaterThan(672);
    for (const p of pts) expect(p.pnl).toBeCloseTo(pnlAtExpiry(CONDOR, p.spot), 9);
  });

  it("is empty without strikes", () => {
    expect(payoffCurve([], [])).toEqual([]);
  });
});
