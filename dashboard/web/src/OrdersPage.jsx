import { money, time, usePolling } from "./api.js";

const TERMINAL_BAD = new Set(["RISK_REJECTED", "REJECTED", "CANCELLED"]);

export default function OrdersPage({ strategyId }) {
  const { data, error } = usePolling(`/orders?strategy_id=${encodeURIComponent(strategyId)}`);

  if (error && !data) return <p className="error">Could not load orders: {error}. Is the API running?</p>;
  if (!data) return <p>Loading orders…</p>;
  if (data.length === 0) return <p>No orders for {strategyId}.</p>;

  return (
    <section>
      {error && <p className="error">Refresh failed: {error}</p>}
      <table>
        <thead>
          <tr>
            <th>Order</th>
            <th>Client ID</th>
            <th>State</th>
            <th className="num">Filled</th>
            <th className="num">Limit</th>
            <th className="num">Avg price</th>
            <th>Reason</th>
            <th>Updated</th>
          </tr>
        </thead>
        <tbody>
          {data.map((o) => (
            <tr key={o.order_id}>
              <td className="mono">{o.order_id}</td>
              <td className="mono">{o.client_order_id}</td>
              <td>
                <span className={`state ${o.state === "FILLED" ? "good" : TERMINAL_BAD.has(o.state) ? "bad" : ""}`}>
                  {o.state}
                </span>
              </td>
              <td className="num">
                {o.filled_qty}
                {o.qty ? ` / ${o.qty}` : ""}
              </td>
              <td className="num">
                {money(o.limit_price)}
                {o.price_type ? ` ${o.price_type.toLowerCase()}` : ""}
              </td>
              <td className="num">{money(o.avg_price)}</td>
              <td>{o.reason ?? ""}</td>
              <td>{time(o.updated_ts)}</td>
            </tr>
          ))}
        </tbody>
      </table>
    </section>
  );
}
