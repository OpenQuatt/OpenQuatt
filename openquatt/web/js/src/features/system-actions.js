import { getControlModeOverrideChoices } from "../core/control-mode-override.js";
import { hasEntity } from "../core/app-shared.js";
import { setEntityBackupValue, verifyEntityBackupSelectState } from "../core/entity-backup.js";
import { getEntityValue, getOpenQuattPauseDraftValue, getOpenQuattPausePresetValue } from "../core/entity-store.js";
import { commitNumber, commitOpenQuattRegulationPause, commitOpenQuattRegulationResumeNow, commitSelect, triggerNamedButton } from "../core/entity-write-actions.js";
import { refreshEntities } from "../core/entity-sync.js";
import { invokeActionMap } from "../core/action-router.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { FLOW_CALIBRATION_MODAL_ID, syncUrlAppView } from "../core/navigation.js";
import { getRuntimeCounterResetKey } from "./device-context.js";
import { clearPreparedDebugRecordingCopy, clearDebugRecordingDevicePollTimer, scheduleDebugRecordingDeviceStatusPoll } from "./debug-recording.js";
import { refreshAuthStatus, stopLoginAuthStatusPolling } from "./security-actions.js";
import { clearSettingsBackupDraft, isSettingsBackupDialog } from "./storage-history.js";
import { fetchPowerHouseRequestSnapshot } from "./power-house-request.js";
import { t } from "../i18n/index.js";

function closeSystemModal() {
  if (state.settingsBackupBusy && isSettingsBackupDialog()) return;
  stopLoginAuthStatusPolling();
  clearDebugRecordingDevicePollTimer();
  const wasElectricalLimitConfirm = state.systemModal === "electrical-limit-confirm";
  const wasSystemRecorder = state.systemModal === "debug-recording";
  const wasFlowCalibration = state.systemModal === FLOW_CALIBRATION_MODAL_ID;
  const wasHistoryImport = Boolean(state.settingsStorageImportLink);
  const returnToQuickStart = state.systemModal === "history-storage"
    && state.settingsStorageHasOverview && state.quickStartModalOpen;
  state.systemModal = "";
  state.settingsStorageImportLink = "";
  state.settingsStorageFileFocusPending = false;
  state.authDraftCurrentPassword = "";
  state.authDraftNewPassword = "";
  state.authDraftConfirmPassword = "";
  state.authNotice = "";
  state.authError = "";
  state.apiSecurityNotice = "";
  state.apiSecurityError = "";
  state.pendingControlModeOverride = "";
  state.pendingControlModeOverrideChoice = "";
  if (wasElectricalLimitConfirm) {
    // Annuleren zet het invoerveld terug op de bevestigde waarde.
    delete state.drafts.electricalCurrentLimit;
    delete state.inputDrafts.electricalCurrentLimit;
    state.pendingElectricalLimit = null;
  }
  clearSettingsBackupDraft();
  if (wasSystemRecorder) {
    clearPreparedDebugRecordingCopy();
  }
  if (wasSystemRecorder || wasHistoryImport || wasFlowCalibration) {
    syncUrlAppView("replace");
  }
  render();
  if (returnToQuickStart) {
    state.root?.querySelector('[data-oq-modal="quickstart-forced"] [data-oq-action="open-history-storage-modal"]')?.focus({ preventScroll: true });
  }
  scheduleDebugRecordingDeviceStatusPoll();
}

