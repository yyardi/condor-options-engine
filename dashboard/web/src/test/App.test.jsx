import { render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { describe, expect, it } from "vitest";
import App from "../App.jsx";
import { ORDERS, PNL, POSITIONS, mockApi } from "./fixtures.js";

const HEALTHY = { status: "ok", db: "ok" };

describe("App", () => {
  it("opens on the Overview page", async () => {
    mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);
    expect(screen.getByRole("heading", { level: 1, name: "Overview" })).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Overview" })).toHaveAttribute("aria-current", "page");
    expect(await screen.findByText("Realized P&L")).toBeInTheDocument();
  });

  it("switches pages from the sidebar", async () => {
    mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);

    await userEvent.click(screen.getByRole("button", { name: "Positions" }));
    expect(screen.getByRole("heading", { level: 1, name: "Positions" })).toBeInTheDocument();
    expect(await screen.findByText("Open positions")).toBeInTheDocument();

    await userEvent.click(screen.getByRole("button", { name: "Orders" }));
    expect(screen.getByRole("heading", { level: 1, name: "Orders" })).toBeInTheDocument();
    expect(await screen.findByRole("tablist", { name: "Filter orders" })).toBeInTheDocument();
  });

  it("opens the P&L page from the sidebar", async () => {
    mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS, "/pnl": PNL });
    render(<App />);
    await userEvent.click(screen.getByRole("button", { name: "P&L" }));
    expect(screen.getByRole("heading", { level: 1, name: "P&L" })).toBeInTheDocument();
    expect(await screen.findByText("Closed condors", { selector: "h2" })).toBeInTheDocument();
  });

  it("has the kill switch in the top bar on every page", async () => {
    mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS, "/pnl": PNL });
    render(<App />);
    for (const page of ["Overview", "Positions", "Orders", "P&L"]) {
      await userEvent.click(screen.getByRole("button", { name: page }));
      expect(screen.getByRole("button", { name: "Kill switch" })).toBeInTheDocument();
    }
  });

  it("View all on the Overview opens the Orders page", async () => {
    mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);
    await userEvent.click(await screen.findByRole("button", { name: "View all" }));
    expect(screen.getByRole("heading", { level: 1, name: "Orders" })).toBeInTheDocument();
  });

  it("shows the strategy as a label and asks the API for it", async () => {
    const { calls } = mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);
    await screen.findByText("Realized P&L");
    expect(screen.queryByRole("textbox")).not.toBeInTheDocument();
    expect(screen.getByText("condor", { selector: ".strategy-id" })).toBeInTheDocument();
    expect(calls.some((c) => c.path === "/positions?strategy_id=condor")).toBe(true);
  });

  it("views another strategy from ?strategy= in the URL", async () => {
    window.history.pushState({}, "", "/?strategy=spy-puts");
    const { calls } = mockApi({ "/health": HEALTHY, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);
    await screen.findByText("Realized P&L");
    expect(calls.some((c) => c.path === "/positions?strategy_id=spy-puts")).toBe(true);
    window.history.pushState({}, "", "/");
  });

  it.each([
    [HEALTHY, "Live"],
    [{ status: "ok", db: "unavailable" }, "Database offline"],
    [new TypeError("Failed to fetch"), "API offline"],
  ])("connection status reflects /health (%#)", async (health, label) => {
    mockApi({ "/health": health, "/positions": POSITIONS, "/orders": ORDERS });
    render(<App />);
    expect(await screen.findByRole("status")).toHaveTextContent(label);
  });
});
