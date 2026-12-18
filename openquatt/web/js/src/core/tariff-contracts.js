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
  if (!plan?.workspace) return undefined;
  if (!plan.available || !plan.today) return null;
  const source = plan.live[carrier];
  return source.managed ? source.row || null : undefined;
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
  const manual = payload.manual === true;
  const using = Object.fromEntries(entries.map(entry => [entry.carrier, entry.using ?? 0]));
  if (carrierIds.some(id => !uint(using[id]) || (using[id] &&
      (!manual || using[id] !== currentContract(timelines[id], today)?.start)))) return null;
  const workspace = manual && payload.workspace === true;
  if (workspace && entries.some(entry => typeof entry.managed !== "boolean" ||
      (entry.using && !entry.managed))) return null;
  const live = Object.fromEntries(entries.map(entry => [entry.carrier, {
    managed: entry.managed, rate: validPrice(entry.rate_micros) ? entry.rate_micros : null,
    row: entry.rows.find(row => row.start === entry.using),
  }]));
  const follow = entries.find(entry => entry.carrier === "electricity").follow_start;
  if (follow !== undefined && !uint(follow)) return null;
  return { ...(workspace ? { workspace, live, follow, scheduledTariffs: payload.scheduled_tariffs === true } : {}), carrier, available: plan.available, revision: plan.revision, rows: plan.rows, timelines, today, manual, using,
    removeByDate: payload.remove_by_date === true, canRemove: payload.can_remove === true, canStop: manual && payload.can_stop === true, csrfToken: payload.csrf_token };
}

export function requestTariff(resource, path, options) {
  return fetchWithTimeout(`${getBasePath()}/energy/${resource}${path}`, { cache: "no-store", ...options }, 4000, "", async response => ({
    status: response.status, data: response.ok ? await response.json() : null,
  }));
}

const request = requestTariff.bind(null, "contracts");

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

function sameSavedSchedule(saved, submitted, original, carrier, today, { schedule, editedStart }) {
  const withdrawn = schedule === 0 && original.find(row => row.scheduled && row.start > today)?.start;
  return saved.every((row, i) => {
    const expected = submitted[i];
    const old = editedStart ? original[i] : original.find(item => item.start === row.start);
    if (schedule === row.start) return row.scheduled === true;
    if (!old?.scheduled || withdrawn === row.start) return !row.scheduled;
    // Saving a changed future tariff cancels its automatic activation.
    const kept = row.start <= today || editedStart || encodeRows([expected], carrier) === encodeRows([old], carrier);
    return !!row.scheduled === !!kept;
  });
}

