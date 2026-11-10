// Order states from interface.md section 4, grouped by how the dashboard colors them.
const TONE = {
  FILLED: "good",
  PARTIAL: "info",
  NEW: "neutral",
  SENT: "neutral",
  ACKED: "info",
  CANCEL_REQUESTED: "warn",
  CANCELLED: "muted",
  REJECTED: "bad",
  RISK_REJECTED: "bad",
};

const LABEL = {
  RISK_REJECTED: "Risk rejected",
  CANCEL_REQUESTED: "Cancel requested",
};

export function stateLabel(state) {
  return LABEL[state] ?? state.charAt(0) + state.slice(1).toLowerCase();
}

export default function StatusPill({ state }) {
  return <span className={`pill pill-${TONE[state] ?? "neutral"}`}>{stateLabel(state)}</span>;
}
