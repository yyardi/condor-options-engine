import { useState } from "react";
import OrdersPage from "./OrdersPage.jsx";
import PositionsPage from "./PositionsPage.jsx";

const PAGES = { positions: "Positions", orders: "Orders" };

export default function App() {
  const [page, setPage] = useState("positions");
  const [strategyInput, setStrategyInput] = useState("condor");
  const strategyId = strategyInput.trim() || "condor";

  return (
    <main>
      <header>
        <h1>Condor Dashboard</h1>
        <label>
          Strategy{" "}
          <input value={strategyInput} onChange={(e) => setStrategyInput(e.target.value)} />
        </label>
      </header>
      <nav>
        {Object.entries(PAGES).map(([key, label]) => (
          <button key={key} className={page === key ? "active" : ""} onClick={() => setPage(key)}>
            {label}
          </button>
        ))}
      </nav>
      {page === "positions" ? <PositionsPage strategyId={strategyId} /> : <OrdersPage strategyId={strategyId} />}
    </main>
  );
}
