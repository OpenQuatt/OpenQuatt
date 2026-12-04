import { boilerCostRateCode, estimateBoilerCost, formatBoilerQuantity, getBoilerCostArchive, getBoilerCostRecords,
  MAX_BOILER_HEAT_WH, MAX_BOILER_RATE } from "../core/boiler-cost-history.js";
import { addEnergyHistoryDays, formatEnergyHistoryDateLabel, getEnergyHistoryDateKeyFromDate,
  parseEnergyHistoryDateInputValue, parseEnergyHistoryLine } from "../core/energy-history-domain.js";
import { getEntityValue } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { getBasePath } from "../core/url-path.js";
import { formatNumber, t } from "../i18n/index.js";
import { postEnergyHistoryImportLines, readEnergyHistoryCsrfToken, refreshEnergyHistoryData } from "./storage-history.js";

let form = { draft: {}, plan: null, busy: false, message: "" };
const fields = [["from", "tariffBackfill.from"], ["to", "tariffBackfill.to"]];
const rateUnit = electric => electric ? "€/kWh" : "€/m³";
const quantity = value => formatNumber(value, { maximumFractionDigits: 3 });
const money = milli => formatNumber(milli / 1000, { style: "currency", currency: "EUR", maximumFractionDigits: 2 });
const currentMode = () => ({ Gas: 1, "Electric boiler": 2 }[getEntityValue("boilerHistoryFuel")] || 0);

export function parseBoilerCostPeriod(draft, today) {
  const from = parseEnergyHistoryDateInputValue(draft.from);
  const to = parseEnergyHistoryDateInputValue(draft.to);
  if (!from || !to || from.key > to.key || to.key >= today ||
    addEnergyHistoryDays(from.date, 365).getTime() < to.date.getTime()) throw new Error(t("boilerHistory.dates"));
  const text = String(draft.rate || "");
  const rate = /^\d{1,2}(?:[.,]\d{1,3})?$/.test(text) ? Math.round(Number(text.replace(",", ".")) * 1000) : NaN;
  if (!Number.isInteger(rate) || rate > MAX_BOILER_RATE) throw new Error(t("boilerHistory.badRate"));
  return { from, to, rate };
}

export function planHistoricalBoilerCosts(raw, period, mode) {
  const archive = getBoilerCostArchive(raw);
  const csrf = readEnergyHistoryCsrfToken(raw);
  if (!csrf || !archive) throw new Error(t("boilerHistory.unavailable"));
  if (!mode || archive.active !== mode) throw new Error(t("boilerHistory.modeChanged"));
  const existing = getBoilerCostRecords(raw);
  const newest = new Map();
  for (const line of raw.split("\n")) {
    const day = parseEnergyHistoryLine(line);
    if (day && day.dateKey >= period.from.key && day.dateKey <= period.to.key &&
      day.sequence >= (newest.get(day.dateKey)?.sequence ?? -1)) newest.set(day.dateKey, day);
  }
  const electric = mode === 2;
  const rateCode = boilerCostRateCode(period.rate, electric);
  const days = [];
  for (let date = period.from.date; date <= period.to.date; date = addEnergyHistoryDays(date, 1)) {
    const dateKey = getEnergyHistoryDateKeyFromDate(date);
    const day = newest.get(dateKey);
    const heatWh = day?.boilerHeatOutputWh;
    const previous = existing.get(dateKey);
    const reason = previous ? previous.electric === electric ? "already" : "sourceConflictDay" :
      !day || day.partial || !Number.isInteger(heatWh) || heatWh <= 0 || heatWh > MAX_BOILER_HEAT_WH ? "missing" : "";
    const details = reason ? {} : estimateBoilerCost({ heatWh, rate: period.rate, electric }, archive);
    days.push({ dateKey, sequence: day?.sequence, reason, ...details });
  }
  const targets = days.filter(day => !day.reason);
  return { csrf, archive, mode, electric, rateCode, days, targets,
    quantity: targets.reduce((sum, day) => sum + day.quantity, 0),
    costMilli: targets.reduce((sum, day) => sum + day.costMilli, 0) };
}

