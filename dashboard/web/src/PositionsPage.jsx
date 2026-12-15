import { isExpired } from "./account.js";
import { money, shortDate, signedMoney, strike, usePolling } from "./api.js";
import { ErrorState } from "./OverviewPage.jsx";

export default function PositionsPage({ strategyId }) {
  const { data, error } = usePolling(`/positions?strategy_id=${encodeURIComponent(strategyId)}`);

  if (error && !data) return <ErrorState what="positions" error={error} />;
  if (!data) return <div className="empty">Loading positions…</div>;

  // Sort puts then calls, by strike, so a condor reads left wing to right wing.
  const rows = [...data.positions].sort(
    (a, b) =>
      (a.instrument.right ?? "").localeCompare(b.instrument.right ?? "") * -1 ||
      (a.instrument.strike ?? 0) - (b.instrument.strike ?? 0)
  );

  const expiredCount = rows.filter((p) => isExpired(p, data.ts)).length;
  const live = rows.length - expiredCount;

  return (
    <section className="card">
      <header className="card-head">
        <div>
          <h2>Open positions</h2>
          <p className="muted">
            {live} {live === 1 ? "leg" : "legs"} · realized P&amp;L {signedMoney(data.realized_pnl)}
            {expiredCount > 0 && ` · ${expiredCount} expired, not settled`}
          </p>
        </div>
      </header>
      {rows.length === 0 ? (
        <div className="empty">No open positions for {strategyId}.</div>
      ) : (
        <table className="table">
          <thead>
            <tr>
              <th>Contract</th>
              <th>Expiry</th>
              <th>Side</th>
              <th className="num">Strike</th>
              <th className="num">Qty</th>
              <th className="num">Avg price</th>
              <th className="num">Premium</th>
            </tr>
          </thead>
          <tbody>
            {rows.map((p) => {
              const i = p.instrument;
              const type = i.right === "C" ? "Call" : i.right === "P" ? "Put" : "Stock";
              const mult = i.right ? 100 : 1;
              const premium = -p.qty * mult * p.avg_price;
              return (
                <tr key={`${i.underlying}-${i.expiry}-${i.right}-${i.strike}`}>
                  <td>
                    <div className="contract">
                      <span className="ticker">{i.underlying}</span>
                      <span className={`tag tag-${type.toLowerCase()}`}>{type}</span>
                    </div>
                  </td>
                  <td className="muted">
                    {shortDate(i.expiry)}
                    {isExpired(p, data.ts) && <span className="tag tag-expired">Expired</span>}
                  </td>
                  <td>
                    <span className={`side ${p.qty < 0 ? "side-short" : "side-long"}`}>{p.qty < 0 ? "Short" : "Long"}</span>
                  </td>
                  <td className="num">{strike(i.strike)}</td>
                  <td className="num">{p.qty > 0 ? `+${p.qty}` : p.qty}</td>
                  <td className="num">{money(p.avg_price)}</td>
                  <td className={`num ${premium >= 0 ? "tone-good" : "tone-bad"}`}>{signedMoney(premium)}</td>
                </tr>
              );
            })}
          </tbody>
        </table>
      )}
    </section>
  );
}
