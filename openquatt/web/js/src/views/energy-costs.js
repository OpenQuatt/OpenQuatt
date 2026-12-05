import { parseEnergyHistoryDateKey } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { formatNumber, t } from "../i18n/index.js";
import { renderStatCard } from "./stat-card.js";

const COST_SCALE = 1e12;
const ELECTRICITY_SEEN = 1;
const GAS_SEEN = 2;
const GAPS = 4 | 8;

export function parseEnergyCostRecords(raw) {
  const byDay = new Map();
  for (const line of String(raw || "").split(/\r?\n/)) {
    if (!line.startsWith("@cost|")) continue;
    const fields = line.split("|").slice(1);
    if (fields.length !== 9 || fields.some((field) => !/^-?\d+$/.test(field))) continue;
    const [seq, date, electricity, gas, unpricedElectricity, unpricedGas, aux, volume, flags] = fields.map(Number);
    if (!parseEnergyHistoryDateKey(date) || !fields.every((field) => Number.isFinite(Number(field))) ||
        seq < 0 || seq > 0xffffffff || flags < 0 || flags > 127 ||
        [unpricedElectricity, unpricedGas, aux, volume].some((value) => value < 0 || value > 0xffffffff)) continue;
    if ((byDay.get(date)?.sequence ?? -1) > seq) continue;
    byDay.set(date, {
      sequence: seq,
      electricity: flags & ELECTRICITY_SEEN ? electricity / COST_SCALE : null,
      gas: flags & GAS_SEEN ? gas / COST_SCALE : null,
      gasM3: flags & 32 ? volume / 1e6 : null,
      gap: Boolean((flags & GAPS) || unpricedElectricity || unpricedGas),
    });
  }
  return byDay;
}

export function sumEnergyCosts(rows) {
  const sum = { electricity: null, gas: null, gasM3: null, gap: false };
  for (const row of rows) {
    if (!row) {
      sum.gap = true;
      continue;
    }
    for (const key of ["electricity", "gas", "gasM3"]) {
      if (row[key] !== null) sum[key] = (sum[key] || 0) + row[key];
    }
    sum.gap ||= row.gap;
  }
  return sum;
}

function euros(value) {
  return value === null ? "–" : formatNumber(value, {
    style: "currency", currency: "EUR", minimumFractionDigits: 2, maximumFractionDigits: 2,
  });
}

function renderCostChart(rows) {
  if (rows.length < 2) return "";
  const height = 140;
  const width = 720;
  const step = (width - 72) / rows.length;
  const values = rows.map(({ electricity, gas }) => [electricity || 0, gas || 0]);
  const max = Math.max(0, ...values.map((pair) => pair.reduce((a, x) => a + Math.max(x, 0), 0)));
  const min = Math.min(0, ...values.map((pair) => pair.reduce((a, x) => a + Math.min(x, 0), 0)));
  const y = (v) => 12 + (max - v) / Math.max(0.01, max - min) * (height - 42);
  const bars = rows.map(({ label, electricity, gas }, i) => {
    let high = 0;
    let low = 0;
    const x = 56 + i * step + step / 6;
    const segments = values[i].map((amount, j) => {
      if (!amount) return "";
      const start = amount < 0 ? low : high;
      if (amount < 0) low += amount; else high += amount;
      return `<rect x="${x}" y="${Math.min(y(start), y(start + amount))}" width="${step * 2 / 3}" height="${Math.abs(y(start) - y(start + amount))}" class="oq-energy-history-bar oq-energy-history-bar--${j ? "boiler" : "input"}"/>`;
    }).join("");
    const description = `${label}: ${t("costs.electricityCosts")} ${euros(electricity)}, ${t("costs.gasCosts")} ${euros(gas)}`;
    const tick = i % Math.ceil(rows.length / 12) === 0;
    return `<g tabindex="0" role="img" aria-label="${escapeHtml(description)}"><title>${escapeHtml(description)}</title>${segments}</g>
      ${tick ? `<text x="${x + step / 3}" y="${height - 10}" text-anchor="middle" class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`;
  }).join("");
  const ticks = [...new Set([max, max / 2, 0, min])].map((amount) =>
    `<line x1="52" x2="${width - 12}" y1="${y(amount)}" y2="${y(amount)}" class="oq-energy-history-grid-line"/>
     <text x="46" y="${y(amount)}" text-anchor="end" dominant-baseline="middle" class="oq-energy-history-axis-label">${escapeHtml(formatNumber(amount, { notation: "compact", maximumFractionDigits: 2 }))}</text>`).join("");
  return `<svg class="oq-energy-history-chart" viewBox="0 0 ${width} ${height}" role="img" aria-label="${escapeHtml(t("costs.title"))}">
    <text x="8" y="12" class="oq-energy-history-axis-label">€</text>${ticks}${bars}</svg>`;
}

export function renderEnergyCosts(summary, buckets = []) {
  if (!summary) return "";
  const { electricity, gas, gasM3, gap } = summary;
  const total = electricity === null && gas === null ? null : (electricity || 0) + (gas || 0);
  const gasNote = gasM3 === null ? "" : `≈ ${formatNumber(gasM3, { maximumFractionDigits: 2 })} m³ gas`;
  return `<div class="oq-energy-history-chart-head"><h4>${escapeHtml(t("costs.title"))}</h4></div>
    <div class="oq-energy-history-stats oq-energy-history-stats--three">
      ${renderStatCard({ label: t("costs.electricityCosts"), value: euros(electricity) })}
      ${renderStatCard({ label: t("costs.gasCosts"), value: euros(gas), note: gasNote })}
      ${renderStatCard({ label: t("costs.totalCosts"), value: euros(total) })}
    </div>
    ${gap ? `<p>${escapeHtml(t("costs.coverage"))}</p>` : ""}
    ${renderCostChart(buckets)}`;
}
