import { refreshWeatherForecast, suspendWeatherForecast } from "./weather-forecast.js";
import { isChillConfigured, isTrendHistoryEnabled } from "../core/app-shared.js";
import { invokeActionMap } from "../core/action-router.js";
import { CHILL_FAN_OPTIONS, CHILL_MODE_AUTO, CHILL_MODE_COOL, CHILL_MODE_HEAT, CHILL_MODE_OFF, CHILL_SLOT_CONFIGS, SETTINGS_GROUPS } from "../core/config.js";
import { syncEntities } from "../core/entity-sync.js";
import { commitSelect, undoSettingsChange } from "../core/entity-write-actions.js";
import { cancelChillPairing, cancelChillUnpair, confirmChillPairing, confirmChillUnpair, getChillLastMode, getChillManualMode, requestChillUnpair, startChillPairing } from "./chill-pairing.js";
import {
  chooseChillCommissioningPath,
  finishChillCommissioning,
  resetChillCommissioningPath,
  restartChillCommissioning,
  startChillFlowTest,
  startChillPurge,
  stopChillFlowTest,
  stopChillPurge,
  toggleChillCommissioningCheck,
} from "./chill-commissioning.js";
import { isLearningPanel, setAppView, syncUrlAppView } from "../core/navigation.js";
import { render } from "../core/render-scheduler.js";
import { setFeedbackPosition, setHpLayoutMode, setHpVisualMode, setOverviewTheme, setSettingsGroup } from "../core/runtime.js";
import { invalidateHouseLearningShadow, state } from "../core/state.js";
import { setTrendWindowHours } from "../core/trend-window.js";
import { setEnergyHistoryCostMode, setEnergyHistoryPeriodToNow, setEnergyHistoryView, shiftEnergyHistoryPeriod } from "../views/energy.js";
import { refreshTrendHistoryData } from "./storage-history.js";
import { refreshOduRuntimeFrequencyStatuses } from "./odu-runtime-frequency.js";
import { refreshOduDefrostStatuses } from "./odu-defrost.js";
import { refreshOduSettingsStatuses } from "./odu-settings.js";
import { dismissSettingsFeedback, finishFeedbackUndo, takeFeedbackUndo } from "./settings-feedback.js";
import { CHANGE_LOG_GROUP_ID, exportSettingsChangeLog, refreshSettingsChangeLog } from "./settings-change-log.js";

function openServiceSettings() {
  state.systemModal = "";
  setAppView("settings");
  setSettingsGroup("service");
  render();
  void syncEntities({ forceFast: true });
}

function openServiceTask(button, event) {
  const taskKey = String(button.dataset.serviceTask || "").trim();
  if (["autotune", "boiler", "purge", "manual-flow", "manual-hp", "hp-water-calibration", "flow-calibration"].includes(taskKey)) {
    const linked = button.tagName === "A";
    if (linked) {
      if (event?.defaultPrevented || event?.button > 0 || event?.metaKey || event?.ctrlKey || event?.shiftKey || event?.altKey) return;
      event?.preventDefault();
      state.settingsInfoOpen = "";
      setSettingsGroup("service", { syncUrl: false });
    }
    state.systemModal = `service-task-${taskKey}`;
    if (linked) syncUrlAppView("push");
    render();
    void syncEntities({ forceFast: true });
  }
}

function toggleDetails(event, button, selector, stateKey) {
  event.preventDefault();
  const details = button.closest(selector);
  state[stateKey] = !(details && details.hasAttribute("open"));
  render();
}

function toggleSettingsAdvanced(event, button) {
  event.preventDefault();
  const id = String(button.dataset.settingsAdvanced || "").trim();
  if (!id) {
    return;
  }
  const details = button.closest(`[data-oq-settings-advanced="${id}"]`);
  state.settingsAdvancedOpen = {
    ...(state.settingsAdvancedOpen || {}),
    [id]: !(details && details.hasAttribute("open")),
  };
  render();
}

