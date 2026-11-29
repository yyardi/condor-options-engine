import { render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { describe, expect, it } from "vitest";
import OrdersPage from "../OrdersPage.jsx";
import { ORDERS, mockApi } from "./fixtures.js";

function orderIds() {
  return within(screen.getByRole("table"))
    .getAllByRole("row")
    .slice(1)
    .map((r) => within(r).getAllByRole("cell")[0].textContent);
}

function pillTexts() {
  return [...document.querySelectorAll("tbody .pill")].map((p) => p.textContent);
}

describe("OrdersPage", () => {
  it("shows every order newest first with its state, fill and reason", async () => {
    mockApi({ "/orders": ORDERS });
    render(<OrdersPage strategyId="condor" />);
    await screen.findByRole("table");
    expect(orderIds()).toEqual(["E-44", "E-43", "E-42"]);
    expect(pillTexts()).toEqual(["Acked", "Risk rejected", "Filled"]);
    expect(screen.getByText("MAX_EXPOSURE")).toHaveClass("code");
  });

  it("counts orders on each filter tab", async () => {
    mockApi({ "/orders": ORDERS });
    render(<OrdersPage strategyId="condor" />);
    await screen.findByRole("table");
    const tabs = screen.getAllByRole("tab").map((t) => t.textContent);
    expect(tabs).toEqual(["All 3", "Open 1", "Filled 1", "Rejected 1", "Cancelled 0"]);
    expect(screen.getByRole("tab", { name: "All 3" })).toHaveAttribute("aria-selected", "true");
  });

  it("filters by tab", async () => {
    mockApi({ "/orders": ORDERS });
    render(<OrdersPage strategyId="condor" />);
    await screen.findByRole("table");

    await userEvent.click(screen.getByRole("tab", { name: /^Filled/ }));
    expect(orderIds()).toEqual(["E-42"]);
    expect(screen.getByRole("tab", { name: /^Filled/ })).toHaveAttribute("aria-selected", "true");

    await userEvent.click(screen.getByRole("tab", { name: /^Rejected/ }));
    expect(orderIds()).toEqual(["E-43"]);

    await userEvent.click(screen.getByRole("tab", { name: /^Open/ }));
    expect(orderIds()).toEqual(["E-44"]);

    await userEvent.click(screen.getByRole("tab", { name: /^Cancelled/ }));
    expect(screen.getByText("No orders match this filter.")).toBeInTheDocument();
  });

  it("shows limit price with credit or debit, and the filled quantity", async () => {
    mockApi({ "/orders": ORDERS });
    render(<OrdersPage strategyId="condor" />);
    await screen.findByRole("table");
    const filled = within(screen.getByRole("table")).getAllByRole("row")[3];
    const cells = within(filled).getAllByRole("cell").map((c) => c.textContent);
    expect(cells[3]).toBe("1 / 1");
    expect(cells[4]).toBe("$0.40 credit");
    expect(cells[5]).toBe("$0.40");
  });

  it("requests only the selected strategy", async () => {
    const { calls } = mockApi({ "/orders": [] });
    render(<OrdersPage strategyId="other" />);
    expect(await screen.findByText("No orders for other.")).toBeInTheDocument();
    expect(calls[0].path).toBe("/orders?strategy_id=other");
  });
});
