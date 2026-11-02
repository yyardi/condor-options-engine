import { useEffect, useState } from "react";

export const API_URL = import.meta.env.VITE_API_URL ?? "http://localhost:8000";
const REFRESH_MS = 2000;

// Fetches `${API_URL}${path}` and re-fetches every 2s so new engine messages show up.
export function usePolling(path) {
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
    const id = setInterval(load, REFRESH_MS);
    return () => {
      cancelled = true;
      clearInterval(id);
    };
  }, [path]);

  return { data, error };
}

export function money(value) {
  if (value === null || value === undefined) return "-";
  return value.toLocaleString("en-US", { style: "currency", currency: "USD" });
}

// ts is nanoseconds since the epoch (interface.md section 1).
export function time(ts) {
  if (!ts) return "-";
  return new Date(Number(BigInt(ts) / 1000000n)).toLocaleString();
}
