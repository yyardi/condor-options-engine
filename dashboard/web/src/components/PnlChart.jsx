import { useMemo, useRef, useState } from "react";
import { signedMoney, time, tsToDate } from "../api.js";
import { niceTicks, useWidth } from "./chartUtils.js";

const H = 260;
const PAD = { top: 18, right: 20, bottom: 36, left: 84 };

// Axis label precise enough to tell the ticks apart: dates across days,
// times within a day, seconds within a few minutes.
export function axisFormat(spanMs) {
  if (spanMs > 36 * 3600 * 1000) return { month: "short", day: "numeric" };
  if (spanMs > 10 * 60 * 1000) return { hour: "numeric", minute: "2-digit" };
  return { hour: "numeric", minute: "2-digit", second: "2-digit" };
}

// Cumulative realized P&L over time. realized_pnl only changes when a position
// closes, so the line is drawn as steps: flat until the next update.
export default function PnlChart({ history }) {
  const wrapRef = useRef(null);
  const W = useWidth(wrapRef);
  const [hover, setHover] = useState(null);

  const geom = useMemo(() => {
    const pts = history.map((p) => ({ ...p, ms: tsToDate(p.ts).getTime() }));
    let xMin = pts[0].ms;
    let xMax = pts[pts.length - 1].ms;
    if (xMax === xMin) {
      xMin -= 30 * 60 * 1000;
      xMax += 30 * 60 * 1000;
    }
    const vals = pts.map((p) => p.realized_pnl);
    let yMax = Math.max(...vals, 0);
    let yMin = Math.min(...vals, 0);
    const span = yMax - yMin || 1;
    yMax += span * 0.15;
    yMin -= span * 0.15;
    const x = (ms) => PAD.left + ((ms - xMin) / (xMax - xMin)) * (W - PAD.left - PAD.right);
    const y = (v) => PAD.top + ((yMax - v) / (yMax - yMin)) * (H - PAD.top - PAD.bottom);
    let line = `M${x(pts[0].ms).toFixed(1)},${y(pts[0].realized_pnl).toFixed(1)}`;
    for (let i = 1; i < pts.length; i++) {
      line += `H${x(pts[i].ms).toFixed(1)}V${y(pts[i].realized_pnl).toFixed(1)}`;
    }
    const fmt = axisFormat(xMax - xMin);
    const label = (ms) => (fmt.month ? new Date(ms).toLocaleDateString("en-US", fmt) : new Date(ms).toLocaleTimeString("en-US", fmt));
    const seen = new Set();
    const xTicks = niceTicks(xMin, xMax, 5)
      .map((t) => ({ t, text: label(t) }))
      .filter(({ text }) => !seen.has(text) && seen.add(text));
    const yTicks = niceTicks(yMin, yMax, 4);
    return { pts, x, y, line, xMin, xMax, xTicks, yTicks };
  }, [history, W]);

  const { pts, x, y, line, xMin, xMax, xTicks, yTicks } = geom;
  const last = pts[pts.length - 1];

  function onMove(e) {
    const rect = e.currentTarget.getBoundingClientRect();
    const ms = xMin + ((e.clientX - rect.left - PAD.left) / (W - PAD.left - PAD.right)) * (xMax - xMin);
    // The value in force at that moment is the last update at or before it.
    const at = pts.filter((p) => p.ms <= ms).pop() ?? pts[0];
    setHover(at);
  }

  return (
    <div className="chart" ref={wrapRef}>
      <svg
        width={W}
        height={H}
        role="img"
        aria-label="Cumulative realized profit and loss over time"
        onMouseMove={onMove}
        onMouseLeave={() => setHover(null)}
      >
        {yTicks.map((v) => (
          <g key={v}>
            <line x1={PAD.left} x2={W - PAD.right} y1={y(v)} y2={y(v)} className={v === 0 ? "axis-zero" : "grid"} />
            <text x={PAD.left - 12} y={y(v) + 4} className="tick" textAnchor="end">
              {signedMoney(v)}
            </text>
          </g>
        ))}
        {!yTicks.includes(0) && <line x1={PAD.left} x2={W - PAD.right} y1={y(0)} y2={y(0)} className="axis-zero" />}
        {xTicks.map(({ t, text }) => (
          <text key={t} x={x(t)} y={H - 12} className="tick" textAnchor="middle">
            {text}
          </text>
        ))}
        <path d={line} className={`curve ${last.realized_pnl < 0 ? "curve-bad" : ""}`} />
        {pts.map((p) => (
          <circle key={p.ts} cx={x(p.ms)} cy={y(p.realized_pnl)} r="2.5" className="point" />
        ))}
        {hover && <circle cx={x(hover.ms)} cy={y(hover.realized_pnl)} r="4.5" className="hover-dot" />}
      </svg>
      <div className="chart-readout" aria-live="polite">
        {hover ? (
          <>
            <span>{time(hover.ts)}</span>
            <span className={hover.realized_pnl > 0 ? "tone-good" : hover.realized_pnl < 0 ? "tone-bad" : "tone-flat"}>
              Realized <strong>{signedMoney(hover.realized_pnl)}</strong>
            </span>
          </>
        ) : (
          <span className="muted">Hover the chart to read realized P&amp;L at any time. Each dot is a position update.</span>
        )}
      </div>
    </div>
  );
}
