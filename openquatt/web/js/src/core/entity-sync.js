import { invalidateWeatherForecast, refreshWeatherForecast, shouldRefreshWeatherForecast } from "../features/weather-forecast.js";
import { syncPerformanceTelemetryPrompt } from "../features/performance-telemetry-prompt.js";
import { AUTOMATIC_FREQUENCY_TABLE_KEYS, CHILL_SHARING_KEYS, FREQUENCY_MINIMUM_KEYS, HP_PANEL_CONFIGS } from "./config.js";
import { patchFrequencyLimitWarnings } from "../features/frequency-limits.js";
import { t } from "../i18n/index.js";
import { getSetupCompleteState, isChillConfigured, isChillViewAllowed, isEntityActive, isTrendHistoryEnabled, parseBinaryEntityState, renderAppSummary } from "./app-shared.js";
import { AUX_RELAY_SETTING_KEYS, AUX_RELAY_STATE_KEYS, BOILER_DIAGNOSTIC_KEYS, BOILER_SETTING_KEYS, BOILER_SUPPORT_SWITCHING_KEYS, BULK_POLL_INTERVAL_MS, CHILL_MASTER_KEY, CHILL_PRIME_KEYS, CHILL_SETTINGS_KEYS, CHILL_SLOT_CONFIGS, CHILL_VIEW_KEYS, COMMISSIONING_STATE_KEYS, COMPRESSOR_SETTING_KEYS, CONNECTIVITY_PROBE_SUCCESS_TTL_MS, CONNECTIVITY_PROBE_TIMEOUT_MS, CONTROL_REPLAY_STATE_KEYS, COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY, COOLING_SCHEDULE_SOURCE_KEY, COOLING_SCHEDULE_TIME_KEYS, COOLING_SCHEDULE_VALID_KEY, COOLING_SETTING_KEYS, CURVE_POINTS, CURVE_SETTING_KEYS, DIAGNOSIS_VIEW_KEYS, ENTITY_DEFS, ENTITY_REFRESH_CONCURRENCY, FAST_OVERVIEW_KEYS, FAST_VIEW_ENTITY_REFRESH_CONCURRENCY, FIRMWARE_ENTITY_KEYS, FIRMWARE_MODAL_KEYS, FLOW_SETTING_KEYS, FLOW_TUNING_KEYS, FREQUENCY_CAP_KEYS, FREQUENCY_EXCLUSION_STATE_KEYS, HEADER_ENTITY_KEYS, HIDDEN_POLL_INTERVAL_MS, INSTALLATION_MONITORING_STATE_KEYS, LIMIT_KEYS, OPENTHERM_DIAGNOSTIC_KEYS, OPENTHERM_SETTING_KEYS, OTB_DIAGNOSTIC_KEYS, OVERVIEW_ENERGY_COLUMN_CONFIGS, OVERVIEW_KEYS, OVERVIEW_METADATA_KEYS, POWER_HOUSE_KEYS, QUICK_START_FLOW_SOURCE_KEYS, QUICK_START_THERMOSTAT_SOURCE_KEYS, SENSOR_CALIBRATION_KEYS, SENSOR_CALIBRATION_STATE_KEYS, SENSOR_SELECTION_KEYS, SENSOR_SELECTION_STATE_KEYS, SERVICE_CONTROL_KEYS, SERVICE_STATUS_ENTITY_KEYS, SETTINGS_GROUP_IDS, SETTINGS_GROUPS, SETTINGS_KEYS, TARIFF_SETTING_KEYS, SILENT_SETTING_KEYS, STATIC_POLL_INTERVAL_MS, WARMUP_SETTING_KEYS, WARMUP_STATE_KEYS } from "./config.js";
import { buildEntityPath, isCurveMode } from "./domain-helpers.js";
import { getEntityValue, hasEntity, parseLooseNumber } from "./entity-store.js";
import { invalidateHouseLearningShadow, state } from "./state.js";
import { updateWebServerLogState } from "./feature-state.js";
import { getDefaultAppView, getUrlAppView, setAppView } from "./navigation.js";
import { isFirmwareOtaQuietActive } from "./firmware-quiet.js";
import { getInstallationMonitoringModel, syncInstallationMonitoringDetailsState } from "./installation-monitoring.js";
import { getIncidentMonitoringFailureUpdate, getIncidentMonitoringSuccessUpdate, getIncidentMonitoringUnsupportedUpdate } from "./incident-monitoring.js";
import { ODU_FIRMWARE_KEYS, ODU_GENERATION_DETECT_KEYS, ODU_GENERATION_KEYS, ODU_GENERATION_VARIANT_KEYS } from "./odu-generation.js";
import { beginDeviceReconnect, clearDeviceReconnect, isRestartRefreshActive, markDeviceReconnectRecovered, reconcileOtaEvidence, reconcileRestartEvidence } from "./device-reconnect.js";
import { getSettingsRenderSignature } from "./render-signatures.js";
import { isAccessSettingsGroupActive, isSystemSettingsGroupActive } from "./surface-state.js";
import { getHeaderRenderSignature, patchHeaderDom } from "./header-render-controls.js";
import { patchSettingsDom } from "./settings-render-controls.js";
import { ENERGY_HISTORY_VIEW_KEYS, getSettingsStorageRefreshKeys, LEARNING_STORAGE_KEYS, SETTINGS_STORAGE_KEYS, TREND_HISTORY_VIEW_KEYS } from "./storage-history-keys.js";
import { refreshDecisionLogStorageMetadata, refreshEnergyHistoryData, refreshSettingsStorageState, refreshTrendHistoryData, refreshTrendHistoryMetadata, shouldRefreshSettingsStorageForCurrentSurface } from "./storage-history-controls.js";
import { patchControlReplayDom, patchDiagnosisDom, patchEnergyDom, patchLearningDom, patchOverviewDom, patchResultsDom } from "./view-patch-controls.js";
import { clearWebServerLogOutput, closeWebServerLogStream, resetWebServerLogRecoveryState } from "./webserver-log-controls.js";
import { refreshCloudStatus, shouldRefreshCloudStatusForCurrentSurface } from "../features/cloud-actions.js";
import { getMqttSensorsModalRenderSignature, refreshMqttStatus, shouldRefreshMqttStatusForCurrentSurface } from "../features/mqtt-actions.js";
import { refreshApiSecurityStatus, refreshAuthStatus, shouldRefreshApiSecurityStatusForCurrentSurface, shouldRefreshAuthStatusForCurrentSurface } from "../features/security-actions.js";
import { refreshOduEepromDumpStatuses, shouldRefreshOduEepromDumpSurface } from "../features/odu-eeprom-dump.js";
import { refreshOduDefrostStatuses, shouldRefreshOduDefrostSurface } from "../features/odu-defrost.js";
import { refreshOduRuntimeFrequencyStatuses, shouldRefreshOduRuntimeFrequencySurface } from "../features/odu-runtime-frequency.js";
import { refreshHouseLearningStatus, shouldRefreshHouseLearningStatusSurface } from "../features/house-learning.js";
import { refreshOduSettingsStatuses, shouldRefreshOduSettingsSurface } from "../features/odu-settings.js";
import {
  captureUsageTelemetryPreview,
  loadUsageTelemetryPreviewCloudEnabled,
  loadUsageTelemetryPreviewMqttEnabled,
  USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS,
} from "./usage-telemetry-preview.js";
import { render } from "./render-scheduler.js";
import { fetchWithTimeout } from "./browser-utils.js";
import { downloadDecisionLog } from "./decision-log-download.js";

  const ODU_GENERATION_STATUS_KEYS = [...ODU_GENERATION_KEYS, ...ODU_FIRMWARE_KEYS];

  export function scheduleOverviewPrefetch() {
    if (state.appView !== "settings") {
      return;
    }

    const run = () => {
      if (state.appView !== "settings") {
        return;
      }
      if (state.loadingEntities || state.focusedField || state.draggingCurveKey || state.busyAction || state.settingsInteractionLock) {
        window.setTimeout(scheduleOverviewPrefetch, 250);
        return;
      }
      void syncEntities({ prefetchView: "overview", forceFast: true });
    };

    if (typeof window.requestIdleCallback === "function") {
      window.requestIdleCallback(run, { timeout: 2000 });
      return;
    }

    window.setTimeout(run, 0);
  }

  export async function hydrateOverviewMetadata() {
    if (!isInitialOverviewView() || state.overviewMetadataHydrated || state.overviewMetadataHydrating) {
      return false;
    }

    const keys = getOverviewMetadataHydrationKeys();
    if (!keys.length) {
      state.overviewMetadataHydrated = true;
      return false;
    }

    state.overviewMetadataHydrating = true;
    try {
      await refreshEntities(keys, "all", { concurrency: ENTITY_REFRESH_CONCURRENCY });
      state.overviewMetadataHydrated = true;
      return true;
    } catch (_error) {
      return false;
    } finally {
      state.overviewMetadataHydrating = false;
      if (state.mounted) {
        render();
      }
    }
  }

  export async function primeDeferredEntities(keys, detail = "state") {
    if (!keys.length) {
      return;
    }

    state.entitySyncInFlight = true;
    try {
      await refreshEntities(keys, detail, {
        concurrency: detail === "all" ? ENTITY_REFRESH_CONCURRENCY : FAST_VIEW_ENTITY_REFRESH_CONCURRENCY,
      });
    } finally {
      state.entitySyncInFlight = false;
      const pendingOptions = state.pendingEntitySyncOptions;
      state.pendingEntitySyncOptions = null;
      if (pendingOptions) {
        window.setTimeout(() => {
          void syncEntities(pendingOptions);
        }, 0);
      }
    }

    if (state.mounted) {
      render();
    }
  }

  export async function primeSupplementaryData() {
    try {
      if (isInitialOverviewView()) {
        await hydrateOverviewMetadata();
      }
      if (state.appView === "overview" || state.appView === "control" || state.appView === "diagnosis") {
        await refreshTrendHistoryData({ force: true });
      }
      if (state.appView === "results") {
        await refreshEnergyHistoryData({ force: true });
      }
      await refreshAuthStatus({ force: true });
      if (isAccessSettingsGroupActive()) {
        await refreshApiSecurityStatus({ force: true });
      }
      if (isSystemSettingsGroupActive()) {
        await refreshSettingsStorageState({ forceTrendHistory: true, forceEnergyHistory: true });
      }
    } finally {
      if (state.mounted) {
        render();
      }
      scheduleOverviewPrefetch();
    }
  }

  export async function primeEntities() {
    state.loadingEntities = true;
    render();
    const loadDelayMs = getDevInitialLoadDelayMs();
    if (loadDelayMs > 0) {
      await new Promise((resolve) => window.setTimeout(resolve, loadDelayMs));
    }
    const initialKeys = getInitialPrimeKeys();
    const deferredKeys = getDeferredPrimeKeys(initialKeys);
    const initialDetail = state.appView === "settings" ? "all" : "state";
    try {
      await Promise.all([
        refreshEntities(initialKeys, initialDetail, {
          concurrency: initialDetail === "all" ? ENTITY_REFRESH_CONCURRENCY : FAST_VIEW_ENTITY_REFRESH_CONCURRENCY,
        }),
        shouldRefreshIncidentMonitoringSurface()
          ? refreshIncidentMonitoringData({ force: true })
          : false,
      ]);
      if (shouldRefreshWeatherForecast()) void refreshWeatherForecast();
      if (shouldRefreshHouseLearningStatusSurface()) {
        void refreshHouseLearningStatus({ force: true });
      }
      if (state.appView === "settings") {
        await waitForInitialSettingsReady();
      } else {
        await waitForInitialOverviewReady();
      }
    } finally {
      state.loadingEntities = false;
      render();
    }
    const deferredDetail = state.appView === "settings" ? "all" : "state";
    window.setTimeout(() => {
      void primeDeferredEntities(deferredKeys, deferredDetail);
    }, DEFERRED_ENTITY_PRIME_DELAY_MS);
    schedulePrimeSupplementaryData(getSupplementaryPrimeDelayMs());
  }

  export const INITIAL_SETTINGS_READY_KEY_MAP = {
    installation: [
      "hpGeneration",
      "electricalCurrentLimit",
      "boilerCvAssistEnabled",
      "boilerRatedHeatPower",
      ...BOILER_SETTING_KEYS,
      "otbLinkAvailable",
      "otbConnectionAutoSelected",
      "otbConnectionMismatch",
      "otbConnectionState",
      "auxRelayFunction",
      "flowControlMode",
      "flowSetpoint",
      "manualIpwm",
      "silentStartTime",
      "silentEndTime",
      "maxWater",
      "minRuntime",
    ],
    service: [
      "auxHeatSourcePresent",
      "compressorStarts2hWarningLimit",
      "compressorStarts72hWarningLimit",
      "compressorCyclingWarning2h",
      "compressorCyclingWarning72h",
      "alternatingCompressorStartsWarning",
      "boilerFaultFallbackEnabled",
      "commissioningStatus",
      "cm100Active",
    ],
    heating: ["strategy", "maxWater"],
    cooling: [
      "manualCoolingEnable",
      "coolingWithoutDewPointMode",
      ...COOLING_SCHEDULE_TIME_KEYS,
      COOLING_SCHEDULE_SOURCE_KEY,
      COOLING_SCHEDULE_VALID_KEY,
      COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY,
    ],
    integrations: ["otEnabled", "flowSource", "boilerConnection", "boilerCommandValid", "otbLinkAvailable", "otbConnectionState"],
    system: ["setupComplete", "projectVersionText", "releaseChannelText", "firmwareUpdateChannel", "statusLedsEnabled", "usageTelemetryEnabled", "usageTelemetryChoiceConfigured", "usageTelemetryInstallationId", "performanceTelemetryEnabled"],
    backup: [],
    changes: [],
    sharing: ["setupComplete", "usageTelemetryEnabled", "usageTelemetryChoiceConfigured", "usageTelemetryInstallationId", "performanceTelemetryEnabled", ...CHILL_SHARING_KEYS],
    chill: [CHILL_MASTER_KEY, "chillEnabled1", "chillEnabled2"],
  };

  export const SETTINGS_GROUP_KEY_MAP = {
    tariffs: TARIFF_SETTING_KEYS,
    installation: [
      "setupComplete",
      "costAuxiliarySource",
      "installationTopology",
      "hpGeneration",
      "hpOperationMode",
      "hpOperationStopStatus",
      "heatingSourceChoice",
      "controlModeLabel",
      "electricalCurrentLimit",
      ...ODU_GENERATION_KEYS,
      ...ODU_FIRMWARE_KEYS,
      ...ODU_GENERATION_VARIANT_KEYS,
      ...ODU_GENERATION_DETECT_KEYS,
      "boilerCvAssistEnabled",
      "boilerRatedHeatPower",
      ...BOILER_SETTING_KEYS,
      "otbLinkAvailable",
      "otbConnectionAutoSelected",
      "otbConnectionMismatch",
      "otbConnectionState",
      ...BOILER_SUPPORT_SWITCHING_KEYS,
      ...AUX_RELAY_SETTING_KEYS,
      ...AUX_RELAY_STATE_KEYS,
      ...FLOW_SETTING_KEYS,
      ...FLOW_TUNING_KEYS,
      "silentModeOverride",
      ...SILENT_SETTING_KEYS,
      ...COMPRESSOR_SETTING_KEYS,
      ...FREQUENCY_EXCLUSION_STATE_KEYS,
      ...FREQUENCY_MINIMUM_KEYS,
      ...SENSOR_CALIBRATION_KEYS,
      ...SENSOR_CALIBRATION_STATE_KEYS,
      "maxWater",
      "postDhwRunThrough",
    ],
    service: [
      ...INSTALLATION_MONITORING_STATE_KEYS,
      ...COMMISSIONING_STATE_KEYS,
      "hpGeneration",
      ...SENSOR_CALIBRATION_KEYS,
      ...SENSOR_CALIBRATION_STATE_KEYS,
      "auxHeatSourcePresent",
      "boilerCvAssistEnabled",
      "boilerRatedHeatPower",
      "flowSelected",
      "flowSetpoint",
      "flowKp",
      "flowKi",
      ...SERVICE_CONTROL_KEYS,
    ],
    heating: [
      "roomTemp",
      "roomSetpoint",
      ...WARMUP_SETTING_KEYS,
      ...WARMUP_STATE_KEYS,
      "strategy",
      "maxWater",
      ...POWER_HOUSE_KEYS,
      "houseLearningEnabled",
      "houseLearningReset",
      "hp1WaterIn",
      "hp1WaterOut",
      "hp2WaterIn",
      "hp2WaterOut",
      ...CURVE_SETTING_KEYS,
      ...FREQUENCY_CAP_KEYS,
      ...FREQUENCY_MINIMUM_KEYS,
    ],
    cooling: [
      "manualCoolingEnable",
      COOLING_SCHEDULE_SOURCE_KEY,
      COOLING_SCHEDULE_VALID_KEY,
      COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY,
      "coolingWithoutDewPointMode",
      "coolingDewPointSelected",
      "coolingMinimumSafeSupplyTemp",
      "coolingSupplyTarget",
      "coolingSupplyError",
      "silentModeOverride",
      "silentActive",
      ...FREQUENCY_CAP_KEYS,
      ...COOLING_SETTING_KEYS,
      ...FREQUENCY_MINIMUM_KEYS,
    ],
    integrations: [
      ...OPENTHERM_SETTING_KEYS,
      ...OPENTHERM_DIAGNOSTIC_KEYS,
      ...BOILER_SETTING_KEYS,
      ...BOILER_DIAGNOSTIC_KEYS,
      ...OTB_DIAGNOSTIC_KEYS,
      ...SENSOR_SELECTION_KEYS,
      ...SENSOR_SELECTION_STATE_KEYS,
      "hpGeneration",
      ...ODU_GENERATION_KEYS,
      "pt1000IgnoreFaults",
      "waterSupplyCalibrationOffset",
      "waterSupplyCalibrationRequired",
      "waterSupplyCalibrationStatus",
    ],
    system: [
      "setupComplete",
      ...FIRMWARE_ENTITY_KEYS,
      "firmwareUpdateChannel",
      "projectVersionText",
      "releaseChannelText",
      "statusLedsEnabled",
      "factoryResetButton",
      "usageTelemetryEnabled",
      "usageTelemetryChoiceConfigured",
      "usageTelemetryInstallationId",
      "performanceTelemetryEnabled",
      ...SETTINGS_STORAGE_KEYS,
      ...LEARNING_STORAGE_KEYS,
      "debugLevel",
    ],
    backup: ["lifetimeEnergyHistoryEnabled"],
    sharing: [
      "setupComplete",
      "usageTelemetryEnabled",
      "usageTelemetryChoiceConfigured",
      "usageTelemetryInstallationId",
      "performanceTelemetryEnabled",
      ...CHILL_SHARING_KEYS,
    ],
    changes: [],
    chill: [...CHILL_SETTINGS_KEYS],
  };

  export function getSettingsRefreshKeys() {
    return [...new Set(["setupComplete", ...SETTINGS_KEYS])];
  }

  export function getDevInitialLoadDelayMs() {
    const raw = __OQ_PREVIEW__ && typeof window !== "undefined" ? Number(window.__OQ_DEV_LOAD_DELAY_MS || 0) : 0;
    return Number.isFinite(raw) && raw > 0 ? raw : 0;
  }

  export const INITIAL_OVERVIEW_READY_KEYS = [
    "strategy",
    "controlModeLabel",
    "openquattEnabled",
    "installationTopology",
    "hpGeneration",
    "totalPower",
    "flowSelected",
    "totalCop",
    "manualCoolingEnable",
    COOLING_SCHEDULE_SOURCE_KEY,
    "coolingEnableSelected",
    COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY,
    "silentModeOverride",
    "totalHeat",
    "totalCoolingPower",
  ];

  export const INITIAL_OVERVIEW_TEXT_KEYS = ["strategy", "controlModeLabel", "hpGeneration", COOLING_SCHEDULE_EFFECTIVE_SOURCE_KEY];

  export const INITIAL_OVERVIEW_NUMERIC_KEYS = ["totalPower", "flowSelected"];

  export const INITIAL_OVERVIEW_THERMAL_KEYS = ["totalHeat", "totalCoolingPower"];

  export const INITIAL_OVERVIEW_READY_TIMEOUT_MS = 2000;

  export const INITIAL_OVERVIEW_READY_POLL_MS = 250;

  export const INITIAL_SETTINGS_READY_TIMEOUT_MS = 5000;

  export const INITIAL_SETTINGS_READY_POLL_MS = 250;

  export function getSettingsGroupHydrationKeys(groupId = state.settingsGroup) {
    const normalized = SETTINGS_GROUP_IDS.has(groupId) ? groupId : SETTINGS_GROUPS[0].id;
    return [...new Set([
      "setupComplete",
      "strategy",
      ...HEADER_ENTITY_KEYS,
      ...(SETTINGS_GROUP_KEY_MAP[normalized] || []),
    ])];
  }

  export function getInitialSettingsReadyKeys() {
    const normalized = SETTINGS_GROUP_IDS.has(state.settingsGroup) ? state.settingsGroup : SETTINGS_GROUPS[0].id;
    return [...new Set(INITIAL_SETTINGS_READY_KEY_MAP[normalized] || INITIAL_SETTINGS_READY_KEY_MAP.installation)];
  }

  export const DEFERRED_ENTITY_PRIME_DELAY_MS = 1200;

  export const SUPPLEMENTARY_PRIME_DELAY_MS = 1800;

  export const HISTORY_VIEW_SUPPLEMENTARY_PRIME_DELAY_MS = 0;

  export const OVERVIEW_BULK_FOLLOWUP_DELAY_MS = 3500;

  export function getPrimeBaseKeys() {
    return ["setupComplete", "strategy", "usageTelemetryEnabled", "usageTelemetryChoiceConfigured", ...HEADER_ENTITY_KEYS, ...CHILL_PRIME_KEYS];
  }

  export function getEnergyViewEntityKeys() {
    const keys = new Set(["controlModeLabel", "auxHeatSourcePresent", "boilerCvAssistEnabled", ...HP_PANEL_CONFIGS.flatMap(({ keys }) => [keys.mode, keys.freq, keys.defrost, keys.fourWay])]);
    OVERVIEW_ENERGY_COLUMN_CONFIGS.forEach((column) => {
      if (column.counterResetKey) {
        keys.add(column.counterResetKey);
      }
      (column.categories || []).forEach((category) => {
        (category.groups || []).forEach((group) => {
          (group.rows || []).forEach((row) => {
            const key = Array.isArray(row) ? row[1] : "";
            if (key) {
              keys.add(key);
            }
          });
        });
      });
    });
    return [...keys];
  }

  export function getOverviewLikeHydrationKeys(view, options = {}) {
    const forceFast = options.forceFast === true;
    const includeBulk = options.includeBulk === true;
    if (view === "results") {
      return [...new Set([...getPrimeBaseKeys(), "trendHistoryEnabled", ...ENERGY_HISTORY_VIEW_KEYS])];
    }
    if (view === "energy") {
      return [...new Set([...getPrimeBaseKeys(), ...INITIAL_OVERVIEW_READY_KEYS, ...getEnergyViewEntityKeys()])];
    }
    if (view === "diagnosis") {
      return [...new Set([...getPrimeBaseKeys(), ...TREND_HISTORY_VIEW_KEYS, ...DIAGNOSIS_VIEW_KEYS])];
    }
    return [...new Set([
      ...getPrimeBaseKeys(),
      ...(forceFast || !includeBulk ? FAST_OVERVIEW_KEYS : OVERVIEW_KEYS),
      ...(view === "control" ? CONTROL_REPLAY_STATE_KEYS : []),
      ...(view === "overview" ? getOverviewChillKeys(includeBulk) : []),
    ])];
  }

  // The overview's Chill line, only once a Chill is configured: the help status and each enabled
  // unit's command on every sync; whether a slot is enabled, its name, target and readings (room
  // temperature) once and then with the bulk sync.
  export function getOverviewChillKeys(includeBulk = false) {
    if (!isChillConfigured()) return [];
    const slow = (key) => (includeBulk || !hasEntity(key) ? [key] : []);
    return ["chillHeatPumpHelp", ...CHILL_SLOT_CONFIGS.flatMap(({ keys }) => [
      ...slow(keys.enabled),
      ...(isEntityActive(keys.enabled) ? [keys.command, ...slow(keys.label), ...slow(keys.setpoint), ...slow(keys.telemetry)] : []),
    ])];
  }

  export function getSupplementaryPrimeDelayMs(view = state.appView) {
    return view === "diagnosis" || view === "results" || (view === "settings" && isSystemSettingsGroupActive())
      ? HISTORY_VIEW_SUPPLEMENTARY_PRIME_DELAY_MS
      : SUPPLEMENTARY_PRIME_DELAY_MS;
  }

  export function schedulePrimeSupplementaryData(delayMs = getSupplementaryPrimeDelayMs()) {
    if (state.supplementaryPrimeTimer) {
      window.clearTimeout(state.supplementaryPrimeTimer);
    }
    state.supplementaryPrimeTimer = window.setTimeout(() => {
      state.supplementaryPrimeTimer = null;
      void primeSupplementaryData();
    }, delayMs);
  }

  export function queuePendingEntitySyncOptions(options = {}) {
    const current = state.pendingEntitySyncOptions || {};
    const merged = {
      ...current,
      ...options,
    };
    if (current.forceBulk || options.forceBulk) {
      merged.forceBulk = true;
      merged.forceFast = false;
    } else if (current.forceFast || options.forceFast) {
      merged.forceFast = true;
    }
    state.pendingEntitySyncOptions = merged;
  }

  export function hasUsableEntityValue(key) {
    const value = String(getEntityValue(key) ?? "").trim().toLowerCase();
    return value !== "" && value !== "unknown" && value !== "unavailable" && value !== "nan";
  }

  export function hasUsableNumericEntityValue(key) {
    return hasUsableEntityValue(key) && Number.isFinite(parseLooseNumber(getEntityValue(key)));
  }

  export function isInitialOverviewView() {
    return state.appView === "overview" || state.appView === "energy";
  }

  export function getOverviewMetadataHydrationKeys() {
    return [...new Set(OVERVIEW_METADATA_KEYS)].filter((key) => {
      const entity = state.entities[key];
      if (!entity) {
        return !ENTITY_DEFS[key]?.optional;
      }
      const unit = String(entity.uom ?? entity.unit_of_measurement ?? "").trim();
      return !unit;
    });
  }

  export function isInitialOverviewReady() {
    if (!isInitialOverviewView()) {
      return true;
    }

    return INITIAL_OVERVIEW_TEXT_KEYS.every(hasUsableEntityValue)
      && INITIAL_OVERVIEW_NUMERIC_KEYS.every(hasUsableNumericEntityValue)
      && INITIAL_OVERVIEW_THERMAL_KEYS.some(hasUsableNumericEntityValue);
  }

  export function isInitialSettingsView() {
    return state.appView === "settings";
  }

  export function isInitialSettingsReady() {
    if (!isInitialSettingsView()) {
      return true;
    }

    return getInitialSettingsReadyKeys().every((key) => {
      if (ENTITY_DEFS[key]?.optional && !state.entities[key]) {
        return true;
      }
      return hasUsableEntityValue(key);
    });
  }

  export async function waitForInitialOverviewReady() {
    if (isInitialOverviewReady()) {
      return;
    }

    const deadline = Date.now() + INITIAL_OVERVIEW_READY_TIMEOUT_MS;
    while (!isInitialOverviewReady() && Date.now() < deadline) {
      await new Promise((resolve) => window.setTimeout(resolve, INITIAL_OVERVIEW_READY_POLL_MS));
      try {
        await refreshEntities(INITIAL_OVERVIEW_READY_KEYS, "state");
      } catch (_error) {
        return;
      }
    }
  }

  export async function waitForInitialSettingsReady() {
    if (isInitialSettingsReady()) {
      return;
    }

    const deadline = Date.now() + INITIAL_SETTINGS_READY_TIMEOUT_MS;
    while (!isInitialSettingsReady() && Date.now() < deadline) {
      await new Promise((resolve) => window.setTimeout(resolve, INITIAL_SETTINGS_READY_POLL_MS));
      try {
        await refreshEntities(getInitialSettingsReadyKeys(), "all");
      } catch (_error) {
        return;
      }
    }
  }

  export const ENTITY_REQUEST_TIMEOUT_MS = 8000;

  export const RECONNECT_ENTITY_REQUEST_TIMEOUT_MS = 3000;

  export const BULK_ENTITY_ENDPOINT = "/openquatt/entities";

  export const BULK_ENTITY_REQUEST_BODY_MAX_CHARS = 900;

  export const SERVICE_STATUS_ENDPOINT = "/openquatt/service/status";
  export const DECISION_LOG_ENDPOINT = "/openquatt/decision-log";
  export const INCIDENT_MONITORING_ENDPOINT = "/openquatt/incidents";
  export const DECISION_LOG_REFRESH_INTERVAL_MS = 15000;
  export const INCIDENT_MONITORING_REFRESH_INTERVAL_MS = 10000;

  export function getEntityRequestTimeoutMs() {
    return state.deviceReconnectMode || state.busyAction === "restartAction" || state.updateInstallBusy || state.updateInstallPhaseHint
      ? RECONNECT_ENTITY_REQUEST_TIMEOUT_MS
      : ENTITY_REQUEST_TIMEOUT_MS;
  }

  export function isLikelyDeviceConnectionError(message) {
    const normalized = String(message || "").toLowerCase();
    return normalized.includes("failed to fetch")
      || normalized.includes("load failed")
      || normalized.includes("networkerror")
      || normalized.includes("network request failed")
      || normalized.includes("connection refused")
      || normalized.includes("connection reset")
      || normalized.includes("err_connection")
      || normalized.includes("timeout");
  }

  export const OPTIONAL_MISSING_RETRY_INTERVAL_MS = 5 * 60 * 1000;

  export function clearOptionalMissingEntities() {
    if (!state.optionalMissingEntities) {
      return;
    }
    for (const key of Object.keys(state.optionalMissingEntities)) {
      delete state.optionalMissingEntities[key];
    }
  }

  export function noteEntityRefreshSuccess() {
    const now = Date.now();
    state.lastEntitySyncAt = now;
    state.lastEntitySyncSuccessAt = now;
    state.entitySyncFailureCount = 0;
    reconcileOtaEvidence();
    reconcileRestartEvidence();
    const wasReconnectActive = Boolean(state.deviceReconnectMode);
    const reconnectRecovered = wasReconnectActive && !isRestartRefreshActive() && typeof markDeviceReconnectRecovered === "function"
      ? markDeviceReconnectRecovered()
      : false;
    if (reconnectRecovered) {
      state.lastFastEntitySyncAt = 0;
      state.lastBulkEntitySyncAt = 0;
      state.lastStaticEntitySyncAt = 0;
      state.trendHistoryRaw = "";
      state.trendHistoryError = "";
      state.trendHistorySignature = "";
      state.trendHistoryNowMs = Number.NaN;
      state.trendHistoryLastFetchAt = 0;
      state.trendHistoryFetchPromise = null;
      state.decisionLog = null;
      state.decisionLogError = "";
      state.decisionLogSignature = "";
      state.decisionLogLastFetchAt = 0;
      state.incidentMonitoringSnapshot = null;
      state.incidentMonitoringError = "";
      state.incidentMonitoringUnsupported = false;
      state.incidentMonitoringFailureCount = 0;
      state.incidentMonitoringSignature = "";
      state.incidentMonitoringRenderPending = false;
      state.incidentMonitoringLastFetchAt = 0;
      state.incidentAction = {
        hp: 0,
        kind: "",
        requestId: 0,
        pending: false,
        ok: null,
        result: "",
      };
      if (typeof resetWebServerLogRecoveryState === "function") {
        resetWebServerLogRecoveryState();
      } else {
        closeWebServerLogStream();
        clearWebServerLogOutput();
        updateWebServerLogState({ webServerLogEnabled: null, webServerLogConnected: false });
      }
      clearOptionalMissingEntities();
    }
  }

  export function noteEntityRefreshFailure(message) {
    if (!isLikelyDeviceConnectionError(message)) {
      state.entitySyncFailureCount = 0;
      if (!state.restartRefresh.on) {
        clearDeviceReconnect();
      }
      return;
    }
    if (state.ota.ok === 1) {
      state.ota.ok = 2;
    }
    if (state.restartRefresh.ok === 1) {
      state.restartRefresh.ok = 2;
    }
    state.entitySyncFailureCount = Number(state.entitySyncFailureCount || 0) + 1;
    state.deviceReconnectLastError = String(message || "");
    if (
      state.deviceReconnectMode
      || state.busyAction === "restartAction"
      || state.updateInstallBusy
      || state.updateInstallPhaseHint
      || state.ota.on
      || state.restartRefresh.on
      || state.entitySyncFailureCount >= 2
    ) {
      beginDeviceReconnect(
        state.updateInstallBusy || state.updateInstallPhaseHint || state.ota.on
          ? "ota"
          : state.restartRefresh.on ? "restart"
          : state.busyAction === "restartAction" ? "restart" : "reconnect",
        message,
      );
    }
  }

  export function shouldRefreshConnectivityProbe(now = Date.now(), options = {}) {
    if (options.forceProbe === true) {
      return true;
    }
    if (
      state.deviceReconnectMode
      || state.busyAction === "restartAction"
      || state.updateInstallBusy
      || state.updateInstallPhaseHint
      || Number(state.entitySyncFailureCount || 0) > 0
    ) {
      return true;
    }

    const lastSuccessAt = Number(state.lastEntitySyncSuccessAt || state.lastEntitySyncAt || state.lastEntityResponseAt || 0);
    if (!lastSuccessAt) {
      return true;
    }

    const ttlMs = document.hidden ? HIDDEN_POLL_INTERVAL_MS : CONNECTIVITY_PROBE_SUCCESS_TTL_MS;
    return (now - lastSuccessAt) >= ttlMs;
  }

  export async function refreshConnectivityProbe() {
    const entity = ENTITY_DEFS.status || ENTITY_DEFS.setupComplete;
    if (!entity) {
      return { ok: true, message: "" };
    }
    const timeoutMs = state.deviceReconnectMode ? RECONNECT_ENTITY_REQUEST_TIMEOUT_MS : CONNECTIVITY_PROBE_TIMEOUT_MS;
    const url = buildEntityPath(entity.domain, entity.name);

    try {
      const response = await fetchWithTimeout(
        url,
        { cache: "no-store" },
        timeoutMs,
        `${entity.name} request timed out after ${timeoutMs}ms`,
      );
      state.lastEntityResponseAt = Date.now();
      return {
        ok: response.ok || response.status === 404,
        message: response.ok || response.status === 404 ? "" : `${entity.name} HTTP ${response.status}`,
      };
    } catch (error) {
      return { ok: false, message: error.message || String(error) };
    }
  }

  export function isKnownOptionalMissingEntity(key, now = Date.now()) {
    const missingAt = state.optionalMissingEntities?.[key];
    if (!ENTITY_DEFS[key]?.optional || !missingAt) {
      return false;
    }
    return (now - Number(missingAt)) < OPTIONAL_MISSING_RETRY_INTERVAL_MS;
  }

  export function markOptionalMissingEntity(key, now = Date.now()) {
    if (!state.optionalMissingEntities) {
      return;
    }
    state.optionalMissingEntities[key] = now;
  }

  export function getBulkEntityLine(key) {
    const entity = ENTITY_DEFS[key];
    return entity ? `${key}\t${entity.domain}\t${entity.name}` : "";
  }

  export function buildBulkEntityRequestBody(lines, detail) {
    const params = new URLSearchParams();
    params.set("detail", detail === "all" ? "all" : "state");
    params.set("entities", lines.join("\n"));
    return params.toString();
  }

  export function buildBulkEntityChunks(keys, detail) {
    const chunks = [];
    let currentKeys = [];
    let currentLines = [];
    let currentBody = "";

    keys.forEach((key) => {
      const line = getBulkEntityLine(key);
      if (!line) {
        return;
      }

      const nextLines = [...currentLines, line];
      const nextBody = buildBulkEntityRequestBody(nextLines, detail);
      if (currentLines.length && nextBody.length > BULK_ENTITY_REQUEST_BODY_MAX_CHARS) {
        chunks.push({ keys: currentKeys, body: currentBody });
        currentKeys = [key];
        currentLines = [line];
        currentBody = buildBulkEntityRequestBody(currentLines, detail);
        return;
      }

      currentKeys = [...currentKeys, key];
      currentLines = nextLines;
      currentBody = nextBody;
    });

    if (currentLines.length) {
      chunks.push({ keys: currentKeys, body: currentBody });
    }

    return chunks;
  }

  export async function fetchBulkEntityChunk(chunk, timeoutMs = getEntityRequestTimeoutMs(), signal) {
    const fetchOptions = {
      method: "POST",
      cache: "no-store",
      headers: { "Content-Type": "application/x-www-form-urlencoded" },
      body: chunk.body,
      signal,
    };

    return fetchWithTimeout(
      BULK_ENTITY_ENDPOINT,
      fetchOptions,
      timeoutMs,
      `bulk entities request timed out after ${timeoutMs}ms`,
      (response) => {
        if (!response.ok) throw new Error(`bulk entities HTTP ${response.status}`);
        return response.json();
      },
    );
  }

  export async function fetchServiceStatusPayload() {
    const timeoutMs = getEntityRequestTimeoutMs();
    const fetchOptions = { cache: "no-store", headers: { "Cache-Control": "no-store" } };

    const response = await fetchWithTimeout(
      SERVICE_STATUS_ENDPOINT,
      fetchOptions,
      timeoutMs,
      `service status request timed out after ${timeoutMs}ms`,
    );
    if (!response.ok) {
      throw new Error(`service status HTTP ${response.status}`);
    }
    return response.json();
  }

  async function fetchIncidentMonitoringPayload() {
    const timeoutMs = getEntityRequestTimeoutMs();
    const response = await fetchWithTimeout(
      INCIDENT_MONITORING_ENDPOINT,
      { cache: "no-store", headers: { "Cache-Control": "no-store" } },
      timeoutMs,
      `incident monitoring request timed out after ${timeoutMs}ms`,
    );
    if (response.status === 404) {
      return { unsupported: true, payload: null };
    }
    if (!response.ok) {
      throw new Error(`incident monitoring HTTP ${response.status}`);
    }
    return { unsupported: false, payload: await response.json() };
  }

  function shouldRefreshIncidentMonitoringSurface(appView = state.appView, settingsGroup = state.settingsGroup) {
    return appView === "overview" || (appView === "settings" && settingsGroup === "service");
  }

  export async function refreshIncidentMonitoringData(options = {}) {
    if (!shouldRefreshIncidentMonitoringSurface() && options.prefetchOverview !== true) {
      return false;
    }
    const force = options.force === true;
    const now = Date.now();
    if (state.incidentMonitoringFetchPromise) {
      return state.incidentMonitoringFetchPromise;
    }
    if (!force && state.incidentMonitoringUnsupported) {
      return false;
    }
    if (!force && (now - Number(state.incidentMonitoringLastFetchAt || 0)) < INCIDENT_MONITORING_REFRESH_INTERVAL_MS) {
      return false;
    }

    const applyUpdate = (update) => {
      Object.assign(state, update);
      if (update.changed) syncInstallationMonitoringDetailsState(getInstallationMonitoringModel());
      return update.changed;
    };
    const request = (async () => {
      try {
        const result = await fetchIncidentMonitoringPayload();
        return applyUpdate(result.unsupported
          ? getIncidentMonitoringUnsupportedUpdate(state)
          : getIncidentMonitoringSuccessUpdate(state, result.payload));
      } catch (error) {
        return applyUpdate(getIncidentMonitoringFailureUpdate(state, error));
      }
    })();
    state.incidentMonitoringFetchPromise = request;

    try {
      return await request;
    } finally {
      if (state.incidentMonitoringFetchPromise === request) {
        state.incidentMonitoringFetchPromise = null;
      }
    }
  }

  export function getDecisionLogSignature(payload = {}) {
    const events = Array.isArray(payload.events) ? payload.events : [];
    const buckets = Array.isArray(payload.buckets) ? payload.buckets : [];
    const firstEvent = events[0] || {};
    const lastEvent = events[events.length - 1] || {};
    const lastBucket = buckets[buckets.length - 1] || {};
    return [
      payload?.meta?.event_count ?? events.length,
      payload?.meta?.dropped_count ?? 0,
      events.length,
      firstEvent.seq ?? "",
      lastEvent.seq ?? "",
      lastEvent.uptime_s ?? "",
      payload?.meta?.boot_epoch_s ?? "",
      firstEvent.epoch_s ?? "",
      lastEvent.epoch_s ?? "",
      buckets.length,
      lastBucket.hour_start_uptime_s ?? "",
      lastBucket.hour_start_epoch_s ?? "",
      lastBucket.source ?? "",
      lastBucket.attention_count ?? "",
      payload?.meta?.flash_write_count ?? "",
    ].join("|");
  }

  export async function refreshDecisionLogData(options = {}) {
    if (state.appView !== "control") {
      return false;
    }
    const force = options.force === true;
    const now = Date.now();
    if (state.decisionLogFetchPromise) {
      return state.decisionLogFetchPromise;
    }
    if (!force && (state.decisionLog || state.decisionLogError) &&
        (now - Number(state.decisionLogLastFetchAt || 0)) < DECISION_LOG_REFRESH_INTERVAL_MS) {
      return false;
    }

    state.decisionLogFetchPromise = (async () => {
      const payload = await downloadDecisionLog(DECISION_LOG_ENDPOINT, {
        requestTimeoutMs: getEntityRequestTimeoutMs(),
        shouldContinue: () => state.appView === "control",
      });
      const events = Array.isArray(payload?.events) ? payload.events : [];
      if (!payload?.ok || !Array.isArray(payload?.events)) {
        throw new Error("decision log response mist events");
      }
      const signature = getDecisionLogSignature(payload);
      const changed = state.decisionLogError !== "" || state.decisionLogSignature !== signature || !state.decisionLog;
      state.decisionLog = {
        ...payload,
        events,
        buckets: Array.isArray(payload.buckets) ? payload.buckets : [],
      };
      state.decisionLogError = "";
      state.decisionLogSignature = signature;
      state.decisionLogLastFetchAt = Date.now();
      return changed;
    })();

    try {
      return await state.decisionLogFetchPromise;
    } catch (error) {
      if (error.name === "AbortError") return false;
      const nextError = error.message || String(error);
      const changed = Boolean(state.decisionLog) || state.decisionLogError !== nextError;
      state.decisionLog = null;
      state.decisionLogError = nextError;
      state.decisionLogSignature = "";
      state.decisionLogLastFetchAt = Date.now();
      return changed;
    } finally {
      state.decisionLogFetchPromise = null;
    }
  }

  function clearSnapshotReadings() {
    // Never combine a new service snapshot with old flow or timer values.
    delete state.entities.hp1DisplayFlow;
    delete state.entities.hp2DisplayFlow;
    delete state.entities.warmupStatus;
    delete state.entities.warmupElapsed;
  }

  export function mergeServiceStatusPayload(payload = {}) {
    const entities = payload?.entities && typeof payload.entities === "object" ? payload.entities : {};
    clearSnapshotReadings();
    Object.entries(entities).forEach(([key, entity]) => {
      if (!SERVICE_STATUS_ENTITY_KEYS.has(key)) {
        return;
      }
      if (state.optionalMissingEntities) {
        delete state.optionalMissingEntities[key];
      }
      state.entities[key] = mergeEntityPayload(key, state.entities[key], entity);
    });
  }

  let serviceReadSequence = 0;
  let appliedServiceRead = 0;

  export async function refreshServiceStatusEntities(keys) {
    if (!keys.length) {
      return { ok: true, message: "" };
    }
    const read = ++serviceReadSequence;
    try {
      const payload = await fetchServiceStatusPayload();
      if (read < appliedServiceRead) return { ok: true, message: "" };
      appliedServiceRead = read;
      mergeServiceStatusPayload(payload);
      state.lastEntityResponseAt = Date.now();
      return { ok: true, message: "" };
    } catch (error) {
      if (read < appliedServiceRead) return { ok: true, message: "" };
      appliedServiceRead = read;
      clearSnapshotReadings();
      return { ok: false, message: error.message || String(error) };
    }
  }

  let entityWriteRevision = 0;
  let overrideReadSequence = 0;
  let appliedOverrideRead = 0;

  export function getEntityWriteRevision() {
    return entityWriteRevision;
  }

  export function beginEntityWriteAction() {
    invalidateHouseLearningShadow();
    return ++entityWriteRevision;
  }

  export function isEntityWriteActionCurrent(revision) {
    return revision === entityWriteRevision;
  }

  let busyWriteRevision = 0;

  export function startEntityWriteAction(action) {
    const revision = beginEntityWriteAction();
    busyWriteRevision = revision;
    state.busyAction = action;
    return revision;
  }

  export function ownsBusyAction(revision, action) {
    return busyWriteRevision === revision && state.busyAction === action;
  }

  function controlErrorGuard() {
    const previousControlError = state.controlError;
    const writeRevision = entityWriteRevision;
    const learningRequestId = state.houseLearningRequestId;
    const learningSwitchBusy = state.busyAction === "switch-houseLearningEnabled";
    const weatherRevision = state.weatherConfigRevision;
    const weatherWriteBusy = ["switch-weatherEnabled", "save-weatherLocation"].includes(state.busyAction);
    return () => !learningSwitchBusy && state.busyAction !== "switch-houseLearningEnabled"
      && !weatherWriteBusy && weatherRevision === state.weatherConfigRevision
      && writeRevision === entityWriteRevision && learningRequestId === state.houseLearningRequestId
      && state.controlError === previousControlError;
  }

  export async function refreshEntities(keys, detail = "state", options = {}) {
    const { signal } = options;
    if (signal?.aborted) throw signal.reason;
    const now = Date.now();
    const canUpdateControlError = controlErrorGuard();
    const writeRevision = entityWriteRevision;
    const defrostRecoverySwitchBusy = state.busyAction === "switch-phDefrostRecoveryEnabled";
    const pt1000SwitchBusy = state.busyAction === "switch-pt1000IgnoreFaults";
    const overrideWriteBusy = state.controlModeOverrideBusy;
    const overrideWriteRevision = state.controlModeOverrideRevision;
    const overrideRead = keys.includes("controlModeOverride") ? ++overrideReadSequence : 0;
    const timeWriteRevision = state.timeWriteRevision;
    const frequencyRangeWriteRevision = state.frequencyRangeWriteRevision;
    const savingFrequencyRange = state.savingFrequencyRange;
    const weatherRevision = state.weatherConfigRevision;
    const weatherWriteBusy = ["switch-weatherEnabled", "save-weatherLocation"].includes(state.busyAction);
    const learningRequestId = state.houseLearningRequestId;
    const learningSwitchBusy = state.busyAction === "switch-houseLearningEnabled";
    const performancePromptWriteRevision = state.performanceTelemetryPromptWriteRevision;
    const forceMissing = options.forceMissing === true;
    const refreshKeys = keys.filter((key) =>
      forceMissing || SERVICE_STATUS_ENTITY_KEYS.has(key) || !isKnownOptionalMissingEntity(key, now)
    );
    if (!refreshKeys.length) {
      return;
    }
    const serviceStatusKeys = refreshKeys.filter((key) => SERVICE_STATUS_ENTITY_KEYS.has(key));
    const regularKeys = refreshKeys.filter((key) => !SERVICE_STATUS_ENTITY_KEYS.has(key));
    const serviceStatusResult = await refreshServiceStatusEntities(serviceStatusKeys);
    const entityRefreshKeys = serviceStatusResult.ok
      ? regularKeys
      : [...regularKeys, ...serviceStatusKeys.filter(key => key !== "hp1DisplayFlow" && key !== "hp2DisplayFlow")];
    if (!entityRefreshKeys.length) {
      applyDerivedState();
      syncInstallationMonitoringDetailsState(getInstallationMonitoringModel());
      if (!state.busyAction) noteEntityRefreshSuccess();
      if (canUpdateControlError()) state.controlError = "";
      return;
    }

    const requestedConcurrency = Number(options.concurrency);
    const concurrency = Number.isFinite(requestedConcurrency) && requestedConcurrency > 0
      ? Math.floor(requestedConcurrency)
      : ENTITY_REFRESH_CONCURRENCY;
    const chunks = buildBulkEntityChunks(entityRefreshKeys, detail);
    const chunkConcurrency = Math.max(1, Math.min(concurrency, ENTITY_REFRESH_CONCURRENCY));
    const results = [];
    for (let index = 0; index < chunks.length; index += chunkConcurrency) {
      if (signal?.aborted) throw signal.reason;
      const batch = chunks.slice(index, index + chunkConcurrency);
      const batchResults = await Promise.allSettled(
        batch.map(async (chunk) => ({ chunk, payload: await fetchBulkEntityChunk(chunk, undefined, signal) }))
      );
      if (signal?.aborted) throw signal.reason;
      results.push(...batchResults);
    }

    if (results.some((result) => result.status === "fulfilled")) {
      state.lastEntityResponseAt = Date.now();
    }

    let firstError = "";
    results.forEach((result, index) => {
      if (result.status !== "fulfilled") {
        if (chunks[index].keys.includes("pt1000IgnoreFaults") && !pt1000SwitchBusy
            && state.busyAction !== "switch-pt1000IgnoreFaults" && writeRevision === entityWriteRevision) {
          delete state.entities.pt1000IgnoreFaults;
        }
        const message = result.reason.message || String(result.reason);
        if (!firstError) {
          firstError = message;
        }
        return;
      }

      const { chunk, payload } = result.value;
      const entities = payload?.entities && typeof payload.entities === "object" ? payload.entities : {};
      const missing = new Set(Array.isArray(payload?.missing) ? payload.missing : []);

      chunk.keys.forEach((key) => {
        // A poll started before/during a prompt write must not restore unhandled consent.
        if (["performanceTelemetryEnabled", "performanceTelemetryChoiceConfigured", "performanceTelemetryPromptHandled"].includes(key)
            && (state.performanceTelemetryPromptBusy || state.performanceTelemetryPromptWriteRevision !== performancePromptWriteRevision)) return;
        if (key === "houseLearningEnabled"
            && (learningSwitchBusy || state.busyAction === "switch-houseLearningEnabled"
              || learningRequestId !== state.houseLearningRequestId)) return;
        if (["weatherEnabled", "weatherLocation", "weatherStatus"].includes(key)
            && (weatherWriteBusy || ["switch-weatherEnabled", "save-weatherLocation"].includes(state.busyAction)
              || weatherRevision !== state.weatherConfigRevision)) return;
        if (key === "phDefrostRecoveryEnabled"
            && (defrostRecoverySwitchBusy || state.busyAction === "switch-phDefrostRecoveryEnabled"
              || writeRevision !== entityWriteRevision)) return;
        if (key === "pt1000IgnoreFaults"
            && (pt1000SwitchBusy || state.busyAction === "switch-pt1000IgnoreFaults"
              || writeRevision !== entityWriteRevision)) return;
        if (key === "controlModeOverride"
            && (overrideWriteBusy || state.controlModeOverrideBusy
              || overrideWriteRevision !== state.controlModeOverrideRevision || overrideRead < appliedOverrideRead)) return;
        // A poll started before/during a time write must not restore the old time.
        if (ENTITY_DEFS[key]?.domain === "time"
            && (state.savingTimeFields.has(key) || state.timeWriteRevision !== timeWriteRevision)) return;
        if ((savingFrequencyRange || state.frequencyRangeWriteRevision !== frequencyRangeWriteRevision)
            && /^hp[12]Exclude(?:Scope|MinHz|MaxHz)$/.test(key)) return;
        if (Object.prototype.hasOwnProperty.call(entities, key)) {
          if (state.optionalMissingEntities) {
            delete state.optionalMissingEntities[key];
          }
          let incoming = entities[key];
          if (options.readback) options.readback[key] = incoming?.value ?? incoming?.state;
          if (key === "pt1000IgnoreFaults") {
            const value = parseBinaryEntityState(incoming);
            const stateValue = incoming?.state == null ? value : parseBinaryEntityState({ state: incoming.state });
            if (value === null || stateValue !== value || missing.has(key)) {
              delete state.entities[key];
              if (!firstError) firstError = t("entitySync.missingBulkField", { name: ENTITY_DEFS[key].name });
              return;
            }
            incoming = { ...incoming, value, state: value ? "ON" : "OFF" };
          }
          if (key === "controlModeOverride") {
            const value = incoming?.value ?? incoming?.state;
            if (typeof value !== "string" || !value) return;
            appliedOverrideRead = overrideRead;
            state.unconfirmedControlModeOverride = "";
            incoming = { ...incoming, value, state: value };
          }
          state.entities[key] = mergeEntityPayload(key, state.entities[key], incoming);
          return;
        }

        const entity = ENTITY_DEFS[key];
        if (key === "pt1000IgnoreFaults") delete state.entities[key];
        if (entity?.optional) {
          if (missing.has(key)) {
            if (key === "phDefrostRecoveryEnabled") delete state.entities[key];
            markOptionalMissingEntity(key, now);
          }
        } else if (!firstError) {
          firstError = t("entitySync.missingBulkField", { name: entity?.name || key });
        }
      });
    });

    applyDerivedState();
    syncInstallationMonitoringDetailsState(getInstallationMonitoringModel());
    if (firstError) {
      noteEntityRefreshFailure(firstError);
      const message = t("entitySync.refreshIncomplete", { error: firstError });
      if (canUpdateControlError()) state.controlError = state.deviceReconnectMode ? "" : message;
      if (options.requireComplete) throw new Error(message);
    } else {
      if (!state.busyAction) noteEntityRefreshSuccess();
      if (canUpdateControlError()) state.controlError = "";
    }
  }

  export function mergeEntityPayload(key, previous = {}, payload = {}) {
    const next = {
      ...(previous || {}),
      ...(payload || {}),
    };
    if (key === "weatherStatus") {
      next.consent_state = typeof payload?.value === "string" ? payload.consent_state : null;
      if (next.consent_state === "off") state.weatherOptOutUnconfirmed = false;
      if (previous?.consent_state !== next.consent_state) invalidateWeatherForecast();
    }
    if (previous && (key === "weatherLocation" || key === "weatherEnabled")
        && (next.value !== previous.value || next.save_request !== previous.save_request
          || next.save_status !== previous.save_status)) invalidateWeatherForecast();
    if (key === "firmwareUpdate") {
      // Revision is live confirmation metadata, never a cached capability from older firmware.
      next.manifest_revision = payload?.manifest_revision;
    }
    const isSelect = ENTITY_DEFS[key]?.domain === "select";
    if (!isSelect) {
      return next;
    }

    if (!String(payload.state ?? "").trim() && String(previous?.state ?? "").trim()) {
      next.state = previous.state;
    }
    if (!String(payload.value ?? "").trim() && String(previous?.value ?? "").trim()) {
      next.value = previous.value;
    }
    if (!Array.isArray(payload.option) && Array.isArray(previous?.option)) {
      next.option = previous.option;
    }
    if (!Array.isArray(payload.options) && Array.isArray(previous?.options)) {
      next.options = previous.options;
    }
    return next;
  }

  export function applyDerivedState() {
    state.complete = getSetupCompleteState();
    state.stage = state.complete === true ? t("common.done") : state.complete === false ? "Quick Start" : t("common.loading");
    state.summary = renderAppSummary();
    if (state.appView === "diagnosis" && !isTrendHistoryEnabled()) {
      setAppView(getDefaultAppView(), { syncMode: "replace", forceSync: true });
    }
    if (state.appView === "chill" && !isChillViewAllowed()) {
      setAppView(getDefaultAppView(), { syncMode: "replace", forceSync: true });
    }
    if (!state.appView) {
      setAppView(getUrlAppView() || getDefaultAppView(), { syncMode: "replace", forceSync: true });
    }
  }

  const LEARNING_VIEW_KEYS = [
    ...LEARNING_STORAGE_KEYS,
    "houseColdTemp", "houseOutdoorMax", "housePower",
    "outsideTempSelected",
    "hp1WaterIn", "hp1WaterOut", "hp2WaterIn", "hp2WaterOut", "weatherLocation", "weatherEnabled", "weatherStatus",
  ];

  export function getInitialPrimeKeys() {
    const base = getPrimeBaseKeys();
    if (state.appView === "learning") return [...new Set([...base, ...LEARNING_VIEW_KEYS])];
    if (state.appView === "settings") {
      return [...new Set([...base, ...getSettingsGroupHydrationKeys()])];
    }
    if (state.appView === "energy" || state.appView === "results") {
      return getOverviewLikeHydrationKeys(state.appView, { forceFast: true });
    }
    if (state.appView === "overview" || state.appView === "diagnosis") {
      return getOverviewLikeHydrationKeys(state.appView, { forceFast: true });
    }
    if (state.appView === "chill") return [...new Set([...base, ...CHILL_VIEW_KEYS])];
    return [...new Set(base)];
  }

  export function getDeferredPrimeKeys(initialKeys = []) {
    const initial = new Set(initialKeys);
    const fullKeys = state.appView === "settings"
      ? getSettingsGroupHydrationKeys()
      : state.appView === "overview" || state.appView === "control" || state.appView === "diagnosis"
        ? [...new Set([...getOverviewLikeHydrationKeys(state.appView, { includeBulk: true }), ...FIRMWARE_ENTITY_KEYS])]
        : state.appView === "energy" || state.appView === "results"
        ? [...new Set([...getOverviewLikeHydrationKeys(state.appView, { forceFast: true }), ...FIRMWARE_ENTITY_KEYS])]
        : state.appView === "chill"
        ? [...new Set([...getPrimeBaseKeys(), ...CHILL_VIEW_KEYS])]
        : [...new Set(["setupComplete", "strategy", ...HEADER_ENTITY_KEYS])];
    return fullKeys.filter((key) => !initial.has(key));
  }

  export function isBulkEntitySyncDue(now = Date.now(), options = {}) {
    if (options.forceBulk === true) {
      return true;
    }
    return (now - Number(state.lastBulkEntitySyncAt || 0)) >= BULK_POLL_INTERVAL_MS;
  }

  // The Chill tab polls state only; its sliders need min/max/unit once, which later
  // state-only merges keep.
  export function isChillNumberMetadataMissing() {
    return CHILL_SLOT_CONFIGS.some((panel) => state.entities[panel.keys.setpoint]
      && state.entities[panel.keys.setpoint].min_value === undefined);
  }

  export async function syncEntities(options = {}) {
    if (state.loadingEntities || state.draggingCurveKey || state.busyAction || state.settingsInteractionLock) {
      return;
    }
    if (state.updateInstallBusy || isFirmwareOtaQuietActive()) {
      state.pendingEntitySyncOptions = null;
      return;
    }
    if (state.focusedField && state.appView !== "settings") {
      return;
    }
    if (state.entitySyncInFlight) {
      queuePendingEntitySyncOptions(options);
      return;
    }

    const now = Date.now();
    if (document.hidden && (now - Number(state.lastEntitySyncAttemptAt || 0)) < HIDDEN_POLL_INTERVAL_MS) {
      return;
    }

    const canUpdateControlError = controlErrorGuard();
    const appView = state.appView;
    const isPrefetchOverview = options.prefetchView === "overview" && !options.forceBulk && appView === "settings";
    const syncView = isPrefetchOverview ? "overview" : appView;
    const quickStartModalVisible = state.quickStartModalOpen
      && (state.complete !== true || state.quickStartModalMode === "generation");
    const usageTelemetryPreviewSurface = syncView === "settings"
      && state.settingsGroup === "sharing"
      && !quickStartModalVisible
      ? "settings-sharing"
      : "";
    const shouldCaptureUsageTelemetryPreview = Boolean(usageTelemetryPreviewSurface)
      && state.usageTelemetryPreviewSurface !== usageTelemetryPreviewSurface;
    if (!usageTelemetryPreviewSurface && state.usageTelemetryPreviewSurface === "settings-sharing") {
      state.usageTelemetryPreviewSurface = "";
    }
    const usageTelemetryPreviewKeys = shouldCaptureUsageTelemetryPreview
      ? USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS
      : [];
    const isOverviewLike = syncView === "overview" || syncView === "control" || syncView === "diagnosis" ||
      syncView === "energy" || syncView === "results";
    const usesOverviewBulkSync = syncView === "overview" || syncView === "control";
    const forceFast = options.forceFast === true && !options.forceBulk;
    const isBulkDue = !forceFast && !isPrefetchOverview && isBulkEntitySyncDue(now, options);
    const isStaticDue = (now - Number(state.lastStaticEntitySyncAt || 0)) >= STATIC_POLL_INTERVAL_MS;
    const staticKeys = isStaticDue || state.updateInstallBusy || state.updateInstallPhaseHint
      ? FIRMWARE_ENTITY_KEYS
      : [];
    const quickStartFlowSourceKeys = quickStartModalVisible && state.currentStep === "flow-source"
      ? QUICK_START_FLOW_SOURCE_KEYS
      : [];
    const quickStartSetupKeys = quickStartModalVisible && state.currentStep === "setup"
      ? FIRMWARE_MODAL_KEYS
      : [];
    const quickStartThermostatSourceKeys = quickStartModalVisible && state.currentStep === "thermostat-source"
      ? QUICK_START_THERMOSTAT_SOURCE_KEYS
      : [];
    const quickStartGenerationKeys = quickStartModalVisible
      && (state.currentStep === "generation" || state.currentStep === "confirm")
      ? ODU_GENERATION_STATUS_KEYS
      : [];
    const settingsStorageKeys = shouldRefreshSettingsStorageForCurrentSurface()
      ? getSettingsStorageRefreshKeys()
      : [];
    const keys = isPrefetchOverview
      ? [
          ...FAST_OVERVIEW_KEYS,
          ...HEADER_ENTITY_KEYS,
          "setupComplete",
          ...staticKeys,
        ]
      : isOverviewLike
      ? [
          ...getOverviewLikeHydrationKeys(syncView, { forceFast, includeBulk: isBulkDue }),
          ...staticKeys,
        ]
      : appView === "learning"
        ? ["setupComplete", ...HEADER_ENTITY_KEYS, ...LEARNING_VIEW_KEYS, ...staticKeys]
      : appView === "settings"
        ? [...new Set([
            ...getSettingsGroupHydrationKeys(),
            ...settingsStorageKeys,
            ...usageTelemetryPreviewKeys,
            ...staticKeys,
          ])]
      : appView === "chill"
        ? [...new Set([...getPrimeBaseKeys(), ...CHILL_VIEW_KEYS, ...staticKeys])]
        : isBulkDue
          ? [
              "setupComplete",
              ...staticKeys,
              ...HEADER_ENTITY_KEYS,
              "strategy",
              ...LIMIT_KEYS,
              ...FLOW_SETTING_KEYS,
              ...(isCurveMode() ? CURVE_POINTS.map((point) => point.key) : POWER_HOUSE_KEYS),
            ]
          : ["setupComplete", ...HEADER_ENTITY_KEYS, "strategy", ...staticKeys];
    const generationBefore = ODU_GENERATION_STATUS_KEYS.map(getEntityValue).join();
    if (state.systemModal === "silent-settings" || (quickStartModalVisible && state.currentStep === "silent")) {
      keys.push(...FREQUENCY_CAP_KEYS, ...FREQUENCY_MINIMUM_KEYS, ...AUTOMATIC_FREQUENCY_TABLE_KEYS);
    }

    state.entitySyncInFlight = true;
    state.lastEntitySyncAttemptAt = now;
    try {
      let usageTelemetryPreviewChanged = false;
      const reconnectModeBefore = state.deviceReconnectMode;
      const systemModalBefore = state.systemModal;
      const probe = shouldRefreshConnectivityProbe(now, options)
        ? await refreshConnectivityProbe()
        : { ok: true, message: "" };
      if (!probe.ok) {
        noteEntityRefreshFailure(probe.message);
        if (!isPrefetchOverview) {
          render();
        }
        return;
      }
      await refreshEntities([...new Set([...keys, ...(state.ota.wait || state.restartRefresh.wait ? ["uptime", "projectVersionText"] : []), ...quickStartSetupKeys, ...quickStartFlowSourceKeys, ...quickStartThermostatSourceKeys, ...quickStartGenerationKeys])], isPrefetchOverview ? "state" : appView === "settings" || quickStartSetupKeys.length || (appView === "chill" && isChillNumberMetadataMissing()) ? "all" : "state", {
        concurrency: forceFast && isOverviewLike ? FAST_VIEW_ENTITY_REFRESH_CONCURRENCY : ENTITY_REFRESH_CONCURRENCY,
      });
      state.lastFastEntitySyncAt = Date.now();
      patchFrequencyLimitWarnings();
      if (isBulkDue && usesOverviewBulkSync && !isPrefetchOverview) {
        state.lastBulkEntitySyncAt = state.lastFastEntitySyncAt;
      }
      if (staticKeys.length) {
        state.lastStaticEntitySyncAt = state.lastFastEntitySyncAt;
      }
      if (isPrefetchOverview) {
        await refreshIncidentMonitoringData({ prefetchOverview: true });
        return;
      }
      if (shouldCaptureUsageTelemetryPreview
        && state.appView === "settings"
        && state.settingsGroup === "sharing"
        && !quickStartModalVisible) {
        const [mqttEnabled, cloudEnabled] = await Promise.all([
          loadUsageTelemetryPreviewMqttEnabled(),
          loadUsageTelemetryPreviewCloudEnabled(),
        ]);
        if (state.appView === "settings"
          && state.settingsGroup === "sharing"
          && !(state.quickStartModalOpen
            && (state.complete !== true || state.quickStartModalMode === "generation"))) {
          captureUsageTelemetryPreview(usageTelemetryPreviewSurface, { mqttEnabled, cloudEnabled });
          usageTelemetryPreviewChanged = true;
        }
      }
      if (isOverviewLike && !state.overviewMetadataHydrated && !state.overviewMetadataHydrating) {
        void hydrateOverviewMetadata();
      }
      const reconnectChanged = reconnectModeBefore !== state.deviceReconnectMode;
      const incidentMonitoringChanged = shouldRefreshIncidentMonitoringSurface(syncView, state.settingsGroup)
        ? await refreshIncidentMonitoringData({ force: options.forceIncidentMonitoring === true })
        : false;
      const shouldDeferSupplementary = forceFast && isOverviewLike;
      const trendChanged = shouldDeferSupplementary
        ? false
        : syncView === "overview" || syncView === "control" || syncView === "diagnosis"
          ? await refreshTrendHistoryData()
          : false;
      const energyHistoryChanged = shouldDeferSupplementary
        ? false
        : state.appView === "results"
          ? await refreshEnergyHistoryData()
          : false;
      const decisionLogChanged = syncView === "control"
        ? await refreshDecisionLogData({ force: options.forceDecisionLog === true })
        : false;
      const settingsStorageChanged = shouldDeferSupplementary
        ? false
        : shouldRefreshSettingsStorageForCurrentSurface()
          ? (await Promise.all([
              refreshTrendHistoryMetadata(),
              hasEntity("decisionLogHistoryEnabled") ? refreshDecisionLogStorageMetadata() : false,
              refreshEnergyHistoryData({ metaOnly: true }),
            ])).some(Boolean)
          : false;
      const authChanged = shouldDeferSupplementary || !shouldRefreshAuthStatusForCurrentSurface() ? false : await refreshAuthStatus();
      const apiSecurityChanged = shouldDeferSupplementary || !shouldRefreshApiSecurityStatusForCurrentSurface() ? false : await refreshApiSecurityStatus();
      const mqttChanged = shouldDeferSupplementary || !shouldRefreshMqttStatusForCurrentSurface()
        ? false
        : await refreshMqttStatus({ force: state.systemModal === "mqtt-sensors" });
      const cloudChanged = shouldDeferSupplementary || !shouldRefreshCloudStatusForCurrentSurface()
        ? false
        : await refreshCloudStatus();
      if (!shouldDeferSupplementary && shouldRefreshOduEepromDumpSurface()) {
        await refreshOduEepromDumpStatuses();
      }
      if (!shouldDeferSupplementary && shouldRefreshOduDefrostSurface()) {
        await refreshOduDefrostStatuses();
      }
      if (!shouldDeferSupplementary && shouldRefreshOduRuntimeFrequencySurface()) {
        await refreshOduRuntimeFrequencyStatuses();
      }
      if (!shouldDeferSupplementary && shouldRefreshWeatherForecast()) void refreshWeatherForecast();
      if (!shouldDeferSupplementary && shouldRefreshHouseLearningStatusSurface()) {
        await refreshHouseLearningStatus();
      }
      if (!shouldDeferSupplementary && shouldRefreshOduSettingsSurface()) {
        await refreshOduSettingsStatuses();
      }
      syncPerformanceTelemetryPrompt();
      if (systemModalBefore !== state.systemModal) {
        render();
        return;
      }
      const nextHeaderSignature = getHeaderRenderSignature();
      if (shouldDeferSupplementary) {
        schedulePrimeSupplementaryData(getSupplementaryPrimeDelayMs(syncView));
      }
      if (generationBefore !== ODU_GENERATION_STATUS_KEYS.map(getEntityValue).join()) {
        render();
        return;
      }
      if (reconnectChanged) {
        render();
        return;
      }
      if (usageTelemetryPreviewChanged) {
        render();
        return;
      }
      if (incidentMonitoringChanged && state.appView === "settings" && state.settingsGroup === "service") {
        if (state.focusedField) {
          state.incidentMonitoringRenderPending = true;
        } else {
          state.incidentMonitoringRenderPending = false;
          render();
        }
        return;
      }
      if (trendChanged && state.appView === "diagnosis" && !state.root?.querySelector(".oq-overview-trends")) {
        render();
        return;
      }
      if (energyHistoryChanged && state.appView === "results" && !state.root?.querySelector(".oq-energy-history")) {
        render();
        return;
      }
      if (decisionLogChanged && state.appView === "control") {
        if (!patchControlReplayDom()) {
          render();
        }
        return;
      }
      if (settingsStorageChanged && state.appView === "settings") {
        render();
        return;
      }
      if (authChanged && (state.systemModal === "login" || isAccessSettingsGroupActive())) {
        render();
        return;
      }
      if (apiSecurityChanged && state.appView === "settings") {
        render();
        return;
      }
      if (state.systemModal === "mqtt-sensors") {
        const nextMqttSensorsSignature = getMqttSensorsModalRenderSignature();
        if (nextMqttSensorsSignature !== state.mqttSensorsModalRenderSignature) {
          render();
        }
        return;
      }
      if ((mqttChanged || cloudChanged) && state.appView === "settings") {
        render();
        return;
      }
      const hasOpenOverlay = Boolean(state.updateModalOpen || state.systemModal || state.interfacePanelOpen);
      if (nextHeaderSignature !== state.headerRenderSignature) {
        if (hasOpenOverlay && patchHeaderDom()) {
          state.headerRenderSignature = nextHeaderSignature;
        } else {
          render();
          return;
        }
      } else {
        patchHeaderDom();
      }
      const hasLearningStorageDialog = state.systemModal === "history-storage"
        && (state.settingsStoragePage === "learning-data" || state.settingsStoragePage === "measurement-archive");
      if (state.appView === "settings" && (hasLearningStorageDialog
        || String(state.systemModal || "").startsWith("service-task-") || state.systemModal === "water-sensor-corrections")) {
        const nextSettingsSignature = getSettingsRenderSignature();
        if (nextSettingsSignature !== state.settingsRenderSignature) {
          render();
        }
        return;
      }
      if (hasOpenOverlay) {
        if (state.systemModal === "silent-settings" && !state.focusedField
          && FREQUENCY_CAP_KEYS.some((key) => state.entities[key] && !state.root?.querySelector(`[data-oq-field="${key}"]`))) {
          render();
        }
        return;
      }
      if (state.appView === "settings") {
        if (state.warmupSettingsRenderPending
            && (state.warmupSettingsPointerActive || document.activeElement?.closest?.("button, [data-oq-action]"))) return;
        const nextSettingsSignature = getSettingsRenderSignature();
        if (nextSettingsSignature !== state.settingsRenderSignature) {
          if (!state.focusedField) {
            render();
            return;
          }
        }
        if (!patchSettingsDom()) {
          if (!state.focusedField) {
            render();
          }
          return;
        }
        if (state.focusedField && !state.warmupSettingsRenderPending) {
          state.settingsRenderSignature = nextSettingsSignature;
        }
        return;
      }
      if (state.appView === "learning") {
        if (!patchLearningDom()) render();
        return;
      }
      if (state.appView === "diagnosis") {
        if (!patchDiagnosisDom()) {
          render();
        }
        return;
      }
      if (state.appView === "control") {
        if (!patchControlReplayDom()) {
          render();
        }
        return;
      }
      if (state.appView === "energy") {
        if (!patchEnergyDom()) {
          render();
        }
        return;
      }
      if (state.appView === "results") {
        if (!patchResultsDom()) {
          render();
        }
        return;
      }
      if (!patchOverviewDom()) {
        render();
      }
    } catch (error) {
      if (!isPrefetchOverview && canUpdateControlError()) {
        state.controlError = t("entitySync.statusLoadFailed", { error: error.message });
        render();
      }
    } finally {
      state.entitySyncInFlight = false;
      const pendingOptions = state.pendingEntitySyncOptions;
      state.pendingEntitySyncOptions = null;
      if (pendingOptions) {
        window.setTimeout(() => {
          void syncEntities(pendingOptions);
        }, 0);
      }
      if (forceFast && usesOverviewBulkSync && !isPrefetchOverview && !pendingOptions && isBulkEntitySyncDue(Date.now())) {
        window.setTimeout(() => {
          void syncEntities({ forceBulk: true });
        }, OVERVIEW_BULK_FOLLOWUP_DELAY_MS);
      }
    }
  }
