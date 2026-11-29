import { render, screen, within } from "@testing-library/react";
import { describe, expect, it } from "vitest";
import PositionsPage from "../PositionsPage.jsx";
import { EMPTY_POSITIONS, POSITIONS, mockApi } from "./fixtures.js";

function bodyRows() {
  return within(screen.getByRole("table")).getAllByRole("row").slice(1); // skip the header row
}

describe("PositionsPage", () => {
  it("lists every leg, puts first, each wing by strike", async () => {
    mockApi({ "/positions": POSITIONS });
    render(<PositionsPage strategyId="condor" />);
    await screen.findByRole("table");
    const strikes = bodyRows().map((r) => within(r).getAllByRole("cell")[3].textContent);
    expect(strikes).toEqual(["628", "630", "670", "672"]);
    expect(screen.getByText("4 legs · realized P&L +$12.50")).toBeInTheDocument();
  });

  it("shows side, signed qty and the premium each leg paid or collected", async () => {
    mockApi({ "/positions": POSITIONS });
    render(<PositionsPage strategyId="condor" />);
    await screen.findByRole("table");
    const shortPut = bodyRows()[1];
    const cells = within(shortPut).getAllByRole("cell").map((c) => c.textContent);
    // Contract, Expiry, Side, Strike, Qty, Avg price, Premium
    expect(cells[0]).toBe("SPYPut");
    expect(cells[1]).toBe("Nov 6, 2026");
    expect(cells[2]).toBe("Short");
    expect(cells[4]).toBe("-1");
    expect(cells[5]).toBe("$1.10");
    expect(cells[6]).toBe("+$110.00"); // short 1 contract at 1.10 collects $110

    const longPut = within(bodyRows()[0]).getAllByRole("cell").map((c) => c.textContent);
    expect(longPut[2]).toBe("Long");
    expect(longPut[4]).toBe("+1");
    expect(longPut[6]).toBe("−$80.00");
  });

  it("premiums add up to the net credit", async () => {
    mockApi({ "/positions": POSITIONS });
    render(<PositionsPage strategyId="condor" />);
    await screen.findByRole("table");
    const total = bodyRows()
      .map((r) => within(r).getAllByRole("cell")[6].textContent.replace("−", "-").replace(/[$,+]/g, ""))
      .reduce((s, v) => s + Number(v), 0);
    expect(total).toBeCloseTo(40, 6);
  });

  it("says so when there are no open positions", async () => {
    mockApi({ "/positions": EMPTY_POSITIONS });
    render(<PositionsPage strategyId="condor" />);
    expect(await screen.findByText("No open positions for condor.")).toBeInTheDocument();
    expect(screen.queryByRole("table")).not.toBeInTheDocument();
  });

  it("shows an error card when the API fails", async () => {
    mockApi({ "/positions": { __status: 503 } });
    render(<PositionsPage strategyId="condor" />);
    expect(await screen.findByText("Can't load positions")).toBeInTheDocument();
    expect(screen.getByText(/HTTP 503/)).toBeInTheDocument();
  });
});
