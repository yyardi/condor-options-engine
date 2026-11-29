import { render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { describe, expect, it, vi } from "vitest";
import OverviewPage from "../OverviewPage.jsx";
import { EMPTY_POSITIONS, ORDERS, POSITIONS, mockApi } from "./fixtures.js";

function card(label) {
  return screen.getByText(label).closest(".stat");
}

describe("OverviewPage", () => {
  it("shows the condor's numbers in the summary cards", async () => {
    mockApi({ "/positions": POSITIONS, "/orders": ORDERS });
    render(<OverviewPage strategyId="condor" onOpenOrders={() => {}} />);

    expect(await screen.findByText("Realized P&L")).toBeInTheDocument();
    expect(within(card("Realized P&L")).getByText("+$12.50")).toBeInTheDocument();
    expect(within(card("Net credit")).getByText("+$40.00")).toBeInTheDocument();
    expect(within(card("Net credit")).getByText("4 open legs")).toBeInTheDocument();
    expect(within(card("Max profit at expiry")).getByText("+$40.00")).toBeInTheDocument();
    expect(within(card("Max profit at expiry")).getByText("Breakevens $629.60 / $670.40")).toBeInTheDocument();
    expect(within(card("Max loss at expiry")).getByText("−$160.00")).toBeInTheDocument();
    expect(within(card("Max loss at expiry")).getByText("Defined risk")).toBeInTheDocument();
  });

  it("draws the payoff chart with the breakevens in the caption", async () => {
    mockApi({ "/positions": POSITIONS, "/orders": ORDERS });
    render(<OverviewPage strategyId="condor" onOpenOrders={() => {}} />);
    expect(await screen.findByRole("img", { name: /profit and loss at expiry/i })).toBeInTheDocument();
    expect(screen.getByText("Breakevens at $629.60 and $670.40")).toBeInTheDocument();
  });

  it("asks the API for this strategy only, and recent orders capped at 5", async () => {
    const { calls } = mockApi({ "/positions": POSITIONS, "/orders": ORDERS });
    render(<OverviewPage strategyId="my strat" onOpenOrders={() => {}} />);
    await screen.findByText("Realized P&L");
    const paths = calls.map((c) => c.path);
    expect(paths).toContain("/positions?strategy_id=my%20strat");
    expect(paths).toContain("/orders?strategy_id=my%20strat&limit=5");
  });

  it("lists recent orders, counts the open ones, and links to the Orders page", async () => {
    mockApi({ "/positions": POSITIONS, "/orders": ORDERS });
    const onOpenOrders = vi.fn();
    render(<OverviewPage strategyId="condor" onOpenOrders={onOpenOrders} />);

    expect(await screen.findByText("E-44")).toBeInTheDocument();
    expect(screen.getByText("E-43")).toBeInTheDocument();
    expect(screen.getByText("1 open")).toBeInTheDocument();
    expect(screen.getByText("Risk rejected")).toBeInTheDocument();

    await userEvent.click(screen.getByRole("button", { name: "View all" }));
    expect(onOpenOrders).toHaveBeenCalledOnce();
  });

  it("shows an empty state when the strategy has no positions", async () => {
    mockApi({ "/positions": EMPTY_POSITIONS, "/orders": [] });
    render(<OverviewPage strategyId="condor" onOpenOrders={() => {}} />);
    expect(await screen.findByText("No open positions for condor.")).toBeInTheDocument();
    expect(screen.getByText("No orders yet.")).toBeInTheDocument();
    expect(screen.queryByRole("img")).not.toBeInTheDocument();
  });

  it("explains what to check when the API is down", async () => {
    mockApi({ "/positions": new TypeError("Failed to fetch"), "/orders": new TypeError("Failed to fetch") });
    render(<OverviewPage strategyId="condor" onOpenOrders={() => {}} />);
    expect(await screen.findByText("Can't load positions")).toBeInTheDocument();
    expect(screen.getByText(/API is running on port 8000/)).toBeInTheDocument();
  });
});