function previewDayText(day, electric) {
  switch (day.reason) {
    case "already": return t("boilerHistory.already");
    case "sourceConflictDay": return t("boilerHistory.sourceConflictDay");
    case "missing": return t("boilerHistory.missing");
    default: return `${formatBoilerQuantity(day.quantity, electric)} · ${money(day.costMilli)}`;
  }
}

function renderPreview(plan) {
  const total = plan.targets.length ? t("boilerHistory.previewTotal", {
    count: plan.targets.length, skipped: plan.days.length - plan.targets.length,
    quantity: formatBoilerQuantity(plan.quantity, plan.electric), cost: money(plan.costMilli),
  }) : t("boilerHistory.none", { skipped: plan.days.length });
  const conflicts = plan.days.filter(day => day.reason === "sourceConflictDay").length;
  const assumption = t(plan.electric ? "boilerHistory.electricModel" : "boilerHistory.gasModel",
    { heat: quantity(plan.archive.gasWh / 1000) });
  return `<p>${escapeHtml(total)}</p><p>${escapeHtml(assumption)}</p>
    ${conflicts ? `<p>${escapeHtml(t("boilerHistory.sourceConflictCount", { count: conflicts }))}</p>` : ""}
    <details class="oq-energy-history-rates">
      <summary>${escapeHtml(t("boilerHistory.days"))}</summary>
      <div class="oq-energy-history-rate-list"><table><tbody>${plan.days.map(day =>
        `<tr><th scope="row">${escapeHtml(formatEnergyHistoryDateLabel(day.dateKey))}</th>
          <td>${escapeHtml(previewDayText(day, plan.electric))}</td></tr>`).join("")}</tbody></table></div>
    </details>`;
}

