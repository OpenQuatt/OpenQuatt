import { createCsrfForm, fetchWithTimeout } from "./browser-utils.js";
import { getBasePath } from "./url-path.js";

export const CONTRACT_LIMIT = 8;
// Momentopname uit de controller. Een inactieve, eerder gekozen bron
// mag nooit terugvallen op de oude entiteiten.
export const tariffWorkspace = { plan: null, stamp: 0, pending: null, notice: "" };

export function updateTariffWorkspace(plan, notice = "") {
  Object.assign(tariffWorkspace, { plan, stamp: Date.now(), pending: null, notice });
}

export function managedTariff(carrier) {
  const plan = tariffWorkspace.plan;
  if (!plan) return undefined;
  if (!plan.available) return null;
  const source = plan.live[carrier];
  if (!source.managed) return undefined;
  return plan.today ? source.row || null : null;
}

const MAX_PRICE = 25_000_000;
const carrierIds = ["electricity", "gas"];
const rejection = new Set(["stale", "invalid", "clock_unavailable", "storage_unavailable"]);

function uint(value, max = 0xffffffff) {
  return Number.isInteger(value) && value >= 0 && value <= max;
}

export function contractDateKey(value) {
  const match = /^(\d{4})-(\d{2})-(\d{2})$/.exec(value);
  if (!match) return 0;
  const [, yearText, monthText, dayText] = match;
  const year = Number(yearText), month = Number(monthText), day = Number(dayText);
  const check = new Date(Date.UTC(year, month - 1, day));
  return year >= 2019 && year <= 2106 && check.getUTCFullYear() === year && check.getUTCMonth() === month - 1
    && check.getUTCDate() === day ? Number(yearText + monthText + dayText) : 0;
}

export function contractDateInput(key) {
  const date = String(key);
  return date.length === 8 ? `${date.slice(0, 4)}-${date.slice(4, 6)}-${date.slice(6)}` : "";
}

export function parseContractPrice(value) {
  const match = /^(-?)([0-9]{1,2})(?:[,.]([0-9]{1,6}))?$/.exec(String(value).trim());
  if (!match) return null;
  const price = Number(match[2]) * 1_000_000 + Number((match[3] || "").padEnd(6, "0"));
  return price <= MAX_PRICE ? (price && match[1] ? -price : price) : null;
}

const validPrice = amount => Number.isInteger(amount) && Math.abs(amount) <= MAX_PRICE;

export function flatContractPrice(row) {
  if (row.mode === undefined) return row.price_micros;
  return (row.mode === "nl" || row.mode === "daily") && row.normal_micros === row.off_micros ? row.normal_micros : null;
}

function encodeRate(row, carrier) {
  if (row.mode === undefined) return validPrice(row.price_micros) ? String(row.price_micros) : null;
  if (row.price_micros !== undefined) return null;
  if (row.mode === "dynamic") return uint(row.fee_micros, MAX_PRICE) ? `${row.fee_micros},dynamic` : null;
  if (carrier !== "electricity" || !["nl", "daily"].includes(row.mode) ||
      !validPrice(row.normal_micros) || !validPrice(row.off_micros) ||
      !uint(row.off_start, 23) || !uint(row.off_end, 23) || row.off_start === row.off_end) return null;
  return [row.normal_micros, row.mode, row.off_micros, row.off_start, row.off_end].join(",");
}

function encodeRows(rows, carrier) {
  if (!Array.isArray(rows) || rows.length > CONTRACT_LIMIT) return null;
  let previous = null;
  const encoded = [];
  for (const row of rows) {
    if (!row || contractDateKey(contractDateInput(row.start)) !== row.start || !row.start
        || !uint(row.through) || (row.through && (
          contractDateKey(contractDateInput(row.through)) !== row.through || row.through < row.start))
        || (row.scheduled !== undefined && typeof row.scheduled !== "boolean")
      || (previous && (row.start <= previous.start || (!row.scheduled && previous.through >= row.start)))) return null;
    const rate = encodeRate(row, carrier);
    if (rate === null) return null;
    encoded.push(`${row.start},${row.through},${rate}`);
    previous = row;
  }
  return encoded.join(";");
}

export function contractThrough(row, next) {
  return next ? Math.min(row.through || Infinity, dayBefore(next.start)) : row.through;
}

export function expiredContract(rows, index, today) {
  const row = rows[index];
  const end = row && contractThrough(row, rows[index + 1]);
  return !!(today && end && end < today);
}

export function currentContract(rows, today) {
  const row = rows.findLast(item => item.start <= today);
  return row && (!row.through || row.through >= today) ? row : null;
}

