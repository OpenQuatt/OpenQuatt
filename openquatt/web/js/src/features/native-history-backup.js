import { FetchTimeoutError, fetchWithTimeout } from "../core/browser-utils.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";
import { archiveDate, archiveDownloadPath } from "./measurement-archive-export.js";

const daySeconds = 86400;
const archivePath = "/openquatt/measurement-archive";
const learningPath = "/openquatt/learning";
export const ARCHIVE_UNLINKED = Symbol();
const legacyArchiveUnavailable = Symbol();
const archiveRangeTooLarge = Symbol();
const archiveBusy = Symbol();
const archiveChanged = Symbol();
const series = [
  { key: "measurements", bytes: 28, limit: 359 * 145 },
  { key: "weather", bytes: 48, limit: 207 * 84 },
  { key: "solar", bytes: 20, limit: 87 * 203 },
];
const unregisteredContext = 49;
const requestBytes = 4096;
const archiveRetryDelaysMs = [80, 160, 320, 640];
const readonly = { cache: "no-store", redirect: "error" };

function invalidBackup() {
  return new Error(t("installationBackup.invalidFile"));
}

function isHex(value) {
  return typeof value === "string" && value.length % 2 === 0 && /^[0-9a-f]+$/.test(value);
}

function decodeHex(value) {
  const bytes = new Uint8Array(value.length / 2);
  for (let index = 0; index < bytes.length; index += 1) {
    bytes[index] = Number.parseInt(value.slice(2 * index, 2 * index + 2), 16);
  }
  return bytes;
}

export function validLearningJournal(data) {
  if (!isHex(data) || data.length < 72 || data.length > 16384 || !data.startsWith("4a4c514f")) return false;
  const header = new DataView(decodeHex(data.slice(0, 64)).buffer);
  const schema = header.getUint16(4, true);
  return schema >= 4 && schema <= 9 && header.getUint16(6, true) === 32
    && header.getUint32(8, true) === data.length / 2 && header.getUint16(22, true) <= 128;
}

function validatePeriods(periods) {
  if (periods?.schema !== 2) throw invalidBackup();
  for (const { key, limit } of series) {
    const values = periods[key];
    if (!Array.isArray(values) || values.length !== 3 || !values.every(Number.isSafeInteger)) throw invalidBackup();
    const [first, last, count] = values;
    if (count < 0 || count > limit || (count === 0 ? first !== 0 || last !== 0 :
      first < 1577836800 || last < first || last >= 0xffffffff - daySeconds)) throw invalidBackup();
  }
}

export function nativeArchiveCount({ periods }) {
  return series.reduce((count, { key }) => count + periods[key][2], 0);
}

class ArchiveValidator {
  constructor(periods) {
    validatePeriods(periods);
    this.periods = periods;
    this.seen = new Map(series.map(({ key }) => [key, { count: 0, last: 0 }]));
  }

  validateDay(payload, date, trimSnapshot = false, from = 0, until = daySeconds) {
    if (payload?.schema !== 2 || payload.date_utc !== date || !Array.isArray(payload.contexts)
      || payload.contexts.length >= unregisteredContext) throw invalidBackup();
    const contexts = new Map();
    for (const entry of payload.contexts) {
      if (!Array.isArray(entry) || entry.length !== 2) throw invalidBackup();
      const [id, bytes] = entry;
      if (!Number.isInteger(id) || id < 1 || id >= unregisteredContext || contexts.has(id)
        || !isHex(bytes) || bytes.length > 2048) throw invalidBackup();
      contexts.set(id, bytes);
    }

    for (const { key, bytes } of series) {
      if (!Array.isArray(payload[key])) throw invalidBackup();
      const [first, last, count] = this.periods[key];
      const seen = this.seen.get(key);
      const accepted = [];
      for (const record of payload[key]) {
        if (!Array.isArray(record) || record.length !== 3) throw invalidBackup();
        const [epoch, context, encoded] = record;
        if (!Number.isInteger(epoch) || epoch < 1577836800 || epoch > 0xffffffff || archiveDate(epoch) !== date
          || epoch % daySeconds < from || epoch % daySeconds >= until
          || (context !== unregisteredContext && (!contexts.has(context) || key === "solar"))
          || !isHex(encoded) || encoded.length !== bytes * 2
          || new DataView(decodeHex(encoded.slice(0, 8)).buffer).getUint32(0, true) !== epoch)
          throw invalidBackup();
        if (trimSnapshot && (!count || epoch > last)) continue;
        if (epoch < first || epoch > last || epoch <= seen.last || (!seen.count && epoch !== first)) throw invalidBackup();
        seen.count += 1;
        seen.last = epoch;
        if (seen.count > count) throw invalidBackup();
        accepted.push(record);
      }
      if (trimSnapshot) payload[key] = accepted;
    }
    return contexts;
  }

