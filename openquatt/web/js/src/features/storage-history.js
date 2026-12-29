import { invalidateTariffCosts, refreshTariffCosts } from "../core/tariff-corrections.js";
import { collectTariffBackup, parseTariffBackup, restoreTariffBackup, updateTariffWorkspace, loadContractPlan } from "../core/tariff-contracts.js";
import { validHourCosts } from "../core/energy-history-domain.js";
import { getSetupCompleteState, hasEntity, isEntityActive, isTrendHistoryEnabled } from "../core/app-shared.js";
import { invokeActionMap } from "../core/action-router.js";
import { createCancellationController, downloadBlobFile, downloadJsonFile, fetchWithTimeout } from "../core/browser-utils.js";
import { COOLING_SCHEDULE_SOURCE_KEY, COOLING_SCHEDULE_TIME_KEYS, ENTITY_DEFS, FAST_VIEW_ENTITY_REFRESH_CONCURRENCY, SETTINGS_BACKUP_KEY_SET, SETTINGS_BACKUP_KEYS, SETTINGS_BACKUP_SCHEMA_VERSION, SETTINGS_BACKUP_SECTIONS, TREND_HISTORY_REFRESH_INTERVAL_MS } from "../core/config.js";
import { buildEntityPath } from "../core/domain-helpers.js";
import { requestConfirmation } from "../core/confirmation.js";
import { canClearMeasurementArchive } from "../settings/measurement-archive.js";
import { getEnergyHistoryRequestQuery } from "../core/energy-history-query.js";
import { getEnergyHistoryDateKeyFromDate, parseEnergyHistoryDateKey, parseEnergyHistoryMetadata } from "../core/energy-history-domain.js";
import { updateEnergyHistoryState } from "../core/feature-state.js";
import { isLocalBleSourceSelection } from "../core/settings-backup-domain.js";
import { setEntityBackupValue, verifyEntityBackupValue, verifyEntityBackupSwitchState } from "../core/entity-backup.js";
import { formatValue, getEntityValue, normalizeDateTimeValue, normalizeNumber, normalizeTimeValue, parseLooseNumber } from "../core/entity-store.js";
import { syncUrlAppView } from "../core/navigation.js";
import { refreshEntities, syncEntities } from "../core/entity-sync.js";
import { buildSettingsBackupMqttConfig, collectUnknownSettingsBackupItems, isSettingsBackupMqttSourceSelection, migrateLegacySettingsBackupSettings, normalizeSettingsBackupMqttConfig, normalizeSettingsBackupOduProfiles, SETTINGS_BACKUP_MIN_SCHEMA_VERSION, SETTINGS_BACKUP_MQTT_INPUT_KEYS, SETTINGS_BACKUP_MQTT_RETAINED_KEYS, settingsBackupMqttNeedsPassword } from "../core/settings-backup-domain.js";
import { DEFAULT_TREND_WINDOW_HOURS, state } from "../core/state.js";
import { ENERGY_HISTORY_VIEW_KEYS, getSettingsStorageRefreshKeys, LEARNING_STORAGE_KEYS, SETTINGS_STORAGE_KEYS, TREND_HISTORY_VIEW_KEYS } from "../core/storage-history-keys.js";
import { setStorageHistoryControls } from "../core/storage-history-controls.js";
import { isSystemSettingsGroupActive } from "../core/surface-state.js";
import { normalizeTrendWindowHours, setTrendWindowHours } from "../core/trend-window.js";
import { getBasePath } from "../core/url-path.js";
import { getFirmwareDeviceLabel, getInstallationLabel, getInstallationTopology } from "./device-context.js";
import { getFirmwareCurrentVersion } from "./firmware-update.js";
import { exportFlowCalibrationBackup, restoreFlowCalibrationBackup } from "./flow-calibration-backup.js";
import { collectInstallationBackup, readInstallationBackup } from "./installation-backup.js";
import { nativeArchiveCount, readArchiveRestoreEpoch, readNativeBackupToken, restoreNativeArchive, restoreNativeLearning } from "./native-history-backup.js";
import { getOduSettingsBackupProfiles, restoreOduSettingsBackupProfiles } from "./odu-settings.js";
import { render } from "../core/render-scheduler.js";
import { formatNumber, t } from "../i18n/index.js";

  let installationBackupRequest = null;

  export function backupSectionLabel(section) {
    return section?.labelKey ? t(section.labelKey) : String(section?.label || section?.id || "");
  }

  export function energyHistoryImportRecordHasHour(row) {
    return Object.prototype.hasOwnProperty.call(row, "hour") ||
      Object.prototype.hasOwnProperty.call(row, "hour_of_day") ||
      Object.prototype.hasOwnProperty.call(row, "hourOfDay");
  }

  export function energyHistoryImportRowsHaveTimestamp(rows) {
    return rows.some((row) => getEnergyHistoryImportTimestampValue(row) !== undefined);
  }

  export function energyHistoryImportRowsHaveMultipleRowsPerDay(rows) {
    const seenDates = new Set();
    for (const row of rows) {
      const dateKey = parseEnergyHistoryImportDateKey(
        row.date_key ?? row.dateKey ?? row.date ?? row.from ?? getEnergyHistoryImportTimestampValue(row),
      );
      if (!dateKey) {
        continue;
      }
      if (seenDates.has(dateKey)) {
        return true;
      }
      seenDates.add(dateKey);
    }
    return false;
  }

  export function energyHistoryImportRowsLookHourly(rows) {
    return rows.some(energyHistoryImportRecordHasHour) ||
      (energyHistoryImportRowsHaveTimestamp(rows) && energyHistoryImportRowsHaveMultipleRowsPerDay(rows));
  }

  export { ENERGY_HISTORY_VIEW_KEYS, getSettingsStorageRefreshKeys, SETTINGS_STORAGE_KEYS, TREND_HISTORY_VIEW_KEYS };

  export function getEmptyTrendHistoryMetadata() {
    return {
      available: t("storageHistory.liveOnly"),
      oldest: t("storageHistory.noData"),
      newest: t("storageHistory.noData"),
      lastFlush: t("storageHistory.noData"),
      sizeKb: 0,
      writes: 0,
      eraseCount: 0,
      eraseFailures: 0,
      lastEraseDurationMs: 0,
      maxEraseDurationMs: 0,
      writeFailures: 0,
      lastWriteDurationMs: 0,
      maxWriteDurationMs: 0,
      lastFlushDurationMs: 0,
      maxFlushDurationMs: 0,
      lastIndexUpdateDurationMs: 0,
      maxIndexUpdateDurationMs: 0,
      nowMs: Number.NaN,
    };
  }

  function parseTrendFlashMetric(value) {
    const numeric = Number(value);
    if (!Number.isFinite(numeric) || numeric <= 0) {
      return 0;
    }
    return Math.min(Math.trunc(numeric), 4294967295);
  }

  export function parseDecisionLogStorageMetadata(payload = {}) {
    return {
      enabled: payload?.enabled === true,
      available: payload?.available === true,
      storedEvents: Math.max(0, Number(payload?.stored_events) || 0),
      capacityEvents: Math.max(0, Number(payload?.capacity_events) || 5120),
      retentionDays: Math.max(0, Number(payload?.retention_days) || 7),
      oldestEpochS: Math.max(0, Number(payload?.oldest_epoch_s) || 0),
      newestEpochS: Math.max(0, Number(payload?.newest_epoch_s) || 0),
      lastFlushEpochS: Math.max(0, Number(payload?.last_flush_epoch_s) || 0),
      storageBytes: Math.max(0, Number(payload?.storage_bytes) || 0),
      writeCount: Math.max(0, Number(payload?.write_count) || 0),
    };
  }

  export async function fetchHistoryResource(path, format = "text") {
    const response = await fetch(`${getBasePath()}${path}`, { cache: "no-store" });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    return response[format]();
  }

  async function refreshHistoryMetadata(prefix, options, load, errorPrefix) {
    const promiseKey = prefix + "FetchPromise";
    const signatureKey = prefix + "Signature";
    const errorKey = prefix + "Error";
    const timestampKey = prefix + "LastFetchAt";
    if (options.force !== true) {
      if (state[promiseKey]) return state[promiseKey];
      if ((state[signatureKey] || state[errorKey])
          && Date.now() - Number(state[timestampKey] || 0) < TREND_HISTORY_REFRESH_INTERVAL_MS) {
        return false;
      }
    }

    const request = (async () => {
      try {
        const { metadata, signature } = await load();
        // A forced refresh can supersede this request while its response is pending.
        if (state[promiseKey] !== request) return false;
        const changed = signature !== state[signatureKey] || state[errorKey] !== "";
        state[prefix] = metadata;
        state[errorKey] = "";
        state[signatureKey] = signature;
        state[timestampKey] = Date.now();
        return changed;
      } catch (error) {
        if (state[promiseKey] !== request) return false;
        const nextError = `${errorPrefix} ${error.message}`;
        const changed = state[errorKey] !== nextError;
        state[prefix] = {};
        state[errorKey] = nextError;
        state[signatureKey] = "";
        state[timestampKey] = Date.now();
        return changed;
      } finally {
        if (state[promiseKey] === request) state[promiseKey] = null;
      }
    })();
    state[promiseKey] = request;
    return request;
  }

  export async function refreshDecisionLogStorageMetadata(options = {}) {
    return refreshHistoryMetadata("decisionLogStorageMetadata", options, async () => {
      const payload = await fetchHistoryResource("/openquatt/decision-log?meta=1", "json");
      if (!payload?.ok) throw new Error(t("storageHistory.invalidResponse"));
      return { metadata: parseDecisionLogStorageMetadata(payload), signature: JSON.stringify(payload) };
    }, t("storageHistory.decisionLogLoadFailed"));
  }

  export function parseTrendHistoryMetadata(raw) {
    const metadata = getEmptyTrendHistoryMetadata();
    String(raw || "").split(/\r?\n/).forEach((line) => {
      if (line.startsWith("@now|")) {
        metadata.nowMs = Number(line.slice(5));
        return;
      }
      if (line.startsWith("@flash_io|")) {
        const parts = line.split("|");
        metadata.eraseCount = parseTrendFlashMetric(parts[1]);
        metadata.eraseFailures = parseTrendFlashMetric(parts[2]);
        metadata.lastEraseDurationMs = parseTrendFlashMetric(parts[3]);
        metadata.maxEraseDurationMs = parseTrendFlashMetric(parts[4]);
        metadata.writeFailures = parseTrendFlashMetric(parts[5]);
        metadata.lastWriteDurationMs = parseTrendFlashMetric(parts[6]);
        metadata.maxWriteDurationMs = parseTrendFlashMetric(parts[7]);
        metadata.lastFlushDurationMs = parseTrendFlashMetric(parts[8]);
        metadata.maxFlushDurationMs = parseTrendFlashMetric(parts[9]);
        metadata.lastIndexUpdateDurationMs = parseTrendFlashMetric(parts[10]);
        metadata.maxIndexUpdateDurationMs = parseTrendFlashMetric(parts[11]);
        return;
      }
      if (!line.startsWith("@flash|")) {
        return;
      }
      const parts = line.split("|");
      metadata.available = parts[1] || metadata.available;
      metadata.oldest = parts[2] || metadata.oldest;
      metadata.newest = parts[3] || metadata.newest;
      metadata.lastFlush = parts[4] || metadata.lastFlush;
      metadata.sizeKb = Number(parts[5]) || 0;
      metadata.writes = Number(parts[6]) || 0;
    });
    return metadata;
  }

  export async function refreshTrendHistoryMetadata(options = {}) {
    if (!hasEntity("trendHistoryEnabled") && !isDevPreviewEnvironmentForFetches()) {
      const changed = Boolean(state.trendHistoryMetadataSignature || state.trendHistoryMetadataError);
      state.trendHistoryMetadataFetchPromise = null;
      state.trendHistoryMetadata = {};
      state.trendHistoryMetadataError = "";
      state.trendHistoryMetadataSignature = "";
      state.trendHistoryMetadataLastFetchAt = 0;
      return changed;
    }

    return refreshHistoryMetadata("trendHistoryMetadata", options, async () => {
      const raw = await fetchHistoryResource("/trends/history?meta=1");
      return {
        metadata: parseTrendHistoryMetadata(raw),
        signature: `${raw.length}|${raw.slice(0, 120)}|${raw.slice(-120)}`,
      };
    }, t("storageHistory.trendMetadataLoadFailed"));
  }

  export async function refreshSettingsStorageState(options = {}) {
    await refreshEntities(getSettingsStorageRefreshKeys(), "all", {
      concurrency: FAST_VIEW_ENTITY_REFRESH_CONCURRENCY,
      forceMissing: options.forceMissing === true,
    });
    await Promise.all([
      refreshTrendHistoryMetadata({ force: options.forceTrendHistory === true }),
      refreshDecisionLogStorageMetadata({ force: options.forceDecisionLog === true }),
      refreshEnergyHistoryData({ force: options.forceEnergyHistory === true, metaOnly: true }),
    ]);
  }

  export function refreshSettingsStorageStateSoon(delays = [250, 1000, 2500], options = {}) {
    delays.forEach((delayMs) => {
      window.setTimeout(() => {
        if (state.appView !== "settings") {
          return;
        }
        void refreshSettingsStorageState({
          forceMissing: delayMs === 0,
          forceTrendHistory: options.forceTrendHistory === true,
          forceDecisionLog: options.forceDecisionLog === true,
          forceEnergyHistory: options.forceEnergyHistory === true,
        }).finally(() => {
          if (state.appView === "settings" && state.mounted) {
            render();
          }
        });
      }, delayMs);
    });
  }

  export const ENERGY_HISTORY_IMPORT_SCHEMA_LINE = "@schema|openquatt.energy_history_import.v1";

  export const ENERGY_HISTORY_IMPORT_MAX_BODY_CHARS = 850;

  export const ENERGY_HISTORY_EXPORT_MODES = [
    { id: "days", labelKey: "storageHistory.exportDays", fileLabel: "daily" },
    { id: "days_and_hours", labelKey: "storageHistory.exportDaysHours", fileLabel: "daily-hourly" },
    { id: "hours", labelKey: "storageHistory.exportHours", fileLabel: "hourly" },
  ];

  export const ENERGY_HISTORY_IMPORT_ERROR_LABELS = {
    forbidden: "storageHistory.importForbidden",
    archive_cleared: "storageHistory.importArchiveCleared",
    archive_write_unconfirmed: "installationBackup.unconfirmed",
    partition_unavailable: "storageHistory.importPartitionUnavailable",
    time_unavailable: "storageHistory.importTimeUnavailable",
    empty_records: "storageHistory.importEmptyRecords",
    payload_too_large: "storageHistory.importPayloadTooLarge",
  };

  export const ENERGY_HISTORY_IMPORT_VALUE_KEYS = {
    electricalInput: [
      "electrical_input_wh",
      "electricalInputWh",
      "energy_hp_electric",
      "hpElectric",
      "hp_electric_wh",
      "total_hp_electric_wh",
      "totalHpElectric",
    ],
    heatingInput: ["heating_input_wh", "heatingInputWh"],
    coolingInput: ["cooling_input_wh", "coolingInputWh"],
    heatpumpHeatOutput: [
      "heatpump_heat_output_wh",
      "heatpumpHeatOutputWh",
      "energy_hp_heat",
      "hpHeat",
      "hp_heat_wh",
      "total_hp_heat_wh",
      "totalHpHeat",
    ],
    heatpumpCoolingOutput: [
      "heatpump_cooling_output_wh",
      "heatpumpCoolingOutputWh",
      "energy_hp_cooling",
      "hpCooling",
      "hp_cooling_wh",
      "total_hp_cooling_wh",
      "totalHpCooling",
    ],
    boilerHeatOutput: [
      "boiler_heat_output_wh",
      "boilerHeatOutputWh",
      "energy_boiler_heat",
      "boilerHeat",
      "boiler_heat_wh",
      "total_boiler_heat_wh",
      "totalBoilerHeat",
    ],
    systemHeatOutput: ["system_heat_output_wh", "systemHeatOutputWh"],
  };

  export function normalizeEnergyHistoryExportMode(value) {
    const mode = String(value || "").trim();
    return ENERGY_HISTORY_EXPORT_MODES.some((option) => option.id === mode) ? mode : "days_and_hours";
  }

  export function getEnergyHistoryExportModeMeta(value) {
    const mode = normalizeEnergyHistoryExportMode(value);
    const meta = ENERGY_HISTORY_EXPORT_MODES.find((option) => option.id === mode) || ENERGY_HISTORY_EXPORT_MODES[1];
    return { ...meta, label: t(meta.labelKey) };
  }

  export function getEnergyHistoryExportFileName(value) {
    const meta = getEnergyHistoryExportModeMeta(value);
    const stamp = new Date().toISOString().slice(0, 10);
    return `openquatt-energy-history-${meta.fileLabel}-${stamp}.json`;
  }

  export async function exportEnergyHistoryRecords() {
    if (state.energyHistoryExportBusy || state.busyAction === "lifetimeEnergyHistoryClear") {
      return;
    }

    const mode = normalizeEnergyHistoryExportMode(state.energyHistoryExportMode);
    const meta = getEnergyHistoryExportModeMeta(mode);
    updateEnergyHistoryState({
      energyHistoryExportMode: mode,
      energyHistoryExportBusy: true,
      energyHistoryExportError: "",
      energyHistoryExportNotice: "",
    });
    render();

    if (isDevPreviewEnvironmentForFetches()) {
      state.energyHistoryExportBusy = false;
      state.energyHistoryExportNotice = t("storageHistory.exportPreview", { mode: meta.label.toLowerCase() });
      render();
      return;
    }

    try {
      const response = await fetch(`${getBasePath()}/energy/history/export?mode=${encodeURIComponent(mode)}`, {
        cache: "no-store",
      });
      if (!response.ok) {
        throw new Error(`HTTP ${response.status}`);
      }
      const blob = await response.blob();
      downloadBlobFile(blob, getEnergyHistoryExportFileName(mode));
      state.energyHistoryExportNotice = t("storageHistory.exportComplete", { mode: meta.label });
    } catch (error) {
      state.energyHistoryExportError = t("storageHistory.exportFailed", { error: error.message });
    } finally {
      state.energyHistoryExportBusy = false;
      render();
    }
  }

  export function resetEnergyHistoryImportState(keepNotice = false) {
    const notice = keepNotice ? state.energyHistoryImportNotice : "";
    updateEnergyHistoryState({
      energyHistoryImportFileName: "",
      energyHistoryImportSource: "",
      energyHistoryImportRange: "",
      energyHistoryImportRecords: [],
      energyHistoryImportHourRecords: [],
      energyHistoryImportDuplicateCount: 0,
      energyHistoryImportSkippedCount: 0,
      energyHistoryImportInvalidCount: 0,
      energyHistoryImportUnsupportedCount: 0,
      energyHistoryImportBusy: false,
      energyHistoryImportProgressPercent: 0,
      energyHistoryImportError: "",
      energyHistoryImportNotice: notice,
    });
  }

  export function parseEnergyHistoryImportDateKey(value) {
    if (value === null || value === undefined || value === "") {
      return 0;
    }
    const text = String(value).trim();
    const timestampParts = parseEnergyHistoryImportTimestampParts(text);
    if (timestampParts) {
      return timestampParts.dateKey;
    }
    const compact = text.match(/^\d{8}$/)?.[0]
      || text.match(/^(\d{4})-(\d{2})-(\d{2})$/)?.slice(1).join("");
    let parsed = compact ? parseEnergyHistoryDateKey(compact) : null;
    if (!parsed) {
      const date = new Date(text);
      parsed = Number.isNaN(date.getTime()) ? null : parseEnergyHistoryDateKey(getEnergyHistoryDateKeyFromDate(date));
    }
    return parsed && parsed.year <= 2099 ? parsed.key : 0;
  }

  export function formatEnergyHistoryImportDateKey(dateKey) {
    const key = String(Math.round(Number(dateKey) || 0)).padStart(8, "0");
    if (!/^\d{8}$/.test(key)) {
      return "";
    }
    return `${key.slice(6, 8)}-${key.slice(4, 6)}-${key.slice(0, 4)}`;
  }

  export function getEnergyHistoryImportTimestampValue(record) {
    return record.timestamp ?? record.time ?? record.datetime ?? record.date_time ?? record.dateTime;
  }

  export function parseEnergyHistoryImportTimestampParts(value) {
    if (value === null || value === undefined || value === "") {
      return null;
    }
    const text = String(value).trim();
    const match = text.match(
      /^(\d{4})-(\d{2})-(\d{2})[T\s](\d{1,2})(?::(\d{2}))?(?::(\d{2})(?:\.\d+)?)?(?:Z|[+-]\d{2}:?\d{2})?$/i,
    );
    if (!match) {
      return null;
    }

    const hasZone = /(?:Z|[+-]\d{2}:?\d{2})$/i.test(text);
    const year = Number(match[1]);
    const month = Number(match[2]);
    const day = Number(match[3]);
    const hour = Number(match[4]);
    const minute = Number(match[5] || "0");
    const second = Number(match[6] || "0");
    if ([year, month, day, hour, minute, second].some((part) => Number.isNaN(part))) {
      return null;
    }

    const parsedDate = hasZone
      ? new Date(text)
      : new Date(year, month - 1, day, hour, minute, second, 0);
    if (Number.isNaN(parsedDate.getTime())) {
      return null;
    }

    const localYear = parsedDate.getFullYear();
    const localMonth = parsedDate.getMonth() + 1;
    const localDay = parsedDate.getDate();
    const localHour = parsedDate.getHours();
    if (localYear < 2020 || localYear > 2099 || localMonth < 1 || localMonth > 12 || localDay < 1 || localDay > 31) {
      return null;
    }
    return {
      dateKey: (localYear * 10000) + (localMonth * 100) + localDay,
      hour: localHour,
    };
  }

  export function parseEnergyHistoryImportNumber(value) {
    if (value === null || value === undefined || value === "") {
      return null;
    }
    const numeric = Number(String(value).trim().replace(",", "."));
    if (!Number.isFinite(numeric) || numeric < 0 || numeric >= 4294967295) {
      return null;
    }
    return Math.round(numeric);
  }

  export function parseEnergyHistoryImportWh(record, keys, fallback = null) {
    for (const key of keys) {
      if (!Object.prototype.hasOwnProperty.call(record, key)) {
        continue;
      }
      const parsed = parseEnergyHistoryImportNumber(record[key]);
      if (parsed !== null) {
        return parsed;
      }
    }
    return fallback;
  }

  export function hasEnergyHistoryImportWh(record, keys) {
    return parseEnergyHistoryImportWh(record, keys) !== null;
  }

  export function normalizeEnergyHistoryImportDailyRecord(record, preserveUnknown = false) {
    const dateKey = parseEnergyHistoryImportDateKey(
      record.date_key ?? record.dateKey ?? record.date ?? record.from ?? getEnergyHistoryImportTimestampValue(record),
    );
    if (!dateKey) {
      return null;
    }

    const costFields = record.cost_v1;
    const costValid = Array.isArray(costFields) && costFields.length === 7 &&
      costFields.every((value, i) => i < 2
        ? typeof value === "string" && /^-?\d{1,19}$/.test(value)
        : Number.isInteger(value) && value >= 0 && value <= 0xffffffff);
    if (costFields !== undefined && !costValid) return null;
    const unknown = preserveUnknown ? 0xffffffff : null;
    const electricalInputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.electricalInput, unknown);
    const heatpumpHeatOutputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.heatpumpHeatOutput, unknown);
    if (electricalInputWh === null || heatpumpHeatOutputWh === null) {
      return null;
    }

    const heatingInputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.heatingInput, unknown ?? electricalInputWh);
    const coolingInputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.coolingInput, unknown ?? 0);
    const heatpumpCoolingOutputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.heatpumpCoolingOutput, unknown ?? 0);
    const boilerHeatOutputWh = parseEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.boilerHeatOutput, unknown ?? 0);
    const systemHeatOutputWh = parseEnergyHistoryImportWh(
      record,
      ENERGY_HISTORY_IMPORT_VALUE_KEYS.systemHeatOutput,
      unknown ?? (heatpumpHeatOutputWh + boilerHeatOutputWh),
    );
    const hasFullImportFields = preserveUnknown || hasEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.heatingInput) ||
      hasEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.coolingInput) ||
      hasEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.heatpumpCoolingOutput) ||
      hasEnergyHistoryImportWh(record, ENERGY_HISTORY_IMPORT_VALUE_KEYS.systemHeatOutput);
    const readings = [electricalInputWh, heatingInputWh, coolingInputWh, heatpumpHeatOutputWh,
      heatpumpCoolingOutputWh, boilerHeatOutputWh, systemHeatOutputWh];
    if (readings.includes(null) || (preserveUnknown && readings.every(value => value === unknown))) {
      return null;
    }

    return {
      ...(costValid ? { costFields } : {}),
      dateKey,
      electricalInputWh,
      heatingInputWh,
      coolingInputWh,
      heatpumpHeatOutputWh,
      heatpumpCoolingOutputWh,
      boilerHeatOutputWh,
      systemHeatOutputWh,
      hasFullImportFields,
    };
  }

  export function parseEnergyHistoryImportHour(record) {
    const directHour = parseEnergyHistoryImportNumber(record.hour ?? record.hour_of_day ?? record.hourOfDay);
    if (directHour !== null && directHour >= 0 && directHour <= 23) {
      return directHour;
    }
    const timestamp = getEnergyHistoryImportTimestampValue(record);
    if (timestamp) {
      const timestampText = String(timestamp).trim();
      const timestampParts = parseEnergyHistoryImportTimestampParts(timestampText);
      if (timestampParts) {
        return timestampParts.hour;
      }
      const parsedDate = new Date(timestampText);
      if (!Number.isNaN(parsedDate.getTime())) {
        return parsedDate.getHours();
      }
      const hourMatch = timestampText.match(/^(\d{1,2})(?::\d{2})/);
      if (hourMatch) {
        const hour = Number(hourMatch[1]);
        if (hour >= 0 && hour <= 23) {
          return hour;
        }
      }
    }
    return -1;
  }

  export function normalizeEnergyHistoryImportHourlyRecord(record, native = false) {
    const normalized = normalizeEnergyHistoryImportDailyRecord(record, native);
    const hour = parseEnergyHistoryImportHour(record);
    if (!normalized || hour < 0 || hour > 23) {
      return null;
    }
    const cost = record.hour_cost_v1;
    if (cost !== undefined && !validHourCosts(cost)) return null;
    return { ...normalized, hour, hourCost: cost };
  }

  export function parseEnergyHistoryImportCsv(text) {
    const rows = [];
    let row = [];
    let field = "";
    let inQuotes = false;

    const pushField = () => {
      row.push(field);
      field = "";
    };
    const pushRow = () => {
      pushField();
      if (row.some((value) => String(value).trim() !== "")) {
        rows.push(row);
      }
      row = [];
    };

    for (let index = 0; index < text.length; index += 1) {
      const char = text[index];
      if (inQuotes) {
        if (char === '"' && text[index + 1] === '"') {
          field += '"';
          index += 1;
        } else if (char === '"') {
          inQuotes = false;
        } else {
          field += char;
        }
      } else if (char === '"') {
        inQuotes = true;
      } else if (char === ",") {
        pushField();
      } else if (char === "\n") {
        pushRow();
      } else if (char !== "\r") {
        field += char;
      }
    }
    if (field || row.length) {
      pushRow();
    }
    if (!rows.length) {
      return [];
    }

    const headers = rows.shift().map((header) => String(header || "").trim());
    return rows.map((values) => {
      const record = {};
      headers.forEach((header, index) => {
        if (header) {
          record[header] = values[index] ?? "";
        }
      });
      return record;
    });
  }

  export function flattenEnergyHistoryImportDailyRecord(row) {
    if (!row || typeof row !== "object" || Array.isArray(row) || !row.summary ||
        typeof row.summary !== "object" || Array.isArray(row.summary)) {
      return row;
    }
    return { ...row.summary, ...row };
  }

  export function collectEnergyHistoryImportRows(payload) {
    const dailyRows = [];
    const hourlyRows = [];
    if (Array.isArray(payload)) {
      const rows = payload.map(flattenEnergyHistoryImportDailyRecord);
      if (energyHistoryImportRowsLookHourly(rows)) {
        hourlyRows.push(...rows);
      } else {
        dailyRows.push(...rows);
      }
      return { dailyRows, hourlyRows, source: "JSON" };
    }

    const source = String(payload?.schema || payload?.import_schema || "JSON").trim() || "JSON";
    const days = Array.isArray(payload?.days)
      ? payload.days
      : Array.isArray(payload?.daily)
        ? payload.daily
        : Array.isArray(payload?.openquatt_import?.daily)
          ? payload.openquatt_import.daily
          : [];
    const hourly = Array.isArray(payload?.hourly)
      ? payload.hourly
      : Array.isArray(payload?.hours)
        ? payload.hours
        : Array.isArray(payload?.openquatt_import?.hourly)
          ? payload.openquatt_import.hourly
          : [];

    dailyRows.push(...days.map(flattenEnergyHistoryImportDailyRecord));
    hourlyRows.push(...hourly.map(flattenEnergyHistoryImportDailyRecord));
    days.forEach((day) => {
      if (!Array.isArray(day?.samples)) {
        return;
      }
      day.samples.forEach((sample) => {
        hourlyRows.push(flattenEnergyHistoryImportDailyRecord({ ...sample, date: sample.date ?? day.date }));
      });
    });
    return { dailyRows, hourlyRows, source };
  }

  export function parseEnergyHistoryImportPayload(fileName, text) {
    const trimmed = String(text || "").trim();
    if (!trimmed) {
      throw new Error(t("storageHistory.fileEmpty"));
    }

    let dailyRows = [];
    let hourlyRows = [];
    let source = "";
    if (trimmed[0] === "{" || trimmed[0] === "[") {
      const collected = collectEnergyHistoryImportRows(JSON.parse(trimmed));
      dailyRows = collected.dailyRows;
      hourlyRows = collected.hourlyRows;
      source = collected.source;
    } else {
      const rows = parseEnergyHistoryImportCsv(trimmed);
      if (energyHistoryImportRowsLookHourly(rows) || String(fileName || "").toLowerCase().includes("hour")) {
        hourlyRows = rows;
      } else {
        dailyRows = rows;
      }
      source = "CSV";
    }

    return normalizeEnergyHistoryImportRows(dailyRows, hourlyRows, source);
  }

  function normalizeEnergyHistoryImportRows(dailyRows, hourlyRows, source) {
    const recordsByDate = new Map();
    const hourRecordsByKey = new Map();
    const native = source === "openquatt.quatt_insights_daily.v1";
    let duplicates = 0;
    let invalid = 0;

    dailyRows.forEach((row) => {
      const record = normalizeEnergyHistoryImportDailyRecord(row, native);
      if (!record) {
        invalid += 1;
        return;
      }
      if (recordsByDate.has(record.dateKey)) {
        duplicates += 1;
      }
      recordsByDate.set(record.dateKey, record);
    });

    hourlyRows.forEach((row) => {
      const record = normalizeEnergyHistoryImportHourlyRecord(row, native);
      if (!record) {
        invalid += 1;
        return;
      }
      const key = `${record.dateKey}:${record.hour}`;
      if (hourRecordsByKey.has(key)) {
        duplicates += 1;
      }
      hourRecordsByKey.set(key, record);
    });

    const records = [...recordsByDate.values()].sort((a, b) => a.dateKey - b.dateKey);
    const hourRecords = [...hourRecordsByKey.values()].sort((a, b) => (a.dateKey - b.dateKey) || (a.hour - b.hour));
    if (!records.length && !hourRecords.length) {
      throw new Error(t("storageHistory.noSupportedRecords"));
    }

    const dateKeys = [...records.map((record) => record.dateKey), ...hourRecords.map((record) => record.dateKey)].sort((a, b) => a - b);
    const range = dateKeys.length
      ? `${formatEnergyHistoryImportDateKey(dateKeys[0])} t/m ${formatEnergyHistoryImportDateKey(dateKeys[dateKeys.length - 1])}`
      : "";

    return {
      records,
      hourRecords,
      source,
      range,
      duplicates,
      invalid,
    };
  }

  export function formatEnergyHistoryImportRecordLine(record) {
    if (record.hasFullImportFields || record.costFields) {
      return [
        record.costFields ? "daycost" : "day",
        record.dateKey,
        record.electricalInputWh,
        record.heatingInputWh,
        record.coolingInputWh,
        record.heatpumpHeatOutputWh,
        record.heatpumpCoolingOutputWh,
        record.boilerHeatOutputWh,
        record.systemHeatOutputWh,
        ...(record.costFields || []),
      ].join("|");
    }
    return [
      "day",
      record.dateKey,
      record.electricalInputWh,
      record.heatpumpHeatOutputWh,
      record.boilerHeatOutputWh,
    ].join("|");
  }

  export function formatEnergyHistoryImportHourDayLines(hourRecords) {
    const byDate = new Map();
    hourRecords.forEach((record) => {
      if (!byDate.has(record.dateKey)) {
        byDate.set(record.dateKey, new Map());
      }
      byDate.get(record.dateKey).set(record.hour, record);
    });

    return [...byDate.entries()]
      .sort((a, b) => a[0] - b[0])
      .map(([dateKey, recordsByHour]) => {
        let hourMask = 0;
        const values = [];
        const useFullFormat = [...recordsByHour.values()].some((record) => record.hasFullImportFields);
        for (let hour = 0; hour < 24; hour += 1) {
          const record = recordsByHour.get(hour);
          if (record) {
            hourMask |= 1 << hour;
          }
          if (useFullFormat) {
            values.push(
              record?.electricalInputWh ?? 0,
              record?.heatingInputWh ?? 0,
              record?.coolingInputWh ?? 0,
              record?.heatpumpHeatOutputWh ?? 0,
              record?.heatpumpCoolingOutputWh ?? 0,
              record?.boilerHeatOutputWh ?? 0,
              record?.systemHeatOutputWh ?? 0,
            );
          } else {
            values.push(
              record?.electricalInputWh ?? 0,
              record?.heatpumpHeatOutputWh ?? 0,
              record?.boilerHeatOutputWh ?? 0,
            );
          }
        }
        if ([...recordsByHour.values()].some(record => record.hourCost)) {
          const costs = Array.from({ length: 24 }, (_, hour) => recordsByHour.get(hour)?.hourCost || [0, 0, 0]);
          return ["hourdaycost", dateKey, hourMask, ...values, ...costs.flat()].join("|");
        }
        return ["hourday", dateKey, hourMask, ...values].join("|");
      });
  }

  export function buildEnergyHistoryImportRequestBody(lines, csrfToken, preserve = false) {
    const body = new URLSearchParams();
    body.set("records", [ENERGY_HISTORY_IMPORT_SCHEMA_LINE, ...lines].join("\n"));
    if (preserve) body.set("preserve", "1");
    if (csrfToken) {
      body.set("csrf_token", csrfToken);
    }
    return body;
  }

  export function getEnergyHistoryImportLineBatches(lines, csrfToken, preserve = false) {
    const batches = [];
    let batch = [];
    lines.forEach((line) => {
      const candidate = [...batch, line];
      if (batch.length && String(buildEnergyHistoryImportRequestBody(candidate, csrfToken, preserve)).length > ENERGY_HISTORY_IMPORT_MAX_BODY_CHARS) {
        batches.push(batch);
        batch = [line];
      } else {
        batch = candidate;
      }
    });
    if (batch.length) {
      batches.push(batch);
    }
    return batches;
  }

  export function summarizeEnergyHistoryImportResult(result) {
    const parts = [];
    if (result.written > 0) {
      parts.push(t("storageHistory.importDayRecords", { count: result.written }));
    }
    if (result.hourWritten > 0) {
      parts.push(t("storageHistory.importHourDays", { count: result.hourWritten }));
    }
    const imported = parts.length
      ? t("storageHistory.importComplete", { records: parts.join(` ${t("common.and")} `) })
      : t("storageHistory.importNone");
    const details = [];
    if (result.duplicates > 0) {
      details.push(t("storageHistory.importAlreadyPresent", { count: result.duplicates }));
    }
    if (result.skipped > 0) {
      details.push(t("storageHistory.importSkipped", { count: result.skipped }));
    }
    if (result.invalid > 0) {
      details.push(t("storageHistory.importInvalid", { count: result.invalid }));
    }
    if (result.unsupported > 0) {
      details.push(t("storageHistory.importUnknown", { count: result.unsupported }));
    }
    return details.length ? `${imported} (${details.join(", ")}.)` : imported;
  }

  export async function postEnergyHistoryImportLines(lines, csrfToken, preserve) {
    return fetchWithTimeout(`${getBasePath()}/energy/history/import`, {
      method: "POST",
      cache: "no-store",
      headers: { "Content-Type": "application/x-www-form-urlencoded; charset=UTF-8" },
      body: buildEnergyHistoryImportRequestBody(lines, csrfToken, preserve),
    }, 30000, t("storageHistory.importUnconfirmed"), async (response) => {
      const payload = await response.json().catch(() => null);
      if (!response.ok || payload?.ok !== true) {
        const errorCode = typeof payload?.error === "string" ? payload.error : "";
        const errorKey = ENERGY_HISTORY_IMPORT_ERROR_LABELS[errorCode];
        throw new Error(errorKey ? t(errorKey) : errorCode || (response.ok
          ? t("storageHistory.importUnconfirmed") : `HTTP ${response.status}`));
      }
      return payload;
    });
  }

  export function readEnergyHistoryCsrfToken(raw) {
    const line = String(raw || "").split(/\r?\n/).find((entry) => entry.startsWith("@csrf|"));
    return line ? line.slice(6) : "";
  }

  export async function refreshEnergyHistoryImportCsrfToken(preserve = false) {
    if (isDevPreviewEnvironmentForFetches()) {
      return;
    }
    const token = await fetchWithTimeout(`${getBasePath()}/energy/history?meta=1`, { cache: "no-store" },
      8000, t("storageHistory.csrfMissing"), async (response) => {
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        const payload = await response.text();
        if (preserve && !payload.split(/\r?\n/).includes("@restore_preserve|1"))
          throw new Error(t("installationBackup.energyPreserveUnavailable"));
        return readEnergyHistoryCsrfToken(payload);
      });
    if (!token) {
      throw new Error(t("storageHistory.csrfMissing"));
    }
    state.energyHistoryCsrfToken = token;
    return token;
  }

  export function updateEnergyHistoryImportProgress(done, total) {
    state.energyHistoryImportProgressPercent = total > 0 ? Math.min(99, Math.max(1, Math.round((done / total) * 100))) : 0;
    render();
  }

  export async function handleEnergyHistoryImportFileSelection(file) {
    resetEnergyHistoryImportState();
    if (!file) {
      render();
      return;
    }

    updateEnergyHistoryState({ energyHistoryImportFileName: file.name || t("storageHistory.exportFile") });
    try {
      const parsed = parseEnergyHistoryImportPayload(file.name || "", await file.text());
      updateEnergyHistoryState({
        energyHistoryImportRecords: parsed.records,
        energyHistoryImportHourRecords: parsed.hourRecords,
        energyHistoryImportSource: parsed.source,
        energyHistoryImportRange: parsed.range,
        energyHistoryImportDuplicateCount: parsed.duplicates,
        energyHistoryImportInvalidCount: parsed.invalid,
      });
    } catch (error) {
      state.energyHistoryImportError = t("storageHistory.fileReadFailed", { error: error.message });
    }
    render();
  }

  function chooseHistoryFile(accept, selectFile) {
    const input = document.createElement("input");
    input.type = "file";
    input.accept = accept;
    input.style.position = "fixed";
    input.style.left = "-1000px";
    input.style.top = "0";
    input.addEventListener("change", () => {
      const file = input.files?.[0];
      input.remove();
      if (file) return selectFile(file);
    }, { once: true });
    input.addEventListener("cancel", () => input.remove(), { once: true });
    document.body.appendChild(input);
    input.click();
  }

  async function writeEnergyHistoryImport(lines, onProgress, preserve = false) {
    const totals = { written: 0, hourWritten: 0, duplicates: 0, skipped: 0, invalid: 0, unsupported: 0 };
    const csrfToken = await refreshEnergyHistoryImportCsrfToken(preserve);
    const batches = getEnergyHistoryImportLineBatches(lines, csrfToken, preserve);
    let processedLines = 0;
    for (const batch of batches) {
      const result = await postEnergyHistoryImportLines(batch, csrfToken, preserve);
      totals.written += Number(result.written || 0);
      totals.hourWritten += Number(result.hour_written || 0);
      totals.duplicates += Number(result.duplicates || 0);
      totals.skipped += Number(result.skipped || 0);
      totals.invalid += Number(result.invalid || 0);
      totals.unsupported += Number(result.unsupported || 0);
      processedLines += batch.length;
      onProgress?.(processedLines, lines.length, totals);
    }
    return totals;
  }

  export async function importEnergyHistoryRecords() {
    if (state.energyHistoryImportBusy || state.busyAction === "lifetimeEnergyHistoryClear") {
      return;
    }
    const lines = [
      ...state.energyHistoryImportRecords.map(formatEnergyHistoryImportRecordLine),
      ...formatEnergyHistoryImportHourDayLines(state.energyHistoryImportHourRecords),
    ];
    if (!lines.length) {
      state.energyHistoryImportError = t("storageHistory.chooseExportFile");
      render();
      return;
    }

    if (state.settingsBackupRestoreRunning) return;
    state.energyHistoryImportBusy = true;
    state.energyHistoryImportError = "";
    state.energyHistoryImportNotice = "";
    state.energyHistoryImportProgressPercent = 1;
    render();

    if (isDevPreviewEnvironmentForFetches()) {
      const hourDayCount = new Set(state.energyHistoryImportHourRecords.map((record) => record.dateKey)).size;
      state.energyHistoryImportBusy = false;
      state.energyHistoryImportProgressPercent = 0;
      state.energyHistoryImportNotice = t("storageHistory.importPreview", {
        days: state.energyHistoryImportRecords.length,
        hourDays: hourDayCount,
      });
      render();
      return;
    }

    try {
      const totals = await writeEnergyHistoryImport(lines, updateEnergyHistoryImportProgress);
      state.energyHistoryImportProgressPercent = 100;
      state.energyHistoryImportNotice = summarizeEnergyHistoryImportResult(totals);
      state.energyHistoryImportError = "";
      state.energyHistoryRaw = "";
      state.energyHistorySignature = "";
      state.energyHistoryLastFetchAt = 0;
      await refreshSettingsStorageState({ forceMissing: true, forceEnergyHistory: true });
    } catch (error) {
      state.energyHistoryImportError = t("storageHistory.importFailed", { error: error.message });
    } finally {
      state.energyHistoryImportBusy = false;
      state.energyHistoryImportProgressPercent = 0;
      render();
    }
  }

  export function shouldRefreshSettingsStorageForCurrentSurface() {
    return isSystemSettingsGroupActive() || (state.appView === "settings" && state.systemModal === "history-storage");
  }

  export function isSettingsBackupDialog() {
    return state.systemModal === "settings-backup-import" || state.systemModal === "settings-backup-restore";
  }

  export function clearSettingsBackupDraft() {
    state.settingsBackupDraft = null;
    state.settingsBackupSelection = null;
    state.settingsBackupMqttPassword = "";
    state.settingsBackupError = "";
  }

  export function getSettingsBackupSourceMeta() {
    return {
      device: getFirmwareDeviceLabel(),
      installation: getInstallationLabel(),
      topology: typeof getInstallationTopology === "function" ? getInstallationTopology() : "",
      firmware_version: getFirmwareCurrentVersion(),
      firmware_channel: String(getEntityValue("firmwareUpdateChannel") || getEntityValue("releaseChannelText") || "").trim(),
    };
  }

  export function getSettingsBackupValue(key) {
    const entity = ENTITY_DEFS[key];
    if (!entity) {
      return undefined;
    }

    if (key === "setupComplete") {
      return getSetupCompleteState();
    }

    const value = getEntityValue(key);
    if (value === "" || value === null || value === undefined) {
      return undefined;
    }

    if (entity.domain === "switch" || entity.domain === "binary_sensor") {
      return isEntityActive(key);
    }
    if (entity.domain === "number") {
      const numeric = parseLooseNumber(value);
      return Number.isNaN(numeric) ? undefined : numeric;
    }
    if (entity.domain === "time") {
      const normalized = normalizeTimeValue(value);
      return normalized || undefined;
    }
    if (entity.domain === "datetime") {
      const normalized = normalizeDateTimeValue(value);
      return normalized || undefined;
    }

    const text = String(value || "").trim();
    return text || undefined;
  }

  export function buildSettingsBackupSnapshot(mqtt = null, oduBottomPlate = {}, flowCalibration = null) {
    const settings = {};
    SETTINGS_BACKUP_SECTIONS.forEach((section) => {
      const values = {};
      section.keys.forEach((key) => {
        const value = getSettingsBackupValue(key);
        if (value !== undefined) {
          values[key] = value;
        }
      });
      settings[section.id] = values;
    });

    return {
      schema_version: SETTINGS_BACKUP_SCHEMA_VERSION,
      exported_at: new Date().toISOString(),
      source: getSettingsBackupSourceMeta(),
      settings,
      mqtt,
      odu_bottom_plate: oduBottomPlate,
      ...(flowCalibration ? { flow_calibration: flowCalibration } : {}),
    };
  }

  export async function fetchSettingsBackupMqttStatus(signal) {
    return fetchWithTimeout("/mqtt/status", { cache: "no-store", signal }, 8000, t("installationBackup.mqttReadTimeout"),
      (response) => {
        if (response.status === 404) return null;
        if (!response.ok) throw new Error(`MQTT-status HTTP ${response.status}`);
        return response.json();
      });
  }

  function getSettingsBackupFilename(snapshot, section) {
    const stamp = String(snapshot.exported_at || new Date().toISOString())
      .replace(/[:.]/g, "-")
      .replace(/T/, "_");
    const installation = String(snapshot.source?.installation || "OpenQuatt").replace(/\s+/g, "-").toLowerCase();
    const scope = section === "all" ? "" : `${section === "measurements" ? "measurement-archive" : section}-`;
    return `${installation}-${scope}backup-${stamp}.json`;
  }

  export function getSettingsBackupFieldLabel(key) {
    const entity = ENTITY_DEFS[key];
    if (entity?.name) {
      return entity.name;
    }
    return key
      .replaceAll(/([a-z])([A-Z])/g, "$1 $2")
      .replaceAll(/_/g, " ")
      .trim();
  }

  export function formatSettingsBackupFieldValue(key, value) {
    if (value === undefined || value === null || value === "") {
      return "—";
    }

    const entity = ENTITY_DEFS[key];
    if (!entity) {
      return String(value).trim() || "—";
    }

    if (entity.domain === "number") {
      return formatValue(key, value);
    }
    if (entity.domain === "time") {
      return normalizeTimeValue(value)?.slice(0, 5) || "—";
    }
    if (entity.domain === "datetime") {
      return normalizeDateTimeValue(value) || "—";
    }
    if (entity.domain === "switch" || entity.domain === "binary_sensor") {
      return value ? t("common.on") : t("common.off");
    }

    const text = String(value).trim();
    return text || "—";
  }

  export function getSettingsBackupFieldStatusLabel(status) {
    switch (status) {
      case "same":
        return t("storageHistory.statusSame");
      case "different":
        return t("storageHistory.statusDifferent");
      case "missing":
        return t("storageHistory.statusMissingBackup");
      case "current-missing":
        return t("storageHistory.statusMissingCurrent");
      case "optional-missing":
      case "optional-unavailable":
        return t("storageHistory.statusMissing");
      default:
        return t("common.unknown");
    }
  }

  export function getSettingsBackupSelectionSummary(snapshot) {
    const settings = snapshot?.settings && typeof snapshot.settings === "object" ? snapshot.settings : {};
    const source = snapshot?.source && typeof snapshot.source === "object" ? snapshot.source : {};
    const backupKeySet = SETTINGS_BACKUP_KEY_SET;
    let requiredPresent = 0;
    let requiredMissing = 0;
    let optionalPresent = 0;
    let optionalMissing = 0;
    let unknown = 0;
    let requiredTotal = 0;
    let differenceCount = 0;
    let currentPresent = 0;
    const sectionSummaries = SETTINGS_BACKUP_SECTIONS.map((section) => {
      const values = settings[section.id] && typeof settings[section.id] === "object" ? settings[section.id] : {};
      let sectionRequiredPresent = 0;
      let sectionRequiredMissing = 0;
      let sectionOptionalPresent = 0;
      let sectionOptionalMissing = 0;
      let sectionOptionalTotal = 0;
      let sectionDifferenceCount = 0;
      let sectionCurrentPresent = 0;
      const rows = section.keys.map((key) => {
        const entity = ENTITY_DEFS[key];
        const optional = Boolean(entity?.optional);
        const hasBackupValue = Object.prototype.hasOwnProperty.call(values, key);
        const backupValue = hasBackupValue ? values[key] : undefined;
        const currentValue = getSettingsBackupValue(key);
        const currentExists = hasEntity(key);
        const backupDisplay = hasBackupValue
          ? formatSettingsBackupFieldValue(key, backupValue)
          : (optional ? t("storageHistory.statusMissingCurrent") : t("storageHistory.statusMissingBackup"));
        const currentDisplay = currentExists
          ? formatSettingsBackupFieldValue(key, currentValue)
          : (optional ? t("storageHistory.unavailableCurrent") : t("storageHistory.missingCurrent"));
        let status = "same";
        if (!hasBackupValue && optional) {
          status = "optional-missing";
        } else if (!hasBackupValue) {
          status = "missing";
        } else if (!currentExists) {
          status = optional ? "optional-unavailable" : "current-missing";
        } else if (JSON.stringify(currentValue) !== JSON.stringify(backupValue)) {
          status = "different";
        }
        if (currentExists) {
          sectionCurrentPresent += 1;
          currentPresent += 1;
        }
        if (status !== "same") {
          sectionDifferenceCount += 1;
          differenceCount += 1;
        }

        if (optional) {
          sectionOptionalTotal += 1;
          if (hasBackupValue) {
            sectionOptionalPresent += 1;
            optionalPresent += 1;
          } else {
            sectionOptionalMissing += 1;
            optionalMissing += 1;
          }
        } else if (hasBackupValue) {
          sectionRequiredPresent += 1;
          requiredPresent += 1;
        } else {
          sectionRequiredMissing += 1;
          requiredMissing += 1;
        }

        return {
          key,
          label: getSettingsBackupFieldLabel(key),
          optional,
          hasBackupValue,
          backupDisplay,
          currentDisplay,
          status,
          statusLabel: getSettingsBackupFieldStatusLabel(status),
        };
      });
      requiredTotal += section.keys.filter((key) => !ENTITY_DEFS[key]?.optional).length;
      return {
        id: section.id,
        label: backupSectionLabel(section),
        present: sectionRequiredPresent,
        currentPresent: sectionCurrentPresent,
        requiredTotal: section.keys.filter((key) => !ENTITY_DEFS[key]?.optional).length,
        optionalTotal: sectionOptionalTotal,
        optionalPresent: sectionOptionalPresent,
        optionalMissing: sectionOptionalMissing,
        requiredMissing: sectionRequiredMissing,
        total: section.keys.length,
        differenceCount: sectionDifferenceCount,
        rows,
      };
    });

    Object.entries(settings).forEach(([sectionId, values]) => {
      if (!SETTINGS_BACKUP_SECTIONS.some((section) => section.id === sectionId)) {
        unknown += 1;
        return;
      }
      if (!values || typeof values !== "object") {
        return;
      }
      Object.keys(values).forEach((key) => {
        if (!backupKeySet.has(key)) {
          unknown += 1;
        }
      });
    });

    return {
      source,
      sectionSummaries,
      requiredPresent,
      requiredMissing,
      requiredAvailable: requiredTotal,
      optionalPresent,
      optionalMissing,
      unknown,
      differenceCount,
      currentPresent,
      requiredTotal,
      total: SETTINGS_BACKUP_KEYS.length,
    };
  }

  export function parseSettingsBackupPayload(rawText, fileName = "") {
    const document = JSON.parse(rawText);
    const installation = readInstallationBackup(document);
    const parsed = installation?.settings ?? document;
    if (!parsed || typeof parsed !== "object") {
      throw new Error(t("storageHistory.backupNotObject"));
    }

    const schemaVersion = Number(parsed.schema_version ?? parsed.schemaVersion ?? 0);
    if (!Number.isInteger(schemaVersion) || schemaVersion < SETTINGS_BACKUP_MIN_SCHEMA_VERSION || schemaVersion > SETTINGS_BACKUP_SCHEMA_VERSION) {
      throw new Error(t("storageHistory.unknownBackupVersion"));
    }

    const settings = migrateLegacySettingsBackupSettings(parsed.settings && typeof parsed.settings === "object" ? parsed.settings : {});
    const mqtt = schemaVersion >= 2 ? normalizeSettingsBackupMqttConfig(parsed.mqtt) : null;
    const oduBottomPlate = schemaVersion >= 3 ? normalizeSettingsBackupOduProfiles(parsed.odu_bottom_plate) : {};
    let tariffs = null;
    if (Object.hasOwn(parsed, "tariffs")) {
      try {
        tariffs = parseTariffBackup(parsed.tariffs);
      } catch {
        throw Error(t("storageHistory.tariffBackupInvalid"));
      }
    }
    const hasFlowCalibration = schemaVersion >= 3 && Object.hasOwn(parsed, "flow_calibration");
    const snapshot = {
      schema_version: schemaVersion,
      exported_at: String(parsed.exported_at || ""),
      source: parsed.source && typeof parsed.source === "object" ? parsed.source : {},
      settings,
      mqtt,
      odu_bottom_plate: oduBottomPlate,
      tariffs,
      ...(hasFlowCalibration ? { flow_calibration: parsed.flow_calibration } : {}),
      file_name: fileName || "",
      settingsIncluded: !installation || Boolean(mqtt || tariffs) || Object.keys(oduBottomPlate).length > 0 || hasFlowCalibration
        || Object.values(settings).some((section) => section && typeof section === "object" && Object.keys(section).length > 0),
    };
    if (installation) {
      const energy = installation.energy;
      const hasEnergy = energy && (energy.days.length || energy.hourly.length);
      const { dailyRows, hourlyRows, source } = hasEnergy ? collectEnergyHistoryImportRows(energy) : {};
      snapshot.history = {
        energy: hasEnergy ? normalizeEnergyHistoryImportRows(dailyRows, hourlyRows, source) : null,
        learning: installation.learning?.records.length ?? null,
        learningJournal: installation.learning?.journal ?? null,
        measurements: installation.measurements?.schema === 2 ? nativeArchiveCount(installation.measurements)
          : installation.measurements?.measurement_count ?? null,
        measurementArchive: installation.measurements?.schema === 2 ? installation.measurements : null,
        archiveOmitted: installation.measurement_archive_omitted === "archive_unlinked",
      };
    }
    snapshot.summary = getSettingsBackupSelectionSummary(snapshot);
    return snapshot;
  }

  export function getSettingsBackupRestoreSections(draft) {
    const history = draft.history;
    return {
      settings: draft.settingsIncluded !== false,
      energy: Boolean(history?.energy?.records?.length || history?.energy?.hourRecords?.length),
      learning: Boolean(history?.learningJournal),
      measurements: Boolean(history?.measurementArchive && history.measurements),
    };
  }

  export function getSettingsBackupRestoreSelection(draft) {
    const available = getSettingsBackupRestoreSections(draft);
    const selection = state.settingsBackupSelection;
    return Object.fromEntries(Object.entries(available).map(([key, enabled]) => [key, enabled && selection?.[key] !== false]));
  }

  export function setSettingsBackupRestoreSection(section, selected) {
    const draft = state.settingsBackupDraft;
    if (!draft || state.systemModal !== "settings-backup-restore" || state.settingsBackupBusy) return;
    const available = getSettingsBackupRestoreSections(draft);
    if (!Object.hasOwn(available, section) || !available[section]) return;
    state.settingsBackupSelection = { ...getSettingsBackupRestoreSelection(draft), [section]: selected };
    if (section === "settings" && !selected) state.settingsBackupMqttPassword = "";
    state.settingsBackupError = "";
    render();
  }

  async function exportSettingsBackup(section = "settings") {
    if (state.settingsBackupBusy) return;
    const request = createCancellationController();
    installationBackupRequest = request;
    state.settingsBackupBusy = true;
    state.settingsBackupExportSection = section;
    state.controlError = "";
    state.controlNotice = "";
    render();

    try {
      let snapshot;
      if (section === "all" || section === "settings") {
        const { signal } = request;
        await refreshEntities(SETTINGS_BACKUP_KEYS, "all", { requireComplete: section === "all", signal });
        if (signal.aborted) throw signal.reason;
        const [mqttStatus, oduBottomPlate, flowCalibration] = await Promise.all([
          fetchSettingsBackupMqttStatus(signal),
          getOduSettingsBackupProfiles(signal),
          exportFlowCalibrationBackup(signal),
        ]);
        if (signal.aborted) throw signal.reason;
        snapshot = buildSettingsBackupSnapshot(buildSettingsBackupMqttConfig(mqttStatus), oduBottomPlate, flowCalibration);
        if (!isDevPreviewEnvironmentForFetches()) {
          try {
            const tariffs = await collectTariffBackup(signal);
            if (tariffs) snapshot.tariffs = tariffs;
          } catch (error) {
            if (signal.aborted) throw error;
            throw Error(t("storageHistory.tariffBackupUnavailable"));
          }
        }
      } else {
        snapshot = { schema_version: SETTINGS_BACKUP_SCHEMA_VERSION, exported_at: new Date().toISOString(),
          source: getSettingsBackupSourceMeta(), settings: {} };
      }
      const name = getSettingsBackupFilename(snapshot, section);
      if (section === "settings") {
        downloadJsonFile(name, snapshot);
        state.controlNotice = t("storageHistory.backupDownloaded");
        return;
      }
      const { file, archiveOmitted } = await collectInstallationBackup(snapshot, request.signal, (done, total, section) => {
        state.installationBackupProgress = { done, total, section };
        render();
      }, section);
      downloadBlobFile(file, name);
      state.controlNotice = t("installationBackup.downloaded")
        + (archiveOmitted ? ` ${t("installationBackup.archiveOmitted")}` : "");
    } catch (error) {
      if (request.signal.aborted) {
        state.controlNotice = t("installationBackup.cancelled");
      } else {
        state.controlError = t("storageHistory.backupExportFailed", { error: error.message });
      }
    } finally {
      installationBackupRequest = null;
      state.settingsBackupExportSection = null;
      state.installationBackupProgress = null;
      state.settingsBackupBusy = false;
      render();
    }
  }

  async function captureArchiveRestoreIntent() {
    try {
      return { epoch: await readArchiveRestoreEpoch() };
    } catch (error) {
      return { error };
    }
  }

  async function handleSettingsBackupFileSelection(file) {
    const ownsDialog = () => state.systemModal === "settings-backup-import";
    if (!file || state.settingsBackupBusy || !ownsDialog()) {
      return;
    }

    state.settingsBackupBusy = true;
    state.settingsBackupDraft = null;
    state.settingsBackupSelection = null;
    state.settingsBackupMqttPassword = "";
    state.settingsBackupRestoreResult = null;
    state.settingsBackupError = "";
    state.controlError = "";
    state.controlNotice = "";
    render();

    try {
      const rawText = await file.text();
      if (!ownsDialog()) return;
      await refreshEntities(SETTINGS_BACKUP_KEYS, "all");
      if (!ownsDialog()) return;
      const snapshot = parseSettingsBackupPayload(rawText, file.name || "");
      if (getSettingsBackupRestoreSections(snapshot).measurements && !isDevPreviewEnvironmentForFetches()) {
        snapshot.archiveIntent = await captureArchiveRestoreIntent();
        if (!ownsDialog()) return;
      }
      state.settingsBackupDraft = snapshot;
      state.systemModal = "settings-backup-restore";
    } catch (error) {
      if (ownsDialog()) {
        state.settingsBackupDraft = null;
        state.settingsBackupError = t("storageHistory.backupReadFailed", { error: error.message });
      }
    } finally {
      state.settingsBackupBusy = false;
      render();
    }
  }

  export function createSettingsBackupRestoreItem(key, section, reason, detail = "", severity = "warning") {
    const mqttLabels = {
      "mqtt.config": t("storageHistory.mqttConfig"),
      flow_calibration: t("storageHistory.flowCurve"),
      "odu_bottom_plate.hp1": t("storageHistory.oduBottomPlateHp1"),
      "odu_bottom_plate.hp2": t("storageHistory.oduBottomPlateHp2"),
    };
    return {
      key,
      section,
      label: mqttLabels[key] || (key.startsWith("mqtt.") ? key.replace(/^mqtt\./, "MQTT ").replaceAll("_", " ") : getSettingsBackupFieldLabel(key)),
      reason,
      detail,
      severity,
    };
  }

  export function getSettingsBackupUnknownItems(draft) {
    return collectUnknownSettingsBackupItems(draft?.settings, SETTINGS_BACKUP_SECTIONS).map(({ section, key }) => ({
      key,
      section,
      label: getSettingsBackupFieldLabel(key),
      reason: t("storageHistory.unknownField"),
      detail: t("storageHistory.unknownFieldDetail"),
      severity: "warning",
    }));
  }

  export async function postSettingsBackupMqtt(path, csrfToken, values) {
    const params = new URLSearchParams();
    params.set("csrf_token", csrfToken);
    Object.entries(values).forEach(([key, value]) => params.set(key, String(value)));
    const unconfirmed = t("installationBackup.writeUnconfirmed");
    await fetchWithTimeout(path, {
      method: "POST",
      headers: { "Content-Type": "application/x-www-form-urlencoded;charset=UTF-8" },
      body: params.toString(),
    }, 8000, unconfirmed, async (response) => {
      const payload = await response.json().catch(() => null);
      if (!response.ok) throw new Error(payload?.error || `HTTP ${response.status}`);
      if (payload?.ok !== true || payload.pending === true) throw new Error(payload?.error || unconfirmed);
    });
  }

  export async function prepareSettingsBackupMqttRestore(mqtt, password) {
    if (!mqtt) {
      return null;
    }
    if (settingsBackupMqttNeedsPassword(mqtt) && !password) {
      throw new Error(t("storageHistory.mqttPasswordMissing"));
    }
    const status = await fetchSettingsBackupMqttStatus();
    const csrfToken = String(status?.csrf_token || "");
    if (!status || !csrfToken) {
      throw new Error(t("storageHistory.mqttUnavailable"));
    }
    await postSettingsBackupMqtt("/mqtt/save", csrfToken, {
      enabled: false,
      broker: mqtt.broker,
      port: mqtt.port,
      username: mqtt.username,
      password: password || "",
      clear_password: mqtt.password_was_set ? false : true,
    });
    return { csrfToken, mqtt };
  }

  export async function finishSettingsBackupMqttRestore(context, applied) {
    if (!context) {
      return;
    }
    const { csrfToken, mqtt } = context;
    for (const key of SETTINGS_BACKUP_MQTT_INPUT_KEYS) {
      await postSettingsBackupMqtt("/mqtt/input/save", csrfToken, {
        input: key,
        enabled: mqtt.input_enabled[key],
      });
      applied.push(`mqtt.input_enabled.${key}`);
    }
    for (const key of SETTINGS_BACKUP_MQTT_RETAINED_KEYS) {
      await postSettingsBackupMqtt("/mqtt/input/retained/save", csrfToken, {
        input: key,
        accept_retained: mqtt.input_accept_retained[key],
      });
      applied.push(`mqtt.input_accept_retained.${key}`);
    }
    if (mqtt.enabled) {
      await postSettingsBackupMqtt("/mqtt/save", csrfToken, {
        enabled: true,
        broker: mqtt.broker,
        port: mqtt.port,
        username: mqtt.username,
        password: "",
        clear_password: false,
      });
    }
    applied.push("mqtt.config");
  }

  export function shouldDisableUsageTelemetryForSetupRestore(shouldCompleteSetup, setupWasComplete) {
    return shouldCompleteSetup && !setupWasComplete;
  }

  export function isUsageTelemetrySetupCompletionSafe(shouldCompleteSetup, setupWasComplete, telemetryAvailable) {
    return !shouldDisableUsageTelemetryForSetupRestore(shouldCompleteSetup, setupWasComplete) || telemetryAvailable;
  }

  async function setVerifiedBackupValue(key, value, normalize) {
    const written = await setEntityBackupValue(key, value);
    const verify = ENTITY_DEFS[key].domain === "switch" ? verifyEntityBackupSwitchState : verifyEntityBackupValue;
    for (const delay of [0, 100, 300]) {
      if (delay) await new Promise((resolve) => setTimeout(resolve, delay));
      if (await verify(key, written, normalize)) return written;
    }
    throw new Error(t("storageHistory.notConfirmed"));
  }

  async function guardCoolingSchedule() {
    try {
      await setVerifiedBackupValue(COOLING_SCHEDULE_SOURCE_KEY, "Disabled");
      return true;
    } catch (_error) {
      return false;
    }
  }

  async function restoreFrequencyExclusions(section, values, applied, skipped) {
    const handled = new Set();
    for (const hp of ["hp1", "hp2"]) {
      const scope = `${hp}ExcludeScope`;
      const limitKeys = [`${hp}ExcludeMinHz`, `${hp}ExcludeMaxHz`];
      const bounds = limitKeys.filter((key) => Object.hasOwn(values, key));
      const hasScope = Object.hasOwn(values, scope);
      const keys = hasScope ? [...bounds, scope] : bounds;
      if (!keys.length || !hasEntity(scope)) continue;
      keys.forEach((key) => handled.add(key));
      const previous = getSettingsBackupValue(scope);
      const target = hasScope ? String(values[scope] ?? "").trim() : previous;
      let scopeRestoreDetail = "";

      try {
        const expected = limitKeys.map((key) => Object.hasOwn(values, key)
          ? normalizeNumber(key, values[key]) : getSettingsBackupValue(key));
        const [min, max] = expected;
        if (target !== "Off" && (!Number.isFinite(min) || !Number.isFinite(max) || (max > 0 && min > max))) {
          throw new Error(t("settingsControls.invalidRange"));
        }
        if (bounds.length) {
          if (!hasScope && !await verifyEntityBackupValue(scope, previous)) {
            throw new Error(t("storageHistory.notConfirmed"));
          }
          if (hasScope || previous !== "Off") scopeRestoreDetail = t("storageHistory.frequencyScopeUnconfirmed");
          await setVerifiedBackupValue(scope, "Off");
          if (scopeRestoreDetail) scopeRestoreDetail = t("storageHistory.frequencyScopeOffAfterRestore");
          if (hasScope && target === "Off") applied.push(scope);
          for (const key of bounds) {
            await setVerifiedBackupValue(key, values[key]);
            applied.push(key);
          }
        }
        if (target !== "Off") {
          for (const [index, key] of limitKeys.entries()) {
            if (!await verifyEntityBackupValue(key, expected[index])) {
              throw new Error(t("storageHistory.notConfirmed"));
            }
          }
        }
        if (!bounds.length || target !== "Off") {
          scopeRestoreDetail = t("storageHistory.frequencyScopeUnconfirmed");
          await setVerifiedBackupValue(scope, target);
          if (hasScope) applied.push(scope);
        }
      } catch (error) {
        if (!hasScope && scopeRestoreDetail) {
          handled.add(scope);
          keys.push(scope);
        }
        const detail = String(error?.message || error);
        for (const key of keys.filter((key) => !applied.includes(key))) {
          const fieldDetail = key === scope && scopeRestoreDetail ? `${detail} ${scopeRestoreDetail}` : detail;
          skipped.push(createSettingsBackupRestoreItem(key, backupSectionLabel(section),
            t("storageHistory.writeFailed"), fieldDetail, "error"));
        }
      }
    }
    return handled;
  }

  function updateInstallationRestoreProgress(section, done = 0, total = 0) {
    state.installationBackupRestoreProgress = { section, done, total };
    render();
  }

  async function restoreInstallationHistory(history, selection, skipped, archiveIntent) {
    const results = [];
    if (!history) return { results, energyComplete: false };
    const energy = selection.energy ? await restoreInstallationEnergy(history.energy, skipped) : null;
    if (energy) results.push({ label: t("settingsStorage.pageEnergyTitle"), ...energy });
    const native = [
      { key: "learning", label: t("installationBackup.learning"),
        restore: (token) => restoreNativeLearning(history.learningJournal, token) },
      { key: "measurements", label: t("installationBackup.measurements"),
        restore: (token) => restoreNativeArchive(history.measurementArchive, token, (done, total) =>
          updateInstallationRestoreProgress("measurements", done, total), archiveIntent?.epoch) },
    ];
    for (const section of native) {
      const { key, label, restore } = section;
      if (!selection[key]) continue;
      const failure = (reason, detail = "") => skipped.push({ key, section: label, label, reason, detail });
      // The archive counts records it cannot fit as skipped.
      const describe = ({ written, existing, skipped }) => t(
        key === "measurements" && skipped > 0
          ? "installationBackup.archiveCapacityResult"
          : "installationBackup.historyResult",
        { written: formatNumber(written), existing: formatNumber(existing), skipped: formatNumber(skipped) },
      );
      if (isDevPreviewEnvironmentForFetches()) {
        failure(t("installationBackup.preview"));
        continue;
      }
      try {
        updateInstallationRestoreProgress(key);
        if (key === "measurements" && archiveIntent?.error) throw archiveIntent.error;
        const result = await restore(await readNativeBackupToken());
        const detail = describe(result)
          + (result.thermal ? ` ${t("installationBackup.modelRestored")}` : "");
        const complete = result.skipped === 0;
        results.push({ label, detail, complete,
          partial: !complete && Boolean(result.written || result.existing || result.thermal) });
      } catch (error) {
        const confirmed = error.cause;
        if (key === "measurements" && (confirmed?.written || confirmed?.existing || confirmed?.skipped)) {
          results.push({ label, detail: describe(confirmed), complete: false,
            partial: Boolean(confirmed.written || confirmed.existing) });
        }
        failure(t("installationBackup.historyFailed"),
          t("installationBackup.energyRetry", { error: error.message }));
      }
    }
    return { results, energyComplete: energy?.complete === true };
  }

  async function restoreInstallationEnergy(energy, skipped) {
    if (!energy) return "";

    const name = t("settingsStorage.pageEnergyTitle");
    const failure = (detail) => {
      skipped.push({ key: "energy", section: name, label: name, reason: t("installationBackup.energyFailed"), detail });
      return "";
    };
    if (state.energyHistoryImportBusy) return failure(t("installationBackup.energyBusy"));
    if (isDevPreviewEnvironmentForFetches()) return failure(t("installationBackup.preview"));
    state.energyHistoryImportBusy = true;
    let confirmed;
    const summarize = (totals, complete) => ({
      detail: summarizeEnergyHistoryImportResult(totals),
      complete,
      partial: !complete && Boolean(totals.written || totals.hourWritten || totals.duplicates),
    });
    try {
      const lines = [
        ...energy.records.map(formatEnergyHistoryImportRecordLine),
        ...formatEnergyHistoryImportHourDayLines(energy.hourRecords),
      ];
      updateInstallationRestoreProgress("energy", 0, lines.length);
      const totals = await writeEnergyHistoryImport(lines, (done, total, acknowledged) => {
        confirmed = acknowledged;
        state.energyHistoryLastFetchAt = 0;
        updateInstallationRestoreProgress("energy", done, total);
      }, true);
      totals.invalid += energy.invalid || 0;
      return summarize(totals, !totals.skipped && !totals.invalid && !totals.unsupported);
    } catch (error) {
      failure(t("installationBackup.energyRetry", { error: error.message }));
      return confirmed ? summarize(confirmed, false) : null;
    } finally {
      state.energyHistoryImportBusy = false;
    }
  }

  export async function restoreSettingsBackup() {
    const draft = state.settingsBackupDraft;
    if (!draft || state.settingsBackupBusy || state.busyAction || state.energyHistoryImportBusy
      || state.houseLearningReset === "pending") {
      return;
    }
    const ownsDialog = () => state.systemModal === "settings-backup-restore" && state.settingsBackupDraft === draft;
    const selection = getSettingsBackupRestoreSelection(draft);
    if (!Object.values(selection).some(Boolean)) return;
    if (selection.settings && state.savingFrequencyRange) {
      state.settingsBackupError = t("actions.frequencyRangeBusy");
      render();
      return;
    }

    const mqttPassword = String(state.settingsBackupMqttPassword || "");
    if (selection.settings && settingsBackupMqttNeedsPassword(draft.mqtt) && !mqttPassword) {
      state.settingsBackupError = t("storageHistory.enterMqttPassword");
      render();
      return;
    }

    state.settingsBackupBusy = true;
    state.settingsBackupRestoreRunning = true;
    state.settingsBackupError = "";
    state.controlError = "";
    state.controlNotice = "";
    render();

    const applied = [];
    const skipped = [];
    const unknown = selection.settings ? getSettingsBackupUnknownItems(draft) : [];

    async function applySettings() {
      const deferredMqttSources = [];
      let verifiedCoolingTimes = 0;
      let deferredCoolingSource = null;
      let coolingGuarded = null;
      let shouldCompleteSetup = false;
      let setupWasComplete = false;
      let setupCompletionSafe = true;
      let mqttContext = null;
      let mqttRestoreReady = false;
      let mqttRestoreFailureDetail = draft.mqtt ? "" : t("storageHistory.backupNoMqtt");

      await refreshEntities([...SETTINGS_BACKUP_KEYS, "usageTelemetryEnabled"], "all");
      setupWasComplete = isEntityActive("setupComplete");

      const legacyHeatingPermission = draft.settings?.sensor_sources?.heatingEnableSource === "CIC";
      if (legacyHeatingPermission) {
        try {
          await setVerifiedBackupValue("heatingEnableSource", "OT thermostat");
          applied.push("heatingEnableSource");
        } catch (error) {
          throw new Error(t("storageHistory.legacyHeatingSourceRestoreFailed", { error: error.message }));
        }
      }

      const legacyCicFlow = draft.settings?.sensor_sources?.flowSource === "CIC";
      const restoredGeneration = draft.settings?.installation?.hpGeneration;
      let migratedLocalFlow = false;
      if (legacyCicFlow) {
        const previousSettings = [];
        try {
          const previousGeneration = getSettingsBackupValue("hpGeneration");
          const generation = restoredGeneration ?? previousGeneration;
          const generations = ["V1", "V1.5", "V2"];
          const previousFlow = getSettingsBackupValue("qFlowSource");
          if (!generations.includes(generation) || !generations.includes(previousGeneration) ||
              (generation === "V1" && !["Auto", "Local", "Outdoor unit"].includes(previousFlow))) {
            throw new Error(t("storageHistory.notConfirmed"));
          }
          if (!await verifyEntityBackupValue("hpGeneration", previousGeneration) ||
              (generation === "V1" && !await verifyEntityBackupValue("qFlowSource", previousFlow))) {
            throw new Error(t("storageHistory.notConfirmed"));
          }
          if (restoredGeneration !== undefined) {
            if (previousGeneration !== generation) previousSettings.push(["hpGeneration", previousGeneration]);
            await setVerifiedBackupValue("hpGeneration", generation);
            applied.push("hpGeneration");
          }
          if (generation === "V1") {
            if (previousFlow !== "Local") previousSettings.push(["qFlowSource", previousFlow]);
            await setVerifiedBackupValue("qFlowSource", "Local");
            migratedLocalFlow = true;
            applied.push("qFlowSource");
          }
        } catch (error) {
          const details = [error.message];
          for (const [key, previous] of previousSettings.reverse()) {
            try {
              if (!await verifyEntityBackupValue(key, previous)) await setVerifiedBackupValue(key, previous);
            } catch (rollbackError) {
              details.push(t("storageHistory.legacyFlowRollbackFailed", {
                name: ENTITY_DEFS[key].name,
                error: rollbackError.message,
              }));
            }
          }
          throw new Error(t("storageHistory.legacyFlowRestoreFailed", { error: details.join(" ") }));
        }
      }

      const coolingSourceValue = draft.settings?.sensor_sources?.[COOLING_SCHEDULE_SOURCE_KEY];
      const coolingScheduleRequested = String(coolingSourceValue || "").trim() === "Schedule";
      const coolingTimesRequested = COOLING_SCHEDULE_TIME_KEYS.some(
        (key) => draft.settings?.cooling?.[key] !== undefined,
      );
      if (coolingTimesRequested || coolingScheduleRequested) {
        coolingGuarded = false;
      } else if (coolingSourceValue !== undefined) {
        try {
          coolingGuarded = await verifyEntityBackupValue(
            COOLING_SCHEDULE_SOURCE_KEY,
            "Schedule",
          ) ? false : null;
        } catch (_error) {
          coolingGuarded = false;
        }
      }
      if (coolingGuarded === false) {
        coolingGuarded = await guardCoolingSchedule();
      }

      if (draft.mqtt) {
        try {
          mqttContext = await prepareSettingsBackupMqttRestore(draft.mqtt, mqttPassword);
        } catch (error) {
          mqttRestoreFailureDetail = String(error?.message || error);
          skipped.push(createSettingsBackupRestoreItem(
            "mqtt.config",
            "mqtt",
            t("storageHistory.mqttNotPrepared"),
            mqttRestoreFailureDetail,
            "error",
          ));
        }
      }

      for (const section of SETTINGS_BACKUP_SECTIONS) {
        const sectionValues = draft.settings?.[section.id] && typeof draft.settings[section.id] === "object"
          ? draft.settings[section.id]
          : {};

        const restored = section.id === "compressor" && await restoreFrequencyExclusions(section, sectionValues, applied, skipped);
        for (const key of section.keys) {
          if (restored && restored.has(key)) continue;
          if (legacyCicFlow && key === "hpGeneration" && restoredGeneration !== undefined) continue;
          if (migratedLocalFlow && key === "qFlowSource") continue;
          if (!Object.prototype.hasOwnProperty.call(sectionValues, key)) {
            skipped.push(createSettingsBackupRestoreItem(
              key,
              backupSectionLabel(section),
              t("storageHistory.statusMissingBackup"),
              t("storageHistory.notApplied"),
            ));
            continue;
          }

          if (key === "heatingEnableSource" && legacyHeatingPermission) continue;
          let value = sectionValues[key];
          if (value === "CIC") {
            if (key === "waterSupplySource") value = "Local";
            else if (key === "flowSource") value = "Outdoor unit";
            else if (key === "roomTempSource" || key === "roomSetpointSource") value = "OT thermostat";
            else if (key === COOLING_SCHEDULE_SOURCE_KEY) value = "Disabled";
          } else if (key === COOLING_SCHEDULE_SOURCE_KEY && value === "CIC or HA input") {
            value = "HA input";
          }
          // The settings backup contains no BLE device identities. A restored
          // selector would read the target controller's local assignment.
          if (isLocalBleSourceSelection(key, value)) {
            skipped.push(createSettingsBackupRestoreItem(
              key,
              backupSectionLabel(section),
              t("storageHistory.sourceNotApplied"),
              t("storageHistory.bleSourceNotRestored"),
            ));
            continue;
          }
          if (key === "setupComplete") {
            shouldCompleteSetup = value === true;
            continue;
          }

          if (key === "openquattEnabled") {
            continue;
          }

          if (key === COOLING_SCHEDULE_SOURCE_KEY && coolingGuarded !== null) {
            const target = { key, value, section };
            if (isSettingsBackupMqttSourceSelection(key, value)) {
              deferredMqttSources.push(target);
            } else {
              deferredCoolingSource = target;
            }
            continue;
          }

          const coolingScheduleTime = COOLING_SCHEDULE_TIME_KEYS.includes(key);
          if (coolingScheduleTime && coolingGuarded !== null) {
            coolingGuarded = await guardCoolingSchedule();
            if (!coolingGuarded) {
              skipped.push(createSettingsBackupRestoreItem(
                key,
                backupSectionLabel(section),
                t("storageHistory.coolingGuardError"),
                "",
                "error",
              ));
              continue;
            }
          }

          if (isSettingsBackupMqttSourceSelection(key, value)) {
            deferredMqttSources.push({ key, value, section });
            continue;
          }

          const entity = ENTITY_DEFS[key];
          if (!entity || !hasEntity(key)) {
            skipped.push(createSettingsBackupRestoreItem(
              key,
              backupSectionLabel(section),
              t("common.unavailable"),
              t("storageHistory.settingUnavailable"),
            ));
            continue;
          }

          try {
            if (coolingScheduleTime) {
              await setVerifiedBackupValue(key, value, normalizeTimeValue);
              verifiedCoolingTimes += 1;
            } else if (key === "phDefrostRecoveryEnabled") {
              await setVerifiedBackupValue(key, value);
            } else {
              await setEntityBackupValue(key, value);
            }
            applied.push(key);
          } catch (error) {
            skipped.push(createSettingsBackupRestoreItem(
              key,
              backupSectionLabel(section),
              t("storageHistory.writeFailed"),
              String(error?.message || error),
              "error",
            ));
          }
        }
      }

      if (deferredCoolingSource) {
        const { key, value, section } = deferredCoolingSource;
        let detail = "";
        try {
          if (!coolingGuarded || (coolingScheduleRequested &&
              verifiedCoolingTimes < COOLING_SCHEDULE_TIME_KEYS.length) || !await guardCoolingSchedule()) {
            throw new Error(t("storageHistory.coolingGuardError"));
          }
          await setVerifiedBackupValue(key, value);
          applied.push(key);
        } catch (error) {
          detail = await guardCoolingSchedule()
            ? String(error?.message || error)
            : t("storageHistory.coolingGuardError");
          skipped.push(createSettingsBackupRestoreItem(
            key,
            backupSectionLabel(section),
            t("storageHistory.sourceNotApplied"),
            detail,
            "error",
          ));
        }
      }

      if (mqttContext) {
        try {
          await finishSettingsBackupMqttRestore(mqttContext, applied);
          mqttRestoreReady = true;
        } catch (error) {
          mqttRestoreFailureDetail = String(error?.message || error);
          skipped.push(createSettingsBackupRestoreItem(
            "mqtt.config",
            "mqtt",
            t("storageHistory.mqttRestoreFailed"),
            t("storageHistory.mqttRemainsDisabled", { error: mqttRestoreFailureDetail }),
            "error",
          ));
        }
      }

      for (const { key, value, section } of deferredMqttSources) {
        const guardedCoolingSource = key === COOLING_SCHEDULE_SOURCE_KEY && coolingGuarded !== null;
        if (!mqttRestoreReady || (guardedCoolingSource && (!coolingGuarded || !await guardCoolingSchedule()))) {
          skipped.push(createSettingsBackupRestoreItem(
            key,
            backupSectionLabel(section),
            t("storageHistory.mqttSourceNotApplied"),
            mqttRestoreFailureDetail || t("storageHistory.mqttSafeRestoreFailed"),
            "error",
          ));
          continue;
        }

        const entity = ENTITY_DEFS[key];
        if (!entity || (!hasEntity(key) && !guardedCoolingSource)) {
          skipped.push(createSettingsBackupRestoreItem(
            key,
            backupSectionLabel(section),
            t("common.unavailable"),
            t("storageHistory.settingUnavailable"),
          ));
          continue;
        }

        try {
          if (guardedCoolingSource) {
            await setVerifiedBackupValue(key, value);
          } else {
            await setEntityBackupValue(key, value);
          }
          applied.push(key);
        } catch (error) {
          let detail = String(error?.message || error);
          if (guardedCoolingSource && !await guardCoolingSchedule()) {
            detail = t("storageHistory.coolingGuardError");
          }
          skipped.push(createSettingsBackupRestoreItem(
            key,
            backupSectionLabel(section),
            t("storageHistory.writeFailed"),
            detail,
            "error",
          ));
        }
      }

      try {
        const oduResults = await restoreOduSettingsBackupProfiles(draft.odu_bottom_plate || {});
        oduResults.forEach((result) => {
          const resultKey = `odu_bottom_plate.${result.key}`;
          if (result.applied) {
            applied.push(resultKey);
          } else {
            skipped.push(createSettingsBackupRestoreItem(
              resultKey,
              t("storageHistory.outdoorUnit"),
              t("storageHistory.notAppliedNoPeriod"),
              result.reason,
              "error",
            ));
          }
        });
      } catch (error) {
        skipped.push(createSettingsBackupRestoreItem(
          "odu_bottom_plate",
          t("storageHistory.outdoorUnit"),
          t("storageHistory.restoreFailed"),
          String(error?.message || error),
          "error",
        ));
      }

      if (Object.hasOwn(draft, "flow_calibration")) {
        try {
          await restoreFlowCalibrationBackup(draft.flow_calibration);
          applied.push("flow_calibration");
        } catch (error) {
          skipped.push(createSettingsBackupRestoreItem(
            "flow_calibration",
            t("backupSections.sensorSources"),
            t("storageHistory.restoreFailed"),
            String(error?.message || error),
            "error",
          ));
        }
      }

      const operationValues = draft.settings?.operation || {};
      if (Object.prototype.hasOwnProperty.call(operationValues, "openquattEnabled")) {
        if (!hasEntity("openquattEnabled")) {
          skipped.push(createSettingsBackupRestoreItem(
            "openquattEnabled",
            t("backupSections.operation"),
            t("common.unavailable"),
            t("storageHistory.controlBackupValueUnavailable"),
          ));
        } else {
          try {
            await setEntityBackupValue("openquattEnabled", operationValues.openquattEnabled);
            applied.push("openquattEnabled");
          } catch (error) {
            skipped.push(createSettingsBackupRestoreItem(
              "openquattEnabled",
              t("backupSections.operation"),
              t("storageHistory.writeFailed"),
              String(error?.message || error),
              "error",
            ));
          }
        }
      }

      const shouldDisableUsageTelemetry = shouldDisableUsageTelemetryForSetupRestore(shouldCompleteSetup, setupWasComplete);
      const usageTelemetryAvailable = hasEntity("usageTelemetryEnabled");
      if (!isUsageTelemetrySetupCompletionSafe(shouldCompleteSetup, setupWasComplete, usageTelemetryAvailable)) {
        setupCompletionSafe = false;
        skipped.push(createSettingsBackupRestoreItem(
          "usageTelemetryEnabled",
          t("backupSections.installation"),
          t("storageHistory.telemetryUnavailable"),
          t("storageHistory.setupUnsafeWithoutTelemetry"),
          "error",
        ));
      } else if (shouldDisableUsageTelemetry) {
        try {
          await setEntityBackupValue("usageTelemetryEnabled", false);
          const telemetryDisabled = await verifyEntityBackupSwitchState("usageTelemetryEnabled", false);
          if (!telemetryDisabled) {
            throw new Error(t("storageHistory.telemetryDisableUnconfirmed"));
          }
          applied.push("usageTelemetryEnabled");
        } catch (error) {
          setupCompletionSafe = false;
          skipped.push(createSettingsBackupRestoreItem(
            "usageTelemetryEnabled",
            t("backupSections.installation"),
            t("storageHistory.telemetryDisableFailed"),
            String(error?.message || error),
            "error",
          ));
        }
      }

      if (shouldCompleteSetup && ENTITY_DEFS.apply && setupCompletionSafe) {
        try {
          const response = await fetchWithTimeout(buildEntityPath("button", "Complete setup", "press"),
            { method: "POST" }, 8000, t("installationBackup.writeUnconfirmed"));
          if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
          }
          applied.push("setupComplete");
        } catch (error) {
          skipped.push(createSettingsBackupRestoreItem(
            "setupComplete",
            t("backupSections.installation"),
            t("storageHistory.setupConfirmFailed"),
            String(error?.message || error),
            "error",
          ));
        }
      } else if (shouldCompleteSetup && !setupCompletionSafe) {
        skipped.push(createSettingsBackupRestoreItem(
          "setupComplete",
          t("backupSections.installation"),
          t("storageHistory.setupDeliberatelyIncomplete"),
          t("storageHistory.telemetryNotSafelyDisabled"),
          "error",
        ));
      } else if (Object.prototype.hasOwnProperty.call(draft.settings?.installation || {}, "setupComplete")) {
        skipped.push(createSettingsBackupRestoreItem(
          "setupComplete",
          t("backupSections.installation"),
          t("storageHistory.deliberatelyNotApplied"),
          t("storageHistory.backupSetupIncomplete"),
        ));
      }

    }

    async function applyTariffBackup(kind, deferred = false) {
      if (!selection.settings || !draft.tariffs) return 0;
      const label = t(kind === "catalog" ? "storageHistory.tariffBackupCatalog" : "storageHistory.tariffBackupCorrections");
      if (deferred) {
        skipped.push({ key: "tariffs." + kind, section: label, label,
          reason: t("storageHistory.tariffBackupEnergyIncomplete"), severity: "error" });
        return 1;
      }
      try {
        if (isDevPreviewEnvironmentForFetches()) throw Error(t("installationBackup.preview"));
        await restoreTariffBackup(draft.tariffs, kind);
        applied.push("tariffs." + kind);
        return 0;
      } catch {
        skipped.push({ key: "tariffs." + kind, section: t("storageHistory.tariffBackupCatalog"), label,
          reason: t("storageHistory.tariffBackupUnconfirmed"), severity: "error" });
        return 1;
      } finally {
        updateTariffWorkspace(null);
        invalidateTariffCosts();
      }
    }

    try {
      const archiveIntent = selection.measurements && !isDevPreviewEnvironmentForFetches()
        ? draft.archiveIntent ?? await captureArchiveRestoreIntent()
        : null;
      if (selection.settings) {
        updateInstallationRestoreProgress("settings");
        await applySettings();
      }
      await applyTariffBackup("catalog");
      const settingsSkipped = skipped.length;
      const { results: historyResults, energyComplete } =
        await restoreInstallationHistory(draft.history, selection, skipped, archiveIntent);
      const correctionsSkipped = await applyTariffBackup("corrections", selection.energy && !energyComplete);
      try {
        updateInstallationRestoreProgress("refresh");
        await syncEntities();
      } catch (error) {
        // Restore is complete; a later poll refreshes the displayed values.
      }

      state.settingsBackupRestoreResult = {
        applied,
        skipped,
        unknown,
        settingsSelected: selection.settings,
        settingsSkipped: settingsSkipped + correctionsSkipped,
        mqttIncluded: selection.settings && Boolean(draft.mqtt),
        oduBottomPlateIncluded: selection.settings && Object.keys(draft.odu_bottom_plate || {}).length > 0,
        sourceSchemaVersion: draft.schema_version,
        historyResults,
      };
      if (ownsDialog()) state.systemModal = "settings-backup-success";
      const historyComplete = historyResults.filter((item) => item.complete).length;
      const historyPartial = historyResults.filter((item) => item.partial).length;
      const historySelected = [selection.energy, selection.learning, selection.measurements].filter(Boolean).length;
      const historyNotice = historySelected ? t("installationBackup.historyRestoreFinished", {
        complete: historyComplete, partial: historyPartial, notRestored: historySelected - historyComplete - historyPartial,
      }) : "";
      const settingsNotice = selection.settings ? t("storageHistory.backupRestored", {
        applied: applied.length,
        skipped: settingsSkipped + correctionsSkipped
          ? t("storageHistory.backupRestoredSkipped", { count: settingsSkipped + correctionsSkipped }) : "",
        unknown: unknown.length ? t("storageHistory.backupRestoredUnknown", { count: unknown.length }) : "",
      }) : "";
      state.controlNotice = [settingsNotice, historyNotice].filter(Boolean).join(" ");
      if (state.settingsBackupDraft === draft) clearSettingsBackupDraft();
    } catch (error) {
      const message = t("storageHistory.backupRestoreFailed", { error: error.message });
      if (ownsDialog()) state.settingsBackupError = message;
      else state.controlError = message;
      state.settingsBackupMqttPassword = "";
    } finally {
      state.installationBackupRestoreProgress = null;
      state.settingsBackupRestoreRunning = false;
      state.settingsBackupBusy = false;
      render();
    }
  }

  export function isDevPreviewEnvironmentForFetches() {
    return Boolean(
      (__OQ_PREVIEW__ && typeof window !== "undefined" && window.__OQ_DEV_CONTROLS__)
      || (__OQ_PREVIEW__ && typeof window !== "undefined" && window.__OQ_DEV_META)
    );
  }

  export async function refreshTrendHistoryData(options = {}) {
    if (!isTrendHistoryEnabled()) {
      const changed = Boolean(state.trendHistoryRaw || state.trendHistoryError);
      state.trendHistoryRaw = "";
      state.trendHistoryError = "";
      state.trendHistorySignature = "";
      state.trendHistoryNowMs = Number.NaN;
      state.trendHistoryLastFetchAt = 0;
      state.trendHistoryFetchPromise = null;
      return changed;
    }
    if (isDevPreviewEnvironmentForFetches()) {
      return false;
    }

    const force = options.force === true;
    const now = Date.now();
    const windowHours = normalizeTrendWindowHours(state.trendWindowHours || DEFAULT_TREND_WINDOW_HOURS);
    if (windowHours !== state.trendWindowHours) {
      setTrendWindowHours(windowHours);
    }
    if (!force && state.trendHistoryRequestHours === windowHours) {
      if (state.trendHistoryFetchPromise) return state.trendHistoryFetchPromise;
      if ((state.trendHistoryRaw || state.trendHistoryError) && state.trendHistoryLastFetchAt > 0 &&
          now - state.trendHistoryLastFetchAt < TREND_HISTORY_REFRESH_INTERVAL_MS) {
        return false;
      }
    }

    const conditional = state.appView === "diagnosis";
    const signaturePrefix = `${windowHours}|`;
    const previous = !force && conditional
      && state.trendHistorySignature.startsWith(signaturePrefix + "v1-")
      ? state.trendHistorySignature.slice(signaturePrefix.length)
      : "";
    let path = `/trends/history?hours=${windowHours}`;
    if (conditional) path += `&series=${previous || "0"}`;
    const load = async () => {
      const raw = await fetchHistoryResource(path);
      const trailer = raw.match(/\n@series\|(v1-[0-9a-f]{16})\n$/);
      const lines = (trailer ? raw.slice(0, trailer.index + 1) : raw).split(/\r?\n/);
      const nowMs = lines[0].startsWith("@now|") ? Number(lines.shift().slice(5)) : Number.NaN;
      const token = trailer?.[1];
      // A token-only response reuses the rows only when it confirms the requested series.
      const body = lines.join("\n") || (token === previous ? state.trendHistoryRaw : "");
      const signature = (body && token) || `${body.length}|${body.slice(0, 120)}|${body.slice(-120)}`;
      return { nowMs, body, signature: signaturePrefix + signature };
    };
    const isCurrent = () => state.trendHistoryFetchPromise === pending &&
      state.trendWindowHours === windowHours && isTrendHistoryEnabled();
    const pending = load().then(({ nowMs, body, signature }) => {
      if (!isCurrent()) return false;
      const changed = body !== state.trendHistoryRaw || state.trendHistoryError !== "" ||
        state.trendHistorySignature !== signature || !Object.is(state.trendHistoryNowMs, nowMs);
      state.trendHistoryRaw = body;
      state.trendHistoryError = "";
      state.trendHistorySignature = signature;
      state.trendHistoryNowMs = nowMs;
      state.trendHistoryLastFetchAt = Date.now();
      return changed;
    }, (error) => {
      if (!isCurrent()) return false;
      const nextError = t("storageHistory.trendLoadFailed", { error: error.message });
      const changed = state.trendHistoryError !== nextError;
      state.trendHistoryError = nextError;
      state.trendHistoryRaw = "";
      state.trendHistorySignature = "";
      state.trendHistoryNowMs = Number.NaN;
      state.trendHistoryLastFetchAt = Date.now();
      return changed;
    }).finally(() => {
      if (state.trendHistoryFetchPromise === pending) state.trendHistoryFetchPromise = null;
    });
    state.trendHistoryRequestHours = windowHours;
    state.trendHistoryLastFetchAt = 0;
    state.trendHistoryFetchPromise = pending;
    return pending;
  }

  export async function refreshEnergyHistoryData(options = {}) {
    if (!hasEntity("lifetimeEnergyHistoryEnabled") && !isDevPreviewEnvironmentForFetches()) {
      const changed = Boolean(state.energyHistoryRaw || state.energyHistoryError);
      state.energyHistoryRaw = "";
      state.energyHistoryError = "";
      state.energyHistorySignature = "";
      state.energyHistoryNowMs = Number.NaN;
      state.energyHistoryLastFetchAt = 0;
      state.energyHistoryRequestQuery = "";
      state.energyHistoryFetchQuery = "";
      state.energyHistoryCsrfToken = "";
      return changed;
    }

    const force = options.force === true;
    const now = Date.now();
    const query = options.metaOnly === true
      ? "?meta=1"
      : typeof getEnergyHistoryRequestQuery === "function" ? getEnergyHistoryRequestQuery() : "";
    if (!force && state.energyHistoryFetchPromise && state.energyHistoryFetchQuery === query) {
      return state.energyHistoryFetchPromise;
    }
    if (!force && state.energyHistoryRequestQuery === query && (state.energyHistoryRaw || state.energyHistoryError) &&
        (now - Number(state.energyHistoryLastFetchAt || 0)) < TREND_HISTORY_REFRESH_INTERVAL_MS) {
      return false;
    }

    state.energyHistoryFetchQuery = query;
    state.energyHistoryFetchPromise = (async () => {
      const fetchEnergyHistoryText = (requestQuery) => fetchHistoryResource(`/energy/history${requestQuery}`);
      let finalQuery = query;
      let raw = await fetchEnergyHistoryText(finalQuery);
      if (options.metaOnly !== true && finalQuery.includes("meta=1") && typeof getEnergyHistoryRequestQuery === "function") {
        const previousRaw = state.energyHistoryRaw;
        state.energyHistoryRaw = raw;
        const nextQuery = getEnergyHistoryRequestQuery();
        state.energyHistoryRaw = previousRaw;
        if (nextQuery && nextQuery !== finalQuery) {
          finalQuery = nextQuery;
          raw = await fetchEnergyHistoryText(finalQuery);
        }
      }
      const lines = raw.split(/\r?\n/);
      const nextCsrfToken = readEnergyHistoryCsrfToken(raw) || state.energyHistoryCsrfToken;
      let nowMs = Number.NaN;
      lines.forEach((line) => {
        if (line.startsWith("@now|")) {
          nowMs = Number(line.slice(5));
        }
      });
      const signature = `${raw.length}|${raw.slice(0, 120)}|${raw.slice(-120)}`;
      const currentNowValid = Number.isFinite(state.energyHistoryNowMs);
      const nextNowValid = Number.isFinite(nowMs);
      const nowChanged = nextNowValid
        ? !currentNowValid || state.energyHistoryNowMs !== nowMs
        : currentNowValid;
      const changed = raw !== state.energyHistoryRaw || state.energyHistoryError !== "" ||
        state.energyHistorySignature !== signature || nowChanged ||
        nextCsrfToken !== state.energyHistoryCsrfToken;
      state.energyHistoryRaw = raw;
      state.energyHistoryError = "";
      state.energyHistorySignature = signature;
      state.energyHistoryNowMs = Number.isFinite(nowMs) ? nowMs : Number.NaN;
      state.energyHistoryLastFetchAt = Date.now();
      state.energyHistoryRequestQuery = finalQuery;
      state.energyHistoryCsrfToken = nextCsrfToken;
      if (!finalQuery.includes("meta=1")) {
        void refreshTariffCosts(raw, {
          render,
          refresh: () => { void refreshEnergyHistoryData({ force: true }).then(() => render()); },
        }).then(async () => {
          if (state.appView !== "results" || state.energyHistoryRaw !== raw) return;
          const plan = await loadContractPlan("electricity").catch(() => null);
          if (state.appView !== "results" || state.energyHistoryRaw !== raw) return;
          const token = readEnergyHistoryCsrfToken(raw).replace(/\.\d+$/, "");
          const next = plan?.available && plan.today && token === plan.csrfToken ? plan : null;
          const current = state.energyHistoryTariffPlan;
          if (!next && !current || next && current?.csrfToken === token &&
              current.revision === next.revision && current.today === next.today) return;
          state.energyHistoryTariffPlan = next;
          render();
        });
      }
      return changed;
    })();

    try {
      return await state.energyHistoryFetchPromise;
    } catch (error) {
      const nextError = t("storageHistory.energyLoadFailed", { error: error.message });
      const changed = state.energyHistoryError !== nextError;
      state.energyHistoryError = nextError;
      state.energyHistoryRaw = "";
      state.energyHistorySignature = "";
      state.energyHistoryNowMs = Number.NaN;
      state.energyHistoryLastFetchAt = Date.now();
      state.energyHistoryRequestQuery = query;
      state.energyHistoryCsrfToken = "";
      return changed;
    } finally {
      state.energyHistoryFetchPromise = null;
    }
  }

  setStorageHistoryControls({
    refreshDecisionLogStorageMetadata,
    refreshEnergyHistoryData,
    refreshSettingsStorageState,
    refreshTrendHistoryData,
    refreshTrendHistoryMetadata,
    shouldRefreshSettingsStorageForCurrentSurface,
  });

  function focusStorageDialog() {
    state.root?.querySelector("[data-oq-history-storage-scroller]")?.focus({ preventScroll: true });
  }

  function showStoragePage(page, launcher, fromOverview = false, focusFiles = false) {
    const wasOpen = state.systemModal === "history-storage";
    if (!wasOpen) {
      launcher?.focus({ preventScroll: true });
      state.settingsStorageHasOverview = fromOverview;
    }
    state.settingsStoragePage = page;
    state.settingsStorageFilesOpen = page === "energy" && Boolean(
      focusFiles || state.energyHistoryImportFileName || state.energyHistoryImportBusy || state.energyHistoryExportBusy
    );
    state.settingsStorageFileFocusPending = focusFiles;
    state.systemModal = "history-storage";
    render();
    if (!focusFiles) focusStorageDialog();
    if (wasOpen) return;

    if (page === "learning-data" || page === "measurement-archive") {
      return refreshEntities(LEARNING_STORAGE_KEYS, "all", { forceMissing: true }).finally(() => {
        if (state.systemModal === "history-storage" && state.settingsStoragePage === page) render();
      });
    }

    const refresh = refreshSettingsStorageState({ forceMissing: true, forceTrendHistory: true, forceDecisionLog: true, forceEnergyHistory: true });
    refreshSettingsStorageStateSoon([1000, 3000, 7000]);
    return refresh.finally(() => {
      if (state.systemModal === "history-storage") render();
    });
  }

  export function canClearDecisionLogHistory() {
    return hasEntity("decisionLogHistoryClear") && Boolean(state.decisionLogStorageMetadataSignature)
      && state.decisionLogStorageMetadata?.available === true && state.decisionLogStorageMetadata.storedEvents > 0;
  }

  export function canClearLifetimeEnergyHistory() {
    if (!hasEntity("lifetimeEnergyHistoryClear") || state.energyHistoryImportBusy || state.energyHistoryExportBusy) return false;
    const metadata = parseEnergyHistoryMetadata(state.energyHistoryRaw);
    if (String(state.energyHistoryRaw || "").includes("@bounds|")) {
      return metadata.storedDayCount > 0 || metadata.hourStoredDayCount > 0;
    }
    return /^[1-9]\d* (?:dag(?:en)?|days?|records?)$/i.test(String(getEntityValue("lifetimeEnergyHistoryAvailable") ?? "").trim());
  }

  function backToStorageOverview() {
    const previousPage = state.settingsStoragePage;
    state.settingsStoragePage = "overview";
    state.settingsStorageFilesOpen = false;
    state.settingsStorageFileFocusPending = false;
    if (state.settingsStorageImportLink) {
      state.settingsStorageImportLink = "";
      syncUrlAppView("replace");
    }
    render();
    const dialog = state.root?.querySelector("[data-oq-history-storage-scroller]");
    (dialog?.querySelector(`[data-oq-action="open-storage-${previousPage}"]`) || dialog)?.focus();
  }

  const storageHistoryActionHandlers = {
    "flush-trend-history": ({ triggerNamedButton }) => {
      return triggerNamedButton("trendHistoryFlush", {
        successNotice: t("storageHistory.diagnosticsSaved"),
        errorPrefix: t("storageHistory.diagnosticsSaveFailed"),
        refreshKeys: getSettingsStorageRefreshKeys(),
        refreshDelayMs: 500,
      }).then(() => {
        refreshSettingsStorageStateSoon(undefined, { forceTrendHistory: true });
      });
    },
    "flush-decision-log-history": ({ triggerNamedButton }) => {
      return triggerNamedButton("decisionLogHistoryFlush", {
        successNotice: t("storageHistory.decisionLogSaved"),
        errorPrefix: t("storageHistory.decisionLogSaveFailed"),
        refreshKeys: getSettingsStorageRefreshKeys(),
        refreshDelayMs: 500,
      }).then(() => {
        state.decisionLogStorageMetadataLastFetchAt = 0;
        refreshSettingsStorageStateSoon(undefined, { forceDecisionLog: true });
      });
    },
    "clear-decision-log-history": async ({ triggerNamedButton, launcher }) => {
      const canProceed = () => !state.loadingEntities && !state.busyAction
        && !state.settingsBackupBusy && canClearDecisionLogHistory();
      if (!canProceed() || !await requestConfirmation({
        title: t("storageHistory.decisionLogClearTitle"),
        copy: t("storageHistory.decisionLogClearCopy"),
        confirmLabel: t("settingsStorage.clearHistoryAction"),
      }, launcher) || !canProceed()) return;
      return triggerNamedButton("decisionLogHistoryClear", {
        successNotice: t("storageHistory.decisionLogCleared"),
        errorPrefix: t("storageHistory.decisionLogClearFailed"),
        refreshKeys: getSettingsStorageRefreshKeys(),
        refreshDelayMs: 500,
      }).then(() => {
        state.decisionLogStorageMetadataLastFetchAt = 0;
        refreshSettingsStorageStateSoon(undefined, { forceDecisionLog: true });
      });
    },
    "save-lifetime-energy-history": ({ triggerNamedButton }) => {
      return triggerNamedButton("lifetimeEnergyHistoryCapture", {
        successNotice: t("storageHistory.energySaved"),
        errorPrefix: t("storageHistory.energySaveFailed"),
        refreshKeys: getSettingsStorageRefreshKeys(),
        refreshDelayMs: 500,
      }).then(() => {
        state.energyHistoryRaw = "";
        state.energyHistorySignature = "";
        state.energyHistoryLastFetchAt = 0;
        refreshSettingsStorageStateSoon();
        if (state.appView === "results") {
          void refreshEnergyHistoryData({ force: true }).then(() => render());
        }
      });
    },
    "clear-measurement-archive": async ({ triggerNamedButton, launcher }) => {
      if (!canClearMeasurementArchive() || !await requestConfirmation({
        title: t("measurementArchive.clearTitle"),
        copy: t("measurementArchive.clearCopy"),
        confirmLabel: t("settingsStorage.clearHistoryAction"),
      }, launcher) || !canClearMeasurementArchive()) return;
      await triggerNamedButton("measurementArchiveClear", {
        successNotice: "",
        refreshKeys: ["measurementArchiveStatus", "measurementArchiveEnabled"],
        refreshDelayMs: 400,
      });
      const [code] = String(getEntityValue("measurementArchiveStatus") ?? "").split("|");
      if (!state.controlError && !["clearing", "cleared", "clear_error", "clear_unavailable", "archive_unlinked"].includes(code)) {
        state.controlError = t("measurementArchive.clearUnconfirmed");
        render();
      }
    },
    "clear-lifetime-energy-history": async ({ triggerNamedButton, launcher }) => {
      const canProceed = () => !state.loadingEntities && !state.busyAction
        && !state.settingsBackupBusy && canClearLifetimeEnergyHistory();
      if (!canProceed() || !await requestConfirmation({
        title: t("storageHistory.energyClearTitle"),
        copy: t("storageHistory.energyClearCopy"),
        confirmLabel: t("settingsStorage.clearHistoryAction"),
      }, launcher) || !canProceed()) return;
      return triggerNamedButton("lifetimeEnergyHistoryClear", {
        successNotice: t("storageHistory.energyCleared"),
        errorPrefix: t("storageHistory.energyClearFailed"),
        refreshKeys: getSettingsStorageRefreshKeys(),
        refreshDelayMs: 500,
      }).then(() => {
        state.energyHistoryRaw = "";
        state.energyHistorySignature = "";
        state.energyHistoryLastFetchAt = 0;
        refreshSettingsStorageStateSoon();
        if (state.appView === "results") {
          void refreshEnergyHistoryData({ force: true }).then(() => render());
        }
      });
    },
    "select-energy-history-import-file": () => chooseHistoryFile(
      ".json,.csv,application/json,text/csv,text/plain", handleEnergyHistoryImportFileSelection),
    "clear-energy-history-import-file": () => {
      resetEnergyHistoryImportState();
      render();
    },
    "import-energy-history-file": () => importEnergyHistoryRecords(),
    "export-energy-history": () => exportEnergyHistoryRecords(),
    "open-history-storage-modal": ({ launcher }) => showStoragePage("overview", launcher, true),
    "open-storage-diagnosis": ({ launcher }) => showStoragePage("diagnosis", launcher),
    "open-storage-decision-log": ({ launcher }) => showStoragePage("decision-log", launcher),
    "open-storage-energy": ({ launcher }) => showStoragePage("energy", launcher),
    "open-storage-learning-data": ({ launcher }) => showStoragePage("learning-data", launcher),
    "open-storage-measurement-archive": ({ launcher }) => showStoragePage("measurement-archive", launcher),
    "back-storage-overview": backToStorageOverview,
    "download-settings-backup": () => exportSettingsBackup(),
    "open-settings-backup-import": () => {
      if (state.settingsBackupBusy) return;
      state.settingsBackupMqttPassword = "";
      state.settingsBackupRestoreResult = null;
      state.settingsBackupError = "";
      state.systemModal = "settings-backup-import";
      render();
    },
    "confirm-settings-backup-restore": () => restoreSettingsBackup(),
    "download-installation-backup": () => exportSettingsBackup("all"),
    "download-energy-backup": () => exportSettingsBackup("energy"),
    "download-learning-backup": () => exportSettingsBackup("learning"),
    "download-measurements-backup": () => exportSettingsBackup("measurements"),
    "cancel-installation-backup": () => installationBackupRequest?.abort(),
    "select-settings-backup-file": () => chooseHistoryFile(".json,application/json", handleSettingsBackupFileSelection),
  };

  export function handleStorageHistoryAction(action, dependencies) {
    if (action === "clear-decision-log-history" && state.settingsBackupRestoreRunning) return true;
    if (action === "clear-lifetime-energy-history"
      && (state.settingsBackupRestoreRunning || state.energyHistoryImportBusy || state.energyHistoryExportBusy)) return true;
    return invokeActionMap(storageHistoryActionHandlers, action, dependencies);
  }
