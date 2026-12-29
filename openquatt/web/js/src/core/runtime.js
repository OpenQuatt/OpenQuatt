import { FAST_POLL_INTERVAL_MS, HIDDEN_POLL_INTERVAL_MS, POLL_JITTER_MAX_MS, POLL_JITTER_MIN_MS, SETTINGS_GROUP_IDS, SETTINGS_GROUPS } from "./config.js";
import { setEntityPollingControls } from "./entity-polling-controls.js";
import { syncDocumentTheme } from "./app-shared.js";
import { getColorSchemeDarkMedia, getReducedMotionMedia, invalidateHouseLearningShadow, resolveOverviewTheme, state } from "./state.js";
export { DEFAULT_TREND_WINDOW_HOURS, TREND_WINDOW_HOURS_OPTIONS, state } from "./state.js";
import { handleChange, handleClick, handleFocusChange, handleInput, handleKeyDown, handlePointerDown, handlePointerMove, handlePointerUp, handleSettingsInteractionEnd, handleSettingsInteractionStart, handleWheel } from "./event-handlers.js";
import { ENERGY_HISTORY_IMPORT_MODAL_TOKEN, FLOW_CALIBRATION_MODAL_ID, getDefaultAppView, getUrlAppView, getUrlControlReplayCustomRange, getUrlControlReplayTab, getUrlControlReplayWindow, getUrlLearningPanel, getUrlSettingsGroup, getUrlSystemModal, getUrlTariffHistoryOpen, SYSTEM_RECORDER_MODAL_ID, setAppView, syncUrlAppView } from "./navigation.js";
import { primeEntities, syncEntities } from "./entity-sync.js";
import { clearPreparedDebugRecordingCopy, refreshDebugRecordingDeviceStatus } from "../features/debug-recording.js";
import { isFirmwareOtaQuietActive } from "./firmware-quiet.js";
import { clearLegacyMotionVariables, syncMotionAnimations } from "./motion.js";
import { render } from "./render-scheduler.js";
import { patchLearningDom } from "./view-patch-controls.js";

  export function setOverviewTheme(preference) {
    state.overviewThemePreference = preference === "light" || preference === "dark" ? preference : "auto";
    state.overviewTheme = resolveOverviewTheme(state.overviewThemePreference);
    try {
      window.localStorage.setItem("oq-overview-theme", state.overviewThemePreference);
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
  }

  export function setInterfacePanelOpen(open) {
    state.interfacePanelOpen = open === true;
  }

  export function setSettingsGroup(groupId, options = {}) {
    state.settingsGroup = SETTINGS_GROUP_IDS.has(groupId) ? groupId : SETTINGS_GROUPS[0].id;
    state.tariffHistoryOpen = false;
    if (state.settingsGroup !== "sharing" && state.usageTelemetryPreviewSurface === "settings-sharing") {
      state.usageTelemetryPreviewSurface = "";
    }
    try {
      window.localStorage.setItem("oq-settings-group", state.settingsGroup);
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
    if (options.syncUrl !== false && state.appView === "settings") {
      syncUrlAppView(options.syncMode || "replace");
    }
  }

  export function setDevPanelOpen(open) {
    if (!__OQ_PREVIEW__) {
      return;
    }
    state.devPanelOpen = open === true;
    try {
      window.localStorage.setItem("oq-dev-panel-open", state.devPanelOpen ? "true" : "false");
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
  }

  export function setHpVisualMode(mode) {
    state.hpVisualMode = mode === "compact" ? "compact" : "schematic";
    try {
      window.localStorage.setItem("oq-hp-visual-mode", state.hpVisualMode);
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
  }

  export function setFeedbackPosition(position) {
    state.feedbackPosition = position === "bottom" ? "bottom" : "top";
    try {
      window.localStorage.setItem("oq-feedback-position", state.feedbackPosition);
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
  }

  export function setHpLayoutMode(mode) {
    state.hpLayoutMode = mode === "focus-hp1" || mode === "focus-hp2" ? mode : "equal";
    try {
      window.localStorage.setItem("oq-hp-layout-mode", state.hpLayoutMode);
    } catch (_error) {
      // Ignore storage failures in embedded browsers.
    }
  }

  // The CSS media query stops the motion itself; re-anchor animations that restart when motion returns.
  export function handleReducedMotionPreferenceChange(event) {
    state.reducedMotion = Boolean(event?.matches);
    syncMotionAnimations();
  }

  export function bindReducedMotionPreference() {
    const media = getReducedMotionMedia();
    if (!media || state.motionPreferenceMedia === media) {
      return;
    }

    state.motionPreferenceMedia = media;
    state.motionPreferenceListener = handleReducedMotionPreferenceChange;
    if (typeof media.addEventListener === "function") {
      media.addEventListener("change", state.motionPreferenceListener);
    } else if (typeof media.addListener === "function") {
      media.addListener(state.motionPreferenceListener);
    }
    state.reducedMotion = Boolean(media.matches);
  }

  export function handleColorSchemePreferenceChange(event) {
    if (state.overviewThemePreference !== "auto") {
      return;
    }
    const theme = event?.matches ? "dark" : "light";
    if (theme === state.overviewTheme) {
      return;
    }
    state.overviewTheme = theme;
    syncDocumentTheme();
  }

  export function bindColorSchemePreference() {
    const media = getColorSchemeDarkMedia();
    if (!media || state.overviewThemeMedia === media) {
      return;
    }

    state.overviewThemeMedia = media;
    if (typeof media.addEventListener === "function") {
      media.addEventListener("change", handleColorSchemePreferenceChange);
    } else if (typeof media.addListener === "function") {
      media.addListener(handleColorSchemePreferenceChange);
    }
    if (state.overviewThemePreference === "auto") {
      state.overviewTheme = media.matches ? "dark" : "light";
    }
  }

  export function hasLoadedEntities() {
    return Object.keys(state.entities).length > 0;
  }

  export function getEntityPollJitterMs() {
    return POLL_JITTER_MIN_MS + Math.floor(Math.random() * (POLL_JITTER_MAX_MS - POLL_JITTER_MIN_MS + 1));
  }

  export function getEntityPollDelayMs() {
    const base = document.hidden ? HIDDEN_POLL_INTERVAL_MS : FAST_POLL_INTERVAL_MS;
    return base + getEntityPollJitterMs();
  }

  export function scheduleEntityPolling(delayMs = getEntityPollDelayMs()) {
    if (state.pollTimer || state.updateInstallBusy) {
      return;
    }
    if (isFirmwareOtaQuietActive()) {
      return;
    }
    state.pollTimer = window.setTimeout(async () => {
      state.pollTimer = null;
      await syncEntities();
      scheduleEntityPolling();
    }, delayMs);
  }

  export function startEntityPolling() {
    scheduleEntityPolling();
  }

  export function stopEntityPolling() {
    if (!state.pollTimer) {
      return;
    }
    window.clearTimeout(state.pollTimer);
    state.pollTimer = null;
  }

  setEntityPollingControls({ start: startEntityPolling, stop: stopEntityPolling });

  export function handleVisibilityChange() {
    if (document.hidden && state.appView === "learning" && state.learningPanel !== "forecast"
        && state.learningPanel !== "explanation") {
      invalidateHouseLearningShadow();
      if (!patchLearningDom()) render();
    }
    stopEntityPolling();
    startEntityPolling();
    if (!document.hidden) {
      void syncEntities({ forceProbe: true });
    }
  }

  function openEnergyHistoryImportLink() {
    state.systemModal = "history-storage";
    state.settingsStoragePage = "energy";
    state.settingsStorageFilesOpen = true;
    state.settingsStorageImportLink = "pending";
  }

  export function handlePopState() {
    const urlSystemModal = getUrlSystemModal();
    const nextHistoryImport = urlSystemModal === ENERGY_HISTORY_IMPORT_MODAL_TOKEN;
    const nextView = urlSystemModal
      ? "settings"
      : getUrlAppView() || getDefaultAppView();
    const nextSettingsGroup = nextView === "settings"
      ? (urlSystemModal === FLOW_CALIBRATION_MODAL_ID ? "service" : urlSystemModal ? "system" : (getUrlSettingsGroup() || state.settingsGroup))
      : "";
    const nextTariffHistoryOpen = nextSettingsGroup === "tariffs" && getUrlTariffHistoryOpen();
    const nextSystemModal = nextHistoryImport ? "history-storage" : urlSystemModal;
    const nextControlReplayTab = nextView === "control" ? (getUrlControlReplayTab() || "status") : state.controlReplayTab;
    const nextControlReplayWindow = nextView === "control" ? (getUrlControlReplayWindow() || "last24") : state.controlReplayWindow;
    const nextControlReplayCustomRange = nextView === "control" ? getUrlControlReplayCustomRange() : null;
    const nextLearningPanel = nextView === "learning" ? getUrlLearningPanel() : null;
    const learningPanelChanged = nextLearningPanel !== null && nextLearningPanel !== state.learningPanel;
    if (nextView === state.appView &&
        !learningPanelChanged &&
        nextTariffHistoryOpen === state.tariffHistoryOpen &&
        nextSystemModal === (state.systemModal || "") &&
        nextHistoryImport === Boolean(state.settingsStorageImportLink) &&
        (nextView !== "settings" || nextSettingsGroup === state.settingsGroup) &&
        (nextView !== "control" || (
          nextControlReplayTab === state.controlReplayTab &&
          nextControlReplayWindow === state.controlReplayWindow &&
          (!nextControlReplayCustomRange || (
            nextControlReplayCustomRange.start === state.controlReplayCustomStart &&
            nextControlReplayCustomRange.end === state.controlReplayCustomEnd
          ))
        ))) {
      return;
    }

    if (state.appView === "learning" && (nextView !== "learning" || learningPanelChanged)) invalidateHouseLearningShadow();
    state.appView = nextView;
    state.tariffHistoryOpen = nextTariffHistoryOpen;
    if (learningPanelChanged) state.learningPanel = nextLearningPanel;
    if (nextView === "control") {
      state.controlReplayTab = nextControlReplayTab;
      state.controlReplayWindow = nextControlReplayWindow;
      state.controlReplayCustomStart = nextControlReplayCustomRange?.start || "";
      state.controlReplayCustomEnd = nextControlReplayCustomRange?.end || "";
      state.controlReplayPeriodMenuOpen = false;
      state.controlReplayCustomPeriodOpen = false;
      state.controlReplayCustomPeriodError = "";
    }
    if (nextView === "settings" && nextSettingsGroup) {
      state.settingsGroup = nextSettingsGroup;
      try {
        window.localStorage.setItem("oq-settings-group", state.settingsGroup);
      } catch (_error) {
        // Ignore storage failures in embedded browsers.
      }
    }
    if (state.systemModal === SYSTEM_RECORDER_MODAL_ID && nextSystemModal !== SYSTEM_RECORDER_MODAL_ID) {
      clearPreparedDebugRecordingCopy();
    }
    if (nextHistoryImport) {
      openEnergyHistoryImportLink();
    } else if (nextSystemModal === SYSTEM_RECORDER_MODAL_ID) {
      state.systemModal = SYSTEM_RECORDER_MODAL_ID;
      state.debugRecordingError = "";
      state.debugRecordingNotice = "";
      state.debugRecordingConfirmDisable = false;
      state.debugRecordingManageOpen = false;
    } else if (nextSystemModal === FLOW_CALIBRATION_MODAL_ID) {
      state.systemModal = FLOW_CALIBRATION_MODAL_ID;
    } else if (state.systemModal === SYSTEM_RECORDER_MODAL_ID ||
               state.systemModal === FLOW_CALIBRATION_MODAL_ID ||
               (state.systemModal === "history-storage" && state.settingsStorageImportLink)) {
      state.systemModal = "";
    }
    if (!nextHistoryImport) state.settingsStorageImportLink = "";
    render();
    void syncEntities({ forceFast: true });
    if (state.systemModal === SYSTEM_RECORDER_MODAL_ID) {
      void refreshDebugRecordingDeviceStatus();
    }
  }

  export function boot() {
    if (document.readyState === "loading") {
      document.addEventListener("DOMContentLoaded", mountWhenReady, { once: true });
    } else {
      mountWhenReady();
    }
    window.addEventListener("pointermove", handlePointerMove);
    window.addEventListener("pointerup", handlePointerUp);
    window.addEventListener("pointercancel", handlePointerUp);
    window.addEventListener("blur", handlePointerUp);
    window.addEventListener("popstate", handlePopState);
    if (__OQ_PREVIEW__) {
      window.addEventListener("oq-mock-updated", handleMockUpdated);
      window.addEventListener("oq-dev-controls-changed", handleDevControlsChanged);
    }
    document.addEventListener("visibilitychange", handleVisibilityChange);
  }

  export function handleMockUpdated() {
    if (!__OQ_PREVIEW__ || !state.mounted) {
      return;
    }
    void syncEntities({ forceDecisionLog: true, forceIncidentMonitoring: true });
  }

  export function handleDevControlsChanged() {
    if (!__OQ_PREVIEW__ || !state.mounted) {
      return;
    }
    render();
  }

  export function mountWhenReady() {
    ensureViewportMeta();
    if (!state.mounted) {
      // The ESPHome server still emits an empty placeholder; use it only as a mount anchor.
      const anchor = document.querySelector("esp-app");
      if (anchor) anchor.hidden = true;
      mountPanel(anchor);
      state.mounted = true;
      startEntityPolling();
      if (!hasLoadedEntities()) void primeEntities();
      else void syncEntities({ forceFast: true });
    }

    void syncEntities();
    void refreshDebugRecordingDeviceStatus({ silent: true });
  }

  export function ensureViewportMeta() {
    if (!document.head) {
      return;
    }

    let viewport = document.head.querySelector('meta[name="viewport"]');
    if (!viewport) {
      viewport = document.createElement("meta");
      viewport.name = "viewport";
      document.head.appendChild(viewport);
    }
    viewport.setAttribute("content", "width=device-width, initial-scale=1");
  }

  export function mountPanel(anchor) {
    const root = document.createElement("section");
    root.id = "oq-helper-root";
    root.lang = "nl-NL";
    if (document.documentElement && !document.documentElement.lang) {
      document.documentElement.lang = "nl-NL";
    }
    if (anchor) anchor.parentNode.insertBefore(root, anchor);
    else document.body.appendChild(root);
    root.addEventListener("click", handleClick);
    root.addEventListener("change", handleChange);
    root.addEventListener("input", handleInput);
    root.addEventListener("keydown", handleKeyDown);
    root.addEventListener("wheel", handleWheel, { passive: false });
    root.addEventListener("focusin", handleFocusChange);
    root.addEventListener("focusout", handleFocusChange);
    root.addEventListener("mouseover", handleSettingsInteractionStart);
    root.addEventListener("mouseout", handleSettingsInteractionEnd);
    root.addEventListener("pointerdown", handlePointerDown);
    state.root = root;
    bindReducedMotionPreference();
    bindColorSchemePreference();
    const initialUrlSystemModal = getUrlSystemModal();
    const initialUrlView = initialUrlSystemModal
      ? "settings"
      : getUrlAppView() || getDefaultAppView();
    const initialUrlSettingsGroup = initialUrlSystemModal === FLOW_CALIBRATION_MODAL_ID
      ? "service"
      : initialUrlSystemModal ? "system"
      : initialUrlView === "settings" ? getUrlSettingsGroup() : "";
    const initialUrlControlReplayTab = initialUrlView === "control" ? getUrlControlReplayTab() : "";
    const initialUrlControlReplayWindow = initialUrlView === "control" ? getUrlControlReplayWindow() : "";
    const initialUrlControlReplayCustomRange = initialUrlView === "control" ? getUrlControlReplayCustomRange() : null;
    if (initialUrlSettingsGroup) {
      setSettingsGroup(initialUrlSettingsGroup, { syncUrl: false });
    }
    state.tariffHistoryOpen = initialUrlSettingsGroup === "tariffs" && getUrlTariffHistoryOpen();
    if (initialUrlControlReplayTab) {
      state.controlReplayTab = initialUrlControlReplayTab;
    }
    if (initialUrlControlReplayWindow) {
      state.controlReplayWindow = initialUrlControlReplayWindow;
      state.controlReplayCustomStart = initialUrlControlReplayCustomRange?.start || "";
      state.controlReplayCustomEnd = initialUrlControlReplayCustomRange?.end || "";
    }
    if (initialUrlView === "learning") state.learningPanel = getUrlLearningPanel();
    if (initialUrlSystemModal === ENERGY_HISTORY_IMPORT_MODAL_TOKEN) openEnergyHistoryImportLink();
    if (initialUrlSystemModal === FLOW_CALIBRATION_MODAL_ID) state.systemModal = FLOW_CALIBRATION_MODAL_ID;
    setAppView(initialUrlView, { syncMode: "replace", forceSync: true });
    if (initialUrlSystemModal === SYSTEM_RECORDER_MODAL_ID) {
      setSettingsGroup("system", { syncUrl: false });
      state.systemModal = SYSTEM_RECORDER_MODAL_ID;
      state.debugRecordingError = "";
      state.debugRecordingNotice = "";
      state.debugRecordingConfirmDisable = false;
      state.debugRecordingManageOpen = false;
      syncUrlAppView("replace");
    }
    clearLegacyMotionVariables();
    render();
  }

  export function bindHeaderDevControls() {
    if (!__OQ_PREVIEW__ || !state.root) {
      return;
    }
    const controls = typeof window !== "undefined" ? window.__OQ_DEV_CONTROLS__ : null;
    if (!controls || typeof controls.bind !== "function") {
      return;
    }
    controls.bind(state.root);
  }
