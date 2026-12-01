import { render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { describe, expect, it } from "vitest";
import KillSwitch from "../components/KillSwitch.jsx";
import { mockApi } from "./fixtures.js";

const SENT = {
  sent: true,
  ts: 1761436805000000000,
  address: "tcp://127.0.0.1:5556",
  message: { v: 1, ts: 1761436805000000000, strategy_id: "dashboard", reason: "manual" },
};

async function openDialog() {
  await userEvent.click(screen.getByRole("button", { name: "Kill switch" }));
  return screen.getByRole("dialog", { name: "Stop all trading?" });
}

describe("KillSwitch", () => {
  it("asks for confirmation before sending anything", async () => {
    const { calls } = mockApi({ "/kill": SENT });
    render(<KillSwitch />);
    const dialog = await openDialog();
    expect(dialog).toHaveTextContent("cancels every open order, for every strategy");
    expect(calls).toHaveLength(0);
  });

  it("puts focus on Cancel so Enter does not send KILL by accident", async () => {
    mockApi({ "/kill": SENT });
    render(<KillSwitch />);
    await openDialog();
    expect(screen.getByRole("button", { name: "Cancel" })).toHaveFocus();
  });

  it("Cancel and Escape close the dialog without sending", async () => {
    const { calls } = mockApi({ "/kill": SENT });
    render(<KillSwitch />);
    await openDialog();
    await userEvent.click(screen.getByRole("button", { name: "Cancel" }));
    expect(screen.queryByRole("dialog")).not.toBeInTheDocument();
    expect(screen.getByRole("button", { name: "Kill switch" })).toHaveFocus();

    await openDialog();
    await userEvent.keyboard("{Escape}");
    expect(screen.queryByRole("dialog")).not.toBeInTheDocument();
    expect(calls).toHaveLength(0);
  });

  it("confirming POSTs /kill with the reason and shows when it was sent", async () => {
    const { calls } = mockApi({ "/kill": SENT });
    render(<KillSwitch />);
    await openDialog();
    const reason = screen.getByRole("textbox", { name: "Reason" });
    expect(reason).toHaveValue("manual");
    await userEvent.clear(reason);
    await userEvent.type(reason, "drawdown limit");
    await userEvent.click(screen.getByRole("button", { name: "Send KILL" }));

    await waitFor(() => expect(screen.queryByRole("dialog")).not.toBeInTheDocument());
    expect(calls).toHaveLength(1);
    expect(calls[0].path).toBe("/kill");
    expect(calls[0].init.method).toBe("POST");
    expect(JSON.parse(calls[0].init.body)).toEqual({ reason: "drawdown limit" });
    expect(screen.getByRole("status")).toHaveTextContent("KILL sent at");
  });

  it("an empty reason is sent as manual", async () => {
    const { calls } = mockApi({ "/kill": SENT });
    render(<KillSwitch />);
    await openDialog();
    await userEvent.clear(screen.getByRole("textbox", { name: "Reason" }));
    await userEvent.click(screen.getByRole("button", { name: "Send KILL" }));
    await waitFor(() => expect(calls).toHaveLength(1));
    expect(JSON.parse(calls[0].init.body)).toEqual({ reason: "manual" });
  });

  it("keeps the dialog open and says it was not sent when the engine is unreachable", async () => {
    mockApi({ "/kill": { __status: 503, body: { detail: "engine not reachable on tcp://127.0.0.1:5556; KILL was not sent" } } });
    render(<KillSwitch />);
    await openDialog();
    await userEvent.click(screen.getByRole("button", { name: "Send KILL" }));
    expect(await screen.findByRole("alert")).toHaveTextContent("Not sent: engine not reachable on tcp://127.0.0.1:5556");
    expect(screen.getByRole("dialog")).toBeInTheDocument();
    expect(screen.queryByRole("status")).not.toBeInTheDocument();
  });

  it("reports an API that is down", async () => {
    mockApi({ "/kill": new TypeError("Failed to fetch") });
    render(<KillSwitch />);
    await openDialog();
    await userEvent.click(screen.getByRole("button", { name: "Send KILL" }));
    expect(await screen.findByRole("alert")).toHaveTextContent("Not sent: API offline");
  });
});
