import { useState } from "react";
import OrdersPage from "./OrdersPage.jsx";
import OverviewPage from "./OverviewPage.jsx";
import PnlPage from "./PnlPage.jsx";
import PositionsPage from "./PositionsPage.jsx";
import { usePolling } from "./api.js";
import { LogoMark, OrdersIcon, OverviewIcon, PnlIcon, PositionsIcon } from "./components/Icons.jsx";
import KillSwitch from "./components/KillSwitch.jsx";

const PAGES = [
  { key: "overview", label: "Overview", icon: OverviewIcon },
  { key: "positions", label: "Positions", icon: PositionsIcon },
  { key: "orders", label: "Orders", icon: OrdersIcon },
  { key: "pnl", label: "P&L", icon: PnlIcon },
];

function ConnectionStatus() {
  const { data, error } = usePolling("/health", 5000);
  let tone = "pending";
  let text = "Connecting";
  if (error) {
    tone = "down";
    text = "API offline";
  } else if (data) {
    tone = data.db === "ok" ? "up" : "warn";
    text = data.db === "ok" ? "Live" : "Database offline";
  }
  return (
    <span className={`status status-${tone}`} role="status">
      <span className="dot" />
      {text}
    </span>
  );
}

export default function App() {
  const [page, setPage] = useState("overview");
  // One strategy runs at a time. Another id can be viewed with ?strategy=<id>.
  const strategyId = new URLSearchParams(window.location.search).get("strategy")?.trim() || "condor";
  const current = PAGES.find((p) => p.key === page);

  return (
    <div className="shell">
      <aside className="sidebar">
        <div className="brand">
          <LogoMark />
          <span>Condor</span>
        </div>
        <div className="nav-label">Menu</div>
        <nav>
          {PAGES.map(({ key, label, icon: Icon }) => (
            <button
              key={key}
              className={`nav-item ${page === key ? "active" : ""}`}
              aria-current={page === key ? "page" : undefined}
              onClick={() => setPage(key)}
            >
              <Icon />
              {label}
            </button>
          ))}
        </nav>
        <div className="sidebar-foot">
          <ConnectionStatus />
          <span className="muted small">CS222 · Team 3</span>
        </div>
      </aside>

      <div className="main">
        <header className="topbar">
          <h1>{current.label}</h1>
          <div className="topbar-actions">
            <span className="strategy" title="The strategy whose orders and positions are shown">
              <span>Strategy</span>
              <span className="strategy-id">{strategyId}</span>
            </span>
            <KillSwitch />
          </div>
        </header>
        <main className="content">
          {page === "overview" && <OverviewPage strategyId={strategyId} onOpenOrders={() => setPage("orders")} />}
          {page === "positions" && <PositionsPage strategyId={strategyId} />}
          {page === "orders" && <OrdersPage strategyId={strategyId} />}
          {page === "pnl" && <PnlPage strategyId={strategyId} />}
        </main>
      </div>
    </div>
  );
}
