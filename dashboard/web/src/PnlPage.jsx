import { maxDrawdown, percent, tradeStats } from "./account.js";
import { money, shortDate, signedMoney, strike, time, usePolling } from "./api.js";
import PnlChart from "./components/PnlChart.jsx";
import StatCard from "./components/StatCard.jsx";
import { ErrorState } from "./OverviewPage.jsx";

// "628/630 P · 670/672 C": each wing's strikes, low to high.
export function strikesLabel(legs) {
  const wing = (right) =>
    legs
      .filter((l) => l.right === right)
      .map((l) => l.strike)
      .sort((a, b) => a - b)
      .map(strike)
      .join("/");
  return [
    ["P", wing("P")],
    ["C", wing("C")],
  ]
    .filter(([, s]) => s)
    .map(([r, s]) => `${s} ${r}`)
    .join(" · ");
}

export function summarize(trades) {
  const wins = trades.filter((t) => t.realized_pnl > 0).length;
  const losses = trades.filter((t) => t.realized_pnl < 0).length;
  const total = trades.reduce((s, t) => s + t.realized_pnl, 0);
  const pnls = trades.map((t) => t.realized_pnl);
  return {
    count: trades.length,
    wins,
    losses,
    winRate: trades.length ? wins / trades.length : null,
    average: trades.length ? Math.round((total / trades.length) * 100) / 100 : null,
    best: trades.length ? Math.max(...pnls) : null,
    worst: trades.length ? Math.min(...pnls) : null,
  };
}

function tone(v) {
  return v > 0 ? "good" : v < 0 ? "bad" : undefined;
}

export default function PnlPage({ strategyId }) {
  const { data, error } = usePolling(`/pnl?strategy_id=${encodeURIComponent(strategyId)}`);

  if (error && !data) return <ErrorState what="P&L" error={error} />;
  if (!data) return <div className="empty">Loading P&amp;L…</div>;

  const s = summarize(data.trades);
  const t = tradeStats(data.trades);
  const dd = maxDrawdown(data.history);

  return (
    <div className="stack">
      <div className="stats">
        <StatCard
          label="Realized P&L"
          value={signedMoney(data.realized_pnl)}
          tone={tone(data.realized_pnl)}
          footnote={data.history.length ? `Updated ${time(data.history[data.history.length - 1].ts)}` : "No updates yet"}
        />
        <StatCard
          label="Closed condors"
          value={String(s.count)}
          footnote={s.count ? `${s.wins} won · ${s.losses} lost` : "None closed yet"}
        />
        <StatCard
          label="Win rate"
          value={s.winRate === null ? "-" : `${Math.round(s.winRate * 100)}%`}
          footnote={s.count ? `Best ${signedMoney(s.best)} · worst ${signedMoney(s.worst)}` : undefined}
        />
        <StatCard
          label="Average per condor"
          value={s.average === null ? "-" : signedMoney(s.average)}
          tone={s.average === null ? undefined : tone(s.average)}
          footnote={s.count ? "Realized P&L / closed condors" : undefined}
        />
      </div>

      <div className="stats">
        <StatCard
          label="Profit factor"
          value={t.profitFactor === null ? "-" : t.profitFactor.toFixed(1)}
          footnote="Dollars won per dollar lost"
        />
        <StatCard label="Average win" value={t.avgWin === null ? "-" : signedMoney(t.avgWin)} tone={t.avgWin ? "good" : undefined} footnote={`${t.wins} winning ${t.wins === 1 ? "trade" : "trades"}`} />
        <StatCard label="Average loss" value={t.avgLoss === null ? "-" : signedMoney(t.avgLoss)} tone={t.avgLoss ? "bad" : undefined} footnote={`${t.losses} losing ${t.losses === 1 ? "trade" : "trades"}`} />
        <StatCard
          label="Max drawdown"
          value={dd.dollars ? signedMoney(dd.dollars) : money(0)}
          tone={dd.dollars ? "bad" : undefined}
          footnote={dd.dollars ? `${percent(dd.pct)} of the account, realized` : "No fall from a high yet"}
        />
      </div>

      <section className="card">
        <header className="card-head">
          <div>
            <h2>Cumulative realized P&amp;L</h2>
            <p className="muted">From strategy_pnl, one point per position update from the engine</p>
          </div>
        </header>
        {data.history.length ? (
          <PnlChart history={data.history} />
        ) : (
          <div className="empty">No P&amp;L yet for {strategyId}.</div>
        )}
      </section>

      <section className="card">
        <header className="card-head">
          <div>
            <h2>Closed condors</h2>
            <p className="muted">Realized P&amp;L of each close, newest first</p>
          </div>
        </header>
        {data.trades.length === 0 ? (
          <div className="empty">No closed condors yet.</div>
        ) : (
          <table className="table">
            <thead>
              <tr>
                <th>Closed</th>
                <th>Expiry</th>
                <th>Strikes</th>
                <th className="num">Qty</th>
                <th className="num">Credit in</th>
                <th className="num">Paid to close</th>
                <th className="num">Realized P&amp;L</th>
              </tr>
            </thead>
            <tbody>
              {data.trades.map((t) => (
                <tr key={t.trade_id}>
                  <td className="muted">{time(t.closed_ts)}</td>
                  <td>
                    <div className="contract">
                      {t.underlying && <span className="ticker">{t.underlying}</span>}
                      <span className="muted">{shortDate(t.expiry)}</span>
                    </div>
                  </td>
                  <td className="mono">{strikesLabel(t.legs) || "-"}</td>
                  <td className="num">{t.qty}</td>
                  <td className="num">{money(t.entry_credit)}</td>
                  <td className="num">{money(t.exit_debit)}</td>
                  <td className={`num strong tone-${tone(t.realized_pnl) ?? "flat"}`}>{signedMoney(t.realized_pnl)}</td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </section>
    </div>
  );
}
