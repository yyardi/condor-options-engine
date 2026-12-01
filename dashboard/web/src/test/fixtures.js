import { vi } from "vitest";

// The iron condor from the CREATE_ORDER example in interface.md, as the API's
// /positions returns it: $2 wings, 0.40 net credit.
export const CONDOR = [
  { instrument: { underlying: "SPY", expiry: "2026-11-06", right: "P", strike: 628.0 }, qty: 1, avg_price: 0.8 },
  { instrument: { underlying: "SPY", expiry: "2026-11-06", right: "P", strike: 630.0 }, qty: -1, avg_price: 1.1 },
  { instrument: { underlying: "SPY", expiry: "2026-11-06", right: "C", strike: 670.0 }, qty: -1, avg_price: 0.65 },
  { instrument: { underlying: "SPY", expiry: "2026-11-06", right: "C", strike: 672.0 }, qty: 1, avg_price: 0.55 },
];

export const POSITIONS = {
  v: 1,
  ts: 1761436805000000000,
  strategy_id: "condor",
  positions: CONDOR,
  realized_pnl: 12.5,
};

export const EMPTY_POSITIONS = { v: 1, ts: 0, strategy_id: "condor", positions: [], realized_pnl: 0.0 };

function order(overrides) {
  return {
    order_id: "E-42",
    client_order_id: "condor-001",
    strategy_id: "condor",
    state: "FILLED",
    qty: 1,
    filled_qty: 1,
    limit_price: 0.4,
    price_type: "CREDIT",
    avg_price: 0.4,
    reason: null,
    created_ts: 1761436800000000000,
    updated_ts: 1761436805000000000,
    ...overrides,
  };
}

// Newest first, like /orders.
export const ORDERS = [
  order({ order_id: "E-44", client_order_id: "condor-003", state: "ACKED", filled_qty: 0, avg_price: null, updated_ts: 1761437000000000000 }),
  order({
    order_id: "E-43",
    client_order_id: "condor-002",
    state: "RISK_REJECTED",
    filled_qty: 0,
    avg_price: null,
    reason: "MAX_EXPOSURE",
    updated_ts: 1761436900000000000,
  }),
  order({}),
];

// Stubs fetch so each API path returns the given JSON. A route value that is an
// Error makes that request fail; an unknown path gets a 404.
export function mockApi(routes) {
  const calls = [];
  const fetchMock = vi.fn(async (url, init) => {
    const { pathname, search } = new URL(url);
    calls.push({ path: pathname + search, init });
    const key = Object.keys(routes).find((k) => (k.includes("?") ? pathname + search === k : pathname === k));
    if (key === undefined) return { ok: false, status: 404, json: async () => ({}) };
    const value = typeof routes[key] === "function" ? routes[key]({ pathname, search, init }) : routes[key];
    if (value instanceof Error) throw value;
    if (value && value.__status) return { ok: false, status: value.__status, json: async () => value.body ?? {} };
    return { ok: true, status: 200, json: async () => value };
  });
  vi.stubGlobal("fetch", fetchMock);
  return { fetchMock, calls };
}

// /pnl: one condor closed for +$25, a second for -$35.
export const PNL = {
  strategy_id: "condor",
  realized_pnl: -10.0,
  history: [
    { ts: 1761436805000000000, realized_pnl: 0.0 },
    { ts: 1761523200000000000, realized_pnl: 25.0 },
    { ts: 1762128000000000000, realized_pnl: 25.0 },
    { ts: 1762732800000000000, realized_pnl: -10.0 },
  ],
  trades: [
    {
      trade_id: 2,
      underlying: "SPY",
      expiry: "2026-12-18",
      legs: [
        { underlying: "SPY", expiry: "2026-12-18", right: "P", strike: 625.0, qty: 1, avg_price: 1.05 },
        { underlying: "SPY", expiry: "2026-12-18", right: "P", strike: 627.0, qty: -1, avg_price: 1.3 },
        { underlying: "SPY", expiry: "2026-12-18", right: "C", strike: 677.0, qty: 1, avg_price: 0.73 },
        { underlying: "SPY", expiry: "2026-12-18", right: "C", strike: 675.0, qty: -1, avg_price: 1.0 },
      ],
      qty: 1,
      entry_credit: 52.0,
      exit_debit: 87.0,
      realized_pnl: -35.0,
      closed_ts: 1762732800000000000,
    },
    {
      trade_id: 1,
      underlying: "SPY",
      expiry: "2026-11-06",
      legs: CONDOR.map((p) => ({ ...p.instrument, qty: p.qty, avg_price: p.avg_price })),
      qty: 1,
      entry_credit: 40.0,
      exit_debit: 15.0,
      realized_pnl: 25.0,
      closed_ts: 1761523200000000000,
    },
  ],
};

export const EMPTY_PNL = { strategy_id: "condor", realized_pnl: 0.0, history: [], trades: [] };
