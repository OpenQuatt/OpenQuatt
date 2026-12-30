import { isTariffSelectionField } from "./tariff-source.js";
import { commitWeatherLocation } from "../features/weather.js";
import { invalidateWeatherForecast, refreshWeatherForecast } from "../features/weather-forecast.js";
import { requestConfirmation } from "./confirmation.js";
import { getFrequencyExclusionModel, getFrequencyExclusionSaveWarning } from "../features/frequency-exclusion.js";
import { getControlModeOverrideSummary } from "./control-mode-override.js";
import { hasEntity, parseBinaryEntityState } from "./app-shared.js";
import { fetchWithTimeout } from "./browser-utils.js";
import { CHILL_CLEAR_CONFIRM_DELAYS, CHILL_CLEAR_CONFIRM_TIMEOUT_MS, CHILL_MASTER_KEY, CHILL_SLOT_CONFIGS, CURVE_POINTS, ENTITY_DEFS, FIRMWARE_ENTITY_KEYS, FLOW_SETTING_KEYS, HEADER_ENTITY_KEYS, LIMIT_KEYS, OPENQUATT_RESUME_CLEAR_VALUE, OVERVIEW_KEYS, POWER_HOUSE_KEYS, QUICK_STEPS, TARIFF_SETTING_KEYS } from "./config.js";
import { armRestartRefresh, awaitRestartEvidence, beginDeviceReconnect, clearRestartRefresh } from "./device-reconnect.js";
import { buildEntityPath, isCurveMode } from "./domain-helpers.js";
import { formatOpenQuattResumeDateTime, formatValue, getEntityValue, getNumberMeta, normalizeDateTimeValue, normalizeNumber, normalizeTimeValue, parseLooseNumber, toDateTimeInputValue } from "./entity-store.js";
import { beginEntityWriteAction, buildBulkEntityChunks, ENTITY_REQUEST_TIMEOUT_MS, fetchBulkEntityChunk, getEntityWriteRevision, getSettingsGroupHydrationKeys, getSettingsRefreshKeys, isEntityWriteActionCurrent, isLikelyDeviceConnectionError, mergeEntityPayload, ownsBusyAction, refreshEntities, refreshIncidentMonitoringData, startEntityWriteAction, syncEntities } from "./entity-sync.js";
import {
  createIncidentActionRequestId,
  postIncidentActionRequest,
} from "./incident-monitoring.js";
import { setAppView } from "./navigation.js";
import { updateCurvePointDraft } from "./simple-curve.js";
import { render } from "./render-scheduler.js";
import { t } from "../i18n/index.js";
import { clearQuickStartSetupInstall, state } from "./state.js";
import { refreshHouseLearningStatus } from "../features/house-learning.js";
import { pollFirmwareUpdateState, primeFirmwareUpdateState } from "../features/firmware-update.js";
import { updateFirmwareState } from "./feature-state.js";
import { stopLoginAuthStatusPolling } from "../features/security-actions.js";
import { formatChangeLogValue, recordSettingsChange } from "../features/settings-change-log.js";
import { refreshSettingsStorageStateSoon, SETTINGS_STORAGE_KEYS } from "../features/storage-history.js";
import { refreshWebServerLogHistory } from "../features/webserver-logs.js";
import { waitForPerformanceTelemetryChoiceConfirmation } from "./performance-telemetry-domain.js";
import { waitForUsageTelemetryChoiceConfirmation } from "./usage-telemetry-domain.js";
import { getChillLinkState, getChillPeerId, getChillUnitLabel } from "./chill-slots.js";

async function commitTelemetrySwitch({ key, choiceKey, extraRefreshKeys = [], waitForChoiceConfirmation, entity, enabled }) {
  const confirmChoice = (expectedEnabled) => waitForChoiceConfirmation({
    refresh: async () => {
      await refreshEntities([key, choiceKey, ...extraRefreshKeys], "all");
      return [getEntityValue(key), getEntityValue(choiceKey)];
    },
    expectedEnabled,
  });
  const previousEntity = state.entities[key] ? { ...state.entities[key] } : null;
  startEntityWriteAction(`switch-${key}`);
  state.controlNotice = "";
  state.controlError = "";
  render();

  try {
    const action = enabled ? "turn_on" : "turn_off";
    const response = await fetch(buildEntityPath(entity.domain, entity.name, action), { method: "POST" });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    if (!await confirmChoice(enabled)) {
      throw new Error(t("actions.savedChoiceNotConfirmed"));
    }
    state.controlNotice = t(enabled ? "actions.entityEnabled" : "actions.entityDisabled", { name: entity.name });
  } catch (error) {
    let disabledConfirmed = false;
    try {
      const response = await fetch(buildEntityPath(entity.domain, entity.name, "turn_off"), { method: "POST" });
      if (!response.ok) {
        throw new Error(`HTTP ${response.status}`);
      }
      disabledConfirmed = await confirmChoice(false);
    } catch (_disableError) {
      // Report an unknown state instead of presenting an unverified privacy choice.
    }
    if (disabledConfirmed) {
      state.controlNotice = enabled
        ? t("actions.sharingEnableUnconfirmed")
        : t("actions.sharingDisabled");
    } else {
      if (previousEntity) {
        state.entities[key] = previousEntity;
      } else {
        delete state.entities[key];
      }
      state.controlError = t("actions.choiceConfirmFailed", { error: error.message });
    }
  } finally {
    state.busyAction = "";
    render();
  }
}

async function commitUsageTelemetrySwitch(entity, enabled) {
  await commitTelemetrySwitch({
    key: "usageTelemetryEnabled",
    choiceKey: "usageTelemetryChoiceConfigured",
    extraRefreshKeys: ["usageTelemetryInstallationId"],
    waitForChoiceConfirmation: waitForUsageTelemetryChoiceConfirmation,
    entity,
    enabled,
  });
}

async function commitPerformanceTelemetrySwitch(entity, enabled) {
  await commitTelemetrySwitch({
    key: "performanceTelemetryEnabled",
    choiceKey: "performanceTelemetryChoiceConfigured",
    waitForChoiceConfirmation: waitForPerformanceTelemetryChoiceConfirmation,
    entity,
    enabled,
  });
}

// One write, bounded read-only confirmation. Each read keeps the normal entity timeout.
async function pollEntityConfirmation(read, accept, isCurrent = () => true, {
  timeoutMs = 20000, delays = [0, 250, 500, 1000],
} = {}) {
  const deadline = performance.now() + timeoutMs;
  let error = new Error(t("common.unknown"));
  for (const delay of delays) {
    const beforeDelay = deadline - performance.now();
    if (!isCurrent() || beforeDelay <= 0) break;
    if (delay) await new Promise(resolve => setTimeout(resolve, Math.min(delay, beforeDelay)));
    const remaining = deadline - performance.now();
    if (!isCurrent() || remaining <= 0) break;
    let payload;
    try {
      payload = await read(Math.min(ENTITY_REQUEST_TIMEOUT_MS, remaining));
    } catch (readError) {
      error = readError;
      continue;
    }
    if (!isCurrent() || performance.now() >= deadline) break;
    if (accept(payload)) return { confirmed: true };
  }
  return { confirmed: false, error };
}

async function confirmSelectValue(key, option, isCurrent) {
  const entity = ENTITY_DEFS[key];
  let actual = "";
  const { confirmed, error } = await pollEntityConfirmation(
    timeoutMs => fetchWithTimeout(buildEntityPath(entity.domain, entity.name), {
      cache: "no-store",
      headers: { "Cache-Control": "no-store" },
    }, timeoutMs, "", async (response) => {
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      return response.json();
    }),
    payload => {
      const value = String(payload?.value ?? payload?.state ?? "");
      if (!value) return false;
      actual = value;
      state.entities[key] = { ...(state.entities[key] || {}), ...payload, state: value, value };
      return value === option;
    },
    isCurrent,
  );
  if (confirmed || !isCurrent()) return;
  const isOverride = key === "controlModeOverride";
  const value = isOverride ? getControlModeOverrideSummary(actual) : actual;
  throw new Error(t("actions.controllerStatusUnconfirmed", {
    error: actual ? t("actions.controllerMismatch", { value }) : error.message,
  }));
}