export async function saveContractPlan(plan, rows, {
  run = request, gasRows, followStart, activateStart = 0, editStart = 0, pastStart = 0, stopUse = false, removeStart = 0,
  wait = () => new Promise(resolve => setTimeout(resolve, 300)),
} = {}) {
  const both = plan?.carrier === "both";
  const carrier = both ? "electricity" : plan?.carrier;
  const encoded = encodeRows(rows, carrier);
  const gas = both ? encodeRows(gasRows, "gas") : null;
  if (!plan?.available || (!both && !carrierIds.includes(plan.carrier)) || (both && gas === null) || !uint(plan.revision)
      || typeof plan.csrfToken !== "string" || !plan.csrfToken || encoded === null) return { status: "invalid" };
  if (followStart !== undefined && (!uint(followStart) || !plan.workspace || !plan.manual || activateStart ||
      editStart || pastStart || stopUse || removeStart ||
      (followStart ? followStart <= plan.today || !rows.some(row => row.start === followStart) ||
        (both && !gasRows.some(row => row.start === followStart)) : !plan.follow) ||
      (!plan.scheduledTariffs && (plan.carrier !== "electricity" || !plan.using.electricity || !uint(plan.follow)))))
    return { status: "invalid" };
  if (!uint(removeStart)) return { status: "invalid" };
  if (removeStart) {
    const original = plan.timelines[carrier];
    if (!plan.canRemove || !plan.today || both || pastStart || editStart || activateStart
        || stopUse !== (plan.using[carrier] === removeStart) || original.length !== rows.length + 1
        || encodeRows(original.filter(row => row.start !== removeStart), carrier) !== encoded)
      return { status: "invalid" };
  }
  if (!uint(pastStart) || !uint(editStart) || !uint(activateStart)
      || (stopUse && ((!editStart && !removeStart) || !plan.canStop || activateStart))
      || (activateStart && (!plan.manual || currentContract(rows, plan.today)?.start !== activateStart ||
        (both && currentContract(gasRows, plan.today)?.start !== activateStart)))) return { status: "invalid" };
  if (pastStart || editStart) {
    const original = plan.timelines[carrier];
    const index = original.findIndex(row => row.start === (pastStart || editStart));
    if (both || !rows[index] || original.length !== rows.length ||
        encodeRows(original.map((row, i) => i === index ? rows[i] : row), carrier) !== encoded)
      return { status: "invalid" };
    if (pastStart && (activateStart || editStart || !expiredContract(original, index, plan.today)
        || !expiredContract(rows, index, plan.today))) return { status: "invalid" };
    if (editStart) {
      const active = plan.using[carrier] === editStart;
      if (currentContract(original, plan.today) !== original[index] ||
          (activateStart && rows[index].start !== activateStart) ||
          (active && !activateStart && !stopUse) ||
          (stopUse && (!active || currentContract(rows, plan.today) === rows[index]))) return { status: "invalid" };
    }
  }
  const result = await submitTariff(run, plan.csrfToken, {
    ...(followStart !== undefined ? { follow_start: String(followStart) } : {}),
    ...(activateStart ? { activate_start: String(activateStart) } : {}),
    ...(removeStart && plan.removeByDate ? { remove_date: String(removeStart) }
      : { rows: encoded, ...(removeStart ? { remove_start: String(removeStart) } : {}) }),
    ...(stopUse ? { stop_use: "1" } : {}),
    ...(editStart ? { edit_start: String(editStart) } : {}),
    ...(pastStart ? { past_start: String(pastStart) } : {}),
    carrier: plan.carrier, revision: String(plan.revision), ...(both ? { gas_rows: gas } : {}),
  }, wait, { attempts: 8, maxTicket: 0xffffff });
  if (removeStart && result.status === "invalid") return { status: "removeRequest" };
  if (result.status) return { status: result.status === "unavailable" ? "storage_unavailable" : result.status };
  const status = result.data?.status;
  if (removeStart && status === "invalid") return { status: "removeFailed" };
  if (rejection.has(status)) return { status };
  if (status === "saved" || status === "unchanged") {
    try {
      const saved = await loadContractPlan(both ? "electricity" : plan.carrier, run);
      const revision = plan.revision + (status === "saved" ? 1 : 0);
      const matches = saved.available && saved.revision === revision && carrierIds.every(id => {
        const selected = id === carrier || both;
        const original = plan.timelines[id];
        const submitted = !selected ? original : id === carrier ? rows : gasRows;
        const expected = !selected ? encodeRows(original, id) : id === carrier ? encoded : gas;
        const using = selected && stopUse ? 0 : (selected && activateStart) || plan.using[id];
        return saved.using[id] === using && encodeRows(saved.timelines[id], id) === expected &&
          sameSavedSchedule(saved.timelines[id], submitted, original, id, plan.today,
            { schedule: selected && plan.scheduledTariffs ? followStart : undefined,
              editedStart: selected && (pastStart || editStart) });
      });
      if (matches
          && (!removeStart || (status === "saved" && saved.canRemove && saved.today))
          && (!stopUse || (saved.canStop && !saved.using[carrier]))
          && (followStart === undefined || plan.scheduledTariffs || saved.follow === followStart)) return { status, plan: saved };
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

export function historicalContractRanges(plan, supplements = false) {
  if (!plan.available || !plan.today) return [];
  return carrierIds.flatMap(carrier => plan.timelines[carrier].flatMap((row, i, rows) => {
    const next = rows[i + 1];
    const end = contractThrough(row, next);
    const through = Math.min(end || plan.today, dayBefore(plan.today));
    const price = flatContractPrice(row);
    return row.start <= through && (validPrice(price) || supplements) ? [{ ...row, carrier, through, price_micros: price }] : [];
  }));
}