  finish() {
    for (const { key } of series) {
      const [, last, count] = this.periods[key];
      const seen = this.seen.get(key);
      if (seen.count !== count || seen.last !== last) throw invalidBackup();
    }
  }
}

export function validateNativeArchive(archive) {
  if (archive?.schema !== 2 || !Array.isArray(archive.days)) throw invalidBackup();
  const validator = new ArchiveValidator(archive.periods);
  let previousDate = "";
  for (const day of archive.days) {
    if (typeof day?.date_utc !== "string" || !/^\d{4}-\d{2}-\d{2}$/.test(day.date_utc)
      || day.date_utc <= previousDate) throw invalidBackup();
    validator.validateDay(day, day.date_utc);
    previousDate = day.date_utc;
  }
  validator.finish();
}

async function getBackup(path, signal, read, missingAllowed = false) {
  return fetchWithTimeout(path, { ...readonly, signal }, 30000, "", (response) => {
    if (missingAllowed && response.status === 404) return null;
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    return read(response);
  });
}

export async function collectNativeLearning(signal) {
  const bytes = await getBackup(`${getBasePath()}${learningPath}/backup`, signal,
    (response) => response.arrayBuffer(), true);
  if (!bytes) return null;
  const data = [...new Uint8Array(bytes)].map((value) => value.toString(16).padStart(2, "0")).join("");
  if (!validLearningJournal(data)) throw invalidBackup();
  return data;
}

async function fetchArchiveBackup(path, signal, manifest, timeout = 30000) {
  return fetchWithTimeout(path, { ...readonly, signal }, timeout, "", async (response) => {
    if (response.ok) {
      const payload = await response.json();
      if (!payload) throw invalidBackup();
      return payload;
    }
    if (manifest && response.status === 404) return null;
    const payload = await response.json().catch(() => null);
    if (manifest && response.status === 410 && payload?.error === "archive_unlinked") return ARCHIVE_UNLINKED;
    if (!manifest && response.status === 409 && payload?.error === "archive_changed") throw archiveChanged;
    if (!manifest && response.status === 413 && payload?.error === "archive_range_too_large") return archiveRangeTooLarge;
    if (response.status === 503) {
      if (manifest && payload?.error === "archive_unavailable") return legacyArchiveUnavailable;
      if (payload?.error === "archive_busy") return archiveBusy;
      if (payload?.error === "storage_unavailable") throw new Error(t("installationBackup.archiveStorageError"));
    }
    throw new Error(`HTTP ${response.status}`);
  });
}

async function getArchiveBackup(path, signal, manifest = false, timeout) {
  for (let attempt = 0; ; attempt += 1) {
    if (signal?.aborted) throw signal.reason;
    try {
      const payload = await fetchArchiveBackup(path, signal, manifest, timeout);
      if (payload !== archiveBusy) return payload;
      if (attempt === 2) throw new Error(t("installationBackup.archiveBusy"));
    } catch (error) {
      if (signal?.aborted || attempt === 2 || !(error instanceof FetchTimeoutError || error instanceof TypeError)) throw error;
    }
    // GETs have no side effects and are validated only after the whole response arrives.
    await new Promise((resolve) => window.setTimeout(resolve, archiveRetryDelaysMs[attempt]));
  }
}

