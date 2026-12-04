import { estimateBoilerCost, formatBoilerQuantity } from "../core/boiler-cost-history.js";
import { getFixedHistoryRate, getHistoricalRates, mergeEnergyHistoryCosts, parseEnergyHistoryDateKey } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { formatDate, formatNumber, getIntlLocale, t } from "../i18n/index.js";
import { renderStatCard } from "./stat-card.js";

const currency = (milli, digits = 2) => Number.isFinite(milli)
  ? formatNumber(milli / 1000, { style: "currency", currency: "EUR", minimumFractionDigits: digits, maximumFractionDigits: digits })
  : t("common.notAvailable");

export function getCostSummary(records) {
  return records.reduce(mergeEnergyHistoryCosts, {});
}

function recoverEstimatedRate(wh, milli) {
  // The range endpoint omits @fixedrates. Reverse the firmware's rounding only when one integer rate fits.
  const min = Math.max(0, Math.ceil((milli * 1000 - 500) / wh));
  const max = Math.min(32766, Math.floor((milli * 1000 + 499) / wh));
  return min === max ? min : null;
}

export function getSingleHistoryRate(raw, days) {
  let agreedRate = null;
  for (const day of days) {
    const { electricalInputWh: wh, electricityCostMilli: milli, electricityCostPartial: partial } = day;
    if (wh === 0 && !milli) continue;
    if (partial || !Number.isInteger(wh) || wh <= 0 || !Number.isInteger(milli)) return null;

    let rate = null;
    if (day.electricityCostEstimated) {
      rate = (days.length === 1 ? getFixedHistoryRate(raw, day) : null) ?? recoverEstimatedRate(wh, milli);
    } else if (days.length === 1) {
      // A day can have a quarter series without a stored contract type. A gap or a mixed quarter is inconclusive.
      const prices = getHistoricalRates(raw, day.dateKey)?.prices;
      if (Number.isFinite(prices?.[0]) && prices[0] >= 0 && prices.every(price => price === prices[0])) {
        rate = Math.round(prices[0] * 1000);
      }
    }
    if (rate === null || Math.round(wh * rate / 1000) !== milli || (agreedRate !== null && rate !== agreedRate)) return null;
    agreedRate = rate;
  }
  return agreedRate;
}

export function getGasCostHistory(boilerRecords, archive, days) {
  if (!archive) return null;
  const byDate = new Map(boilerRecords.map(record => [record.dateKey, record]));
  const estimates = new Map();
  let quantity = 0, costMilli = 0;
  for (const record of boilerRecords) {
    if (record.electric) continue;
    const estimate = estimateBoilerCost(record, archive);
    estimates.set(record.dateKey, estimate.costMilli);
    quantity += estimate.quantity;
    costMilli += estimate.costMilli;
  }
  const unpriced = days.filter(day => !byDate.has(day.dateKey) && (day.partial || day.boilerHeatOutputWh !== 0));
  if (!estimates.size && (archive.active !== 1 || (byDate.size && !unpriced.length))) return null;
  const electricityByDate = new Map(days.filter(day => day.source !== "hour-summary").map(day => [day.dateKey, day.electricityCostMilli]));
  return {
    estimates, byDate,
    missing: unpriced.map(day => day.dateKey),
    quantity,
    costMilli: estimates.size ? costMilli : null,
    missingElectricity: [...estimates.keys()].some(date => !Number.isFinite(electricityByDate.get(date))),
  };
}

export function addGasCostBuckets(buckets, gas) {
  if (!gas || !buckets.length) return buckets;
  const source = buckets[0].source;
  const key = date => source === "month" ? Math.floor(date / 100) : source === "year" ? Math.floor(date / 10000) : date;
  const amounts = new Map();
  for (const [date, amount] of gas.estimates) {
    const bucket = key(date);
    amounts.set(bucket, (amounts.get(bucket) ?? 0) + amount);
  }
  const missing = new Set(gas.missing.map(key));
  const electric = new Set([...gas.byDate.values()].filter(record => record.electric).map(record => key(record.dateKey)));
  return buckets.map(bucket => {
    const period = key(bucket.dateKey);
    const gasApplicable = amounts.has(period) || missing.has(period) || !electric.has(period);
    return { ...bucket, gasApplicable, gasCostMilli: amounts.get(period), gasCostPartial: missing.has(period) };
  });
}

