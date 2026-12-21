import { contractDateInput, contractDateKey, dayBefore, parseContractPrice, requestTariff, submitTariff } from "./tariff-contracts.js";

const DAY_MS = 864e5;
const amount = value => value === null || (typeof value === "string" && /^-?\d{1,19}$/.test(value));
const uint = (value, max = 0xffffffff) => Number.isInteger(value) && value >= 0 && value <= max;
const civil = key => Date.parse(`${contractDateInput(key)}T00:00:00Z`);
const key = time => contractDateKey(new Date(time).toISOString().slice(0, 10));
const carriers = ["electricity", "gas"];

export const dateBefore = dayBefore;
// IDs 0 and 3 were trial methods. Current correction IDs stay unchanged.
export const method = { fill: 1, average: 2, daily: 4, nl: 5, repriceFixed: 6, repriceAverage: 7, repriceDaily: 8, repriceNl: 9 };
export const dutchDual = id => id === method.nl || id === method.repriceNl;
export const dual = id => dutchDual(id) || id === method.daily || id === method.repriceDaily;
export const reprice = id => id >= method.repriceFixed && id <= method.repriceNl;

function validMethod(row) {
  const id = row.method;
  if (!uint(id, method.repriceNl) || id === 0 || id === 3 || ((id === method.fill || reprice(id)) && !row.from_contract))
    return false;
  if (!uint(row.basis ?? 0, 2)) return false;
  if (!dual(id)) return !(row.off_start || row.off_end || row.off_micros || row.basis);
  return row.basis > 0 && row.from_contract && row.carrier === "electricity" && uint(row.off_start, 23)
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
        || typeof row.needs_review !== "boolean" || typeof row.from_contract !== "boolean")) throw Error("corrections-unavailable");
  return data;
}

const encode = ({ start, until, price_micros }) => `${start},${until},${price_micros}`;

function validProjection(data) {
  return typeof data.can_confirm === "boolean" && uint(data.days, 366) && data.days > 0
    && ["covered", "absent", "unreadable", "original_days", "corrected_days"].every(field => uint(data[field], data.days))
    && ["priced_units", "unpriced_units", "measured_units", "estimated_units"]
      .every(field => uint(data[field], Number.MAX_SAFE_INTEGER))
    && ["original_pico", "corrected_pico", "difference_pico"].every(field => amount(data[field]))
    && (!("hourly_pico" in data) || [data.hourly_pico, data.estimated_pico].every(amount)
      && uint(data.hourly_days, data.days) && uint(data.estimated_days, data.days))
    && (!data.can_confirm || (data.status === "preview" && data.corrected_pico !== null));
}

