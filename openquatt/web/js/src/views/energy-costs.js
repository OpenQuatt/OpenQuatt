import { estimateBoilerCost, formatBoilerQuantity } from "../core/boiler-cost-history.js";
import { getHistoricalRates, mergeEnergyHistoryCosts, parseEnergyHistoryDateKey } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { formatDate, formatNumber, getIntlLocale, t } from "../i18n/index.js";
import { renderStatCard } from "./stat-card.js";

const currency = (milli, digits = 2) => Number.isFinite(milli)
  ? formatNumber(milli / 1000, { style: "currency", currency: "EUR", minimumFractionDigits: digits, maximumFractionDigits: digits })
  : t("common.notAvailable");

export function getCostSummary(records) {
  return records.reduce(mergeEnergyHistoryCosts, {});
}

export function renderCostStats(summary, electricalInputWh) {
  const { electricityCostMilli: milli, electricityCostPartial: partial, electricityCostEstimated: estimated } = summary;
  const average = !partial && Number.isFinite(milli) && electricalInputWh > 0
    ? milli * 1000 / electricalInputWh : null;
  const fixedNote = t("tariffBackfill.estimated");
  const notes = [partial ? t("energy.costIncomplete") : "", estimated ? fixedNote : ""].filter(Boolean).join(" · ");
  return [
    renderStatCard({ label: t("energy.costElectricity"), value: currency(milli), note: notes }),
    renderStatCard({
      label: t("energy.costAverageElectricity"), value: currency(average, 3), valueSuffix: average === null ? "" : "/kWh",
      note: average === null ? "" : estimated ? fixedNote : t("energy.costWeighted"),
    }),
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

export function renderBoilerCostStats(records = [], archive, { timelineOpen = false, infoOpen = false } = {}) {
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
    const cost = t("boilerHistory.estimatedCost", { cost: currency(costMilli) });
    const info = t("boilerHistory.coverage", { count }) + " " + boilerModelNote(electric, archive);
    return `<div class="oq-energy-history-stats oq-energy-history-stats--two">
      <div class="oq-boiler-estimate">
        ${renderStatCard({
          label: t(electric ? "boilerHistory.recordedElectric" : "boilerHistory.recordedGas"),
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
    ${renderBoilerCostInfo(`<p>${escapeHtml(t("boilerHistory.timelineCopy"))}</p><ul>${coverage}</ul>${assumptions}`, infoOpen)}
  </details>`;
}

export function renderCostChart(records, model, view) {
  if (!records.some(record => Number.isFinite(record.electricityCostMilli))) {
    return `<div class="oq-energy-history-empty"><span>${escapeHtml(t("energy.costMissing"))}</span></div>`;
  }
  const amounts = records.map(record => record.electricityCostMilli ?? 0);
  const low = Math.min(0, ...amounts);
  const high = Math.max(100, ...amounts);
  const y = amount => (model.top + (high - amount) / (high - low) * model.plotHeight).toFixed(1);
  const ticks = [...new Set([high, high / 2, 0, low])].map(amount => ({
    amount,
    label: formatNumber(amount / 1000, { maximumFractionDigits: 2 }),
  }));
  const labelX = model.left - 10;
  // Allow up to 11 SVG units per formatted character at the 14.5 px axis font.
  const gutter = Math.max(0, Math.max(...ticks.map(tick => tick.label.length)) * 11 + 8 - labelX);
  const width = model.width + gutter;
  const bars = records.map((record, index) => {
    const center = model.left + model.barSlot * (index + .5);
    const left = (center - model.barWidth / 2).toFixed(1);
    const amount = amounts[index];
    const stack = amount ? `<rect x="${left}" y="${y(Math.max(0, amount))}" width="${model.barWidth.toFixed(1)}"
      height="${Math.abs(Number(y(amount)) - Number(y(0))).toFixed(1)}" class="oq-energy-history-bar--input"/>` : "";
    const label = record.label || "";
    const detail = [record.tooltipLabel || label, `${t("energy.costElectricity")} ${currency(record.electricityCostMilli)}`];
    if (record.electricityCostPartial) detail.push(t("energy.costPartial"));
    if (record.electricityCostEstimated) detail.push(t("tariffBackfill.estimated"));
    const tooltip = escapeHtml(detail.join("\n"));
    const showLabel = records.length <= 12 || index === 0 || index === records.length - 1 || index % 3 === 0;
    return `<g class="oq-energy-history-bar-group" data-oq-energy-history-tip="${tooltip}" tabindex="0">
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
      class="oq-energy-history-grid-line${amount === 0 ? " oq-energy-history-grid-line--zero" : ""}"/><text x="${labelX}" y="${y(amount)}" text-anchor="end"
      dominant-baseline="middle" class="oq-energy-history-axis-label">${escapeHtml(label)}</text>`).join("")}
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
