import { parseEnergyHistoryLine, parseEnergyHistoryDateKey } from "../core/energy-history-domain.js";
import { dayBefore, historicalContractRanges } from "../core/tariff-contracts.js";
import { escapeHtml } from "../core/html.js";
import { formatNumber, t } from "../i18n/index.js";
import { renderStatCard } from "./stat-card.js";

const COST_SCALE = 1e12;
const ELECTRICITY_SEEN = 1;
const GAS_SEEN = 2;
const ELECTRICITY_GAP = 4, GAS_GAP = 8;
const AUX_ESTIMATE = 16, GAS_ESTIMATE = 32, SPLIT_ESTIMATE = 64;
const GAPS = ELECTRICITY_GAP | GAS_GAP;
const UNKNOWN = 0xffffffff;
const carriers = ["electricity", "gas"];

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
      gasM3: flags & GAS_ESTIMATE && volume !== UNKNOWN ? volume / 1e6 : null,
      unpricedElectricity, unpricedGas, aux, flags,
      gap: Boolean((flags & GAPS) || unpricedElectricity || unpricedGas),
    });
  }
  return byDay;
}

// Only suggest volumes that the controller can price. A missing companion for
// a day marked FLAG_COSTS is a read failure, not evidence of unpriced usage.
function missingUnits(day, cost, gas) {
  const wh = day.electricalInputWh;
  if (!cost) return !gas && !day.expectsCost && wh !== null && wh * 1000 < UNKNOWN ? wh * 1000 : null;
  if (day.sequence !== cost.sequence) return null;
  const { flags, aux, unpricedElectricity, unpricedGas } = cost;
  if (gas) return cost.gasM3 !== null && !(flags & GAS_GAP) && unpricedGas <= Math.round(cost.gasM3 * 1e6)
    && (cost.gas !== null || unpricedGas === Math.round(cost.gasM3 * 1e6)) ? unpricedGas : null;
  const total = wh * 1000 + aux;
  if (wh === null || flags & ELECTRICITY_GAP || total >= UNKNOWN || (aux && !(flags & AUX_ESTIMATE))
      || unpricedElectricity === UNKNOWN || unpricedElectricity > total + 500
      || (cost.electricity === null && Math.abs(unpricedElectricity - total) > 500)) return null;
  return unpricedElectricity;
}

export function unpricedPeriods(raw, plan, changes) {
  const records = new Map(), costs = parseEnergyCostRecords(raw);
  for (const line of raw.split(/\r?\n/)) {
    const row = parseEnergyHistoryLine(line);
    if (!row || row.dateKey >= plan.today || row.dateKey < 20200101) continue;
    const previous = records.get(row.dateKey);
    if (previous && previous.sequence > row.sequence) continue;
    if (previous?.sequence === row.sequence) row.partial = true;
    records.set(row.dateKey, row);
  }
  const days = [...records.values()].sort((a, b) => a.dateKey - b.dateKey);
  const ranges = historicalContractRanges(plan);
  const periods = [];
  for (const carrier of carriers) {
    const gas = carrier === "gas";
    let period, previous;
    for (const day of days) {
      const key = day.dateKey, cost = costs.get(key);
      const units = missingUnits(day, cost, gas);
      const contract = ranges.find(row => row.carrier === carrier && row.start <= key && row.through >= key);
      const dual = contract?.mode === "daily" || contract?.mode === "nl";
      const partial = cost?.[carrier] != null;
      if (day.partial || units === null || changes.get(key)?.[carrier]?.sequence === day.sequence
          || (dual && partial && contract.price_micros == null)
          || (!units && partial)) {
        period = null;
        continue;
      }
      // A measured zero can bridge two days. Never bridge a missing date, a
      // contract boundary or a calendar year (the controller accepts 366 days).
      if (period && (dayBefore(key) !== previous || period.contract !== contract || day.year !== period.year))
        period = null;
      previous = key;
      if (!units) continue;
      if (!period) {
        period = { carrier, contract, start: key, year: day.year, units: 0, count: 0 };
        periods.push(period);
      }
      period.through = key;
      period.count++;
      period.units += units;
      period.estimated ||= gas || Boolean(cost?.flags & (AUX_ESTIMATE | SPLIT_ESTIMATE));
    }
  }
  return periods.sort((a, b) => b.through - a.through);
}

// A known flat rate can price the missing part of an archived day. Use the
// same volume checks as explicit completion, including archived gas estimates.
function automaticFixedCost(record, original, carrier, ranges) {
  const product = ranges.find(row => row.carrier === carrier
    && row.start <= record.dateKey && record.dateKey <= row.through);
  if (!Number.isInteger(product?.price_micros)) return null;
  const gas = carrier === "gas";
  const units = missingUnits(record, original, gas);
  if (!units) return null;
  const rate = product.price_micros;
  // An unscheduled first day may include a manual price change after midnight.
  const possibleIntradayChange = record.dateKey === product.start && !product.scheduled;
  return { rate, pico: String(BigInt(units) * BigInt(rate)), automatic: true,
    estimated: gas || possibleIntradayChange || Boolean(original?.flags & (AUX_ESTIMATE | SPLIT_ESTIMATE)) };
}