export async function runCorrection(plan, action, { rule, preview, contractRevision } = {}, {
  run = request, wait = () => new Promise(resolve => setTimeout(resolve, 750)),
} = {}) {
  if (action !== "confirm" && !validRule(rule)) return { status: "invalid" };
  const command = action === "confirm" ? { action, preview: String(preview) }
    : { action, carrier: rule.carrier, rule: encode(rule), revision: String(plan.revision),
      method: String(rule.method),
      ...(dual(rule.method) ? { dual: [dutchDual(rule.method) ? "nl" : "daily",
        rule.off_micros, rule.off_start, rule.off_end].join(",") } : {}),
      ...(rule.basis ? { basis: String(rule.basis) } : {}),
      ...(rule.from_contract ? { from_contract: "1" } : {}),
      ...(contractRevision ? { contract_revision: String(contractRevision) } : {}) };
  const { status, data, ticket } = await submitTariff(run, plan.csrf_token, command, wait,
    { attempts: 82, deadlineMs: 61_000, retryBusy: true });
  if (status) return { status };
  if (["conflict", "invalid", "stale", "unavailable", "unconfirmed"].includes(data?.status)) return { status: data.status };
  if (rule && data && data.status === ({ preview: "preview", read: "saved_result", days: "saved_result" })[action] && validProjection(data)
      && data.method === rule.method)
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
let costs = { days: new Map(), revision: 0, pending: false, unavailable: false, needsReview: false };
let stamp = "";
let reload;
let loading;
let retryPartial = false;
export const getTariffCosts = () => costs;

function publish(days = new Map(), pending = false, unavailable = false, needsReview = false) {
  costs = { days, revision: costs.revision + 1, pending, unavailable, needsReview };
}

export function invalidateTariffCosts() {
  stamp = "";
  loading = null;
  retryPartial = false;
  publish(new Map(), true);
  reload?.();
}

function collectPrices(days, rule, data, archive) {
  if (data.status !== "saved_result" || data.archive_revision !== archive || !Array.isArray(data.prices)
      || !data.prices.length || data.prices.length !== data.corrected_days || data.corrected_pico === null) return false;
  let sum = 0n;
  let last = 0;
  const verified = [];
  for (const [date, sequence, rate, pico, estimated] of data.prices) {
    if (!uint(date) || date <= last || date < rule.start || date >= rule.until || !uint(sequence)
        || contractDateKey(contractDateInput(date)) !== date || !Number.isInteger(rate)
        || typeof estimated !== "boolean" || !amount(pico) || pico === null
        || rate < Math.min(rule.price_micros, dual(rule.method) ? rule.off_micros : rule.price_micros)
        || rate > Math.max(rule.price_micros, dual(rule.method) ? rule.off_micros : rule.price_micros)
        || (!estimated && ((dual(rule.method) && !rule.basis) || rule.carrier === "gas" || rule.method === method.average
          || rule.method === method.repriceAverage))) return false;
    if (days.get(date)?.[rule.carrier]) return false;
    verified.push([date, { sequence, rate, pico, estimated, replace: reprice(rule.method) }]);
    sum += BigInt(pico);
    last = date;
  }
  if (sum !== BigInt(data.corrected_pico)) return false;
  for (const [date, price] of verified)
    days.set(date, { ...days.get(date), [rule.carrier]: price });
  return true;
}

export async function refreshTariffCosts(raw, { render, refresh, run = request, wait } = {}) {
  if (refresh) reload = refresh;
  const meta = /^@pricing\|(\d+)\|(\d+)$/m.exec(raw);
  if (!meta) {
    if (stamp || costs.pending || costs.unavailable) publish();
    stamp = "";
    loading = null;
    retryPartial = false;
    return costs;
  }
  const boot = /^@csrf\|(.+)$/m.exec(raw)?.[1];
  const token = boot?.replace(/\.\d+$/, "");
  const next = boot + meta[0];
  const same = stamp === next;
  if (same && loading) {
    const shared = await loading.promise;
    if (shared !== costs) return;
    render?.();
    return shared;
  }
  if (same && !costs.unavailable && !retryPartial) return costs;
  if (!same || !costs.days.size) publish(new Map(), true);
  stamp = next;
  const pending = loading = {};
  pending.promise = readTariffCosts(pending, meta, token, { render, run, wait });
  return pending.promise;
}

async function readTariffCosts(pending, meta, token, { render, run, wait }) {
  try {
    const plan = await loadCorrections(run);
    const current = reply => reply.csrf_token === token && reply.revision === Number(meta[1]);
    if (!current(plan)) throw Error("pricing-changed");
    const days = new Map();
    let needsReview = false;
    let incomplete = false;
    for (const rule of plan.rules) {
      if (pending !== loading) return;
      if (!rule.method) continue;
      if (rule.needs_review) {
        needsReview = true;
        continue;
      }
      const data = await runCorrection(plan, "days", { rule }, { run, wait });
      if (data.status === "saved_result" && data.archive_revision !== Number(meta[2]))
        throw Error("pricing-changed");
      if (data.status === "stale") needsReview = true;
      else if (!collectPrices(days, rule, data, Number(meta[2]))) incomplete = true;
    }
    if (days.size && (needsReview || incomplete) && !current(await loadCorrections(run))) throw Error("pricing-changed");
    if (pending !== loading) return;
    retryPartial = incomplete;
    publish(days, false, incomplete && !days.size, needsReview || incomplete);
  } catch {
    if (pending !== loading) return;
    publish(new Map(), false, true);
  }
  loading = null;
  const result = costs;
  render?.();
  return result;
}
