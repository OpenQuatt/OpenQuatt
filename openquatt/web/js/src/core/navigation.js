import { isChillViewAllowed, isTrendHistoryEnabled } from "./app-shared.js";
import { APP_VIEW_IDS, APP_VIEWS, SETTINGS_GROUP_IDS, SETTINGS_GROUPS } from "./config.js";
import { invalidateHouseLearningShadow, state } from "./state.js";

export function getDefaultAppView() {
  return "overview";
}

export function normalizeAppView(view) {
  if (view === "trends") {
    view = "diagnosis";
  }
  if (!APP_VIEW_IDS.has(view)) {
    return "";
  }
  if (view === "diagnosis" && !isTrendHistoryEnabled()) {
    return "";
  }
  if (view === "chill" && !isChillViewAllowed()) {
    return "";
  }
  return view;
}

export function normalizeUrlToken(value) {
  return String(value || "").trim().toLowerCase();
}

export function normalizeControlReplayTab(value) {
  const token = normalizeUrlToken(value);
  const aliases = {
    actueel: "status",
    current: "status",
    status: "status",
    situatie: "status",
    tijdlijn: "timeline",
    timeline: "timeline",
    log: "timeline",
    grafiek: "graphs",
    grafieken: "graphs",
    graphs: "graphs",
    graph: "graphs",
  };
  return aliases[token] || "";
}

export function getControlReplayTabUrlToken(tab = state.controlReplayTab) {
  const tokens = {
    status: "current",
    timeline: "timeline",
    graphs: "graphs",
  };
  return tokens[tab] || tokens.status;
}

export function normalizeControlReplayWindow(value) {
  const token = normalizeUrlToken(value);
  const aliases = {
    "1h": "last1",
    last1: "last1",
    "2h": "last2",
    last2: "last2",
    "4h": "last4",
    last4: "last4",
    "8h": "last8",
    last8: "last8",
    "12h": "last12",
    last12: "last12",
    "24h": "last24",
    last24: "last24",
    "48h": "last48",
    last48: "last48",
    "3d": "last3d",
    last3d: "last3d",
    "7d": "week",
    week: "week",
    today: "today",
    yesterday: "yesterday",
    custom: "custom",
  };
  return aliases[token] || "";
}

export function getControlReplayWindowUrlToken(windowId = state.controlReplayWindow) {
  const tokens = {
    last1: "1h",
    last2: "2h",
    last4: "4h",
    last8: "8h",
    last12: "12h",
    last24: "24h",
    last48: "48h",
    last3d: "3d",
    today: "today",
    yesterday: "yesterday",
    week: "7d",
    custom: "custom",
  };
  return tokens[windowId] || tokens.last24;
}

