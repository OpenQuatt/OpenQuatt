import { parseEnergyHistoryDateKey } from "./energy-history-domain.js";
import { formatNumber } from "../i18n/index.js";

const ELECTRIC_FLAG = 2 ** 31;
export const MAX_BOILER_HEAT_WH = 8790000;
export const MAX_BOILER_RATE = 32766;

export function getBoilerCostArchive(raw) {
  const match = /^@boiler_archive\|1\|(\d+)\|(\d+)\|(\d+)\|(\d+)\|(\d+)\|(\d+)\|([012])\r?$/m.exec(raw);
  if (!match) return null;
  const [available, count, oldest, newest, gasWh, electricWh, active] = match.slice(1).map(Number);
  if (gasWh < 1 || electricWh < 1) return null;
  return { available, count, oldest, newest, gasWh, electricWh, active };
}

export function boilerCostRateCode(rate, electric) {
  return rate + (electric ? ELECTRIC_FLAG : 0);
}

export function normalizeBoilerCostRecord(dateKey, heatWh, rateCode) {
  const electric = rateCode >= ELECTRIC_FLAG;
  const rate = rateCode - (electric ? ELECTRIC_FLAG : 0);
  return Number.isInteger(dateKey) && dateKey <= 20991231 && parseEnergyHistoryDateKey(dateKey) &&
    Number.isInteger(heatWh) && heatWh > 0 && heatWh <= MAX_BOILER_HEAT_WH &&
    Number.isInteger(rate) && rate >= 0 && rate <= MAX_BOILER_RATE
    ? { dateKey, heatWh, rateCode, electric, rate } : null;
}

export function getBoilerCostRecords(raw) {
  const records = new Map();
  for (const match of String(raw || "").matchAll(/^@boiler_day\|(\d{8})\|(\d+)\|(\d+)\r?$/gm)) {
    const record = normalizeBoilerCostRecord(...match.slice(1).map(Number));
    // The controller journal keeps the first valid estimate for each day.
    if (record && !records.has(record.dateKey)) records.set(record.dateKey, record);
  }
  return records;
}

export function estimateBoilerCost(record, archive) {
  const quantity = record.heatWh / (record.electric ? archive.electricWh : archive.gasWh);
  return { quantity, costMilli: Math.round(quantity * record.rate) };
}

export function formatBoilerQuantity(quantity, electric) {
  const decimals = electric ? { maximumFractionDigits: 3 } : { minimumFractionDigits: 2, maximumFractionDigits: 2 };
  return `${formatNumber(quantity, decimals)} ${electric ? "kWh" : "m³"}`;
}