// Feedback names the field as the settings page shows it; the firmware entity name is the fallback.
function getEntityFeedbackName(key) {
  const title = state.root?.querySelector?.(`[data-oq-settings-field="${key}"] .oq-settings-field-head h3`)?.textContent?.trim();
  return title || ENTITY_DEFS[key]?.name || key;
}

function getEntityCurrentValue(key) {
  const entity = state.entities[key];
  return entity?.value ?? entity?.state;
}

// These writes have their own confirmation or side effects, so undo is not offered for them.
const UNDO_EXCLUDED_KEYS = new Set(["controlModeOverride", "electricalCurrentLimit", "preferredConnection"]);

// Day-to-day operation of a Chill from its card (power and mode, target temperature, fan speed) is
// not a settings change, so it stays out of the change log; the Chill's settings are still logged.
const CHANGE_LOG_EXCLUDED_KEYS = new Set(
  CHILL_SLOT_CONFIGS.flatMap((panel) => [panel.keys.manualMode, panel.keys.setpoint, panel.keys.fanMode]),
);

// Successful writes go into the device change log; the label is captured now, while the field is on screen.
// The previous value is kept as undo for as long as this write's notice is the one on screen.
function recordEntityChange(key, previousValue, nextValue) {
  if (CHANGE_LOG_EXCLUDED_KEYS.has(key)) {
    state.settingsUndo = null;
    return;
  }
  const label = getEntityFeedbackName(key);
  const from = formatChangeLogValue(key, previousValue);
  const to = formatChangeLogValue(key, nextValue);
  void recordSettingsChange(label, from, to);
  const known = previousValue !== undefined && previousValue !== null && previousValue !== "";
  state.settingsUndo = known && from !== to && !UNDO_EXCLUDED_KEYS.has(key)
    ? { key, value: previousValue, label, from, to, notice: state.controlNotice }
    : null;
}

// Writes the previous value back through the same commit path, which also logs the reverse change.
// A toast passes its own undo; without one, only the undo of the notice on screen applies.
export async function undoSettingsChange(toastUndo = null) {
  const undo = toastUndo || state.settingsUndo;
  if (!undo || state.busyAction || (!toastUndo && undo.notice !== state.controlNotice)) return false;
  if (undo === state.settingsUndo) state.settingsUndo = null;
  const domain = ENTITY_DEFS[undo.key]?.domain;
  let restored = false;
  if (domain === "select") {
    restored = await commitSelect(undo.key, String(undo.value));
  } else if (domain === "switch") {
    const enabled = undo.value === true || undo.value === "true" || undo.value === "ON";
    await commitSwitch(undo.key, enabled);
    // A refresh failure afterwards reports its own error; the write itself decides here.
    restored = state.entities[undo.key]?.value === enabled;
  } else if (domain === "number") {
    restored = /^hp[12]Exclude(?:Min|Max)Hz$/.test(undo.key)
      ? await commitFrequencyRangeBoundary(undo.key, undo.value)
      : await commitNumber(undo.key, undo.value);
  } else if (domain === "time") {
    restored = await commitTime(undo.key, undo.value);
  } else if (domain === "datetime") {
    await commitDateTime(undo.key, undo.value);
    restored = !state.controlError;
  }
  if (restored) {
    state.settingsUndo = null;
    state.controlNotice = t("actions.entityRestored", { name: undo.label, value: undo.from });
    render();
  }
  return restored;
}