async function collectArchiveDay(date, signal, validator, snapshot) {
  const path = `${archiveDownloadPath()}?backup=1&date=${date}${snapshot ? `&snapshot=${snapshot}` : ""}`;
  const pending = [[0, daySeconds]];
  const contexts = new Map();
  const day = { schema: 2, date_utc: date, measurements: [], weather: [], solar: [], contexts: [] };
  while (pending.length) {
    const [from, until] = pending.pop();
    const wholeDay = from === 0 && until === daySeconds;
    const payload = await getArchiveBackup(wholeDay ? path : `${path}&from_s=${from}&until_s=${until}`, signal);
    if (payload === archiveRangeTooLarge) {
      if (until - from === 1) throw invalidBackup();
      const middle = Math.floor((from + until) / 2);
      pending.push([middle, until], [from, middle]);
      continue;
    }
    for (const [id, bytes] of validator.validateDay(payload, date, true, from, until)) {
      if (contexts.has(id) && contexts.get(id) !== bytes) throw invalidBackup();
      contexts.set(id, bytes);
    }
    for (const { key } of series) day[key].push(...payload[key]);
  }
  day.contexts = [...contexts];
  return day;
}

export async function collectNativeArchive(signal, onProgress, readLegacyArchiveStatus) {
  for (let attempt = 0; ; attempt += 1) {
    try {
      return await collectArchiveSnapshot(signal, onProgress, readLegacyArchiveStatus);
    } catch (error) {
      if (error !== archiveChanged) throw error;
      if (attempt === 1) throw new Error(t("installationBackup.archiveBusy"));
    }
  }
}

async function collectArchiveSnapshot(signal, onProgress, readLegacyArchiveStatus) {
  const manifest = await getArchiveBackup(`${getBasePath()}${archivePath}/backup`, signal, true);
  if (manifest === null || manifest === ARCHIVE_UNLINKED) return manifest;
  if (manifest === legacyArchiveUnavailable) {
    if (await readLegacyArchiveStatus(signal) === "archive_unlinked|0|0|0") return ARCHIVE_UNLINKED;
    throw new Error(t("installationBackup.archiveStorageError"));
  }
  const { snapshot_revision: snapshot, archive_write_epoch: _restoreEpoch, ...periods } = manifest;
  if (snapshot !== undefined && (!Number.isInteger(snapshot) || snapshot < 1 || snapshot > 0xffffffff))
    throw invalidBackup();
  const validator = new ArchiveValidator(periods);
  const ranges = series.map(({ key }) => periods[key]).filter(([, , count]) => count > 0);
  const first = ranges.length ? Math.floor(Math.min(...ranges.map(([epoch]) => epoch)) / daySeconds) : 0;
  const last = ranges.length ? Math.floor(Math.max(...ranges.map(([, epoch]) => epoch)) / daySeconds) : -1;
  const metadata = JSON.stringify({ schema: 2, periods });
  const parts = [metadata.slice(0, -1), ',"days":['];
  const total = last - first + 1;
  onProgress(0, total);
  for (let day = first; day <= last; day += 1) {
    const date = archiveDate(day * daySeconds);
    const payload = await collectArchiveDay(date, signal, validator, snapshot);
    if (day > first) parts.push(",");
    parts.push(JSON.stringify(payload));
    onProgress(day - first + 1, total);
  }
  if (signal.aborted) throw signal.reason;
  validator.finish();
  parts.push("]}");
  return new Blob(parts, { type: "application/json" });
}

