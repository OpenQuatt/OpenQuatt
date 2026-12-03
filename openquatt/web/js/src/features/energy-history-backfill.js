import { getEnergyHistoryDateKeyFromDate, parseEnergyHistoryDateInputValue, parseEnergyHistoryLine } from "../core/energy-history-domain.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";
import { readEnergyHistoryCsrfToken, refreshEnergyHistoryData } from "./storage-history.js";

const BATCH_SIZE = 24;
const fields = [
  ["from", "tariffBackfill.from", "date"], ["to", "tariffBackfill.to", "date"],
  ["electricity", "tariffBackfill.electricity", "text"], ["gas", "tariffBackfill.gas", "text"],
];
let form = { draft: {}, plan: null, busy: false, message: "" };

function parseRate(value) {
  if (!value) return null;
  const milli = /^\d{1,2}(?:[.,]\d{1,3})?$/.test(value) ? Math.round(Number(value.replace(",", ".")) * 1000) : NaN;
  return milli >= 0 && milli <= 32766 ? milli : NaN;
}

export function parseTariffBackfillDraft(draft, today) {
  const from = parseEnergyHistoryDateInputValue(draft.from), to = parseEnergyHistoryDateInputValue(draft.to);
  if (!from || !to || from.key > to.key || to.key >= today) throw new Error(t("tariffBackfill.invalidDates"));
  const electricity = parseRate(draft.electricity), gas = parseRate(draft.gas);
  if (Number.isNaN(electricity) || Number.isNaN(gas) || (electricity === null && gas === null)) {
    throw new Error(t("tariffBackfill.invalidRates"));
  }
  return { from: from.key, to: to.key, electricity, gas };
}

export function selectTariffBackfillTargets(raw, range) {
  const newestByDate = new Map();
  for (const line of raw.split("\n")) {
    const row = parseEnergyHistoryLine(line);
    if (row && row.dateKey >= range.from && row.dateKey <= range.to &&
      row.sequence >= (newestByDate.get(row.dateKey)?.sequence ?? -1)) newestByDate.set(row.dateKey, row);
  }
  return [...newestByDate.values()].filter(row => !Number.isFinite(row.electricityCostMilli) &&
    !Number.isFinite(row.gasCostMilli) && !row.electricityCostEstimated && !row.gasCostEstimated &&
    ((range.electricity !== null && Number.isFinite(row.electricalInputWh)) ||
      (range.gas !== null && Number.isFinite(row.boilerHeatOutputWh))));
}

export function renderTariffBackfill() {
  const open = state.root?.querySelector("[data-oq-tariff-backfill]")?.open || form.busy || form.plan;
  return `<details class="oq-settings-advanced" data-oq-tariff-backfill${open ? " open" : ""}>
    <summary>${escapeHtml(t("tariffBackfill.title"))}</summary>
    <div class="oq-settings-advanced-body">
      <p class="oq-settings-advanced-copy">${escapeHtml(t("tariffBackfill.copy"))}</p>
      <div class="oq-settings-grid oq-tariff-backfill-fields">
        ${fields.map(([name, label, type]) => `<label>${escapeHtml(t(label))}
          <input type="${type}" data-oq-tariff-backfill-field="${name}" value="${escapeHtml(form.draft[name] || "")}"
            ${type === "text" ? 'inputmode="decimal" maxlength="6"' : ""}${form.busy || form.plan ? " readonly" : ""}>
        </label>`).join("")}
      </div>
      <p role="status">${escapeHtml(form.message)}</p>
      <div class="oq-tariff-backfill-actions">
        ${form.plan ? `<button type="button" class="oq-helper-button oq-helper-button--primary" data-oq-action="write-history-fixed-rates" ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.apply"))}</button>
          <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="edit-history-fixed-rates" ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.edit"))}</button>`
          : `<button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="preview-history-fixed-rates" ${form.busy ? "disabled" : ""}>${escapeHtml(t("tariffBackfill.preview"))}</button>`}
      </div>
    </div>
  </details>`;
}

export async function previewTariffBackfill(button) {
  const panel = button.closest("[data-oq-tariff-backfill]");
  if (!panel || form.busy) return;
  const draft = Object.fromEntries([...panel.querySelectorAll("[data-oq-tariff-backfill-field]")]
    .map(input => [input.dataset.oqTariffBackfillField, input.value.trim()]));
  form = { draft, plan: null, busy: true, message: t("tariffBackfill.checking") };
  render();
  try {
    const range = parseTariffBackfillDraft(draft, getEnergyHistoryDateKeyFromDate(new Date()));
    const response = await fetch(`${getBasePath()}/energy/history?from=${range.from}&to=${range.to}&hours=0&costs=1`, { cache: "no-store" });
    if (!response.ok) throw new Error(t("tariffBackfill.readError"));
    const raw = await response.text();
    const csrf = readEnergyHistoryCsrfToken(raw);
    if (!csrf || !/^@fixed_backfill\|1$/m.test(raw)) throw new Error(t("tariffBackfill.unavailable"));
    const targets = selectTariffBackfillTargets(raw, range);
    form.plan = targets.length ? { ...range, targets, csrf } : null;
    form.message = targets.length ? t("tariffBackfill.ready", { count: targets.length }) : t("tariffBackfill.none");
  } catch (error) {
    form.message = error.message || t("tariffBackfill.readError");
  } finally {
    form.busy = false;
    render();
  }
}

export function editTariffBackfill() {
  if (form.busy) return;
  form.plan = null;
  form.message = "";
  render();
}

export async function writeTariffBackfill() {
  const plan = form.plan;
  if (!plan || form.busy) return;
  form.busy = true;
  form.message = t("tariffBackfill.writing");
  render();
  let written = 0, skipped = 0, failed = 0, interrupted = false;
  try {
    for (let index = 0; index < plan.targets.length; index += BATCH_SIZE) {
      const batch = plan.targets.slice(index, index + BATCH_SIZE);
      const body = new URLSearchParams({ csrf_token: plan.csrf, electricity: plan.electricity ?? "", gas: plan.gas ?? "",
        records: batch.map(row => `${row.sequence}|${row.dateKey}`).join("\n") });
      const response = await fetch(`${getBasePath()}/energy/history/fixed-rates`, { method: "POST", cache: "no-store", body });
      const result = await response.json();
      if (!response.ok || result?.ok !== true || ![result.written, result.skipped, result.failed].every(Number.isInteger) ||
        result.written + result.skipped + result.failed !== batch.length) throw new Error(t("tariffBackfill.writeError"));
      written += result.written;
      skipped += result.skipped;
      failed += result.failed;
    }
  } catch (_error) {
    interrupted = true;
  } finally {
    form.plan = null;
    form.busy = false;
    form.message = [t("tariffBackfill.result", { written, skipped, failed }),
      interrupted ? t("tariffBackfill.writeError") : ""].filter(Boolean).join(" ");
    render();
    void refreshEnergyHistoryData({ force: true });
  }
}
