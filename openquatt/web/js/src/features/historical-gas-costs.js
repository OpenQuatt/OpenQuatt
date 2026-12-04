import {
  getEnergyHistoryDateKeyFromDate, parseEnergyHistoryDateInputValue, parseEnergyHistoryDateKey,
} from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { getBasePath } from "../core/url-path.js";
import { formatDate, formatNumber, t } from "../i18n/index.js";

const fields = [
  ["from", "tariffBackfill.from", "date"], ["to", "tariffBackfill.to", "date"],
  ["volume", "historicalGasCosts.volume", "text"], ["rate", "historicalGasCosts.rate", "text"],
];
let form = { draft: {}, estimate: null, message: "" };

function decimalMilli(raw) {
  const match = /^(\d{1,6})(?:[,.](\d{1,3}))?$/.exec(String(raw ?? "").trim());
  return match ? Number(match[1]) * 1000 + Number((match[2] || "").padEnd(3, "0")) : NaN;
}

function gasEstimate(from, to, volume, rate, today) {
  if (!Number.isInteger(today) || !parseEnergyHistoryDateKey(from) || !parseEnergyHistoryDateKey(to) || from > to || to >= today) {
    throw new Error(t("tariffBackfill.invalidDates"));
  }
  if (!Number.isInteger(volume) || volume < 0 || volume > 999_999_999 || !Number.isInteger(rate) || rate < 0 || rate > 25_000) {
    throw new Error(t("historicalGasCosts.invalidValues"));
  }
  return { from, to, volume, rate, cents: Math.round(volume * rate / 10_000) };
}

export function previewHistoricalGasCosts(draft, today) {
  return gasEstimate(parseEnergyHistoryDateInputValue(draft.from)?.key, parseEnergyHistoryDateInputValue(draft.to)?.key,
    decimalMilli(draft.volume), decimalMilli(draft.rate), today);
}

const storagePrefix = path => `oq-historical-gas-v1:${encodeURIComponent(path)}:`;

export function rememberHistoricalGasCosts(storage, path, estimate) {
  // A distinct set of inputs has its own key. Repeated saves of the same
  // calculation cannot duplicate it or replace a different calculation.
  const key = `${storagePrefix(path)}${[estimate.from, estimate.to, estimate.volume, estimate.rate].join("|")}`;
  if (storage.getItem(key) === "1") return false;
  storage.setItem(key, "1");
  return true;
}

export function readHistoricalGasCosts(storage, path, today) {
  const prefix = storagePrefix(path);
  const records = [];
  for (let index = 0; index < storage.length; index++) {
    const key = storage.key(index);
    if (!key?.startsWith(prefix) || storage.getItem(key) !== "1") continue;
    const tuple = key.slice(prefix.length);
    if (!/^\d{8}\|\d{8}\|\d+\|\d+$/.test(tuple)) continue;
    try {
      records.push(gasEstimate(...tuple.split("|").map(Number), today));
    } catch {
      // Ignore stored entries outside the current validation rules.
    }
  }
  return records.sort((a, b) => b.to - a.to || b.from - a.from || a.volume - b.volume || a.rate - b.rate);
}

function estimateText(estimate) {
  const date = key => formatDate(parseEnergyHistoryDateKey(key).date, { dateStyle: "medium" });
  return t("historicalGasCosts.detail", {
    from: date(estimate.from), to: date(estimate.to),
    volume: formatNumber(estimate.volume / 1000, { maximumFractionDigits: 3 }),
    rate: formatNumber(estimate.rate / 1000, { maximumFractionDigits: 3 }),
    cost: formatNumber(estimate.cents / 100, { style: "currency", currency: "EUR" }),
  });
}

export function renderHistoricalGasCosts() {
  const open = state.root?.querySelector("[data-oq-historical-gas]")?.open || form.estimate;
  let records = [];
  try {
    records = readHistoricalGasCosts(window.localStorage, getBasePath(), getEnergyHistoryDateKeyFromDate(new Date()));
  } catch {
    // The preview remains usable when browser storage is unavailable.
  }
  return `<details class="oq-settings-advanced" data-oq-historical-gas${open ? " open" : ""}>
    <summary>${escapeHtml(t("historicalGasCosts.title"))}</summary>
    <div class="oq-settings-advanced-body">
      <p class="oq-settings-advanced-copy">${escapeHtml(t("historicalGasCosts.copy"))}</p>
      <div class="oq-settings-grid oq-tariff-backfill-fields">
        ${fields.map(([name, label, type]) => `<label>${escapeHtml(t(label))}
          <input type="${type}" data-oq-historical-gas-field="${name}" value="${escapeHtml(form.draft[name] || "")}"
            ${type === "text" ? 'inputmode="decimal" maxlength="10"' : ""}${form.estimate ? " readonly" : ""}>
        </label>`).join("")}
      </div>
      <p role="status">${escapeHtml(form.message || (form.estimate ? estimateText(form.estimate) : ""))}</p>
      <div class="oq-tariff-backfill-actions">
        ${form.estimate ? `<button type="button" class="oq-helper-button oq-helper-button--primary" data-oq-action="save-historical-gas">${escapeHtml(t("historicalGasCosts.save"))}</button>
          <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="edit-historical-gas">${escapeHtml(t("tariffBackfill.edit"))}</button>`
          : `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="preview-historical-gas">${escapeHtml(t("historicalGasCosts.preview"))}</button>`}
      </div>
      ${records.length ? `<ul aria-label="${escapeHtml(t("historicalGasCosts.savedTitle"))}">
        ${records.map(record => `<li>${escapeHtml(estimateText(record))}</li>`).join("")}
      </ul>` : ""}
    </div>
  </details>`;
}

export function prepareHistoricalGasCosts(button) {
  const panel = button.closest("[data-oq-historical-gas]");
  if (!panel) return;
  const draft = Object.fromEntries([...panel.querySelectorAll("[data-oq-historical-gas-field]")]
    .map(input => [input.dataset.oqHistoricalGasField, input.value.trim()]));
  try {
    form = { draft, estimate: previewHistoricalGasCosts(draft, getEnergyHistoryDateKeyFromDate(new Date())), message: "" };
  } catch (error) {
    form = { draft, estimate: null, message: error.message };
  }
  render();
}

export function editHistoricalGasCosts() {
  form = { ...form, estimate: null, message: "" };
  render();
}

export function saveHistoricalGasCosts() {
  if (!form.estimate) return;
  try {
    const stored = rememberHistoricalGasCosts(window.localStorage, getBasePath(), form.estimate);
    form = { draft: {}, estimate: null, message: t(stored ? "historicalGasCosts.saved" : "historicalGasCosts.duplicate") };
  } catch {
    form.message = t("historicalGasCosts.storageError");
  }
  render();
}
