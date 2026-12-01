export default function StatCard({ label, value, tone, footnote }) {
  return (
    <div className="card stat">
      <div className="stat-label">{label}</div>
      <div className={`stat-value ${tone ? `tone-${tone}` : ""}`}>{value}</div>
      {footnote && <div className="stat-foot">{footnote}</div>}
    </div>
  );
}