export function normalizeContractPlan(payload, carrier) {
  const entries = payload?.carriers;
  if (!carrierIds.includes(carrier) || typeof payload?.csrf_token !== "string" || !payload.csrf_token
      || !Array.isArray(entries) || entries.length !== carrierIds.length
      || carrierIds.some(id => entries.filter(item => item?.carrier === id).length !== 1)) return null;
  const plan = entries.find(item => item.carrier === carrier);
  if (typeof plan.available !== "boolean" || !uint(plan.revision)
      || entries.some(entry => entry.available !== plan.available || entry.revision !== plan.revision
        || encodeRows(entry.rows, entry.carrier) === null || (!plan.revision && entry.rows.length))
      || (!plan.available && plan.revision)) return null;
  const today = payload.today ?? 0;
  if (!uint(today) || (today && contractDateKey(contractDateInput(today)) !== today)) return null;
  const timelines = Object.fromEntries(entries.map(entry => [entry.carrier, entry.rows]));
  const using = Object.fromEntries(entries.map(entry => [entry.carrier, entry.using ?? 0]));
  if (carrierIds.some(id => !uint(using[id]) || (using[id] &&
      using[id] !== currentContract(timelines[id], today)?.start))) return null;
  if (entries.some(entry => typeof entry.managed !== "boolean" || (entry.using && !entry.managed))) return null;
  const live = Object.fromEntries(entries.map(entry => [entry.carrier, {
    managed: entry.managed, rate: validPrice(entry.rate_micros) ? entry.rate_micros : null,
    row: entry.rows.find(row => row.start === entry.using),
  }]));
  return { live, carrier, available: plan.available, resetCatalog: !plan.available && payload.reset_catalog === true,
    revision: plan.revision,
    rows: plan.rows, timelines, today, using, csrfToken: payload.csrf_token };
}

export function requestTariff(resource, path, options) {
  return fetchWithTimeout(`${getBasePath()}/energy/${resource}${path}`, { cache: "no-store", ...options }, 4000, "", async response => ({
    status: response.status, data: response.ok ? await response.json() : null,
  }));
}

const request = requestTariff.bind(null, "contracts");

export function parseTariffBackup(data) {
  const hex = (value, length) => typeof value === "string" && value.length === length && /^[0-9a-f]+$/.test(value);
  if (data?.version !== 1 || !hex(data.catalog, 936) || !hex(data.corrections, 1072))
    throw Error("invalid-tariff-backup");
  return { version: 1, catalog: data.catalog, corrections: data.corrections };
}

async function loadTariffBackup(run, signal) {
  const { status, data } = await run("?backup=1", { signal });
  if (status === 404) return null;
  if (status !== 200 || typeof data?.csrf_token !== "string" || !data.csrf_token ||
      !uint(data.catalog_revision) || !uint(data.correction_revision))
    throw Error("tariff-backup-unavailable");
  return { snapshot: parseTariffBackup(data), token: data.csrf_token,
    catalog: data.catalog_revision, corrections: data.correction_revision };
}

export async function collectTariffBackup(signal, run = request) {
  return (await loadTariffBackup(run, signal))?.snapshot ?? null;
}

export async function restoreTariffBackup(backup, kind, {
  run = request, wait = () => new Promise(resolve => setTimeout(resolve, 300)),
} = {}) {
  if (!["catalog", "corrections"].includes(kind)) throw Error("invalid-tariff-backup");
  const snapshot = parseTariffBackup(backup);
  const current = await loadTariffBackup(run);
  if (!current) throw Error("tariff-backup-unavailable");
  if (current.snapshot[kind] === snapshot[kind]) return;
  const { data } = await submitTariff(run, current.token, {
    revision: String(current[kind]), ["restore_" + kind]: snapshot[kind],
  }, wait, { attempts: 12, maxTicket: 0xffffff });
  if (data?.status !== "saved") throw Error("tariff-restore-unconfirmed");
  const saved = await loadTariffBackup(run);
  if (saved?.[kind] !== current[kind] + 1) throw Error("tariff-restore-unconfirmed");
}

// A request with a lost acknowledgement may have committed. Poll or reload;
// never repeat the write to recover a missing result.
export async function submitTariff(run, token, command, wait, {
  attempts, deadlineMs = 60_000, maxTicket = 0xffffffff, retryBusy = false,
}) {
  try {
    const queued = await run("", { method: "POST", body: createCsrfForm(token, command) });
    if (queued.status === 429) return { status: "busy" };
    if (queued.status === 400) return { status: "invalid" };
    if (queued.status === 403 || queued.status === 404) return { status: "unavailable" };
    const ticket = queued.data?.ticket;
    if (queued.status === 202 && ticket && uint(ticket, maxTicket)) {
      const deadline = Date.now() + deadlineMs;
      for (let attempt = 0; attempt < attempts && Date.now() < deadline; attempt++) {
        const { status, data } = await run(`?ticket=${ticket}`, {});
        if (status === 200 && data?.status !== "pending") return { data, ticket };
        if (status !== 200 && !(retryBusy && status === 503)) break;
        if (attempt + 1 < attempts) await wait();
      }
    }
  } catch {
    // Committed state must be verified by the device.
  }
  return { status: "unconfirmed" };
}

