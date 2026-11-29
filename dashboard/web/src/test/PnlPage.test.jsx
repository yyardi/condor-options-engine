import { render, screen, within } from "@testing-library/react";
import { describe, expect, it } from "vitest";
import PnlPage, { strikesLabel, summarize } from "../PnlPage.jsx";
import { EMPTY_PNL, PNL, mockApi } from "./fixtures.js";

function card(label) {
  return screen.getByText(label, { selector: ".stat-label" }).closest(".stat");
}

describe("PnlPage", () => {
  it("summarizes realized P&L and the closed condors", async () => {
    mockApi({ "/pnl": PNL });
    render(<PnlPage strategyId="condor" />);
    expect(await screen.findByText("Realized P&L", { selector: ".stat-label" })).toBeInTheDocument();
    expect(within(card("Realized P&L")).getByText("−$10.00")).toBeInTheDocument();
    expect(within(card("Closed condors")).getByText("2")).toBeInTheDocument();
    expect(within(card("Closed condors")).getByText("1 won · 1 lost")).toBeInTheDocument();
    expect(within(card("Win rate")).getByText("50%")).toBeInTheDocument();
    expect(within(card("Win rate")).getByText("Best +$25.00 · worst −$35.00")).toBeInTheDocument();
    expect(within(card("Average per condor")).getByText("−$5.00")).toBeInTheDocument();
  });

  it("draws the cumulative curve with a point per update", async () => {
    mockApi({ "/pnl": PNL });
    render(<PnlPage strategyId="condor" />);
    const chart = await screen.findByRole("img", { name: /cumulative realized/i });
    expect(chart.querySelectorAll("circle.point")).toHaveLength(4);
    // Ends below zero, so the line is drawn in the loss color.
    expect(chart.querySelector("path.curve")).toHaveClass("curve-bad");
  });

  it("lists each closed condor with strikes, credit, debit and P&L, newest first", async () => {
    mockApi({ "/pnl": PNL });
    render(<PnlPage strategyId="condor" />);
    const rows = within(await screen.findByRole("table")).getAllByRole("row").slice(1);
    const cells = rows.map((r) => within(r).getAllByRole("cell").map((c) => c.textContent));
    // Closed, Expiry, Strikes, Qty, Credit in, Paid to close, Realized P&L
    expect(cells[0].slice(1)).toEqual(["SPYDec 18, 2026", "625/627 P · 675/677 C", "1", "$52.00", "$87.00", "−$35.00"]);
    expect(cells[1].slice(1)).toEqual(["SPYNov 6, 2026", "628/630 P · 670/672 C", "1", "$40.00", "$15.00", "+$25.00"]);
    expect(within(rows[1]).getByText("+$25.00")).toHaveClass("tone-good");
    expect(within(rows[0]).getByText("−$35.00")).toHaveClass("tone-bad");
  });

  it("credit minus paid to close equals realized P&L on every row", async () => {
    mockApi({ "/pnl": PNL });
    render(<PnlPage strategyId="condor" />);
    await screen.findByRole("table");
    for (const t of PNL.trades) expect(t.entry_credit - t.exit_debit).toBeCloseTo(t.realized_pnl, 9);
  });

  it("shows empty states before anything has traded", async () => {
    mockApi({ "/pnl": EMPTY_PNL });
    render(<PnlPage strategyId="condor" />);
    expect(await screen.findByText("No P&L yet for condor.")).toBeInTheDocument();
    expect(screen.getByText("No closed condors yet.")).toBeInTheDocument();
    expect(within(card("Win rate")).getByText("-")).toBeInTheDocument();
  });

  it("requests the selected strategy and reports API errors", async () => {
    const { calls } = mockApi({ "/pnl": { __status: 503 } });
    render(<PnlPage strategyId="spy puts" />);
    expect(await screen.findByText("Can't load P&L")).toBeInTheDocument();
    expect(calls[0].path).toBe("/pnl?strategy_id=spy%20puts");
  });
});

describe("P&L helpers", () => {
  it("labels a condor's strikes by wing", () => {
    expect(strikesLabel(PNL.trades[1].legs)).toBe("628/630 P · 670/672 C");
  });

  it("labels a put spread with just the put wing", () => {
    expect(strikesLabel([{ right: "P", strike: 630 }, { right: "P", strike: 628 }])).toBe("628/630 P");
  });

  it("summarize handles no trades", () => {
    expect(summarize([])).toMatchObject({ count: 0, winRate: null, average: null, best: null, worst: null });
  });

  it("summarize counts a scratch trade as neither win nor loss", () => {
    expect(summarize([{ realized_pnl: 0 }, { realized_pnl: 10 }])).toMatchObject({ wins: 1, losses: 0, winRate: 0.5 });
  });
});

describe("P&L chart axis", () => {
  it("picks a label precise enough for the span", async () => {
    const { axisFormat } = await import("../components/PnlChart.jsx");
    expect(axisFormat(30 * 1000)).toHaveProperty("second");
    expect(axisFormat(6 * 3600 * 1000)).not.toHaveProperty("second");
    expect(axisFormat(10 * 24 * 3600 * 1000)).toHaveProperty("month");
  });

  it("never repeats a tick label", async () => {
    mockApi({ "/pnl": { ...PNL, history: PNL.history.map((h, i) => ({ ...h, ts: 1761436805000000000 + i * 2e9 })) } });
    render(<PnlPage strategyId="condor" />);
    const chart = await screen.findByRole("img", { name: /cumulative realized/i });
    const labels = [...chart.querySelectorAll("text.tick")].map((t) => t.textContent).filter((t) => !t.includes("$"));
    expect(labels.length).toBeGreaterThan(1);
    expect(new Set(labels).size).toBe(labels.length);
  });
});
