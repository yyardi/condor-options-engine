import { useState } from "react";
import { money, time, usePolling } from "./api.js";
import { ErrorState } from "./OverviewPage.jsx";
import StatusPill from "./components/StatusPill.jsx";

const FILTERS = [
  { key: "all", label: "All", match: () => true },
  { key: "open", label: "Open", match: (s) => ["NEW", "SENT", "ACKED", "PARTIAL", "CANCEL_REQUESTED"].includes(s) },
  { key: "filled", label: "Filled", match: (s) => s === "FILLED" },
  { key: "rejected", label: "Rejected", match: (s) => s === "REJECTED" || s === "RISK_REJECTED" },
  { key: "cancelled", label: "Cancelled", match: (s) => s === "CANCELLED" },
];

export default function OrdersPage({ strategyId }) {
  const { data, error } = usePolling(`/orders?strategy_id=${encodeURIComponent(strategyId)}`);
  const [filter, setFilter] = useState("all");

  if (error && !data) return <ErrorState what="orders" error={error} />;
  if (!data) return <div className="empty">Loading orders…</div>;

  const active = FILTERS.find((f) => f.key === filter);
  const rows = data.filter((o) => active.match(o.state));

  return (
    <section className="card">
      <header className="card-head">
        <div>
          <h2>Orders</h2>
          <p className="muted">Latest state of every order, newest first</p>
        </div>
        <div className="segmented" role="tablist" aria-label="Filter orders">
          {FILTERS.map((f) => {
            const count = data.filter((o) => f.match(o.state)).length;
            return (
              <button
                key={f.key}
                role="tab"
                aria-selected={filter === f.key}
                className={filter === f.key ? "active" : ""}
                onClick={() => setFilter(f.key)}
              >
                {f.label} <span className="count">{count}</span>
              </button>
            );
          })}
        </div>
      </header>
      {rows.length === 0 ? (
        <div className="empty">{data.length === 0 ? `No orders for ${strategyId}.` : "No orders match this filter."}</div>
      ) : (
        <table className="table">
          <thead>
            <tr>
              <th>Order</th>
              <th>Client ID</th>
              <th>State</th>
              <th className="num">Filled</th>
              <th className="num">Limit</th>
              <th className="num">Avg fill</th>
              <th>Reason</th>
              <th>Updated</th>
            </tr>
          </thead>
          <tbody>
            {rows.map((o) => (
              <tr key={o.order_id}>
                <td className="mono">{o.order_id}</td>
                <td className="mono muted">{o.client_order_id}</td>
                <td>
                  <StatusPill state={o.state} />
                </td>
                <td className="num">
                  {o.filled_qty}
                  {o.qty ? <span className="muted"> / {o.qty}</span> : null}
                </td>
                <td className="num">
                  {money(o.limit_price)}
                  {o.price_type ? <span className="muted"> {o.price_type.toLowerCase()}</span> : null}
                </td>
                <td className="num">{money(o.avg_price)}</td>
                <td>{o.reason ? <span className="code">{o.reason}</span> : <span className="muted">-</span>}</td>
                <td className="muted">{time(o.updated_ts)}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </section>
  );
}
