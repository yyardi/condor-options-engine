// Account-level numbers built from what the API already serves.
// The dashboard only knows realized P&L: it stores no quotes, so open positions
// are not marked to market here.
import { tsToDate } from "./api.js";

// Starting equity. Give the engine and the strategy runner the same number (--equity).
export const ACCOUNT_EQUITY = Number(import.meta.env.VITE_ACCOUNT_EQUITY ?? 100000);

export function accountValue(realized, equity = ACCOUNT_EQUITY) {
  return { value: equity + realized, returnPct: equity ? (realized / equity) * 100 : null };
}

export function percent(value, digits = 2) {
  if (value === null || value === undefined) return "-";
  return `${value > 0 ? "+" : value < 0 ? "−" : ""}${Math.abs(value).toFixed(digits)}%`;
}

// Win rate, average win and loss, and profit factor (gross wins / gross losses).
export function tradeStats(trades) {
  const wins = trades.filter((t) => t.realized_pnl > 0).map((t) => t.realized_pnl);
  const losses = trades.filter((t) => t.realized_pnl < 0).map((t) => t.realized_pnl);
  const sum = (xs) => xs.reduce((s, x) => s + x, 0);
  const grossWin = sum(wins);
  const grossLoss = -sum(losses);
  return {
    count: trades.length,
    wins: wins.length,
    losses: losses.length,
    winRate: trades.length ? wins.length / trades.length : null,
    avgWin: wins.length ? grossWin / wins.length : null,
    avgLoss: losses.length ? -grossLoss / losses.length : null,
    profitFactor: grossLoss ? grossWin / grossLoss : null,
  };
}

// Largest fall of the account from an earlier high, over the realized P&L history.
export function maxDrawdown(history, equity = ACCOUNT_EQUITY) {
  let peak = equity;
  let worst = 0;
  let worstPct = 0;
  for (const p of history) {
    const v = equity + p.realized_pnl;
    peak = Math.max(peak, v);
    if (v - peak < worst) {
      worst = v - peak;
      worstPct = ((v - peak) / peak) * 100;
    }
  }
  return { dollars: worst, pct: worstPct };
}

// The engine's clock, as a calendar day. In replay this is the replayed day, not today.
export function engineDay(ts) {
  const d = tsToDate(ts);
  return d ? d.toISOString().slice(0, 10) : null;
}

// A leg whose expiry is before the engine's day can no longer trade. The simulated
// broker does not settle expiries, so such legs stay in the book until that is built.
export function isExpired(position, ts) {
  const day = engineDay(ts);
  return Boolean(day && position.instrument.expiry && position.instrument.expiry < day);
}

export function daysToExpiry(expiry, ts) {
  const day = engineDay(ts);
  if (!day || !expiry) return null;
  return Math.round((Date.parse(expiry) - Date.parse(day)) / 86400000);
}
