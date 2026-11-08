import { money, time, usePolling } from "./api.js";

export default function PositionsPage({ strategyId }) {
  const { data, error } = usePolling(`/positions?strategy_id=${encodeURIComponent(strategyId)}`);

  if (error && !data) return <p className="error">Could not load positions: {error}. Is the API running?</p>;
  if (!data) return <p>Loading positions…</p>;

  return (
    <section>
      <p className="meta">
        Realized P&amp;L <strong>{money(data.realized_pnl)}</strong> · last update {time(data.ts)}
        {error && <span className="error"> · refresh failed: {error}</span>}
      </p>
      {data.positions.length === 0 ? (
        <p>No open positions for {strategyId}.</p>
      ) : (
        <table>
          <thead>
            <tr>
              <th>Underlying</th>
              <th>Expiry</th>
              <th>Type</th>
              <th className="num">Strike</th>
              <th className="num">Qty</th>
              <th className="num">Avg price</th>
            </tr>
          </thead>
          <tbody>
            {data.positions.map((p) => {
              const i = p.instrument;
              return (
                <tr key={`${i.underlying}-${i.expiry}-${i.right}-${i.strike}`}>
                  <td>{i.underlying}</td>
                  <td>{i.expiry ?? "-"}</td>
                  <td>{i.right === "C" ? "Call" : i.right === "P" ? "Put" : "Stock"}</td>
                  <td className="num">{i.strike ?? "-"}</td>
                  <td className={`num ${p.qty < 0 ? "short" : "long"}`}>{p.qty}</td>
                  <td className="num">{money(p.avg_price)}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      )}
    </section>
  );
}