export async function readArchiveRestoreEpoch() {
  const manifest = await getArchiveBackup(`${getBasePath()}${archivePath}/backup`, undefined, true, 2000);
  if (manifest === ARCHIVE_UNLINKED) throw new Error(t("installationBackup.archiveProtected"));
  if (!manifest || manifest === legacyArchiveUnavailable) throw new Error(t("installationBackup.archiveRestoreUnavailable"));
  try {
    validatePeriods(manifest);
  } catch {
    throw new Error(t("installationBackup.unconfirmed"));
  }
  const { archive_write_epoch: epoch } = manifest;
  if (epoch !== undefined && (!Number.isInteger(epoch) || epoch < 0 || epoch > 0xffffffff))
    throw new Error(t("installationBackup.unconfirmed"));
  return epoch;
}

export async function readNativeBackupToken() {
  const response = await getBackup(`${getBasePath()}/auth/status`, undefined, (value) => value.json());
  if (typeof response?.csrf_token !== "string" || !response.csrf_token) throw new Error(t("storageHistory.csrfMissing"));
  return response.csrf_token;
}

async function postBackup(path, body, token, recoveryEpoch, archiveEpoch) {
  const headers = { "Content-Type": "application/octet-stream", "X-OpenQuatt-CSRF": token };
  if (recoveryEpoch !== undefined) headers["X-OpenQuatt-Recovery-Epoch"] = String(recoveryEpoch);
  if (archiveEpoch !== undefined) headers["X-OpenQuatt-Archive-Write-Epoch"] = String(archiveEpoch);
  return fetchWithTimeout(`${getBasePath()}${path}`, {
    ...readonly, method: "POST", body, headers,
  }, 30000, t("installationBackup.unconfirmed"), async (response) => ({
    status: response.status, receipt: await response.json().catch(() => null),
  }));
}

function historyRequestFailed(status) {
  return new Error(t("installationBackup.historyRequestFailed", { status }));
}

function report(payload, expected = null) {
  const { written, existing, skipped } = payload;
  if (![written, existing, skipped].every((value) => Number.isSafeInteger(value) && value >= 0)
    || (expected !== null && written + existing + skipped !== expected)) {
    throw new Error(t("installationBackup.unconfirmed"));
  }
  return { written, existing, skipped, thermal: payload.thermal === true };
}

export async function restoreNativeLearning(journal, token) {
  const path = `${learningPath}/restore`;
  const { status, receipt } = await postBackup(path, decodeHex(journal), token);
  const ticket = receipt?.ticket;
  if (status !== 202 || !Number.isSafeInteger(ticket) || ticket <= 0) throw historyRequestFailed(status);
  const deadline = Date.now() + 37000;
  while (Date.now() < deadline) {
    const result = await fetchWithTimeout(`${getBasePath()}${path}?ticket=${ticket}`, readonly, 6000, "",
      async (response) => {
        if (response.status === 202) return null;
        if (!response.ok) throw historyRequestFailed(response.status);
        return response.json();
      });
    if (result?.ok === true) return report(result);
    if (result !== null) break;
    await new Promise((resolve) => window.setTimeout(resolve, 750));
  }
  throw new Error(t("installationBackup.unconfirmed"));
}

function buildArchivePacket(kind, context, rows, rowBytes) {
  const contextBytes = context ? decodeHex(context) : new Uint8Array(0);
  const body = new Uint8Array(4 + contextBytes.length + rows.length * rowBytes);
  body.set([2, kind, contextBytes.length & 255, contextBytes.length >> 8]);
  body.set(contextBytes, 4);
  rows.forEach((encoded, index) => body.set(decodeHex(encoded), 4 + contextBytes.length + index * rowBytes));
  return body;
}

function archiveRestoreFailed(status, code) {
  if (status === 503 && code === "storage_unavailable") return new Error(t("installationBackup.archiveStorageError"));
  if (status === 503 && code === "archive_unavailable") return new Error(t("installationBackup.archiveRestoreUnavailable"));
  return historyRequestFailed(status);
}