export function renderHistoricalBoilerCosts() {
  const mode = currentMode();
  const open = state.root?.querySelector("[data-oq-boiler-history]")?.open || form.busy || form.plan;
  const editable = !form.busy && !form.plan;
  const canWrite = form.plan?.targets.length > 0 && form.plan.targets.length <= form.plan.archive.available &&
    form.plan.mode === mode;
  const unit = rateUnit(mode === 2);
  return `<details class="oq-settings-advanced" data-oq-boiler-history${open ? " open" : ""}>
    <summary>${escapeHtml(t("boilerHistory.title"))}</summary>
    <div class="oq-settings-advanced-body">
      <p class="oq-settings-advanced-copy">${escapeHtml(t("boilerHistory.copy"))}</p>
      ${mode ? `<p>${escapeHtml(t("boilerHistory.selected", { fuel: t(mode === 2 ? "boilerHistory.electric" : "boilerHistory.gas") }))}</p>
      <div class="oq-settings-grid oq-tariff-backfill-fields">
        ${fields.map(([name, label]) => `<label>${escapeHtml(t(label))}
          <input type="date" data-oq-boiler-history-field="${name}" value="${escapeHtml(form.draft[name] || "")}" ${editable ? "" : "readonly"}>
        </label>`).join("")}
        <label>${escapeHtml(t("boilerHistory.rate", { unit }))}
          <input type="text" inputmode="decimal" maxlength="6" data-oq-boiler-history-field="rate"
            value="${escapeHtml(form.draft.rate || "")}" ${editable ? "" : "readonly"}>
        </label>
      </div>` : `<p>${escapeHtml(t("boilerHistory.chooseFuel"))}</p>`}
      <p role="status">${escapeHtml(form.message)}</p>
      ${form.plan ? renderPreview(form.plan) : ""}
      ${form.plan?.targets.length > form.plan?.archive.available ? `<p>${escapeHtml(t("boilerHistory.full"))}</p>` : ""}
      <div class="oq-tariff-backfill-actions">
        ${form.plan ? `${canWrite ? `<button type="button" class="oq-helper-button oq-helper-button--primary"
          data-oq-action="save-historical-boiler" ${form.busy ? "disabled" : ""}>${escapeHtml(t("boilerHistory.save"))}</button>` : ""}
          <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="edit-historical-boiler"
            ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.edit"))}</button>`
          : mode ? `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="preview-historical-boiler"
            ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.preview"))}</button>` : ""}
        <a class="oq-helper-button oq-helper-button--ghost" href="${escapeHtml(getBasePath())}/?view=results">${escapeHtml(t("tariffBackfill.viewResults"))}</a>
      </div>
    </div>
  </details>`;
}

export async function previewHistoricalBoilerCosts(button) {
  const panel = button.closest("[data-oq-boiler-history]");
  const mode = currentMode();
  if (!panel || !mode || form.busy) return;
  const draft = Object.fromEntries([...panel.querySelectorAll("[data-oq-boiler-history-field]")]
    .map(input => [input.dataset.oqBoilerHistoryField, input.value.trim()]));
  form = { draft, plan: null, busy: true, message: t("tariffBackfill.checking") };
  render();
  try {
    const today = Number(new Intl.DateTimeFormat("sv-SE", { timeZone: "Europe/Amsterdam",
      year: "numeric", month: "2-digit", day: "2-digit" }).format(new Date()).replaceAll("-", ""));
    const period = parseBoilerCostPeriod(draft, today);
    const response = await fetch(`${getBasePath()}/energy/history?from=${period.from.key}&to=${period.to.key}&hours=0`, { cache: "no-store" });
    if (!response.ok) throw new Error(t("tariffBackfill.readError"));
    form.plan = planHistoricalBoilerCosts(await response.text(), period, mode);
    form.message = "";
  } catch (error) {
    form.message = error.message || t("tariffBackfill.readError");
  } finally {
    form.busy = false;
    render();
  }
}

export function editHistoricalBoilerCosts() {
  if (form.busy) return;
  form.plan = null;
  form.message = "";
  render();
}

export async function saveHistoricalBoilerCosts() {
  const plan = form.plan;
  if (!plan?.targets.length || form.busy || plan.targets.length > plan.archive.available) return;
  if (currentMode() !== plan.mode) {
    form.plan = null;
    form.message = t("boilerHistory.modeChanged");
    render();
    return;
  }
  form.busy = true;
  form.message = t("tariffBackfill.writing");
  render();
  let written = 0, skipped = 0, failed = 0, sourceConflicts = 0, interrupted = false;
  try {
    for (let index = 0; index < plan.targets.length; index += 24) {
      const lines = plan.targets.slice(index, index + 24).map(day => `boilerprice|${day.sequence}|${day.dateKey}|${plan.rateCode}`);
      const result = await postEnergyHistoryImportLines(lines, plan.csrf);
      const { boiler_written: added, duplicates, skipped: unavailable, invalid, boiler_conflicts: changed,
        boiler_failed: storageErrors, boiler_full: full, boiler_source_conflicts: otherType = 0 } = result;
      const counts = [added, duplicates, unavailable, invalid, changed, storageErrors, full, otherType];
      if (!counts.every(n => Number.isInteger(n) && n >= 0) ||
        counts.reduce((total, n) => total + n, 0) !== lines.length) throw new Error(t("tariffBackfill.writeError"));
      written += added;
      skipped += duplicates + unavailable + invalid + changed + otherType;
      failed += storageErrors + full;
      sourceConflicts += otherType;
    }
  } catch {
    interrupted = true;
  } finally {
    form.plan = null;
    form.busy = false;
    form.message = [t("tariffBackfill.result", { written, skipped, failed }),
      sourceConflicts ? t("boilerHistory.sourceConflictCount", { count: sourceConflicts }) : "",
      interrupted ? t("tariffBackfill.writeError") : ""].filter(Boolean).join(" ");
    render();
    void refreshEnergyHistoryData({ force: true });
  }
}
