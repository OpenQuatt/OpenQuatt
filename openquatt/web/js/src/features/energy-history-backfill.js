import { formatBoilerQuantity, getBoilerCostArchive } from "../core/boiler-cost-history.js";
import { fetchWithTimeout } from "../core/browser-utils.js";
import { TREND_HISTORY_REFRESH_INTERVAL_MS } from "../core/config.js";
import { addEnergyHistoryDays, formatEnergyHistoryDateLabel, getEnergyHistoryDateKeyFromDate,
  parseEnergyHistoryDateInputValue, parseEnergyHistoryDateKey, parseEnergyHistoryLine } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { getBasePath } from "../core/url-path.js";
import { formatNumber, t } from "../i18n/index.js";
import { parseBoilerCostPeriod, planHistoricalBoilerCosts, writeHistoricalBoilerPlan } from "./historical-boiler-costs.js";
import { readEnergyHistoryCsrfToken, refreshEnergyHistoryData } from "./storage-history.js";

const BATCH_SIZE = 24;
const fields = [
  ["from", "tariffBackfill.from", "date"], ["to", "tariffBackfill.to", "date"],
  ["electricity", "tariffBackfill.electricity", "text"], ["gas", "tariffBackfill.gas", "text"],
];
let form = { draft: {}, plans: null, busy: false, messages: [] };

function parseRange(draft, today) {
  const from = parseEnergyHistoryDateInputValue(draft.from), to = parseEnergyHistoryDateInputValue(draft.to);
  if (!from || !to || from.key > to.key || to.key >= today) throw new Error(t("tariffBackfill.invalidDates"));
  return { from: from.key, to: to.key };
}

export function parseTariffBackfillDraft(draft, today) {
  const range = parseRange(draft, today);
  const value = draft.electricity || "";
  const electricity = /^\d{1,2}(?:[.,]\d{1,3})?$/.test(value) ? Math.round(Number(value.replace(",", ".")) * 1000) : NaN;
  if (!Number.isFinite(electricity) || electricity > 32766) throw new Error(t("tariffBackfill.invalidRates"));
  return { ...range, electricity };
}

function electricityDays(raw, range) {
  const newestByDate = new Map();
  for (const line of raw.split("\n")) {
    const row = parseEnergyHistoryLine(line);
    if (row && row.dateKey >= range.from && row.dateKey <= range.to &&
      row.sequence >= (newestByDate.get(row.dateKey)?.sequence ?? -1)) newestByDate.set(row.dateKey, row);
  }
  return [...newestByDate.values()];
}

function electricitySkipReason(row) {
  if (Number.isFinite(row.electricityCostMilli) || row.electricityCostEstimated) return "already";
  return Number.isFinite(row.electricalInputWh) ? "" : "missing";
}

export function selectTariffBackfillTargets(raw, range) {
  return electricityDays(raw, range).filter(row => !electricitySkipReason(row));
}

function electricityPreviewRows(days, { from, to }) {
  const rows = [];
  let next = from;
  for (const day of days) {
    const date = parseEnergyHistoryDateKey(day.dateKey).date;
    if (day.dateKey > next) rows.push({ dateKey: next, through: getEnergyHistoryDateKeyFromDate(addEnergyHistoryDays(date, -1)) });
    rows.push(day);
    next = getEnergyHistoryDateKeyFromDate(addEnergyHistoryDays(date, 1));
  }
  if (next <= to) rows.push({ dateKey: next, through: to });
  return rows;
}

const supportsElectricity = raw => /^@fixed_backfill\|1\r?$/m.test(raw);
const selector = "[data-oq-history-prices]";
let availability = { electricity: false, mode: 0 };
let availabilityRequest, nextAvailabilityCheck = 0;

const tariffsVisible = () => state.appView === "settings" && state.settingsGroup === "tariffs" && !state.nativeOpen;

