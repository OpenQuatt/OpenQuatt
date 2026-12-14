import { SETTINGS_GROUP_IDS, SETTINGS_GROUPS } from "./config.js";
import { readHouseLearningChartPreferences } from "./house-learning-chart-preferences.js";
import { createDiagnosticsState, createFirmwareState, createHistoryState, createMotionState, createSecurityState, createSettingsState } from "./state-slices.js";

export const DEFAULT_TREND_WINDOW_HOURS = 24;
export const TREND_WINDOW_HOURS_OPTIONS = [3, 12, 24, 72, 168, 336, 720];
const QUICK_START_SETUP_INSTALL_STORAGE_KEY = "oq-quickstart-setup-install";
const QUICK_START_SETUP_INSTALL_STATUSES = new Set(["pending", "successful-phase", "complete", "skipped"]);

// Keep the last snapshot for this page if storage is blocked. A failed write
// must also take precedence over a readable but older session record.
let installSnapshot = null;
let installLocalOnly = false;

export function getStoredQuickStartSetupInstall() {
  if (!installLocalOnly) {
    try {
      installSnapshot = window.sessionStorage.getItem(QUICK_START_SETUP_INSTALL_STORAGE_KEY);
    } catch (_error) {
      // Retain the snapshot until storage becomes readable again.
    }
  }
  try {
    const value = JSON.parse(installSnapshot || "null");
    const targetTopology = String(value?.targetTopology || "");
    const targetConnection = String(value?.targetConnection || "");
    const targetChannel = String(value?.targetChannel || "");
    const sourceTopology = String(value?.sourceTopology || "");
    const sourceConnection = String(value?.sourceConnection || "");
    const sourceChannel = String(value?.sourceChannel || "");
    const sourceVersion = String(value?.sourceVersion || "");
    const status = String(value?.status || "");
    const targetChannelValid = status === "skipped"
      ? Boolean(targetChannel)
      : targetChannel === "main";
    if (!QUICK_START_SETUP_INSTALL_STATUSES.has(status)
      || !["single", "duo"].includes(targetTopology)
      || !["wifi", "eth"].includes(targetConnection)
      || !targetChannelValid) {
      return null;
    }
    const sourceValid = ["single", "duo"].includes(sourceTopology)
      && ["wifi", "eth"].includes(sourceConnection)
      && ["main", "dev"].includes(sourceChannel)
      && Boolean(sourceVersion);
    return {
      status,
      targetTopology,
      targetConnection,
      targetChannel,
      targetVersion: String(value?.targetVersion || ""),
      startedAt: Number.isFinite(Number(value?.startedAt)) ? Number(value.startedAt) : 0,
      ...(sourceValid ? { sourceTopology, sourceConnection, sourceChannel, sourceVersion } : {}),
    };
  } catch (_error) {
    return null;
  }
}

export function hasCompletedQuickStartSetupInstallFor(targetTopology, targetConnection) {
  const record = getStoredQuickStartSetupInstall();
  return Boolean(record)
    && (record.status === "complete" || record.status === "skipped")
    && (record.status === "skipped" || record.targetChannel === "main")
    && record.targetTopology === String(targetTopology || "")
    && record.targetConnection === String(targetConnection || "");
}

export function storeQuickStartSetupInstall(record) {
  installSnapshot = record ? JSON.stringify(record) : null;
  try {
    if (record) window.sessionStorage.setItem(QUICK_START_SETUP_INSTALL_STORAGE_KEY, installSnapshot);
    else window.sessionStorage.removeItem(QUICK_START_SETUP_INSTALL_STORAGE_KEY);
    installLocalOnly = false;
  } catch (_error) {
    installLocalOnly = true;
  }
}

export function clearQuickStartSetupInstall() {
  storeQuickStartSetupInstall(null);
}

const initialQuickStartSetupInstall = getStoredQuickStartSetupInstall();
const initialQuickStartSetupComplete = initialQuickStartSetupInstall?.status === "complete" || initialQuickStartSetupInstall?.status === "skipped";
const initialOverviewThemePreference = getStoredOverviewThemePreference();

