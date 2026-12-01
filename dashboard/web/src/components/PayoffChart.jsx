import { useEffect, useMemo, useRef, useState } from "react";
import { money, signedMoney } from "../api.js";
import { payoffCurve } from "../payoff.js";

const H = 280;
const PAD = { top: 20, right: 20, bottom: 36, left: 76 };

// Round tick spacing (1, 2, 2.5, 5 x 10^n) giving about `target` ticks.
function niceTicks(min, max, target = 7) {
  const raw = (max - min) / target;
  const pow = 10 ** Math.floor(Math.log10(raw));
  const step = [1, 2, 2.5, 5, 10].map((m) => m * pow).find((s) => s >= raw);
  const ticks = [];
  for (let v = Math.ceil(min / step) * step; v <= max; v += step) ticks.push(Math.round(v * 1e6) / 1e6);
  return ticks;
}

// Tracks the rendered width so the SVG is drawn 1:1 and text stays 12px at any size.
function useWidth(ref, fallback = 760) {
  const [width, setWidth] = useState(fallback);
  useEffect(() => {
    if (!ref.current || typeof ResizeObserver === "undefined") return;
    const ro = new ResizeObserver(([entry]) => setWidth(Math.max(320, Math.floor(entry.contentRect.width))));
    ro.observe(ref.current);
    return () => ro.disconnect();
  }, [ref]);
  return width;
}

// P&L at expiry across underlying prices. Profit area above zero, loss below.
export default function PayoffChart({ positions, analysis }) {
  const wrapRef = useRef(null);
  const W = useWidth(wrapRef);
  const [hover, setHover] = useState(null);

  const geom = useMemo(() => {
    const pts = payoffCurve(positions, analysis.strikes);
    if (pts.length === 0) return null;
    const xMin = pts[0].spot;
    const xMax = pts[pts.length - 1].spot;
    const yVals = pts.map((p) => p.pnl);
    let yMax = Math.max(...yVals, 0);
    let yMin = Math.min(...yVals, 0);
    const span = yMax - yMin || 1;
    yMax += span * 0.14;
    yMin -= span * 0.14;
    const x = (s) => PAD.left + ((s - xMin) / (xMax - xMin)) * (W - PAD.left - PAD.right);
    const y = (v) => PAD.top + ((yMax - v) / (yMax - yMin)) * (H - PAD.top - PAD.bottom);
    const line = pts.map((p, i) => `${i ? "L" : "M"}${x(p.spot).toFixed(1)},${y(p.pnl).toFixed(1)}`).join("");
    const area = `${line}L${x(xMax).toFixed(1)},${y(0).toFixed(1)}L${x(xMin).toFixed(1)},${y(0).toFixed(1)}Z`;
    return { pts, x, y, xMin, xMax, line, area, zeroY: y(0), xTicks: niceTicks(xMin, xMax) };
  }, [positions, analysis.strikes, W]);

  if (!geom) return null;
  const { pts, x, y, xMin, xMax, line, area, zeroY, xTicks } = geom;

  function onMove(e) {
    const rect = e.currentTarget.getBoundingClientRect();
    const spot = xMin + ((e.clientX - rect.left - PAD.left) / (W - PAD.left - PAD.right)) * (xMax - xMin);
    if (spot < xMin || spot > xMax) return setHover(null);
    setHover(pts.reduce((a, b) => (Math.abs(b.spot - spot) < Math.abs(a.spot - spot) ? b : a)));
  }

  const yTicks = [analysis.maxProfit, 0, analysis.maxLoss].filter((v) => v !== null && v !== undefined);
  const r2 = (v) => Math.round(v * 100) / 100;

  return (
    <div className="payoff" ref={wrapRef}>
      <svg
        width={W}
        height={H}
        role="img"
        aria-label="Profit and loss at expiry by underlying price"
        onMouseMove={onMove}
        onMouseLeave={() => setHover(null)}
      >
        <defs>
          <clipPath id="payoff-above">
            <rect x="0" y="0" width={W} height={zeroY} />
          </clipPath>
          <clipPath id="payoff-below">
            <rect x="0" y={zeroY} width={W} height={H - zeroY} />
          </clipPath>
        </defs>

        {yTicks.map((v) => (
          <g key={v}>
            <line x1={PAD.left} x2={W - PAD.right} y1={y(v)} y2={y(v)} className={v === 0 ? "axis-zero" : "grid"} />
            <text x={PAD.left - 12} y={y(v) + 4} className="tick" textAnchor="end">
              {signedMoney(v)}
            </text>
          </g>
        ))}

        {xTicks.map((t) => (
          <text key={t} x={x(t)} y={H - 12} className="tick" textAnchor="middle">
            {t.toLocaleString("en-US")}
          </text>
        ))}

        {analysis.strikes.map((s) => (
          <line key={s} x1={x(s)} x2={x(s)} y1={H - PAD.bottom} y2={H - PAD.bottom + 6} className="tick-mark" />
        ))}

        <path d={area} className="area-profit" clipPath="url(#payoff-above)" />
        <path d={area} className="area-loss" clipPath="url(#payoff-below)" />
        <path d={line} className="curve" />

        {analysis.breakevens.map((b) => (
          <circle key={b} cx={x(b)} cy={zeroY} r="4" className="breakeven" />
        ))}

        {hover && (
          <g>
            <line x1={x(hover.spot)} x2={x(hover.spot)} y1={PAD.top} y2={H - PAD.bottom} className="crosshair" />
            <circle cx={x(hover.spot)} cy={y(hover.pnl)} r="4.5" className="hover-dot" />
          </g>
        )}
      </svg>
      <div className="payoff-readout" aria-live="polite">
        {hover ? (
          <>
            <span>
              Underlying <strong>{money(r2(hover.spot))}</strong>
            </span>
            <span className={hover.pnl >= 0 ? "tone-good" : "tone-bad"}>
              P&amp;L at expiry <strong>{signedMoney(r2(hover.pnl))}</strong>
            </span>
          </>
        ) : (
          <span className="muted">Hover the chart to read P&amp;L at any underlying price. Tick marks show the strikes.</span>
        )}
      </div>
    </div>
  );
}