export async function refreshHistoricalPriceAvailability() {
  if (!tariffsVisible()) {
    nextAvailabilityCheck = 0;
    return;
  }
  if (availabilityRequest || Date.now() < nextAvailabilityCheck) return;

  // Keep the capability response separate from the date range used in Results.
  availabilityRequest = fetchWithTimeout(`${getBasePath()}/energy/history?meta=1&costs=1`,
    { cache: "no-store" }, 5000, "", response => {
      if (!response.ok) throw new Error();
      return response.text();
    });
  try {
    const raw = await availabilityRequest;
    if (!tariffsVisible()) return;
    availability = { electricity: supportsElectricity(raw), mode: getBoilerCostArchive(raw)?.active ?? 0 };
    nextAvailabilityCheck = Date.now() + TREND_HISTORY_REFRESH_INTERVAL_MS;
    patchHistoricalPricesDom(state.root);
  } catch {
    if (tariffsVisible()) nextAvailabilityCheck = Date.now() + 5000;
  } finally {
    availabilityRequest = null;
  }
}

export function parseHistoricalPricesDraft(draft, today, { electricity, mode }) {
  if (draft.gas && mode !== 1) throw new Error(t("tariffBackfill.gasUnavailable"));
  if (draft.electricity && !electricity && mode !== 2) throw new Error(t("tariffBackfill.unavailable"));
  if (!draft.electricity && !draft.gas) throw new Error(t("tariffBackfill.choosePrice"));
  const range = parseRange(draft, today);
  const fixed = draft.electricity && electricity ? parseTariffBackfillDraft(draft, today) : null;
  const boilerRate = mode === 1 ? draft.gas : mode === 2 ? draft.electricity : "";
  let boiler, boilerError;
  if (boilerRate) {
    try {
      boiler = parseBoilerCostPeriod({ ...draft, rate: boilerRate }, today);
    } catch (error) {
      if (mode !== 2 || !fixed) throw error;
      boilerError = error.message;
    }
  }
  return { range, fixed, boiler, boilerError, mode };
}

export function planHistoricalPrices(raw, { fixed, boiler, boilerError, mode }) {
  const result = [];
  const csrf = readEnergyHistoryCsrfToken(raw);
  if (fixed) {
    const label = "electricityTariffs.electricity";
    if (!csrf || !supportsElectricity(raw)) result.push({ label, error: t("tariffBackfill.unavailable") });
    else {
      const days = electricityDays(raw, fixed).sort((a, b) => a.dateKey - b.dateKey);
      result.push({ label, fixed: true, days, targets: days.filter(day => !electricitySkipReason(day)), ...fixed, csrf });
    }
  }
  if (boiler || boilerError) {
    const label = mode === 2 ? "boilerHistory.electric" : "boilerHistory.gas";
    try {
      result.push(boilerError ? { label, error: boilerError } : { label, ...planHistoricalBoilerCosts(raw, boiler, mode) });
    } catch (error) {
      result.push({ label, error: error.message });
    }
  }
  return result;
}

const isWritable = plan => plan.fixed ? plan.targets.length > 0
  : plan.targets?.length > 0 && plan.targets.length <= plan.archive.available && plan.mode === availability.mode;

function previewDayText(day, plan) {
  let quantity = day.quantity, costMilli = day.costMilli;
  if (plan.fixed) {
    const reason = electricitySkipReason(day);
    if (reason) return t(reason === "already" ? "tariffBackfill.already" : "tariffBackfill.missing");
    quantity = day.electricalInputWh / 1000;
    costMilli = Math.round(day.electricalInputWh * plan.electricity / 1000);
  } else {
    if (day.reason === "already") return t("boilerHistory.already");
    if (day.reason === "sourceConflictDay") return t("boilerHistory.sourceConflictDay");
    if (day.reason) return t("boilerHistory.missing");
  }
  const cost = formatNumber(costMilli / 1000, { style: "currency", currency: "EUR", maximumFractionDigits: 2 });
  return `${formatBoilerQuantity(quantity, plan.fixed || plan.electric)} · ${cost}`;
}

