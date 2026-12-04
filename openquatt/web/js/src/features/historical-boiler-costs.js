import { boilerCostRateCode, estimateBoilerCost, getBoilerCostArchive, getBoilerCostRecords,
  MAX_BOILER_HEAT_WH, MAX_BOILER_RATE } from "../core/boiler-cost-history.js";
import { addEnergyHistoryDays, getEnergyHistoryDateKeyFromDate,
  parseEnergyHistoryDateInputValue, parseEnergyHistoryLine } from "../core/energy-history-domain.js";
import { getEntityValue } from "../core/entity-store.js";
import { t } from "../i18n/index.js";
import { postEnergyHistoryImportLines, readEnergyHistoryCsrfToken } from "./storage-history.js";

export const getBoilerHistoryMode = () => ({ Gas: 1, "Electric boiler": 2 }[getEntityValue("boilerHistoryFuel")] || 0);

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

export async function writeHistoricalBoilerPlan(plan) {
  const outcome = { written: 0, skipped: 0, failed: 0, sourceConflicts: 0, interrupted: false };
  try {
    for (let index = 0; index < plan.targets.length; index += 24) {
      if (getBoilerHistoryMode() !== plan.mode) {
        outcome.modeChanged = true;
        break;
      }
      const lines = plan.targets.slice(index, index + 24).map(day => `boilerprice|${day.sequence}|${day.dateKey}|${plan.rateCode}`);
      const result = await postEnergyHistoryImportLines(lines, plan.csrf);
      const { boiler_written: added, duplicates, skipped: unavailable, invalid, boiler_conflicts: changed,
        boiler_failed: storageErrors, boiler_full: full, boiler_source_conflicts: otherType = 0 } = result;
      const counts = [added, duplicates, unavailable, invalid, changed, storageErrors, full, otherType];
      if (!counts.every(n => Number.isInteger(n) && n >= 0) ||
        counts.reduce((total, n) => total + n, 0) !== lines.length) throw new Error(t("tariffBackfill.writeError"));
      outcome.written += added;
      outcome.skipped += duplicates + unavailable + invalid + changed + otherType;
      outcome.failed += storageErrors + full;
      outcome.sourceConflicts += otherType;
    }
  } catch {
    outcome.interrupted = true;
  }
  return outcome;
}