export const state = {
  mounted: false,
  root: null,
  nativeApp: null,
  nativeFrontendLoaded: false,
  nativeFrontendLoading: false,
  pollTimer: null,
  supplementaryPrimeTimer: null,
  entitySyncInFlight: false,
  pendingEntitySyncOptions: null,
  lastEntitySyncAttemptAt: 0,
  lastFastEntitySyncAt: 0,
  lastBulkEntitySyncAt: 0,
  lastStaticEntitySyncAt: 0,
  lastAuthStatusRefreshAt: 0,
  loginAuthStatusPollTimer: null,
  lastApiSecurityStatusRefreshAt: 0,
  lastMqttStatusRefreshAt: 0,
  lastCloudStatusRefreshAt: 0,
  summary: "",
  stage: "",
  interfacePanelOpen: getStoredInterfacePanelOpen(),
  devPanelOpen: __OQ_PREVIEW__ && getStoredDevPanelOpen(),
  nativeOpen: getStoredSurface() === "native",
  currentStep: initialQuickStartSetupComplete ? "generation" : "setup",
  quickStartModalMode: "wizard",
  settingsGroup: getStoredSettingsGroup(),
  appView: "",
  // Last view opened per top-level tab group, such as Results or Diagnose under Charts.
  appViewGroupLast: {},
  learningPanel: "measurements",
  weatherConfigRevision: 0,
  weatherOptOutUnconfirmed: false,
  weatherForecast: null,
  weatherForecastError: "",
  weatherForecastIndex: null,
  weatherForecastHourlyOpen: false,
  overviewThemePreference: initialOverviewThemePreference,
  overviewTheme: resolveOverviewTheme(initialOverviewThemePreference),
  overviewThemeMedia: null,
  hpVisualMode: getStoredHpVisualMode(),
  hpLayoutMode: getStoredHpLayoutMode(),
  feedbackPosition: getStoredFeedbackPosition(),
  ...createHistoryState(getStoredTrendWindowHours()),
  deviceReconnectMode: "",
  deviceReconnectStartedAt: 0,
  deviceReconnectRecoveryStartedAt: 0,
  deviceReconnectRecoveryTimer: null,
  deviceReconnectLastError: "",
  // OTA refresh lifecycle: ok 0=unconfirmed, 1=accepted, 2=accepted with a later outage.
  ota: { on: false, ok: 0, id: null, wait: false, base: null },
  // Restart refresh lifecycle: ok 0=unconfirmed, 1=accepted, 2=outage observed after the request.
  restartRefresh: { on: false, ok: 0, id: null, wait: false, base: null },
  firmwareOtaQuietUntil: 0,
  firmwareOtaQuietTimer: null,
  entitySyncFailureCount: 0,
  lastEntitySyncAt: 0,
  lastEntitySyncSuccessAt: 0,
  lastEntityResponseAt: 0,
  overviewMetadataHydrated: false,
  overviewMetadataHydrating: false,
  busyAction: "",
  savingFrequencyRange: "",
  frequencyRangeWriteRevision: 0,
  controlError: "",
  controlNotice: "",
  // The previous value of the last plain settings write, offered as undo while its notice shows.
  settingsUndo: null,
  ...createDiagnosticsState(),
  ...createSettingsState(),
  ...readHouseLearningChartPreferences(),
  quickStartSetupUpdateComplete: initialQuickStartSetupComplete,
  updateModalOpen: false,
  systemModal: "",
  ...createSecurityState(),
  ...createFirmwareState(),
  ...createMotionState(getPrefersReducedMotion()),
};

export function invalidateHouseLearningShadow() {
  state.houseLearningShadowEpoch += 1;
  if (state.houseLearningShadowTimer != null) globalThis.window?.clearTimeout?.(state.houseLearningShadowTimer);
  state.houseLearningShadowTimer = null;
  if (state.houseLearningStatus?.shadow) state.houseLearningStatus.shadow = null;
  state.houseLearningLastFetchAt = 0;
}