export function renderCostStats(summary, electricalInputWh, gas, archive, infoOpen = false) {
  const { electricityCostMilli: milli, electricityCostPartial: partial, electricityCostEstimated: estimated,
    electricitySingleRate: singleRate } = summary;
  const average = !partial && Number.isFinite(milli) && electricalInputWh > 0
    ? milli * 1000 / electricalInputWh : null;
  const fixedNote = t("tariffBackfill.estimated");
  const hasSingleRate = !partial && Number.isFinite(singleRate);
  const notes = [partial ? t("energy.costIncomplete") : "", estimated ? fixedNote : "",
    hasSingleRate ? `${currency(singleRate, 3)}/kWh` : ""].filter(Boolean).join(" · ");
  const total = gas && Number.isFinite(milli) && Number.isFinite(gas.costMilli) ? milli + gas.costMilli : null;
  return [
    renderStatCard({ label: t("energy.costElectricityCard"), value: currency(milli), note: notes }),
    ...(gas ? [
      renderGasCostCard(gas, archive, infoOpen),
      renderStatCard({ label: t("energy.costTotal"), value: currency(total),
        note: total === null || partial || gas.missing.length || gas.missingElectricity ? t("energy.costIncomplete") : "" }),
    ] : []),
    ...(hasSingleRate ? [] : [renderStatCard({
      label: t("energy.costAverageElectricity"), value: currency(average, 3), valueSuffix: average === null ? "" : "/kWh",
      note: average === null ? "" : estimated ? fixedNote : t("energy.costWeighted"),
    })]),
  ].join("");
}

function boilerModelNote(electric, archive) {
  return t(electric ? "boilerHistory.electricModel" : "boilerHistory.gasModel",
    { heat: formatNumber(archive.gasWh / 1000, { maximumFractionDigits: 3 }) });
}

function renderBoilerCostInfo(content, open) {
  return `<details class="oq-boiler-estimate-info" data-oq-boiler-estimate-info${open ? " open" : ""}>
    <summary class="oq-settings-info-button" aria-label="${escapeHtml(t("boilerHistory.estimateInfo"))}"><span aria-hidden="true">i</span></summary>
    <div>${content}</div>
  </details>`;
}

function renderGasCostCard(gas, archive, infoOpen) {
  const count = gas.estimates.size;
  const note = count ? `${t("boilerHistory.recordedGas")} · ${formatBoilerQuantity(gas.quantity, false)}` : "";
  const info = t("boilerHistory.coverage", { count }) + " " + boilerModelNote(false, archive);
  return `<div class="oq-boiler-estimate">
    ${renderStatCard({ label: t("energy.costGas"),
      value: count ? currency(gas.costMilli) : t("energy.costNoGasEstimate"), note })}
    ${renderBoilerCostInfo(`<p>${escapeHtml(info)}</p>`, infoOpen)}
  </div>`;
}

export function renderBoilerCostStats(records = [], archive, { timelineOpen = false, infoOpen = false,
  timelineInfoOpen = false, gasInSummary = false } = {}) {
  if (!archive || !records.length) return "";
  const periods = [];
  for (const record of [...records].sort((a, b) => a.dateKey - b.dateKey)) {
    let period = periods.at(-1);
    if (!period || period.electric !== record.electric) {
      period = { from: record.dateKey, electric: record.electric, count: 0, quantity: 0, costMilli: 0 };
      periods.push(period);
    }
    const estimate = estimateBoilerCost(record, archive);
    period.to = record.dateKey;
    period.count += 1;
    period.quantity += estimate.quantity;
    period.costMilli += estimate.costMilli;
  }

  if (periods.length === 1) {
    const { electric, count, quantity, costMilli } = periods[0];
    if (!electric) {
      if (gasInSummary) return "";
      return `<div class="oq-energy-history-stats oq-energy-history-stats--two">
        ${renderGasCostCard(getGasCostHistory(records, archive, []), archive, infoOpen)}</div>`;
    }
    const cost = t("boilerHistory.estimatedCost", { cost: currency(costMilli) });
    const info = t("boilerHistory.coverage", { count }) + " " + boilerModelNote(electric, archive);
    return `<div class="oq-energy-history-stats oq-energy-history-stats--two">
      <div class="oq-boiler-estimate">
        ${renderStatCard({
          label: t("boilerHistory.recordedElectric"),
          value: formatBoilerQuantity(quantity, electric),
          note: cost,
        })}
        ${renderBoilerCostInfo(`<p>${escapeHtml(info)}</p>`, infoOpen)}
      </div>
    </div>`;
  }

  const date = key => formatDate(parseEnergyHistoryDateKey(key).date, { day: "numeric", month: "short", year: "numeric" });
  const dates = ({ from, to }) => from === to ? date(from) : `${date(from)} – ${date(to)}`;
  const assumptions = [false, true].map(electric => `<p>${escapeHtml(boilerModelNote(electric, archive))}</p>`).join("");
  const coverage = periods.map(period =>
    `<li>${escapeHtml(dates(period))} · ${escapeHtml(t("boilerHistory.timelineDays", { count: period.count }))}</li>`).join("");
  return `<details class="oq-energy-history-rates" data-oq-boiler-timeline${timelineOpen ? " open" : ""}>
    <summary>${escapeHtml(t("boilerHistory.timeline"))}</summary>
    <div class="oq-energy-history-rate-list"><table><tbody>${periods.map(period => {
      const { electric, quantity, costMilli } = period;
      return `<tr><th scope="row">${escapeHtml(dates(period))} · ${escapeHtml(t(electric ? "boilerHistory.electric" : "boilerHistory.gas"))}</th>
        <td>${escapeHtml(formatBoilerQuantity(quantity, electric))} · ${escapeHtml(currency(costMilli))}</td></tr>`;
    }).join("")}</tbody></table></div>
    ${renderBoilerCostInfo(`<p>${escapeHtml(t("boilerHistory.timelineCopy"))}</p><ul>${coverage}</ul>${assumptions}`, timelineInfoOpen)}
  </details>`;
}