function renderPreview(plan) {
  const title = `<strong>${escapeHtml(t(plan.label))}</strong>`;
  if (plan.error) return `<p>${title} · ${escapeHtml(plan.error)}</p>`;
  const utc = key => {
    const { year, month, day } = parseEnergyHistoryDateKey(key);
    return Date.UTC(year, month - 1, day);
  };
  const dayCount = plan.fixed ? (utc(plan.to) - utc(plan.from)) / 86400000 + 1 : plan.days.length;
  const count = plan.targets.length, skipped = dayCount - count;
  const note = plan.fixed ? "" : t(plan.electric ? "boilerHistory.electricModel" : "boilerHistory.gasModel",
      { heat: formatNumber(plan.archive.gasWh / 1000, { maximumFractionDigits: 3 }) });
  const rows = plan.fixed ? electricityPreviewRows(plan.days, plan) : plan.days;
  return `<div>
    <p>${title} · ${escapeHtml(t("tariffBackfill.summary", { count, skipped }))}</p>
    ${note ? `<p>${escapeHtml(note)}</p>` : ""}
    ${!plan.fixed && count > plan.archive.available ? `<p>${escapeHtml(t("boilerHistory.full"))}</p>` : ""}
    ${rows.length ? `<details class="oq-energy-history-rates">
      <summary>${escapeHtml(t("boilerHistory.days"))}</summary>
      <div class="oq-energy-history-rate-list"><table><tbody>${rows.map(day => {
        const date = formatEnergyHistoryDateLabel(day.dateKey);
        const label = day.through > day.dateKey ? `${date} – ${formatEnergyHistoryDateLabel(day.through)}` : date;
        const description = day.through ? t("tariffBackfill.noRecord") : previewDayText(day, plan);
        return `<tr><th scope="row">${escapeHtml(label)}</th><td>${escapeHtml(description)}</td></tr>`;
      }).join("")}</tbody></table></div>
    </details>` : ""}
  </div>`;
}

function readDraft(panel) {
  return Object.fromEntries([...panel.querySelectorAll("[data-oq-history-price-field]")]
    .map(input => [input.dataset.oqHistoryPriceField, input.value.trim()]));
}

