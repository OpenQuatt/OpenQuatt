import { fetchWithTimeout } from "../core/browser-utils.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";
import { archiveDate, archiveDownloadPath } from "./measurement-archive-export.js";

const daySeconds = 86400;
const archivePath = "/openquatt/measurement-archive";
const learningPath = "/openquatt/learning";
export const ARCHIVE_UNLINKED = Symbol();
const legacyArchiveUnavailable = Symbol();
const series = [
  { key: "measurements", bytes: 28, limit: 359 * 145 },
  { key: "weather", bytes: 48, limit: 207 * 84 },
  { key: "solar", bytes: 20, limit: 87 * 203 },
];
const unregisteredContext = 49;
const requestBytes = 4096;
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

  validateDay(payload, date, trimSnapshot = false) {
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

async function getArchiveBackup(path, signal, manifest = false) {
  return fetchWithTimeout(path, { ...readonly, signal }, 30000, "", async (response) => {
    if (response.ok) {
      const payload = await response.json();
      if (!payload) throw invalidBackup();
      return payload;
    }
    if (manifest && response.status === 404) return null;
    const payload = await response.json().catch(() => null);
    if (manifest && response.status === 410 && payload?.error === "archive_unlinked") return ARCHIVE_UNLINKED;
    if (response.status === 503) {
      if (manifest && payload?.error === "archive_unavailable") return legacyArchiveUnavailable;
      if (payload?.error === "archive_busy") throw new Error(t("installationBackup.archiveBusy"));
      if (payload?.error === "storage_unavailable") throw new Error(t("installationBackup.archiveStorageError"));
    }
    throw new Error(`HTTP ${response.status}`);
  });
}

export async function collectNativeArchive(signal, onProgress, readLegacyArchiveStatus) {
  const periods = await getArchiveBackup(`${getBasePath()}${archivePath}/backup`, signal, true);
  if (periods === null || periods === ARCHIVE_UNLINKED) return periods;
  if (periods === legacyArchiveUnavailable) {
    if (await readLegacyArchiveStatus(signal) === "archive_unlinked|0|0|0") return ARCHIVE_UNLINKED;
    throw new Error(t("installationBackup.archiveStorageError"));
  }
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
    const payload = await getArchiveBackup(`${archiveDownloadPath()}?backup=1&date=${date}`, signal);
    validator.validateDay(payload, date, true);
    if (day > first) parts.push(",");
    parts.push(JSON.stringify(payload));
    onProgress(day - first + 1, total);
  }
  if (signal.aborted) throw signal.reason;
  validator.finish();
  parts.push("]}");
  return new Blob(parts, { type: "application/json" });
}

export async function readNativeBackupToken() {
  const response = await getBackup(`${getBasePath()}/auth/status`, undefined, (value) => value.json());
  if (typeof response?.csrf_token !== "string" || !response.csrf_token) throw new Error(t("storageHistory.csrfMissing"));
  return response.csrf_token;
}

async function postBackup(path, body, token, queued = false) {
  return fetchWithTimeout(`${getBasePath()}${path}`, {
    ...readonly, method: "POST", body,
    headers: { "Content-Type": "application/octet-stream", "X-OpenQuatt-CSRF": token },
  }, 30000, t("installationBackup.unconfirmed"), async (response) => {
    const result = await response.json().catch(() => null);
    if (queued ? response.status === 202 && Number.isSafeInteger(result?.ticket) && result.ticket > 0
      : response.ok && result?.ok === true) return result;
    throw new Error(t("installationBackup.historyRequestFailed", { status: response.status }));
  });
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
  const { ticket } = await postBackup(path, decodeHex(journal), token, true);
  const deadline = Date.now() + 37000;
  while (Date.now() < deadline) {
    const result = await fetchWithTimeout(`${getBasePath()}${path}?ticket=${ticket}`, readonly, 6000, "",
      async (response) => {
        if (response.status === 202) return null;
        if (!response.ok) throw new Error(t("installationBackup.historyRequestFailed", { status: response.status }));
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

export async function restoreNativeArchive(archive, token, onProgress) {
  const totals = { written: 0, existing: 0, skipped: 0 };
  onProgress(0, archive.days.length);
  for (const [dayIndex, day] of archive.days.entries()) {
    const contexts = new Map(day.contexts);
    for (const [kind, { key, bytes }] of series.entries()) {
      const groups = new Map();
      for (const [, context, encoded] of day[key]) {
        if (!groups.has(context)) groups.set(context, []);
        groups.get(context).push(encoded);
      }
      for (const [context, rows] of groups) {
        const data = contexts.get(context) || "";
        const size = Math.floor((requestBytes - 4 - data.length / 2) / bytes);
        for (let index = 0; index < rows.length; index += size) {
          const batch = rows.slice(index, index + size);
          const body = buildArchivePacket(kind, data, batch, bytes);
          const result = report(await postBackup(`${archivePath}/restore`, body, token), batch.length);
          totals.written += result.written;
          totals.existing += result.existing;
          totals.skipped += result.skipped;
        }
      }
    }
    onProgress(dayIndex + 1, archive.days.length);
  }
  return totals;
}
