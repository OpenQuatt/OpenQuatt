import { fetchWithTimeout } from "../core/browser-utils.js";
import { ENTITY_DEFS } from "../core/config.js";
import { buildEntityPath } from "../core/domain-helpers.js";
import { getBasePath } from "../core/url-path.js";
import { t } from "../i18n/index.js";
import { assembleMeasurementArchive, readMeasurementArchivePeriod } from "./measurement-archive-export.js";
import { ARCHIVE_UNLINKED, collectNativeArchive, collectNativeLearning, validLearningJournal, validateNativeArchive } from "./native-history-backup.js";

const FORMAT = "openquatt.installation_backup";
const VERSION = 2;
const isObject = (value) => value !== null && typeof value === "object" && !Array.isArray(value);

export function getBackupSectionLabels() {
  return {
    settings: t("installationBackup.settings"),
    energy: t("settingsStorage.pageEnergyTitle"),
    learning: t("installationBackup.learning"),
    measurements: t("installationBackup.measurements"),
  };
}

function isEnergyHistory(value) {
  return value?.source === "openquatt.energy_history_export.v1"
    && Array.isArray(value.days) && Array.isArray(value.hourly);
}

function isLearningHistory(value) {
  return value?.schema === 1 && value.mode === "passive"
    && !value.error && value.status !== "reset_pending"
    && Array.isArray(value.record_columns) && Array.isArray(value.records);
}

function isMeasurementArchive(value) {
  return value?.schema === 1 && Array.isArray(value.days)
    && Number.isSafeInteger(value.measurement_count) && value.measurement_count > 0;
}

export function readInstallationBackup(payload) {
  if (!isObject(payload) || !Object.hasOwn(payload, "format")) return null;
  if (payload.format !== FORMAT || ![1, VERSION].includes(payload.version) || !isObject(payload.settings?.settings)
    || (payload.energy !== null && !isEnergyHistory(payload.energy))
    || (payload.learning !== null && (!isLearningHistory(payload.learning)
      || (Object.hasOwn(payload.learning, "journal") && (payload.version !== VERSION || !validLearningJournal(payload.learning.journal)))))
    || (Object.hasOwn(payload, "measurement_archive_omitted") && (payload.version !== VERSION
      || payload.measurement_archive_omitted !== "archive_unlinked" || payload.measurements !== null))
    || (payload.measurements !== null && !(payload.version === VERSION && payload.measurements?.schema === 2)
      && !isMeasurementArchive(payload.measurements))) {
    throw new Error(t("installationBackup.invalidFile"));
  }
  if (payload.measurements?.schema === 2) validateNativeArchive(payload.measurements);
  return payload;
}

export function buildInstallationBackupFile(settings, energy, learning, measurements, archiveOmitted = false) {
  const metadata = { format: FORMAT, version: VERSION, settings };
  if (archiveOmitted) metadata.measurement_archive_omitted = "archive_unlinked";
  return new Blob([
    JSON.stringify(metadata).slice(0, -1), ',"energy":', JSON.stringify(energy),
    ',"learning":', JSON.stringify(learning), ',"measurements":', measurements || "null", "}",
  ], { type: "application/json" });
}

async function fetchSection(path, label, validate, signal) {
  return fetchWithTimeout(
    path,
    { cache: "no-store", redirect: "error", signal },
    30000,
    t("installationBackup.sectionFailed", { section: t(label) }),
    async (response) => {
      if (response.status === 404) return null;
      if (!response.ok) throw new Error(`${t(label)} (HTTP ${response.status})`);
      const payload = await response.json();
      if (!validate(payload)) throw new Error(t("installationBackup.sectionFailed", { section: t(label) }));
      return payload;
    },
  );
}

export async function collectInstallationBackup(settings, signal, onProgress, section = "all") {
  const includes = (key) => section === "all" || section === key;
  const unavailable = () => new Error(t("installationBackup.sectionUnavailable"));
  const noRecords = () => new Error(t("installationBackup.sectionEmpty"));
  const energy = includes("energy") ? await fetchSection(
    `${getBasePath()}/energy/history/export?mode=days_and_hours`, "settingsStorage.pageEnergyTitle", isEnergyHistory, signal,
  ) : null;
  if (section === "energy") {
    if (!energy) throw unavailable();
    if (!energy.days.length && !energy.hourly.length) throw noRecords();
  }
  const learning = includes("learning") ? await fetchSection(
    `${getBasePath()}/openquatt/learning/export`, "installationBackup.learning", isLearningHistory, signal,
  ) : null;
  if (learning) {
    const journal = await collectNativeLearning(signal);
    if (journal) learning.journal = journal;
  }
  if (section === "learning" && !learning?.journal) throw unavailable();
  let measurements = null;
  if (includes("measurements")) {
    let hasArchiveRecords = false;
    measurements = await collectNativeArchive(signal, (done, total) => {
      hasArchiveRecords = total > 0;
      onProgress(done, total);
    }, readLegacyArchiveStatus);
    if (section === "measurements") {
      if (measurements === ARCHIVE_UNLINKED) throw new Error(t("installationBackup.archiveProtected"));
      if (!measurements) throw unavailable();
      if (!hasArchiveRecords) throw noRecords();
    } else if (measurements === null) {
      measurements = await collectLegacyArchive(signal, onProgress);
    }
  }
  if (signal.aborted) throw signal.reason;
  const archiveOmitted = measurements === ARCHIVE_UNLINKED;
  const file = buildInstallationBackupFile(settings, energy, learning, archiveOmitted ? null : measurements, archiveOmitted);
  return { file, archiveOmitted };
}

async function readLegacyArchiveStatus(signal) {
  const { domain, name } = ENTITY_DEFS.measurementArchiveStatus;
  const status = await fetchSection(buildEntityPath(domain, name), "installationBackup.measurements",
    (payload) => typeof (payload?.value ?? payload?.state) === "string", signal);
  return status?.value ?? status?.state ?? null;
}

async function collectLegacyArchive(signal, onProgress) {
  const raw = await readLegacyArchiveStatus(signal);
  if (raw === null) return null;
  if (raw === "archive_unlinked|0|0|0") return ARCHIVE_UNLINKED;
  const period = readMeasurementArchivePeriod(raw);
  if (period) return assembleMeasurementArchive(period, signal, onProgress);
  if (!/^(?:off|waiting|waiting_clock|waiting_sources|paused|recording|recording_unregistered)\|0\|0\|0$/.test(raw)) {
    throw new Error(t("installationBackup.sectionFailed", { section: t("installationBackup.measurements") }));
  }
  return null;
}
