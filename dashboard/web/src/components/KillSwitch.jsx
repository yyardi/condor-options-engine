import { useEffect, useRef, useState } from "react";
import { postJson, time } from "../api.js";
import { PowerIcon } from "./Icons.jsx";

// Sends KILL to the engine (interface.md section 3.4) through POST /kill, after
// a confirm dialog. The engine cancels every open order, for every strategy,
// and blocks new orders until it is restarted.
export default function KillSwitch() {
  const [open, setOpen] = useState(false);
  const [reason, setReason] = useState("manual");
  const [sending, setSending] = useState(false);
  const [error, setError] = useState("");
  const [sentAt, setSentAt] = useState(null);
  const triggerRef = useRef(null);
  const cancelRef = useRef(null);

  function close() {
    setOpen(false);
    setError("");
    triggerRef.current?.focus();
  }

  useEffect(() => {
    if (!open) return undefined;
    cancelRef.current?.focus(); // the safe choice has focus, so Enter does not kill
    const onKey = (e) => {
      if (e.key === "Escape" && !sending) close();
    };
    document.addEventListener("keydown", onKey);
    return () => document.removeEventListener("keydown", onKey);
  }, [open, sending]);

  async function send(e) {
    e.preventDefault();
    setSending(true);
    setError("");
    try {
      const result = await postJson("/kill", { reason: reason.trim() || "manual" });
      setSentAt(result.ts);
      setOpen(false);
      triggerRef.current?.focus();
    } catch (err) {
      setError(err.message);
    } finally {
      setSending(false);
    }
  }

  return (
    <>
      <button ref={triggerRef} className="btn btn-danger" onClick={() => setOpen(true)}>
        <PowerIcon size={16} />
        Kill switch
      </button>

      {sentAt && (
        <div className="kill-banner" role="status">
          <span>
            <strong>KILL sent</strong> at {time(sentAt)}. The engine is cancelling open orders and blocking new ones
            until it restarts.
          </span>
          <button className="link" onClick={() => setSentAt(null)}>
            Dismiss
          </button>
        </div>
      )}

      {open && (
        <div className="overlay" onMouseDown={(e) => e.target === e.currentTarget && !sending && close()}>
          <form className="dialog" role="dialog" aria-modal="true" aria-labelledby="kill-title" onSubmit={send}>
            <h2 id="kill-title">Stop all trading?</h2>
            <p>
              This sends <span className="code">KILL</span> to the engine. It cancels every open order, for every
              strategy, and rejects new orders until the engine is restarted.
            </p>
            <label className="field">
              <span>Reason</span>
              <input value={reason} onChange={(e) => setReason(e.target.value)} maxLength={200} spellCheck="false" />
            </label>
            {error && (
              <p className="dialog-error" role="alert">
                Not sent: {error}
              </p>
            )}
            <div className="dialog-actions">
              <button type="button" ref={cancelRef} className="btn" onClick={close} disabled={sending}>
                Cancel
              </button>
              <button type="submit" className="btn btn-danger solid" disabled={sending}>
                {sending ? "Sending…" : "Send KILL"}
              </button>
            </div>
          </form>
        </div>
      )}
    </>
  );
}