export async function commitSelect(key, option) {
  const entity = ENTITY_DEFS[key];
  const previousEntity = state.entities[key] ? { ...state.entities[key] } : null;
  const verifyControlModeOverride = key === "controlModeOverride";
  const verifyFlowPath = key === "qFlowPath";
  const previousUnconfirmedOverride = state.unconfirmedControlModeOverride;
  const tariffSelection = isTariffSelectionField(key);
  const controlRoot = state.root?.getRootNode?.() ?? globalThis.document;
  const restoreTariffFocus = tariffSelection && controlRoot?.activeElement?.dataset?.oqField === key;
  const verifySelection = verifyFlowPath || key === "waterSupplySource" || key === "localWaterSupplyTempSource"
    || key === "hp1ExcludeScope" || key === "hp2ExcludeScope" || key === "hpOperationMode"
    || key === "heatingSourceChoice" || key === "roomTempSource" || key === "coolingDewPointSource" || tariffSelection;
  const verify = verifySelection || verifyControlModeOverride;
  if (verifyControlModeOverride && state.controlModeOverrideBusy) return false;
  if (verifySelection && (state.busyAction || (state.savingFrequencyRange && /ExcludeScope$/.test(key)))) return false;
  const busyAction = `save-${key}`;
  const actionRevision = verifyControlModeOverride ? ++state.controlModeOverrideRevision : startEntityWriteAction(busyAction);
  const isCurrent = () => verifyControlModeOverride
    ? state.controlModeOverrideRevision === actionRevision : isEntityWriteActionCurrent(actionRevision);
  state.controlNotice = "";
  state.controlError = "";
  if (verifyControlModeOverride) {
    state.controlModeOverrideBusy = true;
    state.unconfirmedControlModeOverride = option;
  }
  if (!verify) {
    state.entities[key] = {
      ...(state.entities[key] || {}),
      state: option,
      value: option,
    };
  }
  render();

  try {
    const url = `${buildEntityPath(entity.domain, entity.name, "set")}?option=${encodeURIComponent(option)}`;
    let response;
    try {
      response = verify
        ? await fetchWithTimeout(url, { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS)
        : await fetch(url, { method: "POST" });
    } catch (error) {
      if (!verifyControlModeOverride && !verifyFlowPath) throw error;
      // The controller may already have queued the write. Only retry readback.
    }
    if (verify && !isCurrent()) return false;
    if (response && !response.ok && (!(verifyControlModeOverride || verifyFlowPath) || response.status < 500)) {
      if (verifyControlModeOverride) state.unconfirmedControlModeOverride = previousUnconfirmedOverride;
      throw new Error(`HTTP ${response.status}`);
    }
    if (verify) {
      await confirmSelectValue(key, option, isCurrent);
      if (!isCurrent()) return false;
    }
    if (verifyControlModeOverride) state.unconfirmedControlModeOverride = "";
    if (verifyFlowPath) {
      await refreshEntities(["qFlowSource", "flowEmergencyStatus", "flowEmergencyRange"], "state");
      if (!isCurrent()) return false;
    }
    delete state.drafts[key];
    delete state.inputDrafts[key];
    state.controlNotice = verifyControlModeOverride
      ? option === "Auto"
        ? t("actions.overrideRestored")
        : t("actions.overrideActivated", { option: getControlModeOverrideSummary(option) })
      : key === "preferredConnection"
        ? option === "Automatic"
          ? t("actions.autoDetect")
          : t("actions.switchStarted", { option })
      : t("actions.entityUpdated", { name: getEntityFeedbackName(key) });
    if (verifyFlowPath) return true;
    recordEntityChange(key, previousEntity?.value ?? previousEntity?.state, option);
    if (verifyControlModeOverride) return true;
    if (key === "firmwareUpdateChannel") {
      updateFirmwareState({ updateInstallCompleted: false, updateInstallCompletedVersion: "" });
      state.entities.firmwareUpdateChannel = {
        ...(state.entities.firmwareUpdateChannel || {}),
        state: option,
        value: option,
      };
      primeFirmwareUpdateState(option);
      render();
      await pollFirmwareUpdateState();
      state.controlNotice = t("actions.releaseChannelUpdated");
    } else if (key === "debugLevel") {
      state.controlNotice = t("actions.loggerLevelUpdated");
      if (state.systemModal === "webserver-logs") {
        void refreshWebServerLogHistory();
      }
    } else if (key === "preferredConnection") {
      // The controller confirms this asynchronous switch once the target is stable.
    } else if (state.appView === "settings") {
      await refreshEntities(getSettingsRefreshKeys().filter((refreshKey) => !verify || refreshKey !== key), "all");
    } else {
      await refreshEntities(["setupComplete", "strategy", "openquattEnabled", "manualCoolingEnable", "silentModeOverride", ...FLOW_SETTING_KEYS, ...LIMIT_KEYS], "state");
    }
    if (key === "strategy" && state.appView !== "settings") {
      await refreshEntities(isCurveMode(option) ? CURVE_POINTS.map((point) => point.key) : POWER_HOUSE_KEYS, "state");
    }
    return true;
  } catch (error) {
    if (verify && !isCurrent()) return false;
    if (!verify && previousEntity) {
      state.entities[key] = previousEntity;
    }
    state.controlError = t("actions.entityUpdateFailed", { name: getEntityFeedbackName(key), error: error.message });
    return false;
  } finally {
    if (verifyControlModeOverride) state.controlModeOverrideBusy = false;
    else if (!verify || ownsBusyAction(actionRevision, busyAction)) state.busyAction = "";
    render();
    const active = controlRoot?.activeElement;
    if (restoreTariffFocus && isCurrent() && state.appView === "settings" && state.settingsGroup === "tariffs"
        && (!active || active === globalThis.document?.body)) {
      state.root?.querySelector(`select[data-oq-field="${key}"]`)?.focus({ preventScroll: true });
    }
  }
}

export function getNumberSettingValidationError(key, value, entities = state.entities) {
  const normalized = parseLooseNumber(value);
  if (!Number.isFinite(normalized)) {
    return "";
  }
  if (key === "warmupTrigger" && normalized !== 0 &&
      (normalized < 0.5 || normalized > 5 || Math.abs(normalized * 10 - Math.round(normalized * 10)) > 0.0001)) {
    return t("warmup.triggerInvalid");
  }
  if (key === "boilerSupportStartThreshold") {
    const stopThreshold = parseLooseNumber(entities.boilerSupportStopThreshold?.value ?? entities.boilerSupportStopThreshold?.state);
    if (Number.isFinite(stopThreshold) && normalized <= stopThreshold) {
      return t("actions.startAboveStop", { value: stopThreshold });
    }
  }
  if (key === "boilerSupportStopThreshold") {
    const startThreshold = parseLooseNumber(entities.boilerSupportStartThreshold?.value ?? entities.boilerSupportStartThreshold?.state);
    if (Number.isFinite(startThreshold) && normalized >= startThreshold) {
      return t("actions.stopBelowStart", { value: startThreshold });
    }
  }
  const exclusionBoundary = key.match(/^hp[12]Exclude(Min|Max)Hz$/);
  if (exclusionBoundary && normalized > 0) {
    const isMinimum = exclusionBoundary[1] === "Min";
    const pairedKey = key.replace(isMinimum ? "MinHz" : "MaxHz", isMinimum ? "MaxHz" : "MinHz");
    const pairedValue = parseLooseNumber(entities[pairedKey]?.value ?? entities[pairedKey]?.state);
    if (Number.isFinite(pairedValue) && pairedValue > 0) {
      if (isMinimum && normalized > pairedValue) {
        return t("actions.minBelowMax", { value: pairedValue });
      }
      if (!isMinimum && normalized < pairedValue) {
        return t("actions.maxAboveMin", { value: pairedValue });
      }
    }
  }
  return "";
}

// A typed value outside the firmware range is reported instead of silently snapped to the nearest boundary.
export function getNumberRangeError(key, value) {
  const numeric = parseLooseNumber(value);
  if (!Number.isFinite(numeric)) {
    return "";
  }
  const meta = getNumberMeta(key);
  if (numeric >= meta.min && numeric <= meta.max) {
    return "";
  }
  return t("actions.numberOutOfRange", {
    name: getEntityFeedbackName(key),
    min: formatValue(key, meta.min),
    max: formatValue(key, meta.max),
  });
}

async function confirmSwitchReadback(key, enabled, isCurrent) {
  const weather = key === "weatherEnabled";
  const archive = key === "measurementArchiveEnabled";
  const [chunk] = buildBulkEntityChunks(weather ? [key, "weatherStatus"] : archive ? [key, "measurementArchiveStatus"] : [key], "all");
  const requestId = state.houseLearningRequestId;
  const weatherRevision = state.weatherConfigRevision;
  const { confirmed } = await pollEntityConfirmation(
    timeoutMs => fetchBulkEntityChunk(chunk, timeoutMs),
    payload => {
      if (!Array.isArray(payload?.missing) || payload.missing.includes(key)) return false;
      const readback = payload.entities?.[key];
      if (weather) {
        const status = payload.entities?.weatherStatus;
        if (payload.missing.includes("weatherStatus") || typeof status?.value !== "string") return false;
        state.entities.weatherStatus = mergeEntityPayload("weatherStatus", state.entities.weatherStatus, status);
        if (status.consent_state === "failed") throw new Error(t("weather.status.consentFailed"));
        if (status.consent_state !== (enabled ? "on" : "off")) return false;
      }
      if (archive) {
        const status = payload.entities?.measurementArchiveStatus;
        if (payload.missing.includes("measurementArchiveStatus") || typeof status?.value !== "string") return false;
        state.entities.measurementArchiveStatus = mergeEntityPayload("measurementArchiveStatus", state.entities.measurementArchiveStatus, status);
        if (status.value.startsWith("preference_error|")) throw new Error(t("measurementArchive.preference_error"));
      }
      if (readback?.value !== enabled || readback.state !== (enabled ? "ON" : "OFF")) return false;
      state.entities[key] = mergeEntityPayload(key, state.entities[key], readback);
      if (weather) state.weatherOptOutUnconfirmed = false;
      return true;
    },
    () => isCurrent() && (!weather || weatherRevision === state.weatherConfigRevision)
      && (key !== "houseLearningEnabled" || requestId === state.houseLearningRequestId),
    weather ? { timeoutMs: 5000, delays: [0, 100, 250, 500, 1000, 1500] } : undefined,
  );
  return confirmed;
}

async function commitChillUsageSwitch(panel, enabled) {
  const { keys } = panel;
  const key = keys.usageStatistics;
  const peer = getChillPeerId(panel);
  if (!peer || getChillLinkState(panel) !== "connected" || !hasEntity(key)
      || !hasEntity(keys.usageConfirmed) || state.loadingEntities || state.busyAction) return;
  const busyAction = `switch-${key}`;
  const revision = startEntityWriteAction(busyAction);
  const isCurrent = () => isEntityWriteActionCurrent(revision) && getChillPeerId(panel) === peer;
  state.controlNotice = "";
  state.controlError = "";
  render();
  try {
    const response = await fetchWithTimeout(buildEntityPath("switch", ENTITY_DEFS[key].name, enabled ? "turn_on" : "turn_off"),
      { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS);
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const [chunk] = buildBulkEntityChunks([keys.peerId, keys.linkState, key, keys.usageConfirmed], "all");
    const result = await pollEntityConfirmation(
      timeout => fetchBulkEntityChunk(chunk, timeout),
      payload => {
        if (!Array.isArray(payload?.missing) || chunk.keys.some(item => payload.missing.includes(item))) return false;
        const entities = payload.entities || {};
        const readPeer = String(entities[keys.peerId]?.value ?? entities[keys.peerId]?.state ?? "").toLowerCase().replace(/[:-]/g, "").trim();
        const link = String(entities[keys.linkState]?.value ?? entities[keys.linkState]?.state ?? "");
        if (readPeer !== peer || link !== "connected" || getChillLinkState(panel) !== "connected") return false;
        const confirmed = parseBinaryEntityState(entities[keys.usageConfirmed]);
        const value = parseBinaryEntityState(entities[key]);
        if (confirmed === null || value === null) return false;
        for (const item of [key, keys.usageConfirmed]) {
          state.entities[item] = mergeEntityPayload(item, state.entities[item], entities[item]);
        }
        return confirmed && value === enabled;
      },
      isCurrent,
      { timeoutMs: 20000, delays: [0, 250, 500, 1000, 2000, 3000, 5000, 4000] },
    );
    if (!isCurrent()) return;
    if (!result.confirmed) throw new Error(t("settingsPrivacy.chillUnconfirmed"));
    state.controlNotice = t("settingsPrivacy.chillSaved");
  } catch (_error) {
    if (isCurrent()) state.controlError = t("settingsPrivacy.chillFailed");
  } finally {
    if (ownsBusyAction(revision, busyAction)) state.busyAction = "";
    render();
  }
}

async function disableChillSupport() {
  if (state.busyAction || state.loadingEntities || !hasEntity(CHILL_MASTER_KEY)) return;
  const slots = CHILL_SLOT_CONFIGS.map(panel => ({
    panel, peer: getChillPeerId(panel), label: getChillUnitLabel(panel),
    online: getChillLinkState(panel) === "connected", observedPending: false, cleared: false,
  })).filter(item => item.peer);
  const reachable = slots.filter(item => item.online);
  const offline = slots.filter(item => !item.online);
  const unknownSlots = CHILL_SLOT_CONFIGS.filter(panel => !hasEntity(panel.keys.peerId)
    || (!getChillPeerId(panel) && Boolean(String(getEntityValue(panel.keys.peerId) ?? "").trim()))
    || (getChillPeerId(panel) && !getChillLinkState(panel)));
  const action = `switch-${CHILL_MASTER_KEY}`;
  const revision = startEntityWriteAction(action);
  const isCurrent = () => isEntityWriteActionCurrent(revision);
  state.controlError = "";
  state.controlNotice = "";
  render();
  try {
    const response = await fetchWithTimeout(buildEntityPath("switch", ENTITY_DEFS[CHILL_MASTER_KEY].name, "turn_off"),
      { method: "POST" }, 20000);
    if (!response.ok) throw new Error(`HTTP ${response.status}`);
    const keys = [CHILL_MASTER_KEY, ...reachable.flatMap(({ panel }) => [panel.keys.peerId, panel.keys.installationIdCleared])];
    const chunks = buildBulkEntityChunks(keys, "all");
    const result = await pollEntityConfirmation(
      timeout => Promise.all(chunks.map(chunk => fetchBulkEntityChunk(chunk, timeout))),
      payloads => {
        const entities = Object.assign({}, ...payloads.map(payload => payload?.entities || {}));
        if (payloads.some(payload => !Array.isArray(payload?.missing))) return false;
        const missing = payloads.flatMap(payload => payload.missing);
        const supportOff = !missing.includes(CHILL_MASTER_KEY) && parseBinaryEntityState(entities[CHILL_MASTER_KEY]) === false;
        if (supportOff) state.entities[CHILL_MASTER_KEY] = mergeEntityPayload(CHILL_MASTER_KEY, state.entities[CHILL_MASTER_KEY], entities[CHILL_MASTER_KEY]);
        for (const item of reachable) {
          const { panel, peer } = item;
          const readPeer = String(entities[panel.keys.peerId]?.value ?? entities[panel.keys.peerId]?.state ?? "").toLowerCase().replace(/[:-]/g, "").trim();
          if (missing.includes(panel.keys.installationIdCleared) || missing.includes(panel.keys.peerId)
              || readPeer !== peer || getChillPeerId(panel) !== peer) continue;
          const cleared = parseBinaryEntityState(entities[panel.keys.installationIdCleared]);
          if (cleared === false) item.observedPending = true;
          item.cleared = item.observedPending && cleared === true;
        }
        return supportOff && reachable.every(item => item.cleared);
      },
      isCurrent,
      { timeoutMs: CHILL_CLEAR_CONFIRM_TIMEOUT_MS, delays: CHILL_CLEAR_CONFIRM_DELAYS },
    );
    if (!isCurrent()) return;
    const failed = reachable.filter(item => !item.cleared);
    if (!result.confirmed) {
      state.controlError = failed.length
        ? t("settingsChill.supportClearFailed", { names: failed.map(item => item.label).join(", ") })
        : t("settingsChill.supportOffUnconfirmed");
    } else {
      state.controlNotice = t("settingsChill.supportOff");
    }
    if (offline.length) {
      const warning = t("settingsChill.supportOfflineIds", { names: offline.map(item => item.label).join(", ") });
      if (state.controlError) state.controlError += ` ${warning}`;
      else state.controlNotice += ` ${warning}`;
    }
    if (unknownSlots.length) {
      const warning = t("settingsChill.supportUnknownIds");
      if (state.controlError) state.controlError += ` ${warning}`;
      else state.controlNotice += ` ${warning}`;
    }
  } catch (_error) {
    if (isCurrent()) {
      state.controlError = t("settingsChill.supportOffUnconfirmed");
      if (offline.length) state.controlError += ` ${t("settingsChill.supportOfflineIds", { names: offline.map(item => item.label).join(", ") })}`;
      if (unknownSlots.length) state.controlError += ` ${t("settingsChill.supportUnknownIds")}`;
    }
  } finally {
    if (ownsBusyAction(revision, action)) state.busyAction = "";
    render();
  }
}

export async function commitSwitch(key, enabled) {
  const entity = ENTITY_DEFS[key];
  if (!entity) {
    return;
  }
  if (key === CHILL_MASTER_KEY && !enabled) {
    await disableChillSupport();
    return;
  }
  const chillUsage = CHILL_SLOT_CONFIGS.find((panel) => panel.keys.usageStatistics === key);
  if (chillUsage) {
    await commitChillUsageSwitch(chillUsage, enabled);
    return;
  }
  if (key === "usageTelemetryEnabled") {
    await commitUsageTelemetrySwitch(entity, enabled);
    return;
  }
  if (key === "performanceTelemetryEnabled") {
    await commitPerformanceTelemetrySwitch(entity, enabled);
    return;
  }

  const previousValue = getEntityCurrentValue(key);
  const isLearningSwitch = key === "houseLearningEnabled";
  const isWeatherSwitch = key === "weatherEnabled";
  const isArchiveSwitch = key === "measurementArchiveEnabled";
  const isPt1000Switch = key === "pt1000IgnoreFaults";
  const confirmedSwitch = isLearningSwitch || isWeatherSwitch || isArchiveSwitch || key === "phDefrostRecoveryEnabled" || isPt1000Switch;
  const name = isArchiveSwitch ? t("measurementArchive.title") : isWeatherSwitch ? t("weather.enableLabel")
    : isPt1000Switch ? t("settingsIntegrations.pt1000IgnoreFaults") : getEntityFeedbackName(key);
  if ((confirmedSwitch && state.busyAction) || (isLearningSwitch && state.houseLearningReset === "pending")) return;
  if (isLearningSwitch) {
    state.houseLearningRequestId += 1;
    state.houseLearningEndpointChecking = false;
  }
  if (isWeatherSwitch) {
    state.weatherConfigRevision += 1;
    if (!enabled) state.weatherOptOutUnconfirmed = true;
  }
  if (isLearningSwitch || isWeatherSwitch) invalidateWeatherForecast();

  const busyAction = `switch-${key}`;
  const actionRevision = startEntityWriteAction(busyAction);
  const weatherRevision = state.weatherConfigRevision;
  const isCurrent = () => isEntityWriteActionCurrent(actionRevision)
    && (!isWeatherSwitch || weatherRevision === state.weatherConfigRevision);
  state.controlNotice = "";
  state.controlError = "";
  if (isPt1000Switch) delete state.entities[key];
  render();

  try {
    const action = enabled ? "turn_on" : "turn_off";
    const path = buildEntityPath(entity.domain, entity.name, action);
    const response = confirmedSwitch
      ? await fetchWithTimeout(path, { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS)
      : await fetch(path, { method: "POST" });
    if (confirmedSwitch && !isCurrent()) return;
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    if (confirmedSwitch) {
      const staleStatus = isLearningSwitch ? state.houseLearningFetchPromise : null;
      if (isLearningSwitch) {
        // Fence status and switch reads issued before the controller acknowledged the write.
        state.houseLearningRequestId = Number(state.houseLearningRequestId || 0) + 1;
        state.houseLearningEndpointChecking = false;
        state.houseLearningStatus = null;
        render();
      }
      const confirmed = await confirmSwitchReadback(key, enabled, isCurrent);
      if (!isCurrent()) return;
      if (staleStatus) await staleStatus;
      if (!isCurrent()) return;
      if (isLearningSwitch) await refreshHouseLearningStatus({ force: true });
      if (!isCurrent()) return;
      if (!confirmed) throw new Error(t(isArchiveSwitch ? "measurementArchive.unconfirmed"
        : isLearningSwitch ? "learning.switchUnconfirmed"
        : isWeatherSwitch ? "weather.switchUnconfirmed" : "actions.savedChoiceNotConfirmed"));
      state.controlNotice = t(enabled ? "actions.entityEnabled" : "actions.entityDisabled", { name });
      recordEntityChange(key, previousValue, enabled);
      return;
    }
    state.entities[key] = {
      ...(state.entities[key] || {}),
      value: enabled,
      state: enabled,
    };
    state.controlNotice = t(enabled ? "actions.entityEnabled" : "actions.entityDisabled", { name });
    recordEntityChange(key, previousValue, enabled);
    state.busyAction = "";
    if (state.appView === "overview") {
      await refreshEntities([...OVERVIEW_KEYS, ...HEADER_ENTITY_KEYS, "setupComplete", ...FIRMWARE_ENTITY_KEYS], "state");
    } else if (state.appView === "settings") {
      await refreshEntities(getSettingsRefreshKeys(), "all");
      if (SETTINGS_STORAGE_KEYS.includes(key)) {
        refreshSettingsStorageStateSoon();
      }
    } else {
      await refreshEntities(["setupComplete", "strategy", "openquattEnabled", "manualCoolingEnable", "silentModeOverride", ...FLOW_SETTING_KEYS, ...LIMIT_KEYS], "state");
    }
    render();
  } catch (error) {
    if (confirmedSwitch && !isCurrent()) return;
    if (isPt1000Switch) delete state.entities[key];
    state.controlError = t("actions.entityAdjustFailed", { name, error: error.message });
    render();
  } finally {
    if (!confirmedSwitch || ownsBusyAction(actionRevision, busyAction)) state.busyAction = "";
    render();
    if (isWeatherSwitch && isCurrent()) void refreshWeatherForecast({ force: true });
  }
}

export async function commitNumber(key, value, successNotice = "") {
  const entity = ENTITY_DEFS[key];
  const normalized = normalizeNumber(key, value);
  const validationError = getNumberSettingValidationError(key, normalized);
  if (validationError) {
    beginEntityWriteAction();
    state.controlNotice = "";
    state.controlError = validationError;
    state.inputDrafts[key] = String(value ?? "");
    state.drafts[key] = normalized;
    render();
    return false;
  }
  const previousValue = getEntityCurrentValue(key);
  const verify = ["houseColdTemp", "houseOutdoorMax", "housePower"].includes(key);
  const busyAction = `save-${key}`;
  const actionRevision = startEntityWriteAction(busyAction);
  const isCurrent = () => isEntityWriteActionCurrent(actionRevision);
  state.controlNotice = "";
  state.controlError = "";
  state.inputDrafts[key] = String(value ?? "");
  state.drafts[key] = normalized;
  render();

  let succeeded = false;
  try {
    const response = await fetch(
      `${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`,
      { method: "POST" }
    );
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    if (verify) {
      const [chunk] = buildBulkEntityChunks([key], "state");
      const { confirmed } = await pollEntityConfirmation(
        timeoutMs => fetchBulkEntityChunk(chunk, timeoutMs),
        payload => {
          const readback = payload?.entities?.[key];
          if (!Array.isArray(payload?.missing) || payload.missing.includes(key) || !readback) return false;
          state.entities[key] = mergeEntityPayload(key, state.entities[key], readback);
          return parseLooseNumber(readback.value ?? readback.state) === normalized;
        },
        isCurrent,
      );
      if (!isCurrent()) return false;
      if (!confirmed) throw new Error(t("actions.savedChoiceNotConfirmed"));
    }
    delete state.drafts[key];
    delete state.inputDrafts[key];
    succeeded = true;
    state.controlNotice = successNotice || t("actions.entityUpdated", { name: getEntityFeedbackName(key) });
    recordEntityChange(key, previousValue, normalized);
    const tariffField = state.settingsGroup === "tariffs" && TARIFF_SETTING_KEYS.includes(key);
    await refreshEntities(
      state.appView === "settings"
        ? (tariffField ? getSettingsGroupHydrationKeys("tariffs") : getSettingsRefreshKeys())
        : [...new Set([key, "setupComplete", "strategy", ...FLOW_SETTING_KEYS, ...LIMIT_KEYS])],
      "state"
    );
  } catch (error) {
    if (verify && !isCurrent()) return false;
    state.inputDrafts[key] = String(normalized).replace(".", ",");
    state.controlError = t("actions.entityUpdateFailed", { name: getEntityFeedbackName(key), error: error.message });
  } finally {
    if (!verify || ownsBusyAction(actionRevision, busyAction)) state.busyAction = "";
    render();
  }
  return succeeded;
}

const frequencyExclusionWarningKeys = (hp) => ["dayMaxHz", "silentMaxHz", `${hp}AutomaticFrequencies`];
const frequencyExclusionKeys = (hp) => [`${hp}ExcludeMinHz`, `${hp}ExcludeMaxHz`, `${hp}ExcludeScope`];

async function readFrequencyExclusionConfirmationValues(hp) {
  const keys = [...frequencyExclusionKeys(hp), ...frequencyExclusionWarningKeys(hp)];
  const [chunk] = buildBulkEntityChunks(keys, "state");
  const payload = await fetchBulkEntityChunk(chunk);
  const read = (field) => payload.entities?.[field]?.value ?? payload.entities?.[field]?.state;
  if (!Array.isArray(payload?.missing)
      || keys.some((field) => payload.missing.includes(field) || read(field) == null)
      || !["Always", "Quiet hours", "Off"].includes(read(keys[2]))
      || [keys[0], keys[1], keys[3], keys[4]].some((field) => {
        const hz = parseLooseNumber(read(field));
        return !Number.isInteger(hz) || hz < 0 || hz > 120;
      })) {
    throw new Error(t("actions.savedChoiceNotConfirmed"));
  }
  return read;
}

export async function confirmFrequencyExclusionChange(hp, edits, launcher) {
  if (edits.Scope === "Off") return true;
  const revision = getEntityWriteRevision();
  const canWrite = () => isEntityWriteActionCurrent(revision)
    && !state.savingFrequencyRange && !state.busyAction && !state.settingsBackupBusy;
  try {
    const read = "Scope" in edits ? await readFrequencyExclusionConfirmationValues(hp) : undefined;
    if (!canWrite()) throw new Error(t("actions.frequencyRangeChanged"));
    const current = getFrequencyExclusionModel(hp, {}, read);
    if ("Scope" in edits && current.invalidRange) {
      state.controlError = t("settingsControls.invalidRange");
      return false;
    }
    const warning = getFrequencyExclusionSaveWarning(hp, edits, read);
    if (!warning) return true;
    if (!await requestConfirmation({ title: t("frequencyExclusion.confirmTitle"), copy: warning, confirmLabel: t("common.save") }, launcher)) {
      return false;
    }
    const fresh = await readFrequencyExclusionConfirmationValues(hp);
    if (canWrite() && JSON.stringify(getFrequencyExclusionModel(hp, {}, fresh)) === JSON.stringify(current)
        && getFrequencyExclusionSaveWarning(hp, edits, fresh) === warning) return true;
  } catch {
    // A missing readback invalidates the consent for this write.
  }
  state.controlError = t("actions.frequencyRangeChanged");
  return false;
}

export async function commitFrequencyRangeBoundary(key, value) {
  const hp = key.slice(0, 3);
  const keys = frequencyExclusionKeys(hp);
  if (!hasEntity(keys[2])) keys.pop();
  const boundary = keys.indexOf(key);
  const saved = (entity, index) => index === 2
    ? String(entity?.value ?? entity?.state ?? "")
    : parseLooseNumber(entity?.value ?? entity?.state);
  const before = keys.map((field, index) => saved(state.entities[field], index));
  const normalized = normalizeNumber(key, value);
  const clearDraft = () => {
    delete state.drafts[key];
    delete state.inputDrafts[key];
  };
  if (state.savingFrequencyRange) return false;
  if (state.busyAction || state.settingsBackupBusy) {
    clearDraft();
    state.controlError = t("actions.frequencyRangeBusy");
    render();
    return false;
  }

  const busyAction = `save-${key}`;
  const revision = startEntityWriteAction(busyAction);
  state.savingFrequencyRange = key;
  state.frequencyRangeWriteRevision += 1;
  state.controlNotice = "";
  state.controlError = "";
  state.drafts[key] = normalized;
  state.inputDrafts[key] = String(normalized);
  render();

  const name = getEntityFeedbackName(key);
  const [chunk] = buildBulkEntityChunks(keys, "state");
  const [preflightChunk] = buildBulkEntityChunks([...keys, ...frequencyExclusionWarningKeys(hp)], "state");
  const unconfirmed = () => new Error(t("actions.savedChoiceNotConfirmed"));
  const read = async (request, timeoutMs) => {
    const payload = await fetchBulkEntityChunk(request, timeoutMs);
    if (!Array.isArray(payload?.missing) || keys.some((field) => payload.missing.includes(field))) throw unconfirmed();
    const values = keys.map((field, index) => saved(payload.entities?.[field], index));
    if (values.slice(0, 2).some((hz) => !Number.isInteger(hz) || hz < 0 || hz > 120)
        || (keys.length > 2 && !["Always", "Quiet hours", "Off"].includes(values[2]))) throw unconfirmed();
    for (const field of keys) {
      state.entities[field] = mergeEntityPayload(field, state.entities[field], payload.entities[field]);
    }
    return { values, entities: payload.entities };
  };

  try {
    const { values: current, entities } = await read(preflightChunk);
    if (current.some((field, index) => field !== before[index]) || !isEntityWriteActionCurrent(revision)) {
      throw new Error(t("actions.frequencyRangeChanged"));
    }
    const error = getNumberSettingValidationError(key, normalized);
    if (error) throw new Error(error);
    if (current[boundary] === normalized) return true;

    const readWarningValue = (field) => entities[field]?.value ?? entities[field]?.state;
    const edits = { [boundary === 0 ? "MinHz" : "MaxHz"]: normalized };
    const warning = getFrequencyExclusionSaveWarning(hp, edits, readWarningValue);
    if (warning) {
      if (!await requestConfirmation({ title: t("frequencyExclusion.confirmTitle"), copy: warning, confirmLabel: t("common.save") })) {
        return false;
      }
      const fresh = await read(preflightChunk);
      const freshWarning = getFrequencyExclusionSaveWarning(hp, edits, (field) =>
        fresh.entities[field]?.value ?? fresh.entities[field]?.state);
      if (!isEntityWriteActionCurrent(revision) || state.settingsBackupBusy
          || fresh.values.some((field, index) => field !== current[index]) || freshWarning !== warning) {
        throw new Error(t("actions.frequencyRangeChanged"));
      }
      const freshError = getNumberSettingValidationError(key, normalized);
      if (freshError) throw new Error(freshError);
    }

    const { domain, name: entityName } = ENTITY_DEFS[key];
    const url = `${buildEntityPath(domain, entityName, "set")}?value=${encodeURIComponent(normalized)}`;
    let writeError;
    try {
      const response = await fetchWithTimeout(url, { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS);
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
    } catch (error) {
      writeError = error;
    }
    // Another setting may use the global write revision while this response is in flight.
    // Always reconcile this boundary on its own before unlocking the frequency controls.
    const { confirmed } = await pollEntityConfirmation((timeoutMs) => read(chunk, timeoutMs),
      ({ values }) => values.every((field, index) => field === (index === boundary ? normalized : current[index])));
    if (!confirmed) throw writeError || unconfirmed();
    if (ownsBusyAction(revision, busyAction)) {
      state.controlNotice = t("actions.entityUpdated", { name });
      recordEntityChange(key, current[boundary], normalized);
    } else {
      void recordSettingsChange(name, formatChangeLogValue(key, current[boundary]), formatChangeLogValue(key, normalized));
    }
    return true;
  } catch (error) {
    state.controlError = t("actions.entityUpdateFailed", { name, error: error.message });
    return false;
  } finally {
    clearDraft();
    state.savingFrequencyRange = "";
    if (ownsBusyAction(revision, busyAction)) state.busyAction = "";
    render();
  }
}

export async function disableRange(minKey, maxKey) {
  if (state.savingFrequencyRange || state.settingsBackupBusy) return false;
  const keys = [minKey, maxKey];
  state.inputDrafts[minKey] = state.inputDrafts[maxKey] = "0";
  render();
  const minStored = await commitNumber(minKey, 0);
  const firstError = state.controlError;
  const maxStored = await commitNumber(maxKey, 0);
  const writeError = firstError || state.controlError;
  keys.forEach((key) => {
    delete state.drafts[key];
    delete state.inputDrafts[key];
  });

  let valuesConfirmed = false;
  let verificationError = "";
  try {
    await refreshEntities(keys, "all");
    valuesConfirmed = keys.every((key) => Number(getEntityValue(key)) === 0);
  } catch (error) {
    verificationError = error.message;
  }
  if (minStored && maxStored && valuesConfirmed) {
    state.controlNotice = t("actions.frequencyExclusionDisabled");
    state.controlError = "";
    render();
    return true;
  }

  state.controlNotice = "";
  state.controlError = writeError || verificationError || t("actions.frequencyExclusionDisableFailed");
  render();
  return false;
}

export async function commitTime(key, value) {
  const entity = ENTITY_DEFS[key];
  const normalized = normalizeTimeValue(value);
  if (!normalized || state.savingTimeFields.has(key)) return false;
  const previousValue = getEntityCurrentValue(key);
  state.savingTimeFields.add(key);
  state.timeWriteRevision += 1;
  state.inputDrafts[key] = String(value);
  startEntityWriteAction(`save-${key}`);
  state.controlNotice = "";
  state.controlError = "";
  render();

  try {
    const response = await fetchWithTimeout(
      `${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`,
      { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS
    );
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    const payload = await fetchWithTimeout(
      buildEntityPath(entity.domain, entity.name), { cache: "no-store" }, ENTITY_REQUEST_TIMEOUT_MS, "",
      async (confirmation) => {
        if (!confirmation.ok) throw new Error(`HTTP ${confirmation.status}`);
        return confirmation.json();
      }
    );
    state.entities[key] = { ...(state.entities[key] || {}), ...payload, value: payload.value ?? payload.state ?? "" };
    if (normalizeTimeValue(payload.value ?? payload.state) !== normalized) {
      throw new Error(t("actions.timeNotConfirmed"));
    }
    delete state.inputDrafts[key];
    state.controlNotice = t("actions.entityUpdated", { name: getEntityFeedbackName(key) });
    recordEntityChange(key, normalizeTimeValue(previousValue), normalized);
    return true;
  } catch (error) {
    // Keep the attempted value visible so the user can retry without retyping.
    state.controlError = t("actions.entityUpdateFailed", { name: getEntityFeedbackName(key), error: error.message });
    return false;
  } finally {
    state.savingTimeFields.delete(key);
    state.timeWriteRevision += 1;
    if (state.busyAction === `save-${key}`) state.busyAction = "";
    render();
  }
}

export async function commitText(key, value) {
  if (key === "weatherLocation") return commitWeatherLocation(value);
  const entity = ENTITY_DEFS[key];
  const normalized = String(value || "").trim();
  startEntityWriteAction(`save-${key}`);
  state.controlNotice = "";
  state.controlError = "";
  state.inputDrafts[key] = String(value ?? "");
  state.drafts[key] = normalized;
  render();

  try {
    const response = await fetch(
      `${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`,
      { method: "POST" }
    );
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    state.entities[key] = {
      ...(state.entities[key] || {}),
      value: normalized,
      state: normalized,
    };
    delete state.drafts[key];
    delete state.inputDrafts[key];
    state.controlNotice = t("actions.entityUpdated", { name: getEntityFeedbackName(key) });
    await refreshEntities(
      state.appView === "settings"
        ? getSettingsRefreshKeys()
        : [key, "setupComplete"],
      "state"
    );
  } catch (error) {
    state.inputDrafts[key] = normalized;
    state.controlError = t("actions.entityUpdateFailed", { name: getEntityFeedbackName(key), error: error.message });
  } finally {
    state.busyAction = "";
    render();
  }
}

export async function postDateTimeValue(key, value) {
  const entity = ENTITY_DEFS[key];
  const normalized = normalizeDateTimeValue(value) || OPENQUATT_RESUME_CLEAR_VALUE;
  const response = await fetch(
    `${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(normalized)}`,
    { method: "POST" }
  );
  if (!response.ok) {
    throw new Error(`HTTP ${response.status}`);
  }
  state.entities[key] = {
    ...(state.entities[key] || {}),
    value: normalized,
    state: normalized,
  };
  return normalized;
}

export async function postSwitchState(key, enabled) {
  const entity = ENTITY_DEFS[key];
  const action = enabled ? "turn_on" : "turn_off";
  const response = await fetch(buildEntityPath(entity.domain, entity.name, action), { method: "POST" });
  if (!response.ok) {
    throw new Error(`HTTP ${response.status}`);
  }
  state.entities[key] = {
    ...(state.entities[key] || {}),
    value: enabled,
    state: enabled,
  };
  return enabled;
}

export async function refreshOpenQuattControlState() {
  await refreshEntities(
    [...new Set([...OVERVIEW_KEYS, ...HEADER_ENTITY_KEYS, "setupComplete", ...FIRMWARE_ENTITY_KEYS])],
    "state"
  );
}

export async function commitDateTime(key, value) {
  const entity = ENTITY_DEFS[key];
  const normalized = normalizeDateTimeValue(value);
  const previousValue = getEntityCurrentValue(key);
  startEntityWriteAction(`save-${key}`);
  state.controlNotice = "";
  state.controlError = "";
  render();

  try {
    await postDateTimeValue(key, normalized);
    state.controlNotice = t("actions.entityUpdated", { name: getEntityFeedbackName(key) });
    recordEntityChange(key, previousValue, normalized);
    await refreshEntities(
      state.appView === "settings"
        ? getSettingsRefreshKeys()
        : [key, "setupComplete", "openquattEnabled"],
      "state"
    );
  } catch (error) {
    state.controlError = t("actions.entityUpdateFailed", { name: getEntityFeedbackName(key), error: error.message });
  } finally {
    state.busyAction = "";
    render();
  }
}

export async function commitOpenQuattRegulationPause(rawResumeValue) {
  const scheduledValue = normalizeDateTimeValue(rawResumeValue);
  if (rawResumeValue && !scheduledValue) {
    beginEntityWriteAction();
    state.controlError = t("actions.pauseInvalidMoment");
    render();
    return;
  }
  if (scheduledValue && !hasEntity("openquattResumeAt")) {
    beginEntityWriteAction();
    state.controlError = t("actions.pauseUnavailableFw");
    render();
    return;
  }

  startEntityWriteAction("openquatt-regulation");
  state.controlNotice = "";
  state.controlError = "";
  render();

  let resumeScheduled = false;
  try {
    if (hasEntity("openquattResumeAt")) {
      await postDateTimeValue("openquattResumeAt", scheduledValue || OPENQUATT_RESUME_CLEAR_VALUE);
      resumeScheduled = Boolean(scheduledValue);
    }
    await postSwitchState("openquattEnabled", false);
    state.pauseResumeDraft = scheduledValue ? toDateTimeInputValue(scheduledValue) : "";
    state.systemModal = "";
    state.controlNotice = scheduledValue
      ? t("actions.pauseUntil", { when: formatOpenQuattResumeDateTime(scheduledValue) })
      : t("actions.pauseIndefinite");
    await refreshOpenQuattControlState();
  } catch (error) {
    if (resumeScheduled && hasEntity("openquattResumeAt")) {
      try {
        await postDateTimeValue("openquattResumeAt", OPENQUATT_RESUME_CLEAR_VALUE);
      } catch (_rollbackError) {
        // Best effort rollback to avoid leaving a stray resume moment behind.
      }
    }
    state.controlError = t("actions.regulationUpdateFailed", { error: error.message });
  } finally {
    state.busyAction = "";
    render();
  }
}

export async function commitOpenQuattRegulationResumeNow() {
  startEntityWriteAction("openquatt-regulation");
  state.controlNotice = "";
  state.controlError = "";
  render();

  try {
    await postSwitchState("openquattEnabled", true);
    state.pauseResumeDraft = "";
    state.systemModal = "";
    state.controlNotice = t("actions.regulationResumed");
    await refreshOpenQuattControlState();
  } catch (error) {
    state.controlError = t("actions.regulationEnableFailed", { error: error.message });
  } finally {
    state.busyAction = "";
    render();
  }
}

export async function triggerButton(action) {
  const entity = ENTITY_DEFS[action];
  startEntityWriteAction(action);
  state.controlError = "";
  state.controlNotice = "";
  render();

  try {
    const response = await fetch(buildEntityPath(entity.domain, entity.name, "press"), {
      method: "POST",
    });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    state.controlNotice = action === "apply"
      ? t("actions.setupCompleted")
      : t("actions.quickStartReset");
    await refreshEntities(["setupComplete"], "state");
    clearQuickStartSetupInstall();
    state.quickStartSetupUpdateComplete = false;
    if (action === "reset") {
      state.currentStep = QUICK_STEPS[0].id;
      state.quickStartSetupDraft = "";
      state.quickStartSetupConfirmation = "";
      state.quickStartModalMode = "wizard";
      state.quickStartModalOpen = true;
    }
    state.quickStartModalOpen = action !== "apply";
    setAppView("overview", { syncMode: "replace" });
    syncEntities({ forceFast: true });
  } catch (error) {
    state.controlError = t("actions.actionFailedFor", { name: entity.name, error: error.message });
  } finally {
    state.busyAction = "";
    render();
  }
}

export function queueHpWaterCalibrationApplyAnchor() {
  window.requestAnimationFrame(() => {
    if (!state.root || state.systemModal !== "service-task-hp-water-calibration") {
      return;
    }
    const scroller = state.root.querySelector("[data-oq-service-task-scroller]");
    const target = state.root.querySelector("[data-oq-hp-water-calibration-actions]");
    if (!scroller || !target) {
      return;
    }
    const scrollerRect = scroller.getBoundingClientRect();
    const targetRect = target.getBoundingClientRect();
    const nextTop = scroller.scrollTop + targetRect.top - scrollerRect.top - 24;
    scroller.scrollTop = Math.max(0, nextTop);
  });
}

export async function triggerIncidentAction(hpIndex, kind, confirmation) {
  const endpoint = kind === "start_failure_retry"
    ? "/openquatt/incidents/retry-start"
    : kind === "confirm_odu_power_cycle"
      ? "/openquatt/incidents/confirm-odu-power-cycle"
      : "";
  if (!endpoint || (hpIndex !== 1 && hpIndex !== 2)) return;
  const matchingPendingAction = state.incidentAction?.pending
      && state.incidentAction.hp === hpIndex
      && state.incidentAction.kind === kind;
  if (matchingPendingAction &&
      !state.incidentAction.outcomeUnknown) {
    await refreshIncidentMonitoringData({ force: true });
    return;
  }

  const requestId = matchingPendingAction
    ? state.incidentAction.requestId
    : createIncidentActionRequestId();
  startEntityWriteAction(`incident-${kind}-hp${hpIndex}`);
  state.controlError = "";
  state.controlNotice = "";
  state.incidentAction = {
    hp: hpIndex,
    kind,
    requestId,
    pending: true,
    ok: null,
    result: "",
  };
  render();

  try {
    const accepted = await postIncidentActionRequest(
      fetch,
      endpoint,
      hpIndex,
      requestId,
      confirmation?.csrfToken ?? state.incidentMonitoringSnapshot?.actionCsrfToken ?? "",
      async () => {
        await refreshIncidentMonitoringData({ force: true });
        return state.incidentMonitoringSnapshot?.actionCsrfToken || "";
      },
      confirmation?.revision,
    );
    state.incidentAction = {
      hp: hpIndex,
      kind,
      requestId,
      pending: true,
      ok: null,
      result: "",
    };
    state.controlNotice = t("actions.hpActionAccepted", { hp: hpIndex });
    render();

  } catch (error) {
    const definitive = error.incidentActionDefinitive === true;
    state.incidentAction = definitive
      ? {
          hp: hpIndex,
          kind,
          requestId,
          pending: false,
          ok: false,
          result: "",
          message: error.message || String(error),
        }
      : {
          hp: hpIndex,
          kind,
          requestId,
          pending: true,
          outcomeUnknown: true,
          ok: null,
          result: "",
          message: error.message || String(error),
        };
    if (definitive) {
      state.controlError = t("actions.hpActionFailed", { hp: hpIndex, error: error.message || error });
    } else {
      state.controlNotice = t("actions.hpActionResponseLost", { hp: hpIndex });
    }
  } finally {
    for (const delayMs of [0, 500, 1500]) {
      if (!state.incidentAction.pending) break;
      if (delayMs) {
        await new Promise((resolve) => window.setTimeout(resolve, delayMs));
      }
      await refreshIncidentMonitoringData({ force: true });
    }
    state.busyAction = "";
    render();
  }
}

export async function triggerNamedButton(key, options = {}) {
  const entity = ENTITY_DEFS[key];
  if (!entity) {
    return;
  }
  const refreshAfterRestart = options.reconnectMode === "restart";
  if (refreshAfterRestart) {
    armRestartRefresh();
  }
  startEntityWriteAction(key);
  state.controlError = "";
  state.controlNotice = "";
  render();

  try {
    const response = await fetch(buildEntityPath(entity.domain, entity.name, "press"), {
      method: "POST",
    });
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    if (refreshAfterRestart) {
      state.restartRefresh.ok = 1;
    }
    const keepCommissioningModalOpen = [
      "commissioningCm100Start",
      "commissioningCm100Stop",
      "boilerPowerTestStart",
      "boilerPowerTestAbort",
      "boilerPowerTestApply",
      "flowCalibrationStart",
      "flowCalibrationAbort",
      "flowAutotuneStart",
      "flowAutotuneAbort",
      "flowAutotuneApply",
      "airPurgeStart",
      "airPurgeAbort",
      "hpWaterCalibrationStart",
      "hpWaterCalibrationAbort",
      "hpWaterCalibrationApply",
      "manualFlowStart",
      "manualFlowAbort",
      "manualFlowApplyHeating",
      "manualFlowApplyCooling",
      "manualHpStart",
      "manualHpAbort",
      "trendHistoryFlush",
      "decisionLogHistoryFlush",
      "decisionLogHistoryClear",
      "houseLearningReset",
      "measurementArchiveClear",
      "lifetimeEnergyHistoryCapture",
      "lifetimeEnergyHistoryClear",
    ].includes(key);
    if (!keepCommissioningModalOpen) {
      stopLoginAuthStatusPolling();
      state.systemModal = "";
    }
    state.controlNotice = key === "airPurgeStart" || key === "airPurgeAbort"
      ? ""
      : (options.successNotice ?? `${entity.name} gestart.`);
    if (options.reconnectMode) {
      beginDeviceReconnect(options.reconnectMode);
    }
    if (refreshAfterRestart) {
      awaitRestartEvidence();
    }
    if (Array.isArray(options.refreshKeys) && options.refreshKeys.length) {
      const refreshDelayMs = Number(options.refreshDelayMs || 0);
      if (Number.isFinite(refreshDelayMs) && refreshDelayMs > 0) {
        await new Promise((resolve) => window.setTimeout(resolve, refreshDelayMs));
      }
      await refreshEntities(options.refreshKeys, "state");
    }
    if (options.refreshIncidentMonitoring === true) {
      await refreshIncidentMonitoringData({ force: true });
    }
  } catch (error) {
    if (key === "commissioningCm100Start") {
      state.pendingCommissioningCm100Start = false;
      state.commissioningTaskLock = "";
    } else if (key === "boilerPowerTestStart") {
      state.pendingBoilerPowerTestStart = false;
      state.commissioningTaskLock = "";
    } else if (key === "flowAutotuneStart") {
      state.pendingFlowAutotuneStart = false;
      state.commissioningTaskLock = "";
    } else if (key === "airPurgeStart") {
      state.pendingAirPurgeStart = false;
      state.commissioningTaskLock = "";
    } else if (key === "hpWaterCalibrationStart") {
      state.pendingHpWaterCalibrationStart = false;
      state.commissioningTaskLock = "";
    } else if (key === "manualFlowStart") {
      state.pendingManualFlowStart = false;
      state.commissioningTaskLock = "";
    } else if (key === "manualHpStart") {
      state.pendingManualHpStart = false;
      state.commissioningTaskLock = "";
    }
    if (refreshAfterRestart && isLikelyDeviceConnectionError(error.message)) {
      state.restartRefresh.ok = 2;
      awaitRestartEvidence();
      beginDeviceReconnect("restart", error.message);
      state.controlNotice = options.successNotice || `${entity.name} gestart.`;
    } else {
      if (refreshAfterRestart) {
        clearRestartRefresh();
      }
      state.controlError = t("actions.actionFailedWithPrefix", { prefix: options.errorPrefix || t("actions.actionFailedName", { name: entity.name }), error: error.message });
    }
  } finally {
    state.busyAction = "";
    render();
    if (key === "hpWaterCalibrationApply") {
      queueHpWaterCalibrationApplyAnchor();
    }
  }
}

export async function triggerNamedButtonGroup(keys, options = {}) {
  const entities = keys.map((key) => ENTITY_DEFS[key]).filter(Boolean);
  if (entities.length === 0) return;

  const busyAction = String(options.busyAction || "named-button-group");
  startEntityWriteAction(busyAction);
  state.controlError = "";
  state.controlNotice = "";
  render();

  try {
    const results = await Promise.allSettled(entities.map(async (entity) => {
      const response = await fetch(buildEntityPath(entity.domain, entity.name, "press"), { method: "POST" });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
    }));

    const failed = results.find((result) => result.status === "rejected");
    const refreshDelayMs = Number(options.refreshDelayMs || 0);
    if (Number.isFinite(refreshDelayMs) && refreshDelayMs > 0) {
      await new Promise((resolve) => window.setTimeout(resolve, refreshDelayMs));
    }
    if (Array.isArray(options.refreshKeys) && options.refreshKeys.length) {
      await refreshEntities(options.refreshKeys, "state");
    }
    if (failed) throw failed.reason;

    const refreshUntil = typeof options.refreshUntil === "function" ? options.refreshUntil : null;
    const refreshIntervalMs = Math.max(0, Number(options.refreshIntervalMs || 0));
    const refreshTimeoutMs = Math.max(0, Number(options.refreshTimeoutMs || 0));
    const refreshStartedAt = Date.now();
    while (refreshUntil && !refreshUntil()) {
      if (state.busyAction !== busyAction) return;
      if (Date.now() - refreshStartedAt >= refreshTimeoutMs) {
        throw new Error(options.refreshTimeoutMessage || t("actions.resultTimeout"));
      }
      await new Promise((resolve) => window.setTimeout(resolve, refreshIntervalMs));
      await refreshEntities(options.refreshKeys, "state");
    }

    if (state.busyAction === busyAction) {
      state.controlNotice = options.successNotice || t("actions.actionsStarted");
    }
  } catch (error) {
    if (state.busyAction === busyAction) {
      state.controlError = t("actions.actionFailedWithPrefix", { prefix: options.errorPrefix || t("actions.actionFailed"), error: error.message });
    }
  } finally {
    if (state.busyAction === busyAction) state.busyAction = "";
    render();
  }
}

export function updateCurveDraftFromPointer(clientY) {
  const svg = state.root ? state.root.querySelector(".oq-helper-curve-svg") : null;
  if (!svg || !state.draggingCurveKey) {
    return;
  }

  const rect = svg.getBoundingClientRect();
  const plotTop = 20;
  const plotHeight = 158;
  const localY = ((clientY - rect.top) / rect.height) * 186;
  const clampedY = Math.min(plotTop + plotHeight, Math.max(plotTop, localY));
  const value = 70 - ((clampedY - plotTop) / plotHeight) * 50;
  if (updateCurvePointDraft(state.draggingCurveKey, value)) {
    render();
  }
}