export function restoreStoredQuickStartSetupInstall() {
  const record = getStoredQuickStartSetupInstall();
  if (!record || record.status === "complete" || record.status === "skipped") {
    return record;
  }
  state.updateInstallMode = "quickstart-setup";
  state.updateInstallTargetConnection = record.targetConnection;
  state.updateInstallTargetTopology = record.targetTopology;
  state.updateInstallTargetVersion = record.targetVersion;
  state.updateInstallSuccessfulPhaseObserved = record.status === "successful-phase";
  state.updateInstallResumedAfterReload = true;
  state.updateInstallPhaseHint = record.status === "successful-phase" ? "rebooting" : "starting";
  state.updateInstallProgressHint = record.status === "successful-phase" ? 100 : 0;
  state.quickStartSetupDraft = `${record.targetTopology}:${record.targetConnection}`;
  return record;
}

restoreStoredQuickStartSetupInstall();

export function getStoredOverviewThemePreference() {
  try {
    const stored = window.localStorage.getItem("oq-overview-theme");
    return stored === "light" || stored === "dark" ? stored : "auto";
  } catch (_error) {
    return "auto";
  }
}

export function getColorSchemeDarkMedia() {
  if (typeof window === "undefined" || typeof window.matchMedia !== "function") {
    return null;
  }
  try {
    return window.matchMedia("(prefers-color-scheme: dark)");
  } catch (_error) {
    return null;
  }
}

export function resolveOverviewTheme(preference) {
  if (preference === "light" || preference === "dark") {
    return preference;
  }
  return getColorSchemeDarkMedia()?.matches ? "dark" : "light";
}

export function getStoredInterfacePanelOpen() {
  return false;
}


export function getStoredSurface() {
  try {
    return window.localStorage.getItem("oq-active-surface") === "native" ? "native" : "app";
  } catch (_error) {
    return "app";
  }
}


export function getStoredDevPanelOpen() {
  if (!__OQ_PREVIEW__) {
    return false;
  }
  try {
    return window.localStorage.getItem("oq-dev-panel-open") === "true";
  } catch (_error) {
    return false;
  }
}


export function getStoredSettingsGroup() {
  try {
    const stored = window.localStorage.getItem("oq-settings-group");
    return SETTINGS_GROUP_IDS.has(stored) ? stored : SETTINGS_GROUPS[0].id;
  } catch (_error) {
    return SETTINGS_GROUPS[0].id;
  }
}


export function getStoredHpVisualMode() {
  try {
    return window.localStorage.getItem("oq-hp-visual-mode") === "compact" ? "compact" : "schematic";
  } catch (_error) {
    return "schematic";
  }
}


export function getStoredFeedbackPosition() {
  try {
    return window.localStorage.getItem("oq-feedback-position") === "bottom" ? "bottom" : "top";
  } catch (_error) {
    return "top";
  }
}


export function getStoredHpLayoutMode() {
  try {
    const stored = window.localStorage.getItem("oq-hp-layout-mode");
    return stored === "focus-hp1" || stored === "focus-hp2" ? stored : "equal";
  } catch (_error) {
    return "equal";
  }
}


export function getStoredTrendWindowHours() {
  try {
    const stored = Number(window.localStorage.getItem("oq-trend-window-hours"));
    return TREND_WINDOW_HOURS_OPTIONS.includes(stored) ? stored : DEFAULT_TREND_WINDOW_HOURS;
  } catch (_error) {
    return DEFAULT_TREND_WINDOW_HOURS;
  }
}


export function getReducedMotionMedia() {
  if (typeof window === "undefined" || typeof window.matchMedia !== "function") {
    return null;
  }
  try {
    return window.matchMedia("(prefers-reduced-motion: reduce)");
  } catch (_error) {
    return null;
  }
}


export function getPrefersReducedMotion() {
  return Boolean(getReducedMotionMedia()?.matches);
}
