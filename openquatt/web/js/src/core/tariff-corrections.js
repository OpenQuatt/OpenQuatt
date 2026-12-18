import { contractDateInput, contractDateKey, dayBefore, parseContractPrice, requestTariff, submitTariff } from "./tariff-contracts.js";

const DAY_MS = 864e5;
const amount = value => value === null || (typeof value === "string" && /^-?\d{1,19}$/.test(value));
const uint = (value, max = 0xffffffff) => Number.isInteger(value) && value >= 0 && value <= max;
const civil = key => Date.parse(`${contractDateInput(key)}T00:00:00Z`);
const key = time => contractDateKey(new Date(time).toISOString().slice(0, 10));
const carriers = ["electricity", "gas"];

export const dateBefore = dayBefore;
export const method = { legacy: 0, fill: 1, average: 2, compare: 3, daily: 4, nl: 5, repriceFixed: 6, repriceAverage: 7 };
const dual = id => id === method.daily || id === method.nl;

function validMethod(row) {
  const id = row.method ?? 0;
  if (!uint(id, method.repriceAverage) || ((id === method.fill || id > method.nl) && !row.from_contract) ||
      (id === method.compare && row.from_contract)) return false;
  if (!uint(row.basis ?? 0, 2)) return false;
  if (!dual(id)) return !(row.off_start || row.off_end || row.off_micros || row.basis);
  return row.from_contract && row.carrier === "electricity" && uint(row.off_start, 23)
    && uint(row.off_end, 23) && row.off_start !== row.off_end
    && Number.isInteger(row.off_micros) && Math.abs(row.off_micros) <= 25_000_000;
}

function validRule(row) {
  return row && validMethod(row) && carriers.includes(row.carrier) && uint(row.start) && uint(row.until)
    && row.start >= 20200101 && row.until <= 21000101
    && contractDateKey(contractDateInput(row.start)) === row.start && contractDateKey(contractDateInput(row.until)) === row.until
    && row.until > row.start && civil(row.until) - civil(row.start) <= 366 * DAY_MS
    && Number.isInteger(row.price_micros) && Math.abs(row.price_micros) <= 25_000_000;
}

export function correctionRule({ carrier, start, through, price, contract, method: id, basis }) {
  const end = contractDateKey(through);
  const rule = { carrier, start: contractDateKey(start), until: end ? key(civil(end) + DAY_MS) : 0,
    price_micros: parseContractPrice(price) };
  if (contract) {
    if (rule.start < contract.start || end > contract.through) return null;
    rule.from_contract = true;
  }
  if (id) {
    rule.method = id;
    if (dual(id) && contract) {
      const { off_micros, off_start, off_end } = contract;
      Object.assign(rule, { off_micros, off_start, off_end });
      if (basis) rule.basis = basis;
    }
  }
  return validRule(rule) ? rule : null;
}

const request = requestTariff.bind(null, "corrections");

export async function loadCorrections(run = request) {
  const { status, data } = await run("", {});
  if (status !== 200 || !uint(data?.revision) || typeof data.csrf_token !== "string" || !data.csrf_token
      || !Array.isArray(data.rules) || data.rules.length > 16 || data.rules.some(row => !validRule(row)
        || row.method === method.compare || (data.supplements === true ? !uint(row.method, data.reprice === true ? method.repriceAverage : method.nl) : !!row.method)
        || typeof row.needs_review !== "boolean" || typeof row.from_contract !== "boolean")) throw Error("corrections-unavailable");
  return data;
}

const encode = ({ start, until, price_micros }) => `${start},${until},${price_micros}`;

function validProjection(data) {
  return typeof data.can_confirm === "boolean" && uint(data.days, 366) && data.days > 0
    && ["covered", "absent", "unreadable", "original_days", "corrected_days"].every(field => uint(data[field], data.days))
    && (!(data.method > method.nl || "priced_units" in data || "unpriced_units" in data)
      || [data.priced_units, data.unpriced_units].every(units => uint(units, Number.MAX_SAFE_INTEGER)))
    && ["measured_units", "estimated_units"].every(field => uint(data[field], Number.MAX_SAFE_INTEGER))
    && ["original_pico", "corrected_pico", "difference_pico"].every(field => amount(data[field]))
    && (!("hourly_pico" in data) || [data.hourly_pico, data.estimated_pico].every(amount)
      && uint(data.hourly_days, data.days) && uint(data.estimated_days, data.days))
    && (!data.can_confirm || (data.status === "preview" && data.corrected_pico !== null));
}

