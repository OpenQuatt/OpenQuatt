import { getHistoricalRates, mergeEnergyHistoryCosts } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { formatNumber, getIntlLocale, t } from "../i18n/index.js";
import { renderStatCard } from "./stat-card.js";

const currency = (milli, digits = 2) => Number.isFinite(milli)
  ? formatNumber(milli / 1000, { style: "currency", currency: "EUR", minimumFractionDigits: digits, maximumFractionDigits: digits })
  : t("common.notAvailable");

export function getCostSummary(records) {
  const costs = records.reduce(mergeEnergyHistoryCosts, {});
  const known = Number.isFinite(costs.electricityCostMilli) || Number.isFinite(costs.gasCostMilli);
  return {
    ...costs,
    total: known ? (costs.electricityCostMilli ?? 0) + (costs.gasCostMilli ?? 0) : null,
    partial: costs.electricityCostPartial || costs.gasCostPartial,
  };
}

export function renderCostStats(summary, electricalInputWh) {
  const average = !summary.electricityCostPartial && Number.isFinite(summary.electricityCostMilli) && electricalInputWh > 0
    ? summary.electricityCostMilli * 1000 / electricalInputWh : null;
  const partialNote = t("energy.costIncomplete");
  const fixedNote = t("tariffBackfill.estimated");
  const note = (partial, estimated) => [partial ? partialNote : "", estimated ? fixedNote : ""].filter(Boolean).join(" · ");
  const estimated = summary.electricityCostEstimated || summary.gasCostEstimated;
  return [
    renderStatCard({
      label: t(summary.partial ? "energy.costKnownTotal" : "energy.costTotal"),
      value: currency(summary.total),
      note: summary.total === null ? "" : note(summary.partial, estimated) || t("energy.costScope"),
    }),
    renderStatCard({
      label: t("energy.costElectricity"), value: currency(summary.electricityCostMilli),
      note: note(summary.electricityCostPartial, summary.electricityCostEstimated),
    }),
    renderStatCard({
      label: t("energy.costGas"), value: currency(summary.gasCostMilli),
      note: note(summary.gasCostPartial, summary.gasCostEstimated),
    }),
    renderStatCard({
      label: t("energy.costAverageElectricity"), value: currency(average, 3),
      valueSuffix: average === null ? "" : "/kWh",
      note: average === null ? "" : summary.electricityCostEstimated ? fixedNote : t("energy.costWeighted"),
    }),
  ].join("");
}

export function renderCostChart(records, model, view) {
  if (!records.some(record => Number.isFinite(record.electricityCostMilli) || Number.isFinite(record.gasCostMilli))) {
    return `<div class="oq-energy-history-empty"><span>${escapeHtml(t("energy.costMissing"))}</span></div>`;
  }
  const amounts = records.map(record => [record.electricityCostMilli ?? 0, record.gasCostMilli ?? 0]);
  const low = Math.min(0, ...amounts.map(pair => pair.reduce((sum, amount) => sum + Math.min(0, amount), 0)));
  const high = Math.max(100, ...amounts.map(pair => pair.reduce((sum, amount) => sum + Math.max(0, amount), 0)));
  const y = amount => (model.top + (high - amount) / (high - low) * model.plotHeight).toFixed(1);
  const ticks = [...new Set([high, high / 2, 0, low])];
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
      return `<rect x="${left}" y="${y(Math.max(start, end))}" width="${model.barWidth.toFixed(1)}"
        height="${Math.abs(Number(y(start)) - Number(y(end))).toFixed(1)}" class="oq-energy-history-bar--${part ? "boiler" : "input"}"/>`;
    }).join("");
    const label = record.label || "";
    const detail = [record.tooltipLabel || label,
      `${t("energy.costElectricity")} ${currency(record.electricityCostMilli)}`,
      `${t("energy.costGas")} ${currency(record.gasCostMilli)}`];
    if (record.electricityCostPartial || record.gasCostPartial) detail.push(t("energy.costPartial"));
    if (record.electricityCostEstimated || record.gasCostEstimated) detail.push(t("tariffBackfill.estimated"));
    const tooltip = escapeHtml(detail.join("\n"));
    const showLabel = records.length <= 12 || index === 0 || index === records.length - 1 || index % 3 === 0;
    return `<g class="oq-energy-history-bar-group" data-oq-energy-history-tip="${tooltip}" tabindex="0">
      <title>${tooltip}</title><rect x="${left}" y="${model.top}" width="${model.barWidth.toFixed(1)}"
        height="${model.plotHeight}" class="oq-energy-history-hit"/>${stack}
      </g>${showLabel ? `<text x="${center.toFixed(1)}" y="${model.height - 18}" text-anchor="middle"
        class="oq-energy-history-axis-label">${escapeHtml(label)}</text>` : ""}`;
  }).join("");
  return `<svg class="oq-energy-history-chart oq-energy-history-chart--${escapeHtml(view)}"
      viewBox="0 0 ${model.width} ${model.height}" role="img" aria-label="${escapeHtml(t("energy.costChart"))}">
    <rect width="${model.width}" height="${model.height}" rx="18" class="oq-energy-history-chart-bg"/>
    <text x="${model.left}" y="18" class="oq-energy-history-axis-unit">€</text>
    ${ticks.map(amount => `<line x1="${model.left}" y1="${y(amount)}" x2="${model.width - model.right}" y2="${y(amount)}"
      class="oq-energy-history-grid-line${amount === 0 ? " oq-energy-history-grid-line--zero" : ""}"/><text x="${model.left - 10}" y="${y(amount)}" text-anchor="end"
      dominant-baseline="middle" class="oq-energy-history-axis-label">${escapeHtml(formatNumber(amount / 1000, { maximumFractionDigits: 2 }))}</text>`).join("")}
    ${bars}</svg>`;
}

export function renderFixedHistoricalRates(rates) {
  if (!rates) return "";
  const values = [
    Number.isFinite(rates.electricity) ? `${t("energy.costElectricity")} ${currency(rates.electricity, 3)}/kWh` : "",
    Number.isFinite(rates.gas) ? `${t("energy.recordedGas")} ${currency(rates.gas, 3)}/m³` : "",
  ].filter(Boolean);
  return `<p>${escapeHtml(`${t("tariffBackfill.estimated")} · ${values.join(" · ")}`)}</p>`;
}

export function renderHistoricalRates(raw, dateKey, open = false) {
  const rates = getHistoricalRates(raw, dateKey);
  if (!rates || !rates.prices.length && rates.gas === null) return "";
  const time = new Intl.DateTimeFormat(getIntlLocale(), {
    timeZone: "Europe/Amsterdam", hour: "2-digit", minute: "2-digit", hourCycle: "h23", timeZoneName: "short",
  });
  const price = (rate, unit) => rate === null ? "—" : `${formatNumber(rate, { maximumFractionDigits: 3 })} ${unit}`;
  return `<details class="oq-energy-history-rates" data-oq-energy-rate-details${open ? " open" : ""}>
    <summary>${escapeHtml(t("energy.recordedRates"))}</summary>
    ${rates.gas === null ? "" : `<p>${escapeHtml(t("energy.recordedGas"))} ${escapeHtml(price(rates.gas, "€/m³"))}</p>`}
    ${rates.prices.length ? `<div class="oq-energy-history-rate-list"><table><tbody>${rates.prices.map((rate, index) =>
      `<tr><th scope="row">${escapeHtml(time.format((rates.epoch + index * 900) * 1000))}</th>
        <td>${escapeHtml(price(rate, "€/kWh"))}</td></tr>`).join("")}</tbody></table></div>` : ""}
  </details>`;
}
