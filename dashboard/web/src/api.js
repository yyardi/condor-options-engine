import { useEffect, useState } from "react";

export const API_URL = import.meta.env.VITE_API_URL ?? "http://localhost:8000";
export const REFRESH_MS = 2000;

// Fetches `${API_URL}${path}` and re-fetches on an interval so new engine messages show up.
export function usePolling(path, intervalMs = REFRESH_MS) {
  const [data, setData] = useState(null);
  const [error, setError] = useState("");

  useEffect(() => {
    let cancelled = false;
    async function load() {
      try {
        const res = await fetch(`${API_URL}${path}`);
        if (!res.ok) throw new Error(`HTTP ${res.status}`);
        const json = await res.json();
        if (!cancelled) {
          setData(json);
          setError("");
        }
      } catch (err) {
        if (!cancelled) setError(err.message);
      }
    }
    load();
    const id = setInterval(load, intervalMs);
    return () => {
      cancelled = true;
      clearInterval(id);
    };
  }, [path, intervalMs]);

  return { data, error };
}

// POSTs JSON and returns the parsed reply. A non-2xx reply throws with the API's
// detail message when it sends one ("engine not reachable on ..."), else HTTP <status>.
export async function postJson(path, body) {
  let res;
  try {
    res = await fetch(`${API_URL}${path}`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
  } catch {
    throw new Error("API offline");
  }
  const json = await res.json().catch(() => null);
  if (!res.ok) throw new Error(typeof json?.detail === "string" ? json.detail : `HTTP ${res.status}`);
  return json;
}

const usd = new Intl.NumberFormat("en-US", { style: "currency", currency: "USD" });

export function money(value) {
  if (value === null || value === undefined) return "-";
  return usd.format(value);
}

// Signed dollars for P&L: "+$40.00", "-$160.00".
export function signedMoney(value) {
  if (value === null || value === undefined) return "-";
  if (value === 0) return usd.format(0);
  return `${value > 0 ? "+" : "\u2212"}${usd.format(Math.abs(value))}`;
}

export function strike(value) {
  if (value === null || value === undefined) return "-";
  return value.toLocaleString("en-US", { minimumFractionDigits: 0, maximumFractionDigits: 2 });
}

// ts is nanoseconds since the epoch (interface.md section 1).
export function tsToDate(ts) {
  if (!ts) return null;
  return new Date(Number(BigInt(ts) / 1000000n));
}

export function time(ts) {
  const d = tsToDate(ts);
  if (!d) return "-";
  return d.toLocaleString("en-US", { month: "short", day: "numeric", hour: "numeric", minute: "2-digit", second: "2-digit" });
}

export function shortDate(iso) {
  if (!iso) return "-";
  const [y, m, d] = iso.split("-").map(Number);
  return new Date(y, m - 1, d).toLocaleDateString("en-US", { month: "short", day: "numeric", year: "numeric" });
}