const viewActionHandlers = {
  "select-tariff-history": (link, event) => {
    if (state.appView !== "settings" || state.settingsGroup !== "tariffs") return;
    if (event?.defaultPrevented || event?.button > 0 || event?.metaKey || event?.ctrlKey || event?.shiftKey || event?.altKey) return;
    event?.preventDefault();
    const open = link.dataset.tariffHistory === "open";
    if (state.tariffHistoryOpen === open) return;
    state.tariffHistoryOpen = open;
    syncUrlAppView("push");
    render();
    state.root?.querySelector(open ? "#oq-tariff-history-title" : ".oq-tariff-history-link")?.focus();
  },
  "select-learning-panel": (button, event) => {
    const panel = button.dataset.learningPanel;
    if (!isLearningPanel(panel)) return;
    if (event?.defaultPrevented || event?.button > 0 || event?.metaKey || event?.ctrlKey || event?.shiftKey || event?.altKey) return;
    event?.preventDefault();
    const changingView = state.appView !== "learning";
    if (!changingView && panel === state.learningPanel) return;
    if (changingView && state.systemModal === "history-storage") {
      state.systemModal = "";
      state.settingsStorageImportLink = "";
      state.settingsStorageFileFocusPending = false;
    }
    invalidateHouseLearningShadow();
    suspendWeatherForecast();
    state.learningPanel = panel;
    setAppView("learning", { syncMode: "push", forceSync: true });
    render();
    const target = button.dataset.learningTarget && state.root?.querySelector(`#${button.dataset.learningTarget}`);
    if (target) {
      target.focus({ preventScroll: true });
      target.scrollIntoView({ block: "start" });
    }
    if (panel === "forecast") void refreshWeatherForecast();
    if (panel !== "forecast" && panel !== "explanation") void syncEntities({ forceFast: true });
  },
  "toggle-weather-hourly": (button, event) => {
    const details = button.closest("details");
    if (!details) return;
    event.preventDefault();
    details.open = !details.open;
    state.weatherForecastHourlyOpen = details.open;
  },
  "select-view": (button) => {
    const viewId = button.dataset.viewId || "";
    if (viewId === "diagnosis" && !isTrendHistoryEnabled()) {
      return;
    }
    if (viewId === "chill" && !isChillConfigured()) {
      return;
    }
    const nextView = button.dataset.viewId || "overview";
    if (state.appView === "learning" && nextView !== "learning") suspendWeatherForecast();
    setAppView(nextView, { syncMode: "push" });
    render();
    void syncEntities({ forceFast: true });
  },
  "select-trend-window": (button) => {
    if (button.disabled) {
      return;
    }
    setTrendWindowHours(Number(button.dataset.trendHours || 24));
    render();
    void refreshTrendHistoryData({ force: true }).then((changed) => {
      if (changed) {
        render();
      }
    });
  },
  "toggle-trend-series": (button) => {
    const cardId = button.dataset.trendCard;
    const seriesId = button.dataset.trendSeries;
    if (!cardId || !seriesId) {
      return;
    }
    const key = `${cardId}:${seriesId}`;
    const restoreFocus = typeof document !== "undefined" && document.activeElement === button;
    state.trendHiddenSeries[key] = !state.trendHiddenSeries[key];
    render();
    if (restoreFocus) {
      const replacement = [...(state.root?.querySelectorAll('[data-oq-action="toggle-trend-series"]') || [])]
        .find((candidate) => candidate.dataset.trendCard === cardId && candidate.dataset.trendSeries === seriesId);
      replacement?.focus({ preventScroll: true });
    }
  },
  "energy-history-unit": (button) => setEnergyHistoryCostMode(button.dataset.energyUnit === "eur"),
  "select-energy-history-view": (button) => {
    if (!button.disabled) {
      setEnergyHistoryView(button.dataset.energyHistoryView || "day");
    }
  },
  "shift-energy-history-period": (button) => {
    if (!button.disabled) {
      shiftEnergyHistoryPeriod(state.energyHistoryView || "day", button.dataset.energyHistoryDirection || "1");
    }
  },
  "select-energy-history-now": (button) => {
    if (!button.disabled) {
      setEnergyHistoryPeriodToNow(state.energyHistoryView || "day");
    }
  },
  "select-settings-group": (button) => {
    setSettingsGroup(button.dataset.groupId || SETTINGS_GROUPS[0].id);
    // The change-log link in a toast on Leren also opens Settings.
    if (state.appView !== "settings") {
      if (state.appView === "learning") suspendWeatherForecast();
      setAppView("settings", { syncMode: "push" });
    }
    if (state.settingsGroup === CHANGE_LOG_GROUP_ID) {
      void refreshSettingsChangeLog();
    }
    render();
    void syncEntities({ forceFast: true });
  },
  "refresh-settings-change-log": () => {
    void refreshSettingsChangeLog();
  },
  "export-settings-change-log": () => {
    exportSettingsChangeLog();
  },
  "select-settings-source": (button) => {
    const key = String(button.dataset.sourceKey || "").trim().replace(/[^a-z0-9_-]/gi, "");
    if (!key) {
      return;
    }
    state.settingsSourceFocusKey = key;
    state.settingsSourceDetailOpen = true;
    state.settingsInfoOpen = "";
    render();
    state.settingsPageScrollRestoreToken = (state.settingsPageScrollRestoreToken || 0) + 1;
    window.requestAnimationFrame(() => {
      const inspector = state.root?.querySelector("[data-oq-source-inspector]");
      const backButton = inspector?.querySelector('[data-oq-action="close-settings-source-detail"]');
      if (inspector && backButton && backButton.offsetParent !== null) {
        inspector.scrollIntoView({ block: "start", behavior: "auto" });
        backButton.focus({ preventScroll: true });
        return;
      }
      state.root?.querySelector(`[data-source-key="${key}"]`)?.focus({ preventScroll: true });
    });
  },
  "close-settings-source-detail": () => {
    const key = String(state.settingsSourceFocusKey || "").trim();
    const safeKey = key.replace(/[^a-z0-9_-]/gi, "");
    state.settingsSourceDetailOpen = false;
    state.settingsInfoOpen = "";
    render();
    state.settingsPageScrollRestoreToken = (state.settingsPageScrollRestoreToken || 0) + 1;
    if (!safeKey) {
      return;
    }
    window.requestAnimationFrame(() => {
      const signal = state.root?.querySelector(`[data-source-key="${safeKey}"]`);
      signal?.focus({ preventScroll: true });
      signal?.scrollIntoView({ block: "nearest", behavior: "auto" });
    });
  },
  "select-overview-theme": (button) => {
    setOverviewTheme(button.dataset.overviewTheme);
    render();
  },
  "select-feedback-position": (button) => {
    setFeedbackPosition(button.dataset.feedbackPosition);
    render();
  },
  "select-hp-visual": (button) => {
    setHpVisualMode(button.dataset.hpVisual === "compact" ? "compact" : "schematic");
    render();
  },
  "select-hp-layout": (button) => {
    setHpLayoutMode(button.dataset.hpLayout || "equal");
    render();
  },
  "toggle-installation-monitoring-details": (button, event) => {
    toggleDetails(event, button, ".oq-settings-monitoring-details", "installationMonitoringDetailsOpen");
  },
  "toggle-compressor-limits": () => {
    state.compressorLimitsOpen = !state.compressorLimitsOpen;
    render();
  },
  "toggle-integration-diagnostics": (button, event) => {
    toggleDetails(event, button, ".oq-settings-integration-diagnostics", "integrationDiagnosticsOpen");
  },
  "open-odu-bottom-plate-settings": () => {
    state.controlNotice = "";
    state.systemModal = "odu-bottom-plate-settings";
    render();
    void refreshOduSettingsStatuses({ force: true });
  },
  "open-odu-frequency-settings": () => {
    state.controlNotice = "";
    state.systemModal = "odu-frequency-settings";
    render();
    void refreshOduRuntimeFrequencyStatuses({ force: true });
  },
  "open-odu-defrost": () => {
    state.oduDefrostError = "";
    state.oduDefrostStatusFailed = true;
    state.systemModal = "odu-defrost";
    render();
    void refreshOduDefrostStatuses({ force: true });
  },
  "toggle-odu-defrost-details": (button, event) => {
    event.preventDefault();
    const hp = Number(button.dataset.hp) === 2 ? 2 : 1;
    state.oduDefrostDetailsOpen = { ...state.oduDefrostDetailsOpen, [hp]: !button.closest("details").open };
    render();
  },
  "toggle-odu-frequency-technical-details": (button, event) => {
    toggleDetails(event, button, ".oq-settings-odu-technical", "oduRuntimeFrequencyTechnicalDetailsOpen");
  },
  "toggle-usage-telemetry-details": (button, event) => {
    toggleDetails(event, button, ".oq-usage-consent-details", "usageTelemetryDetailsOpen");
  },
  "toggle-performance-telemetry-details": (button, event) => {
    toggleDetails(event, button, ".oq-usage-consent-details", "performanceTelemetryDetailsOpen");
  },
  "toggle-storage-files": (button, event) => {
    toggleDetails(event, button, ".oq-settings-storage-files", "settingsStorageFilesOpen");
  },
  "toggle-settings-advanced": (button, event) => {
    toggleSettingsAdvanced(event, button);
  },
  "open-cm100-commissioning-modal": () => openServiceSettings(),
  "open-installation-monitoring": () => openServiceSettings(),
  "toggle-flow-calibration-points": (button, event) => toggleDetails(event, button, "details", "flowCalibrationPointsOpen"),
  "open-service-task-modal": openServiceTask,
  "chill-power": (button) => {
    // Off is the manual mode "uit"; on restores the unit's last mode: the one the firmware
    // remembers (shared with the button on the controller), else this page's, else auto.
    const panel = CHILL_SLOT_CONFIGS.find((candidate) => candidate.slot === Number(button.dataset.chillSlot));
    if (!panel) return;
    const current = getChillManualMode(panel) || CHILL_MODE_AUTO;
    if (current !== CHILL_MODE_OFF) state.chillLastMode = { ...state.chillLastMode, [panel.slot]: current };
    const remembered = getChillLastMode(panel) || state.chillLastMode?.[panel.slot] || CHILL_MODE_AUTO;
    const next = current === CHILL_MODE_OFF ? remembered : CHILL_MODE_OFF;
    void commitSelect(panel.keys.manualMode, next);
  },
  "toggle-chill-card": (button) => {
    const slot = Number(button.dataset.chillSlot);
    if (!CHILL_SLOT_CONFIGS.some((panel) => panel.slot === slot)) return;
    state.chillCardOpen = { ...state.chillCardOpen, [slot]: !state.chillCardOpen?.[slot] };
    render();
  },
  "chill-mode": (button) => {
    const panel = CHILL_SLOT_CONFIGS.find((candidate) => candidate.slot === Number(button.dataset.chillSlot));
    const mode = String(button.dataset.chillMode || "");
    if (!panel || ![CHILL_MODE_AUTO, CHILL_MODE_COOL, CHILL_MODE_HEAT].includes(mode)) return;
    void commitSelect(panel.keys.manualMode, mode);
  },
  "chill-fan": (button) => {
    const panel = CHILL_SLOT_CONFIGS.find((candidate) => candidate.slot === Number(button.dataset.chillSlot));
    const fan = String(button.dataset.chillFan || "");
    if (!panel || !CHILL_FAN_OPTIONS.includes(fan)) return;
    void commitSelect(panel.keys.fanMode, fan);
  },
  "chill-commission-path": (button) => {
    chooseChillCommissioningPath(button.dataset.chillSlot, String(button.dataset.chillCommissionPath || ""));
    render();
  },
  "chill-commission-check": (button) => {
    toggleChillCommissioningCheck(button.dataset.chillSlot, button.dataset.chillCommissionCheck, button.dataset.chillCommissionGroup || "");
    render();
  },
  "chill-purge-start": (button) => {
    void startChillPurge(button.dataset.chillSlot);
  },
  "chill-purge-stop": (button) => {
    void stopChillPurge(button.dataset.chillSlot);
  },
  "chill-commission-back": (button) => {
    resetChillCommissioningPath(button.dataset.chillSlot);
    render();
  },
  "chill-commission-finish": (button) => {
    void finishChillCommissioning(button.dataset.chillSlot);
  },
  "chill-commission-restart": (button) => {
    void restartChillCommissioning(button.dataset.chillSlot);
  },
  "chill-flow-start": (button) => {
    void startChillFlowTest(button.dataset.chillSlot);
  },
  "chill-flow-stop": (button) => {
    void stopChillFlowTest(button.dataset.chillSlot);
  },
  "start-chill-pairing": (button) => {
    startChillPairing(button.dataset.chillPeerId, button.dataset.chillPeerName);
    render();
  },
  "cancel-chill-pairing": () => {
    cancelChillPairing();
    render();
  },
  "confirm-chill-pairing": () => {
    void confirmChillPairing();
  },
  "unpair-chill": (button) => {
    requestChillUnpair(button.dataset.chillSlot);
    render();
  },
  "cancel-unpair-chill": () => {
    cancelChillUnpair();
    render();
  },
  "confirm-unpair-chill": (button) => {
    void confirmChillUnpair(button.dataset.chillSlot);
  },
  "dismiss-settings-feedback": (button) => {
    if (dismissSettingsFeedback(button?.dataset.toastId)) render();
  },
  "undo-settings-change": (button) => {
    const undo = takeFeedbackUndo(button?.dataset.toastId);
    if (undo) void undoSettingsChange(undo).finally(finishFeedbackUndo);
  },
};

export function handleViewAction(action, button, event) {
  return invokeActionMap(viewActionHandlers, action, button, event);
}
