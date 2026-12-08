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

function euros(value, precision = 2) {
  return value === null ? "–" : formatNumber(value, {
    style: "currency", currency: "EUR", minimumFractionDigits: 2, maximumFractionDigits: precision,
  });
}

export function renderCostChart(records, model, view) {
  if (!records.some(record => Number.isFinite(record.electricity) || Number.isFinite(record.gas))) {
    return `<div class="oq-energy-history-empty"><span>${escapeHtml(t("costs.noBookedCosts"))}</span></div>`;
  }
  const amounts = records.map(record => [record.electricity ?? 0, record.gas ?? 0]);
  const low = Math.min(0, ...amounts.map(([power, gas]) => Math.min(0, power) + Math.min(0, gas)));
  const high = Math.max(0.01, ...amounts.map(([power, gas]) => Math.max(0, power) + Math.max(0, gas)));
  const y = amount => (model.top + (high - amount) / (high - low) * model.plotHeight).toFixed(1);
  const yZero = Number(y(0));
  const tickLabelFits = amount => amount === 0 || Math.abs(Number(y(amount)) - yZero) >= 16;
  const ticks = [...new Set([high, high / 2, 0, low])].map(amount => {
    const show = tickLabelFits(amount) && (amount !== high / 2 || Number(y(amount)) - Number(y(high)) >= 16);
    return { amount, label: show ? formatNumber(amount, { maximumFractionDigits: 2 }) : "" };
  });
  const labelX = model.left - 10;
  // Allow up to 11 SVG units per formatted character at the 14.5 px axis font.
  const gutter = Math.max(0, Math.max(...ticks.map(tick => tick.label.length)) * 11 + 8 - labelX);
  const width = model.width + gutter;
  const bars = records.map((record, index) => {
    const center = model.left + model.barSlot * (index + .5);
    const left = (center - model.barWidth / 2).toFixed(1);
    let positive = 0, negative = 0;
    const stack = amounts[index].map((amount, part) => {
      if (!amount) return "";
      const start = amount > 0 ? positive : negative;
      const end = start + amount;
      if (amount > 0) positive = end;
      else negative = end;
      const tone = part ? "oq-energy-history-bar--boiler" : "oq-energy-history-bar--input";
      return `<rect x="${left}" y="${y(Math.max(start, end))}" width="${model.barWidth.toFixed(1)}"
        height="${Math.abs(Number(y(start)) - Number(y(end))).toFixed(1)}" class="oq-energy-history-bar ${tone}"/>`;
    }).join("");
    const label = record.label || "";
    const precision = view === "day" ? 3 : 2;
    const detail = [record.tooltipLabel || label, `${t("costs.electricityCosts")} ${euros(record.electricity, precision)}`];
    if (Number.isFinite(record.gas)) {
      const gas = Number.isFinite(record.gas) ? euros(record.gas, precision) : "–";
      detail.push(`${t("costs.gasCosts")} ${gas}`);
    }
    if (record.estimate) detail.push(t("costs.hourEstimate"));
    if (record.gap) detail.push(t("costs.coverage"));
    const mark = view === "day" && !stack
      ? (Number.isFinite(record.electricity) || Number.isFinite(record.gas)
        ? `<circle cx="${center.toFixed(1)}" cy="${yZero}" r="2" class="oq-energy-history-bar--input"/>`
        : `<text x="${center.toFixed(1)}" y="${yZero-3}" text-anchor="middle" class="oq-energy-history-axis-label">–</text>`)
      : "";
    const tooltip = escapeHtml(detail.join("\n"));
    const showLabel = records.length <= 12 || index === 0 || index === records.length - 1 || index % 3 === 0;
    return `<g class="oq-energy-history-bar-group" data-oq-energy-history-cost data-oq-energy-history-tip="${tooltip}"
      role="img" aria-label="${escapeHtml(detail.join(". "))}" tabindex="0">
      <title>${tooltip}</title><rect x="${left}" y="${model.top}" width="${model.barWidth.toFixed(1)}"
        height="${model.plotHeight}" class="oq-energy-history-hit"/>${stack}${mark}
      </g>${showLabel ? `<text x="${center.toFixed(1)}" y="${model.height - 18}" text-anchor="middle"
        class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`;
  }).join("");
  return `<svg class="oq-energy-history-chart oq-energy-history-chart--${escapeHtml(view)}"
      viewBox="${-gutter} 0 ${width} ${model.height}" role="img" aria-label="${escapeHtml(t("costs.chartTitle"))}">
    <rect x="${-gutter}" width="${width}" height="${model.height}" rx="18" class="oq-energy-history-chart-bg"/>
    <text x="${model.left}" y="18" class="oq-energy-history-axis-unit">€</text>
    ${ticks.map(({ amount, label }) => `<line x1="${model.left}" y1="${y(amount)}" x2="${model.width - model.right}" y2="${y(amount)}"
      class="oq-energy-history-grid-line${amount === 0 ? " oq-energy-history-grid-line--zero" : ""}"/>${label ? `<text x="${labelX}" y="${y(amount)}"
      text-anchor="end" dominant-baseline="middle" class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`).join("")}
    ${bars}</svg>`;
}

export function renderEnergyCosts(summary) {
  if (!summary) return "";
  const { electricity, gas, gasM3, gap } = summary;
  const total = electricity === null && gas === null ? null : (electricity || 0) + (gas || 0);
  const gasNote = gasM3 === null ? "" : `≈ ${formatNumber(gasM3, { maximumFractionDigits: 2 })} m³ gas`;
  return `<div class="oq-energy-history-stats oq-energy-history-stats--three">
      ${renderStatCard({ label: t("costs.electricityCosts"), value: euros(electricity) })}
      ${renderStatCard({ label: t("costs.gasCosts"), value: euros(gas), note: gasNote })}
      ${renderStatCard({ label: t("costs.totalCosts"), value: euros(total) })}
    </div>
    ${gap ? `<p>${escapeHtml(t("costs.coverage"))}</p>` : ""}`;
}