export function getUrlAppView() {
  try {
    const url = new URL(window.location.href);
    const rawQueryView = normalizeUrlToken(url.searchParams.get("view") || "");
    const queryView = normalizeAppView(rawQueryView);
    if (queryView) {
      return queryView;
    }

    const rawHashView = normalizeUrlToken(url.hash.replace(/^#/, ""));
    const hashView = normalizeAppView(rawHashView);
    return hashView || "";
  } catch (_error) {
    return "";
  }
}

const LEARNING_PANELS = ["explanation", "measurements", "forecast", "configuration", "diagnostics"];

export function isLearningPanel(panel) {
  return LEARNING_PANELS.includes(panel);
}

export function getUrlLearningPanel() {
  const params = new URLSearchParams(window.location.search);
  const section = normalizeUrlToken(params.get("section"));
  return isLearningPanel(section) ? section : "measurements";
}

function setUrlLearningSection(params, panel) {
  if (panel === "measurements") params.delete("section");
  else params.set("section", panel);
  params.delete("group");
}

export function getLearningPanelHref(panel) {
  const params = new URLSearchParams(globalThis.window?.location?.search);
  params.set("view", "learning");
  setUrlLearningSection(params, panel);
  return "?" + params.toString();
}

export function getUrlControlReplayTab() {
  try {
    const url = new URL(window.location.href);
    return normalizeControlReplayTab(
      url.searchParams.get("controlTab") ||
      url.searchParams.get("controlView") ||
      "",
    );
  } catch (_error) {
    return "";
  }
}

export function getUrlControlReplayWindow() {
  try {
    const url = new URL(window.location.href);
    return normalizeControlReplayWindow(url.searchParams.get("controlPeriod") || "");
  } catch (_error) {
    return "";
  }
}

export function getUrlControlReplayCustomRange() {
  try {
    const url = new URL(window.location.href);
    return {
      start: String(url.searchParams.get("controlStart") || ""),
      end: String(url.searchParams.get("controlEnd") || ""),
    };
  } catch (_error) {
    return { start: "", end: "" };
  }
}

export function getUrlSettingsGroup() {
  try {
    const url = new URL(window.location.href);
    const section = normalizeUrlToken(url.searchParams.get("section") || "");
    if (SETTINGS_GROUP_IDS.has(section)) {
      return section;
    }

    const legacyGroup = normalizeUrlToken(url.searchParams.get("group") || "");
    if (SETTINGS_GROUP_IDS.has(legacyGroup)) {
      return legacyGroup;
    }

    return "";
  } catch (_error) {
    return "";
  }
}

const tariffHistoryParam = "tariffHistory";

export function isTariffHistoryOpen() {
  return state.appView === "settings" && state.settingsGroup === "tariffs" && state.tariffHistoryOpen;
}

export function getUrlTariffHistoryOpen() {
  return new URLSearchParams(globalThis.window?.location?.search).get(tariffHistoryParam) === "1";
}

export function getTariffHistoryHref(open) {
  const params = new URLSearchParams(globalThis.window?.location?.search);
  params.set("view", "settings");
  params.set("section", "tariffs");
  params.delete("group");
  if (open) params.set(tariffHistoryParam, "1");
  else params.delete(tariffHistoryParam);
  return "?" + params.toString();
}

export const FLOW_CALIBRATION_MODAL_ID = "service-task-flow-calibration";

export function getFlowCalibrationHref() {
  const params = new URLSearchParams(globalThis.window?.location?.search);
  params.set("view", "settings");
  params.set("section", "service");
  params.delete("group");
  params.set("modal", FLOW_CALIBRATION_MODAL_ID);
  return "?" + params.toString();
}

export const SYSTEM_RECORDER_MODAL_ID = "debug-recording";
export const ENERGY_HISTORY_IMPORT_MODAL_TOKEN = "history-import";
export const SYSTEM_RECORDER_MODAL_PARAM = "modal";
export const SYSTEM_RECORDER_DEEP_LINK_TOKEN = "systeemrecorder";
const SYSTEM_RECORDER_MODAL_TOKENS = new Set([
  "debug-recording",
  "systeemrecorder",
  "system-recorder",
  "systemrecorder",
]);

export function normalizeSystemModalToken(value) {
  const token = normalizeUrlToken(value);
  if (token === ENERGY_HISTORY_IMPORT_MODAL_TOKEN || token === FLOW_CALIBRATION_MODAL_ID) {
    return token;
  }
  if (!token) {
    return "";
  }
  if (token === SYSTEM_RECORDER_MODAL_ID || SYSTEM_RECORDER_MODAL_TOKENS.has(token)) {
    return SYSTEM_RECORDER_MODAL_ID;
  }
  return "";
}

export function getUrlSystemModal() {
  try {
    const url = new URL(window.location.href);
    const paramCandidates = [
      url.searchParams.get("modal"),
      url.searchParams.get("systeemrecorder"),
      url.searchParams.get("system-recorder"),
      url.searchParams.get("debug-recording"),
    ];
    for (const candidate of paramCandidates) {
      if (candidate === null || candidate === undefined) {
        continue;
      }
      // `?systeemrecorder` zonder waarde betekent ook de recorder.
      if (String(candidate).trim() === "" && url.searchParams.has("systeemrecorder")) {
        return SYSTEM_RECORDER_MODAL_ID;
      }
      const normalized = normalizeSystemModalToken(candidate);
      if (normalized) {
        return normalized;
      }
    }
    if (url.searchParams.has("systeemrecorder")) {
      return SYSTEM_RECORDER_MODAL_ID;
    }

    const hashToken = normalizeUrlToken(decodeURIComponent(url.hash.replace(/^#/, "")));
    return normalizeSystemModalToken(hashToken);
  } catch (_error) {
    return "";
  }
}

export function syncUrlAppView(mode = "replace") {
  try {
    const url = new URL(window.location.href);
    const normalized = normalizeAppView(state.appView) || getDefaultAppView();
    url.searchParams.set("view", normalized);
    if (normalized === "settings") {
      const group = SETTINGS_GROUP_IDS.has(state.settingsGroup) ? state.settingsGroup : SETTINGS_GROUPS[0].id;
      url.searchParams.set("section", group);
      url.searchParams.delete("group");
    } else if (normalized === "learning") {
      setUrlLearningSection(url.searchParams, state.learningPanel);
    } else {
      url.searchParams.delete("section");
      url.searchParams.delete("group");
    }
    if (isTariffHistoryOpen()) url.searchParams.set(tariffHistoryParam, "1");
    else url.searchParams.delete(tariffHistoryParam);
    if (normalized === "control") {
      url.searchParams.set("controlTab", getControlReplayTabUrlToken());
      url.searchParams.set("controlPeriod", getControlReplayWindowUrlToken());
      if (state.controlReplayWindow === "custom" && state.controlReplayCustomStart && state.controlReplayCustomEnd) {
        url.searchParams.set("controlStart", state.controlReplayCustomStart);
        url.searchParams.set("controlEnd", state.controlReplayCustomEnd);
      } else {
        url.searchParams.delete("controlStart");
        url.searchParams.delete("controlEnd");
      }
      url.searchParams.delete("controlView");
    } else {
      url.searchParams.delete("controlTab");
      url.searchParams.delete("controlPeriod");
      url.searchParams.delete("controlStart");
      url.searchParams.delete("controlEnd");
      url.searchParams.delete("controlView");
    }
    if (url.hash && normalizeAppView(url.hash.replace(/^#/, ""))) {
      url.hash = "";
    }
    if (state.systemModal === SYSTEM_RECORDER_MODAL_ID) {
      url.searchParams.set(SYSTEM_RECORDER_MODAL_PARAM, SYSTEM_RECORDER_DEEP_LINK_TOKEN);
    } else if (state.systemModal === FLOW_CALIBRATION_MODAL_ID) {
      url.searchParams.set("modal", FLOW_CALIBRATION_MODAL_ID);
    } else if (state.systemModal === "history-storage" && state.settingsStorageImportLink) {
      url.searchParams.set("modal", ENERGY_HISTORY_IMPORT_MODAL_TOKEN);
    } else if (!state.systemModal || normalizeSystemModalToken(url.searchParams.get("modal")) === ENERGY_HISTORY_IMPORT_MODAL_TOKEN) {
      if (normalizeSystemModalToken(url.searchParams.get(SYSTEM_RECORDER_MODAL_PARAM) || "")) {
        url.searchParams.delete(SYSTEM_RECORDER_MODAL_PARAM);
      }
      if (url.searchParams.has("systeemrecorder")) {
        url.searchParams.delete("systeemrecorder");
      }
      if (url.searchParams.has("system-recorder")) {
        url.searchParams.delete("system-recorder");
      }
      if (url.searchParams.has("debug-recording")) {
        url.searchParams.delete("debug-recording");
      }
      if (normalizeSystemModalToken(decodeURIComponent(url.hash.replace(/^#/, "")))) {
        url.hash = "";
      }
    }

    const method = mode === "push" ? "pushState" : "replaceState";
    window.history[method]({
      oqView: normalized,
      oqSettingsSection: normalized === "settings" ? state.settingsGroup : "",
      oqControlTab: normalized === "control" ? state.controlReplayTab : "",
      oqControlPeriod: normalized === "control" ? state.controlReplayWindow : "",
    }, "", url.toString());
  } catch (_error) {
    // Ignore history failures in embedded browsers.
  }
}

export function setAppView(view, options = {}) {
  const normalized = normalizeAppView(view) || getDefaultAppView();
  const mode = options.syncMode || "replace";
  const changed = state.appView !== normalized;
  if (changed && state.appView === "learning") invalidateHouseLearningShadow();
  state.appView = normalized;
  if (normalized !== "settings") state.tariffHistoryOpen = false;
  const group = APP_VIEWS.find((item) => item.id === normalized)?.group;
  if (group) state.appViewGroupLast = { ...state.appViewGroupLast, [group]: normalized };
  if (normalized !== "settings" && state.usageTelemetryPreviewSurface === "settings-sharing") {
    state.usageTelemetryPreviewSurface = "";
  }

  if (changed || options.forceSync) {
    syncUrlAppView(mode);
  }
}
