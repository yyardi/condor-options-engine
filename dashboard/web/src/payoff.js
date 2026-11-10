// Payoff math for the positions in a POSITION message (interface.md section 3.3).
// Prices are per share; one option contract is 100 shares.

const MULTIPLIER = 100;

function isOption(inst) {
  return inst.right === "C" || inst.right === "P";
}

function intrinsic(inst, spot) {
  if (inst.right === "C") return Math.max(spot - inst.strike, 0);
  if (inst.right === "P") return Math.max(inst.strike - spot, 0);
  return spot; // stock / ETF
}

// Dollar P&L of the whole position if everything expires with the underlying at `spot`.
export function pnlAtExpiry(positions, spot) {
  return positions.reduce((sum, p) => {
    const mult = isOption(p.instrument) ? MULTIPLIER : 1;
    return sum + p.qty * mult * (intrinsic(p.instrument, spot) - p.avg_price);
  }, 0);
}

// Net premium received (+) or paid (-) to open the position, in dollars.
export function netCredit(positions) {
  return positions.reduce((sum, p) => {
    const mult = isOption(p.instrument) ? MULTIPLIER : 1;
    return sum - p.qty * mult * p.avg_price;
  }, 0);
}

function round2(x) {
  return Math.round(x * 100) / 100;
}

// Max profit, max loss and breakevens at expiry. P&L is piecewise linear with
// kinks only at strikes, so checking 0, each strike, and the slope past the
// highest strike is exact. null means unbounded.
export function analyze(positions) {
  if (positions.length === 0) return null;
  const strikes = [...new Set(positions.filter((p) => isOption(p.instrument)).map((p) => p.instrument.strike))].sort(
    (a, b) => a - b
  );
  const points = [0, ...strikes];
  const values = points.map((s) => pnlAtExpiry(positions, s));

  const top = strikes.length ? strikes[strikes.length - 1] : 0;
  const slopeAbove = pnlAtExpiry(positions, top + 1) - pnlAtExpiry(positions, top);

  const maxProfit = slopeAbove > 1e-9 ? null : round2(Math.max(...values));
  const maxLoss = slopeAbove < -1e-9 ? null : round2(Math.min(...values));

  // Breakevens: where P&L crosses zero between consecutive kink points.
  const breakevens = [];
  const xs = [...points, top + Math.max(top, 1)];
  for (let i = 0; i < xs.length - 1; i++) {
    const a = pnlAtExpiry(positions, xs[i]);
    const b = pnlAtExpiry(positions, xs[i + 1]);
    if (a === 0 && i > 0) breakevens.push(round2(xs[i]));
    else if ((a < 0 && b > 0) || (a > 0 && b < 0)) {
      breakevens.push(round2(xs[i] + ((xs[i + 1] - xs[i]) * -a) / (b - a)));
    }
  }

  return { strikes, maxProfit, maxLoss, breakevens, netCredit: round2(netCredit(positions)) };
}

// Points for drawing the payoff curve over a range around the strikes.
export function payoffCurve(positions, strikes, steps = 160) {
  if (strikes.length === 0) return [];
  const lo = strikes[0];
  const hi = strikes[strikes.length - 1];
  const pad = Math.max((hi - lo) * 0.45, hi * 0.01);
  const start = lo - pad;
  const end = hi + pad;
  const out = [];
  for (let i = 0; i <= steps; i++) {
    const s = start + ((end - start) * i) / steps;
    out.push({ spot: s, pnl: pnlAtExpiry(positions, s) });
  }
  return out;
}