const systemActionHandlers = {
  "open-bluetooth-modal": () => {
    state.systemModal = "bluetooth";
    render();
  },
  "open-connectivity-modal": async () => {
    state.controlError = "";
    state.controlNotice = "";
    state.systemModal = "connectivity";
    state.wifiResetAvailable = false;
    render();
    await refreshAuthStatus({ force: true });
    try {
      const response = await fetch("/recovery/status", { cache: "no-store" });
      if (response.ok) state.wifiResetAvailable = (await response.json()).capabilities?.wifi_reset === true;
    } catch (_) { /* No capability confirmation: keep the destructive action hidden. */ }
    if (state.systemModal === "connectivity") render();
  },
  "open-water-sensor-corrections-modal": () => {
    state.systemModal = "water-sensor-corrections";
    render();
  },
  "open-restart-confirm": () => {
    state.systemModal = "restart-confirm";
    render();
  },
  "open-factory-reset-confirm": () => {
    state.controlError = "";
    state.controlNotice = "";
    state.systemModal = "factory-reset-confirm";
    render();
  },
  "open-control-mode-override-confirm": (button) => {
    const mode = String(button.dataset.controlModeOption || "");
    const choices = getControlModeOverrideChoices(mode, state.entities.controlModeOverride);
    if (state.controlModeOverrideBusy || state.unconfirmedControlModeOverride || !choices.some(({ value }) => value === mode)) return;
    state.controlError = "";
    state.controlNotice = "";
    state.pendingControlModeOverride = mode;
    const current = getEntityValue("controlModeOverride");
    state.pendingControlModeOverrideChoice = choices.some(({ value }) => value === current) ? current : mode;
    state.systemModal = "control-mode-override-confirm";
    render();
  },
  "confirm-control-mode-override": () => {
    if (state.systemModal !== "control-mode-override-confirm" || state.controlModeOverrideBusy || state.unconfirmedControlModeOverride) return;
    const mode = state.pendingControlModeOverride;
    const choice = state.pendingControlModeOverrideChoice;
    if (choice === getEntityValue("controlModeOverride")
      || !getControlModeOverrideChoices(mode, state.entities.controlModeOverride).some(({ value }) => value === choice)) {
      render();
      return;
    }
    state.pendingControlModeOverride = "";
    state.pendingControlModeOverrideChoice = "";
    state.systemModal = "";
    return commitSelect("controlModeOverride", choice);
  },
  "clear-control-mode-override": () => {
    if (!state.controlModeOverrideBusy && (hasEntity("controlModeOverride") || state.unconfirmedControlModeOverride)) {
      return commitSelect("controlModeOverride", "Auto");
    }
  },
  "open-runtime-reset-confirm": () => {
    state.controlError = "";
    state.controlNotice = "";
    state.systemModal = "runtime-reset-confirm";
    render();
  },
  "confirm-runtime-reset": () => {
    const key = getRuntimeCounterResetKey();
    if (!key) {
      closeSystemModal();
      return;
    }
    if (state.busyAction === key) return;
    return triggerNamedButton(key, {
      successNotice: t("system.runtimeResetDone"),
      errorPrefix: t("system.runtimeResetFail"),
    });
  },
  "open-energy-counter-reset-confirm": () => {
    state.controlError = "";
    state.controlNotice = "";
    state.systemModal = "energy-counter-reset-confirm";
    render();
  },
  "confirm-energy-counter-reset": () => triggerNamedButton("resetCumulativeEnergyCounters", {
    successNotice: t("system.energyResetDone"),
    errorPrefix: t("system.energyResetFail"),
  }),
  "confirm-electrical-limit": () => {
    const pending = state.pendingElectricalLimit || {};
    const toA = Number(pending.toA);
    if (!Number.isFinite(toA)) {
      closeSystemModal();
      return;
    }
    state.pendingElectricalLimit = null;
    state.systemModal = "";
    return commitNumber("electricalCurrentLimit", toA, t("system.electricalUpdated"));
  },
  "reset-electrical-limit-to-default": async () => {
    state.pendingElectricalLimit = null;
    if (state.systemModal === "electrical-limit-confirm") {
      state.systemModal = "";
    }
    const { getElectricalLimitTopologyInfo } = await import("../settings/electrical-limit.js");
    const info = getElectricalLimitTopologyInfo();
    return commitNumber("electricalCurrentLimit", info.standardA, t("system.electricalDefault"));
  },
  "open-silent-settings-modal": () => {
    state.systemModal = "silent-settings";
    render();
  },
  "open-cooling-schedule-modal": () => {
    state.systemModal = "cooling-schedule";
    render();
  },
  "open-openquatt-pause-modal": () => {
    state.pauseResumeDraft = getOpenQuattPauseDraftValue();
    state.systemModal = "openquatt-pause";
    render();
  },
  "open-heating-strategy-advice-modal": () => {
    state.systemModal = "heating-strategy-advice";
    render();
  },
  "open-power-house-request-modal": async () => {
    state.systemModal = "power-house-request";
    const requestId = ++state.powerHouseRequestSnapshotRequestId;
    state.powerHouseRequestSnapshot = { status: "loading", snapshot: null, receivedAt: Date.now() };
    render();
    try {
      const result = await fetchPowerHouseRequestSnapshot();
      if (state.systemModal !== "power-house-request" || requestId !== state.powerHouseRequestSnapshotRequestId) return;
      state.powerHouseRequestSnapshot = result;
    } catch (_error) {
      if (state.systemModal !== "power-house-request" || requestId !== state.powerHouseRequestSnapshotRequestId) return;
      state.powerHouseRequestSnapshot = { status: "error", snapshot: null, receivedAt: Date.now() };
    }
    render();
  },
  "apply-heating-strategy-advice": async (button) => {
    const target = String(button.dataset.heatingEnableTarget || "").trim() || "Disabled";
    state.busyAction = "quickstart-heating-enable";
    state.controlNotice = "";
    state.controlError = "";
    render();
    try {
      const applied = await setEntityBackupValue("heatingEnableSource", target);
      if (!await verifyEntityBackupSelectState("heatingEnableSource", applied)) {
        throw new Error(t("system.adviceNotConfirmed"));
      }
      state.entities.heatingEnableSource = { ...(state.entities.heatingEnableSource || {}), value: applied, state: applied };
      state.controlNotice = target === "Disabled" ? t("system.adviceSetDisabled") : t("system.adviceSetSource", { target });
      await refreshEntities(["heatingEnableSource", "heatingEnableValid", "heatingEnableSelected"], "all");
    } catch (error) {
      state.controlError = t("system.adviceSaveFail", { error: error.message });
    } finally {
      state.busyAction = "";
      render();
    }
  },
  "enable-openquatt-now": () => commitOpenQuattRegulationResumeNow(),
  "apply-openquatt-preset": (button) => {
    const presetValue = getOpenQuattPausePresetValue(button.dataset.pausePreset || "");
    state.pauseResumeDraft = presetValue;
    commitOpenQuattRegulationPause(presetValue);
  },
  "apply-openquatt-indefinite": () => commitOpenQuattRegulationPause(""),
  "apply-openquatt-custom-pause": () => {
    if (!String(state.pauseResumeDraft || "").trim()) {
      state.controlError = t("system.pausePickTime");
      render();
      return;
    }
    commitOpenQuattRegulationPause(state.pauseResumeDraft || "");
  },
  "close-system-modal": () => closeSystemModal(),
  "confirm-restart": () => triggerNamedButton("restartAction", {
    successNotice: t("system.restartDone"),
    errorPrefix: t("system.restartFail"),
    reconnectMode: "restart",
  }),
  "confirm-factory-reset": () => triggerNamedButton("factoryResetButton", {
    successNotice: t("system.factoryDone"),
    errorPrefix: t("system.factoryFail"),
  }),
};

export function handleSystemAction(action, button) {
  return invokeActionMap(systemActionHandlers, action, button);
}
