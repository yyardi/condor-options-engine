import { money, signedMoney, time, usePolling } from "./api.js";
import PayoffChart from "./components/PayoffChart.jsx";
import StatCard from "./components/StatCard.jsx";
import StatusPill from "./components/StatusPill.jsx";
import { analyze } from "./payoff.js";

const OPEN_STATES = new Set(["NEW", "SENT", "ACKED", "PARTIAL", "CANCEL_REQUESTED"]);

export default function OverviewPage({ strategyId, onOpenOrders }) {
  const q = encodeURIComponent(strategyId);
  const pos = usePolling(`/positions?strategy_id=${q}`);
  const ord = usePolling(`/orders?strategy_id=${q}&limit=5`);

  if (pos.error && !pos.data) return <ErrorState what="positions" error={pos.error} />;
  if (!pos.data) return <div className="empty">Loading…</div>;

  const positions = pos.data.positions;
  const a = analyze(positions);
  const orders = ord.data ?? [];
  const open = orders.filter((o) => OPEN_STATES.has(o.state)).length;

  return (
    <div className="stack">
      <div className="stats">
        <StatCard
          label="Realized P&L"
          value={signedMoney(pos.data.realized_pnl)}
          tone={pos.data.realized_pnl > 0 ? "good" : pos.data.realized_pnl < 0 ? "bad" : undefined}
          footnote={`Updated ${time(pos.data.ts)}`}
        />
        <StatCard
          label="Net credit"
          value={a ? signedMoney(a.netCredit) : "-"}
          footnote={a ? `${positions.length} open legs` : "No open legs"}
        />
        <StatCard
          label="Max profit at expiry"
          value={a ? (a.maxProfit === null ? "Unlimited" : signedMoney(a.maxProfit)) : "-"}
          tone={a ? "good" : undefined}
          footnote={a ? (a.breakevens.length ? `Breakevens ${a.breakevens.map(money).join(" / ")}` : "No breakeven") : undefined}
        />
        <StatCard
          label="Max loss at expiry"
          value={a ? (a.maxLoss === null ? "Unlimited" : signedMoney(a.maxLoss)) : "-"}
          tone={a ? "bad" : undefined}
          footnote={a && a.maxLoss === null ? "Undefined risk" : a ? "Defined risk" : undefined}
        />
      </div>

      <section className="card">
        <header className="card-head">
          <div>
            <h2>Payoff at expiry</h2>
            <p className="muted">
              {a && a.breakevens.length
                ? `Breakevens at ${a.breakevens.map(money).join(" and ")}`
                : "Profit and loss across underlying prices"}
            </p>
          </div>
        </header>
        {a ? <PayoffChart positions={positions} analysis={a} /> : <div className="empty">No open positions for {strategyId}.</div>}
      </section>

      <section className="card">
        <header className="card-head">
          <div>
            <h2>Recent orders</h2>
            <p className="muted">{open ? `${open} open` : "No open orders"}</p>
          </div>
          <button className="btn" onClick={onOpenOrders}>
            View all
          </button>
        </header>
        {orders.length === 0 ? (
          <div className="empty">No orders yet.</div>
        ) : (
          <table className="table">
            <thead>
              <tr>
                <th>Order</th>
                <th>Client ID</th>
                <th>State</th>
                <th>Updated</th>
              </tr>
            </thead>
            <tbody>
              {orders.map((o) => (
                <tr key={o.order_id}>
                  <td className="mono">{o.order_id}</td>
                  <td className="mono muted">{o.client_order_id}</td>
                  <td>
                    <StatusPill state={o.state} />
                  </td>
                  <td className="muted">{time(o.updated_ts)}</td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </section>
    </div>
  );
}

export function ErrorState({ what, error }) {
  return (
    <div className="card empty error-state">
      <strong>Can't load {what}</strong>
      <span className="muted">
        {error}. Check that the API is running on port 8000 (see dashboard/README.md).
      </span>
    </div>
  );
}