export async function runCorrection(plan, action, { rule, replace, preview, contractRevision } = {}, {
  run = request, wait = () => new Promise(resolve => setTimeout(resolve, 750)),
} = {}) {
  if (((rule?.method > method.nl || action === "days") && plan.reprice !== true) ||
      (rule?.basis && plan.hourly_dual !== true) || (rule?.method && plan.supplements !== true) || (rule && !validRule(rule)) ||
      (rule?.method === method.compare && action !== "preview")) return { status: "invalid" };
  const command = action === "confirm" ? { action, preview: String(preview) }
    : { action, carrier: rule.carrier, rule: encode(rule), revision: String(plan.revision),
      ...(rule.method ? { method: String(rule.method) } : {}),
      ...(dual(rule.method) ? { dual: [rule.method === method.nl ? "nl" : "daily",
        rule.off_micros, rule.off_start, rule.off_end].join(",") } : {}),
      ...(rule.basis ? { basis: String(rule.basis) } : {}),
      ...(rule.from_contract ? { from_contract: "1" } : {}),
      ...(contractRevision ? { contract_revision: String(contractRevision) } : {}),
      ...(replace ? { replace: encode(replace), ...(replace.from_contract ? { replace_from_contract: "1" } : {}) } : {}) };
  const { status, data, ticket } = await submitTariff(run, plan.csrf_token, command, wait,
    { attempts: 82, deadlineMs: 61_000, retryBusy: true });
  if (status) return { status };
  if (["conflict", "invalid", "stale", "unavailable", "unconfirmed"].includes(data?.status)) return { status: data.status };
  if (data && data.status === ({ preview: "preview", read: "saved_result", days: "saved_result" })[action] && validProjection(data)
      && (data.method ?? 0) === (rule.method ?? 0) && !(rule.method === method.compare && data.can_confirm))
    return { ...data, ticket };
  if (["confirm", "undo"].includes(action) && ["unchanged", "saved"].includes(data?.status))
    return { status: data.status };
  return { status: "unconfirmed" };
}

export function correctionEuros(value, locale) {
  if (value === null || !amount(value)) return null;
  const pico = BigInt(value);
  const cents = (pico + (pico < 0n ? -5_000_000_000n : 5_000_000_000n)) / 10_000_000_000n;
  return new Intl.NumberFormat(locale, { style: "currency", currency: "EUR" }).format(Number(cents) / 100);
}

// The archive remains the source of truth. Derive a view only from complete,
// revalidated responses for the same controller boot and archive revision.
let costs = { days: new Map(), revision: 0, pending: false, unavailable: false };
let stamp = "";
let reload;
export const getTariffCosts = () => costs;

function publish(days = new Map(), pending = false, unavailable = false) {
  costs = { days, revision: costs.revision + 1, pending, unavailable };
}

export function invalidateTariffCosts() {
  stamp = "";
  publish(new Map(), true);
  reload?.();
}

function collectPrices(days, rule, data, archive) {
  if (data.status !== "saved_result" || data.archive_revision !== archive || !Array.isArray(data.prices)
      || !data.prices.length || data.prices.length !== data.corrected_days || data.corrected_pico === null) return false;
  let sum = 0n;
  let last = 0;
  for (const [date, sequence, rate, pico, estimated] of data.prices) {
    if (!uint(date) || date <= last || date < rule.start || date >= rule.until || !uint(sequence)
        || contractDateKey(contractDateInput(date)) !== date || !Number.isInteger(rate)
        || typeof estimated !== "boolean" || !amount(pico) || pico === null
        || rate < Math.min(rule.price_micros, dual(rule.method) ? rule.off_micros : rule.price_micros)
        || rate > Math.max(rule.price_micros, dual(rule.method) ? rule.off_micros : rule.price_micros)
        || (!estimated && ((dual(rule.method) && !rule.basis) || rule.carrier === "gas" || rule.method === method.average
          || rule.method === method.repriceAverage))) return false;
    const day = days.get(date) || {};
    if (day[rule.carrier]) return false;
    day[rule.carrier] = { sequence, rate, pico, estimated, replace: rule.method > method.nl };
    days.set(date, day);
    sum += BigInt(pico);
    last = date;
  }
  return sum === BigInt(data.corrected_pico);
}

export async function refreshTariffCosts(raw, { render, refresh, run = request, wait } = {}) {
  reload = refresh;
  const meta = /^@pricing\|(\d+)\|(\d+)$/m.exec(raw);
  if (!meta) {
    if (stamp || costs.pending || costs.unavailable) publish();
    stamp = "";
    return;
  }
  const boot = /^@csrf\|(.+)$/m.exec(raw)?.[1];
  const next = boot + meta[0];
  if (stamp === next && !costs.unavailable) return;
  stamp = next;
  publish(new Map(), true);
  const pending = costs;
  try {
    const plan = await loadCorrections(run);
    if (!boot || !plan.reprice || plan.revision !== Number(meta[1])) throw Error("pricing-changed");
    const days = new Map();
    for (const rule of plan.rules) {
      if (pending !== costs) return;
      if (!rule.method) continue;
      if (rule.needs_review) throw Error("pricing-stale");
      const data = await runCorrection(plan, "days", { rule }, { run, wait });
      if (!collectPrices(days, rule, data, Number(meta[2]))) throw Error("pricing-incomplete");
    }
    if (pending !== costs) return;
    publish(days);
  } catch {
    if (pending !== costs) return;
    publish(new Map(), false, true);
  }
  render?.();
}