export function renderCostChart(records, model, view) {
  if (!records.some(record => Number.isFinite(record.electricityCostMilli) || Number.isFinite(record.gasCostMilli))) {
    return `<div class="oq-energy-history-empty"><span>${escapeHtml(t("energy.costMissing"))}</span></div>`;
  }
  const amounts = records.map(record => [record.electricityCostMilli ?? 0, record.gasCostMilli ?? 0]);
  const low = Math.min(0, ...amounts.map(([power, gas]) => Math.min(0, power) + Math.min(0, gas)));
  const high = Math.max(100, ...amounts.map(([power, gas]) => Math.max(0, power) + Math.max(0, gas)));
  const y = amount => (model.top + (high - amount) / (high - low) * model.plotHeight).toFixed(1);
  const yZero = Number(y(0));
  const tickLabelFits = amount => amount === 0 || Math.abs(Number(y(amount)) - yZero) >= 16;
  const ticks = [...new Set([high, high / 2, 0, low])].map(amount => {
    const show = tickLabelFits(amount) && (amount !== high / 2 || Number(y(amount)) - Number(y(high)) >= 16);
    return { amount, label: show ? formatNumber(amount / 1000, { maximumFractionDigits: 2 }) : "" };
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
    const detail = [record.tooltipLabel || label, `${t("energy.costElectricity")} ${currency(record.electricityCostMilli)}`];
    if (record.gasApplicable || Number.isFinite(record.gasCostMilli)) {
      const gas = Number.isFinite(record.gasCostMilli) ? currency(record.gasCostMilli) : t("energy.costNoGasEstimate");
      detail.push(`${t("energy.costGasEstimated")} ${gas}`);
    }
    if (record.electricityCostPartial || record.gasCostPartial) detail.push(t("energy.costPartial"));
    if (record.electricityCostEstimated) detail.push(t("tariffBackfill.estimated"));
    const tooltip = escapeHtml(detail.join("\n"));
    const showLabel = records.length <= 12 || index === 0 || index === records.length - 1 || index % 3 === 0;
    return `<g class="oq-energy-history-bar-group" data-oq-energy-history-cost data-oq-energy-history-tip="${tooltip}"
      role="img" aria-label="${escapeHtml(detail.join(". "))}" tabindex="0">
      <title>${tooltip}</title><rect x="${left}" y="${model.top}" width="${model.barWidth.toFixed(1)}"
        height="${model.plotHeight}" class="oq-energy-history-hit"/>${stack}
      </g>${showLabel ? `<text x="${center.toFixed(1)}" y="${model.height - 18}" text-anchor="middle"
        class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`;
  }).join("");
  return `<svg class="oq-energy-history-chart oq-energy-history-chart--${escapeHtml(view)}"
      viewBox="${-gutter} 0 ${width} ${model.height}" role="img" aria-label="${escapeHtml(t("energy.costChart"))}">
    <rect x="${-gutter}" width="${width}" height="${model.height}" rx="18" class="oq-energy-history-chart-bg"/>
    <text x="${model.left}" y="18" class="oq-energy-history-axis-unit">€</text>
    ${ticks.map(({ amount, label }) => `<line x1="${model.left}" y1="${y(amount)}" x2="${model.width - model.right}" y2="${y(amount)}"
      class="oq-energy-history-grid-line${amount === 0 ? " oq-energy-history-grid-line--zero" : ""}"/>${label ? `<text x="${labelX}" y="${y(amount)}"
      text-anchor="end" dominant-baseline="middle" class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`).join("")}
    ${bars}</svg>`;
}

export function renderFixedHistoricalRate(rate) {
  if (!Number.isFinite(rate)) return "";
  return `<p>${escapeHtml(`${t("tariffBackfill.estimated")} · ${currency(rate, 3)}/kWh`)}</p>`;
}

export function renderHistoricalRates(raw, dateKey, open = false) {
  const rates = getHistoricalRates(raw, dateKey);
  if (!rates?.prices.length) return "";
  const time = new Intl.DateTimeFormat(getIntlLocale(), {
    timeZone: "Europe/Amsterdam", hour: "2-digit", minute: "2-digit", hourCycle: "h23", timeZoneName: "short",
  });
  const price = (rate, unit) => rate === null ? "—" : `${formatNumber(rate, { maximumFractionDigits: 3 })} ${unit}`;
  return `<details class="oq-energy-history-rates" data-oq-energy-rate-details${open ? " open" : ""}>
    <summary>${escapeHtml(t("energy.recordedRates"))}</summary>
    ${rates.prices.length ? `<div class="oq-energy-history-rate-list"><table><tbody>${rates.prices.map((rate, index) =>
      `<tr><th scope="row">${escapeHtml(time.format((rates.epoch + index * 900) * 1000))}</th>
        <td>${escapeHtml(price(rate, "€/kWh"))}</td></tr>`).join("")}</tbody></table></div>` : ""}
  </details>`;
}