export function renderHistoricalPrices() {
  const { electricity, mode } = availability;
  const existing = state.root?.querySelector(selector);
  const readonly = form.busy || form.plans;
  const draft = !readonly && existing ? { ...form.draft, ...readDraft(existing) } : form.draft;
  const open = existing?.open || readonly;
  if (!electricity && !mode && !form.messages.length && !form.plans && !form.busy) return "";
  const inputFields = fields.filter(([name]) => name === "gas" ? mode === 1
    : name === "electricity" ? electricity || mode === 2 : true);
  return `<details class="oq-settings-advanced" data-oq-history-prices="${Number(electricity)}|${mode}"${open ? " open" : ""}>
    <summary>${escapeHtml(t("tariffBackfill.title"))}</summary>
    <div class="oq-settings-advanced-body">
      <p class="oq-settings-advanced-copy">${escapeHtml(t("tariffBackfill.copy"))}</p>
      ${mode === 2 ? `<p>${escapeHtml(t("tariffBackfill.electricBoiler"))}</p>` : ""}
      <div class="oq-settings-grid oq-tariff-backfill-fields">
        ${inputFields.map(([name, label, type]) => `<label>${escapeHtml(t(label))}
          <input type="${type}" data-oq-history-price-field="${name}" value="${escapeHtml(draft[name] || "")}"
            ${type === "text" ? 'inputmode="decimal" maxlength="6"' : ""}${readonly ? " readonly" : ""}>
        </label>`).join("")}
      </div>
      ${form.plans ? `<div class="oq-settings-grid">${form.plans.map(renderPreview).join("")}</div>` : ""}
      <div role="status" tabindex="-1">${form.messages.map(message => `<p>${escapeHtml(message)}</p>`).join("")}</div>
      <div class="oq-tariff-backfill-actions">
        ${form.plans ? `${form.plans.some(isWritable) ? `<button type="button" class="oq-helper-button oq-helper-button--primary"
          data-oq-action="apply-history-prices" ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.apply"))}</button>` : ""}
          <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="edit-history-prices"
            ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.edit"))}</button>`
          : `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="preview-history-prices"
            ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.preview"))}</button>`}
      </div>
    </div>
  </details>`;
}

function patchHistoricalPricesDom(root, force = false) {
  const mount = root?.querySelector("[data-oq-history-prices-mount]");
  if (!mount) return;
  const signature = `${Number(availability.electricity)}|${availability.mode}`;
  if (!force && signature === mount.querySelector(selector)?.dataset.oqHistoryPrices) return;
  const focused = mount.querySelector(":focus");
  mount.innerHTML = renderHistoricalPrices();
  if (focused) mount.querySelector("[role=status]")?.focus({ preventScroll: true });
}

const refreshForm = () => patchHistoricalPricesDom(state.root, true);

export async function previewHistoricalPrices(button) {
  const panel = button.closest(selector);
  if (!panel || form.busy || form.plans) return;
  const draft = readDraft(panel);
  form = { draft, plans: null, busy: true, messages: [t("tariffBackfill.checking")] };
  refreshForm();
  try {
    const today = Number(new Intl.DateTimeFormat("sv-SE", { timeZone: "Europe/Amsterdam",
      year: "numeric", month: "2-digit", day: "2-digit" }).format(new Date()).replaceAll("-", ""));
    const inputs = parseHistoricalPricesDraft(draft, today, availability);
    const { from, to } = inputs.range;
    const response = await fetch(`${getBasePath()}/energy/history?from=${from}&to=${to}&hours=0&costs=1`, { cache: "no-store" });
    if (!response.ok) throw new Error(t("tariffBackfill.readError"));
    form.plans = planHistoricalPrices(await response.text(), inputs);
    form.messages = [];
  } catch (error) {
    form.messages = [error.message || t("tariffBackfill.readError")];
  } finally {
    form.busy = false;
    refreshForm();
  }
}

export function editHistoricalPrices() {
  if (form.busy) return;
  form.plans = null;
  form.messages = [];
  refreshForm();
}

async function writeElectricityPlan(plan) {
  const outcome = { written: 0, skipped: 0, failed: 0, interrupted: false };
  try {
    for (let index = 0; index < plan.targets.length; index += BATCH_SIZE) {
      const batch = plan.targets.slice(index, index + BATCH_SIZE);
      const body = new URLSearchParams({ csrf_token: plan.csrf, electricity: plan.electricity,
        records: batch.map(row => `${row.sequence}|${row.dateKey}`).join("\n") });
      const response = await fetch(`${getBasePath()}/energy/history/fixed-rates`, { method: "POST", cache: "no-store", body });
      const result = await response.json();
      const counts = [result?.written, result?.skipped, result?.failed];
      if (!response.ok || result?.ok !== true || !counts.every(n => Number.isInteger(n) && n >= 0) ||
        counts.reduce((total, count) => total + count, 0) !== batch.length) throw new Error(t("tariffBackfill.writeError"));
      outcome.written += result.written;
      outcome.skipped += result.skipped;
      outcome.failed += result.failed;
    }
  } catch {
    outcome.interrupted = true;
  }
  return outcome;
}

export async function applyHistoricalPrices() {
  const plans = form.plans;
  if (!plans?.some(isWritable) || form.busy) return;
  form.busy = true;
  form.messages = [t("tariffBackfill.writing")];
  refreshForm();
  const messages = [];
  for (const plan of plans) {
    const label = `${t(plan.label)} · `;
    if (!isWritable(plan)) {
      const reason = plan.error || (plan.targets.length === 0 ? t("tariffBackfill.noDays")
        : plan.mode !== availability.mode ? t("boilerHistory.modeChanged") : t("boilerHistory.full"));
      messages.push(label + reason);
      continue;
    }
    const outcome = await (plan.fixed ? writeElectricityPlan(plan) : writeHistoricalBoilerPlan(plan, () => availability.mode));
    messages.push(label + t(outcome.interrupted ? "tariffBackfill.confirmed" : "tariffBackfill.result", outcome));
    if (outcome.modeChanged) messages.push(label + t("boilerHistory.modeChanged"));
    if (outcome.sourceConflicts) messages.push(label + t("boilerHistory.sourceConflictCount", { count: outcome.sourceConflicts }));
    if (outcome.interrupted) messages.push(label + t("tariffBackfill.writeError"));
  }
  form.plans = null;
  form.busy = false;
  form.messages = messages;
  refreshForm();
  state.energyHistoryLastFetchAt = 0;
  if (state.appView === "results" && await refreshEnergyHistoryData({ force: true })) render();
}