export async function loadContractPlan(carrier, run = request) {
  const response = await run("", {});
  const plan = response.status === 200 ? normalizeContractPlan(response.data, carrier) : null;
  if (!plan) throw new Error("contract-plan-unavailable");
  return plan;
}

export async function resetTariffCatalog(plan, { run = request, wait = () => new Promise(resolve => setTimeout(resolve, 300)) } = {}) {
  if (!plan?.resetCatalog || !plan.today) return { status: "unconfirmed" };
  const result = await submitTariff(run, plan.csrfToken, { reset_catalog: "1" }, wait, {
    attempts: 12, maxTicket: 0xffffff,
  });
  const status = result.data?.status ?? result.status;
  if (status !== "saved") return { status };
  try {
    const next = await loadContractPlan("electricity", run);
    if (next.available && next.csrfToken === plan.csrfToken && carrierIds.every(id =>
      !next.live[id].managed && !next.timelines[id].length)) return { status, plan: next };
  } catch {
    // The catalogue is only usable after the empty state is confirmed.
  }
  return { status: "unconfirmed" };
}

// Use the original snapshot only to verify the reply. The controller applies
// one row to its own timeline against the submitted revision.
export async function saveContractChange(plan, row, {
  run = request, gasRow, originalStart = 0, use = "",
  wait = () => new Promise(resolve => setTimeout(resolve, 300)),
} = {}) {
  const both = plan.carrier === "both";
  const carrier = both ? "electricity" : plan.carrier;
  const encoded = row && encodeRows([row], carrier);
  const gas = both && gasRow && encodeRows([gasRow], "gas");
  if (!plan.available || (row && !encoded) || (both && !gas) || (!row && !originalStart))
    return { status: "invalid" };

  const result = await submitTariff(run, plan.csrfToken, {
    carrier: plan.carrier, revision: String(plan.revision),
    ...(originalStart ? { original_start: String(originalStart) } : {}),
    ...(use ? { use } : {}),
    ...(row ? { row: encoded } : { remove: "1" }),
    ...(both ? { gas_row: gas } : {}),
  }, wait, { attempts: 8, maxTicket: 0xffffff });
  if (result.status)
    return { status: result.status === "unavailable" ? "storage_unavailable" : result.status };
  const status = result.data?.status;
  if (rejection.has(status)) return { status };
  if (status === "saved" || status === "unchanged") {
    try {
      const saved = await loadContractPlan(carrier, run);
      const revision = plan.revision + (status === "saved" ? 1 : 0);
      const matches = saved.available && saved.revision === revision && carrierIds.every(id => {
        const selected = id === carrier || both;
        const prior = plan.timelines[id];
        const change = selected ? (id === carrier ? row : gasRow) : null;
        const original = selected && prior.find(item => item.start === originalStart);
        const expected = original ? prior.filter(item => item !== original) : prior.slice();
        if (change) {
          const scheduled = use === "schedule" || (original?.scheduled && original.start <= plan.today && change.start <= plan.today);
          expected.push({ ...change, scheduled: !!scheduled });
          expected.sort((a, b) => a.start - b.start);
        }
        const using = selected && use === "stop" ? 0 : (selected && use === "now" ? change.start : plan.using[id]);
        return saved.using[id] === using && encodeRows(saved.timelines[id], id) === encodeRows(expected, id)
          && saved.timelines[id].every((item, index) => !!item.scheduled === !!expected[index]?.scheduled);
      });
      if (matches) return { status, plan: saved };
    } catch {
      return { status: "unconfirmed" };
    }
  }
  return { status: "unconfirmed" };
}

export function dayBefore(dateKey) {
  const date = Date.parse(`${contractDateInput(dateKey)}T00:00:00Z`);
  return date ? contractDateKey(new Date(date - 864e5).toISOString().slice(0, 10)) : 0;
}

export function historicalContractRanges(plan) {
  if (!plan.available || !plan.today) return [];
  return carrierIds.flatMap(carrier => plan.timelines[carrier].flatMap((row, i, rows) => {
    const next = rows[i + 1];
    const end = contractThrough(row, next);
    const through = Math.min(end || plan.today, dayBefore(plan.today));
    const price = flatContractPrice(row);
    return row.start <= through ? [{ ...row, carrier, through, price_micros: price }] : [];
  }));
}