// Only closed daily records receive a verified adjustment or a read-only
// fixed-rate completion. Hourly values and original records stay separate.
export function dailyEnergyCosts(record, original, changes, ranges = []) {
  const archived = record.source === "flash";
  if (archived && original && record.sequence !== original.sequence) return;
  const row = { electricity: null, gas: null, gasM3: null, ...original, prices: {} };
  const flags = original?.flags || 0;
  let completed = false;
  for (const carrier of carriers) {
    const saved = changes?.[carrier];
    const verified = archived && !record.partial && saved && record.sequence === saved.sequence &&
      typeof saved.pico === "string" && /^-?\d{1,19}$/.test(saved.pico) && Number.isInteger(saved.rate);
    const change = verified ? saved : archived && !record.partial
      ? automaticFixedCost(record, original, carrier, ranges) : null;
    const booked = change?.replace ? null : row[carrier];
    if (change) row[carrier] = (Math.round((booked ?? 0) * COST_SCALE) + Number(change.pico)) / COST_SCALE;
    if (row[carrier] === null) continue;
    const gas = carrier === "gas";
    if (change) {
      completed = true;
      row[gas ? "unpricedGas" : "unpricedElectricity"] = 0;
    }
    let units = null;
    if (booked !== null && archived && !record.partial) {
      // A day contains a rounded heat-pump meter and optional electric auxiliary heat.
      if (gas && !(flags & GAS_GAP) && row.gasM3 !== null)
        units = row.gasM3 - original.unpricedGas / 1e6;
      if (!gas && !(flags & ELECTRICITY_GAP) && Number.isFinite(record.electricalInputWh) &&
          record.electricalInputWh < UNKNOWN && row.aux !== UNKNOWN && row.unpricedElectricity !== UNKNOWN && ((flags & AUX_ESTIMATE) || !row.aux))
        units = record.electricalInputWh / 1000 + (row.aux - original.unpricedElectricity) / 1e6;
    }
    const estimate = SPLIT_ESTIMATE | (gas ? GAS_ESTIMATE : AUX_ESTIMATE);
    row.prices[carrier] = { booked, units, change,
      estimated: Boolean(change?.estimated || (booked !== null && (flags & estimate))) };
  }
  if (completed) {
    // Without a cost record, other energy use may still be unpriced.
    row.gap = !original || Boolean((flags & GAPS) || row.unpricedElectricity || row.unpricedGas);
  }
  if (row.electricity !== null || row.gas !== null || original) return row;
  if (archived && (record.expectsCost || record.electricalInputWh > 0)) return { ...row, gap: true };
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
    sum.gap ||= Boolean(row.gap);
  }
  for (const carrier of carriers) {
    const prices = rows.map(row => row?.prices?.[carrier]).filter(Boolean);
    if (!prices.length) continue;
    const booked = prices.filter(price => price.booked !== null);
    const units = booked.reduce((total, price) => total + price.units, 0);
    const average = units > 0 && booked.every(price => price.units > 0 || (price.units === 0 && price.booked === 0))
      ? booked.reduce((total, price) => total + price.booked, 0) / units : null;
    const rates = matches => [...new Set(prices.filter(price => price.change && matches(price.change))
      .map(price => price.change.rate))];
    const filled = rates(change => !change.automatic && !change.replace);
    const replaced = rates(change => change.replace);
    const automatic = rates(change => change.automatic);
    sum.adjusted ||= Boolean(filled.length || replaced.length || automatic.length);
    sum.prices ??= {};
    sum.prices[carrier] = { booked: booked.length > 0, average, filled, replaced, automatic,
      estimated: prices.some(price => price.estimated) };
  }
  return sum;
}

function priceNote(record, carrier) {
  const source = record.prices?.[carrier];
  if (!source) return "";
  const unit = carrier === "gas" ? "m³" : "kWh";
  const price = (rate, precision) => euros(rate, precision) + "/" + unit;
  const notes = [];
  if (source.booked) notes.push(source.average === null ? t("costs.bookedUnknown")
    : t("costs.bookedAverage", { price: price(source.average, 4) }));
  for (const [rates, key] of [[source.filled, "costs.filledRate"], [source.replaced, "costs.replacedRate"],
    [source.automatic, "costs.automaticFixedRate"]]) {
    if (rates?.length) notes.push(t(key, { price: rates.length > 2 ? t("costs.multipleRates")
      : rates.map(rate => price(rate / 1e6, 6)).join(" / ") }));
  }
  if (source.estimated) notes.push(t("tariffCorrection.estimate"));
  return notes.join(" · ");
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
  const showRateDetails = view !== "year" && view !== "all";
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
    const powerNote = showRateDetails ? priceNote(record, "electricity") : "";
    if (powerNote) detail.push(powerNote);
    if (Number.isFinite(record.gas)) {
      detail.push(`${t("costs.gasCosts")} ${euros(record.gas, precision)}`);
      const gasNote = showRateDetails ? priceNote(record, "gas") : "";
      if (gasNote) detail.push(gasNote);
    }
    if (record.estimate) detail.push(t("costs.hourEstimate"));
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
  const { electricity, gas, gasM3 } = summary;
  const total = electricity === null && gas === null ? null : (electricity || 0) + (gas || 0);
  const autoNote = carrier => summary.prices?.[carrier]?.automatic?.length ? t("costs.automaticFixed") : "";
  const gasNote = [gasM3 === null ? "" : `≈ ${formatNumber(gasM3, { maximumFractionDigits: 2 })} m³ gas`,
    autoNote("gas")].filter(Boolean).join(" · ");
  return `<div class="oq-energy-history-stats oq-energy-history-stats--three">
      ${renderStatCard({ label: t("costs.electricityCosts"), value: euros(electricity), note: autoNote("electricity") })}
      ${renderStatCard({ label: t("costs.gasCosts"), value: euros(gas), note: gasNote })}
      ${renderStatCard({ label: t(summary.gap ? "costs.knownCosts" : "costs.totalCosts"), value: euros(total) })}
    </div>`;
}