async function restoreArchiveBatch(kind, context, rows, rowBytes, token, recoveryEpoch, archiveEpoch, totals) {
  let stalledRetries = 0;
  for (;;) {
    const body = buildArchivePacket(kind, context, rows, rowBytes);
    const { status, receipt } = await postBackup(`${archivePath}/restore`, body, token, recoveryEpoch, archiveEpoch);
    if (status === 409 && receipt?.error === "archive_changed") throw archiveChanged;
    const busy = status === 503 && receipt?.ok === false && receipt.error === "archive_busy";
    const interrupted = receipt?.ok === false && (
      (status === 503 && receipt.error === "storage_unavailable")
      || (status === 403 && receipt.error === "recovery_changed"));
    // Older firmware reports its confirmed prefix without a reason or recovery epoch.
    const legacy = status === 503 && receipt?.ok === false && receipt.error === undefined
      && receipt.recovery_epoch === undefined && recoveryEpoch === undefined;
    if (!busy && !interrupted && !legacy && (status !== 200 || receipt?.ok !== true))
      throw archiveRestoreFailed(status, receipt?.error);
    const epoch = receipt.recovery_epoch;
    if ((busy || epoch !== undefined) && (!Number.isInteger(epoch) || epoch < 0 || epoch > 0xffffffff)
      || (recoveryEpoch !== undefined && epoch !== recoveryEpoch)) {
      throw new Error(t("installationBackup.unconfirmed"));
    }
    recoveryEpoch = epoch;
    const incomplete = busy || interrupted || legacy;
    const { written, existing, skipped } = report(receipt, incomplete ? null : rows.length);
    const confirmed = written + existing + skipped;
    if (incomplete && (confirmed >= rows.length || (!legacy && epoch === undefined)))
      throw new Error(t("installationBackup.unconfirmed"));
    totals.written += written;
    totals.existing += existing;
    totals.skipped += skipped;
    if (interrupted || legacy) throw archiveRestoreFailed(status, receipt.error);
    if (!busy) return recoveryEpoch;
    // A confirmed prefix advances the batch. Bound retries when the same suffix makes no progress.
    if (confirmed) stalledRetries = 0;
    if (stalledRetries === archiveRetryDelaysMs.length) throw new Error(t("installationBackup.archiveBusy"));
    rows = rows.slice(confirmed);
    const delay = archiveRetryDelaysMs[stalledRetries];
    if (!confirmed) stalledRetries += 1;
    await new Promise((resolve) => window.setTimeout(resolve, delay));
  }
}

export async function restoreNativeArchive(archive, token, onProgress, archiveEpoch) {
  const totals = { written: 0, existing: 0, skipped: 0 };
  let recoveryEpoch;
  onProgress(0, archive.days.length);
  try {
    for (const [dayIndex, day] of archive.days.entries()) {
      const contexts = new Map(day.contexts);
      for (const [kind, { key, bytes }] of series.entries()) {
        const rows = day[key];
        for (let index = 0; index < rows.length;) {
          // Keep the source order so recurring contexts reuse the current sector across days.
          const context = rows[index][1];
          const data = contexts.get(context) || "";
          const limit = Math.floor((requestBytes - 4 - data.length / 2) / bytes);
          const batch = [];
          do {
            batch.push(rows[index++][2]);
          } while (batch.length < limit && rows[index]?.[1] === context);
          recoveryEpoch = await restoreArchiveBatch(kind, data, batch, bytes, token, recoveryEpoch, archiveEpoch, totals);
        }
      }
      onProgress(dayIndex + 1, archive.days.length);
    }
  } catch (error) {
    // A wipe may have erased earlier acknowledgements from the previous generation.
    if (error === archiveChanged) throw new Error(t("installationBackup.archiveRestoreChanged"));
    throw new Error(error.message, { cause: totals });
  }
  return totals;
}
