import { ACCOUNT_EQUITY, accountValue, daysToExpiry, isExpired, percent, tradeStats } from "./account.js";
import { money, shortDate, signedMoney, time, usePolling } from "./api.js";
import PnlChart from "./components/PnlChart.jsx";
import PayoffChart from "./components/PayoffChart.jsx";
import StatCard from "./components/StatCard.jsx";
import StatusPill from "./components/StatusPill.jsx";
import { analyze } from "./payoff.js";

const OPEN_STATES = new Set(["NEW", "SENT", "ACKED", "PARTIAL", "CANCEL_REQUESTED"]);

export default function OverviewPage({ strategyId, onOpenOrders }) {
  const q = encodeURIComponent(strategyId);
  const pos = usePolling(`/positions?strategy_id=${q}`);
  const ord = usePolling(`/orders?strategy_id=${q}&limit=5`);
  const pnl = usePolling(`/pnl?strategy_id=${q}`);

  if (pos.error && !pos.data) return <ErrorState what="positions" error={pos.error} />;
  if (!pos.data) return <div className="empty">Loading…</div>;

  const expired = pos.data.positions.filter((p) => isExpired(p, pos.data.ts));
  const positions = pos.data.positions.filter((p) => !isExpired(p, pos.data.ts));
  const a = analyze(positions);
  const realized = pos.data.realized_pnl;
  const account = accountValue(realized);
  const trades = tradeStats(pnl.data?.trades ?? []);
  const history = pnl.data?.history ?? [];
  const expiry = positions.find((p) => p.instrument.expiry)?.instrument.expiry;
  const daysLeft = daysToExpiry(expiry, pos.data.ts);
  const orders = ord.data ?? [];
  const open = orders.filter((o) => OPEN_STATES.has(o.state)).length;

  return (
    <div className="stack">
      <div className="stats">
        <StatCard
          label="Account value"
          value={money(account.value)}
          footnote={`Started at ${money(ACCOUNT_EQUITY)} · realized only`}
        />
        <StatCard
          label="Realized P&L"
          value={signedMoney(realized)}
          tone={realized > 0 ? "good" : realized < 0 ? "bad" : undefined}
          footnote={`${percent(account.returnPct)} return · as of ${time(pos.data.ts)}`}
        />
        <StatCard
          label="Win rate"
          value={trades.winRate === null ? "-" : `${Math.round(trades.winRate * 100)}%`}
          footnote={trades.count ? `${trades.wins} of ${trades.count} closed trades` : "No closed trades yet"}
        />
        <StatCard
          label="Capital at risk"
          value={a && a.maxLoss !== null ? money(Math.abs(a.maxLoss)) : a ? "Unlimited" : money(0)}
          footnote={
            a && a.maxLoss !== null
              ? `${((Math.abs(a.maxLoss) / account.value) * 100).toFixed(1)}% of the account`
              : a
                ? "Undefined risk"
                : "No open positions"
          }
        />
      </div>

      {history.length > 1 && (
        <section className="card">
          <header className="card-head">
            <div>
              <h2>Realized P&amp;L over time</h2>
              <p className="muted">Steps up or down each time a position closes</p>
            </div>
          </header>
          <PnlChart history={history} />
        </section>
      )}

      <div className="stats">
        <StatCard
          label="Open position"
          value={expiry ? shortDate(expiry) : "-"}
          footnote={expiry ? (daysLeft === null ? "Expiry" : `Expires in ${daysLeft} days`) : "Nothing open"}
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
        {expired.length > 0 && (
          <p className="muted note">
            {expired.length} expired {expired.length === 1 ? "leg is" : "legs are"} left out. The simulated broker does not settle
            expiries yet, so they stay on the Positions page.
          </p>
        )}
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
