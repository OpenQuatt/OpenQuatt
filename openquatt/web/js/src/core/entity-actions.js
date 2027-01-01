import { formatFrequencyRangeLabel, patchFrequencyExclusionDetails } from "../features/frequency-exclusion.js";
import { handleWeatherChartFocus, handleWeatherChartKeyDown, handleWeatherChartPointer } from "../settings/weather-forecast.js";
import { handlePerformanceTelemetryPromptAction, handlePerformanceTelemetryPromptKeyDown } from "../features/performance-telemetry-prompt.js";
import { patchFrequencyLimitWarnings } from "../features/frequency-limits.js";
import { getControlModeOverrideChoices } from "./control-mode-override.js";
import { hasEntity } from "./app-shared.js";
import { ENTITY_DEFS } from "./config.js";
import { refreshEntities } from "./entity-sync.js";
import { handleConfirmationClick, handleConfirmationKeyDown } from "./confirmation.js";
import { getInputDraftValue } from "./control-drafts.js";
import { formatNumericState } from "./formatting.js";
import { reportUnknownAction } from "./action-router.js";
import { commitQuickStartStrategySelection, handleControlAction } from "./control-actions.js";
import { isCurveMode } from "./domain-helpers.js";
import { formatValue, getEntityValue, getNumberMeta, normalizeDateTimeValue, normalizeNumber, parseLooseNumber } from "./entity-store.js";
import { commitDateTime, commitFrequencyRangeBoundary, commitNumber, commitSelect, commitText, confirmFrequencyExclusionChange, disableRange, getNumberRangeError, triggerNamedButton, updateCurveDraftFromPointer } from "./entity-write-actions.js";
import { finishTimeInput, handleTimeInputFocus } from "./time-input.js";
import { handleNamedButtonAction } from "./named-button-actions.js";
import { state } from "./state.js";
import { formatAmps, getCommittedElectricalLimitRaw, getElectricalLimitChangePlan, renderElectricalLimitEstimate, renderElectricalLimitFooter, renderElectricalLimitRestore, resolveElectricalLimitView } from "../settings/electrical-limit.js";
import { setInterfacePanelOpen } from "./runtime.js";
import { handleDebugRecordingAction } from "../features/debug-recording.js";
import { changeHouseCapacitySupply, handleHouseLearningAction } from "../features/house-learning.js";
import { handleTariffCorrectionAction, openHistoricalReview, updateCorrectionDraft } from "../features/tariff-corrections.js";
import { handleContractPlannerAction, updateContractDraft } from "../settings/tariff-contract-planner.js";
import { handleMeasurementArchiveAction } from "../settings/measurement-archive.js";
import { handleControlReplayAction } from "../features/control-replay-actions.js";
import { cancelFirmwareTestPrTitleLookup, handleFirmwareAction, scheduleFirmwareTestPrTitleLookup } from "../features/firmware-actions.js";
import { updateFirmwareState, updateEnergyHistoryState } from "./feature-state.js";
import { getFirmwareLatestVersion, getFirmwareTestAssetUrls, getFirmwareTestPrNumber, getFirmwareTestTargetModel, resetFirmwareManualUploadSelection, resetFirmwareTestSelection } from "../features/firmware-update.js";
import { handleCloudAction } from "../features/cloud-actions.js";
import { handleMqttAction, syncMqttDraftFromInput } from "../features/mqtt-actions.js";
import { setLocale, t } from "../i18n/index.js";
import { updateChillPairingDraft } from "../features/chill-pairing.js";
import { handleOduEepromDumpAction } from "../features/odu-eeprom-dump.js";
import { handleOduDefrostAction, updateOduDefrostDraft } from "../features/odu-defrost.js";
import { handleOduRuntimeFrequencyAction, handleOduRuntimeFrequencyInputKeyDown, updateOduRuntimeFrequencyDraft } from "../features/odu-runtime-frequency.js";
import { handleOduSettingsAction, updateOduSettingsDraft } from "../features/odu-settings.js";
import { confirmQuickStartSetup, handleQuickStartAction } from "../features/quickstart-ui-actions.js";
import { handleSecurityAction, stopLoginAuthStatusPolling } from "../features/security-actions.js";
import { clearSettingsBackupDraft, handleStorageHistoryAction, isSettingsBackupDialog, normalizeEnergyHistoryExportMode, setSettingsBackupRestoreSection } from "../features/storage-history.js";
import { handleSystemAction } from "../features/system-actions.js";
import { syncUrlAppView } from "./navigation.js";
import { handleModalKeyNavigation } from "./modal-shell.js";
import { handleShellAction } from "../features/shell-actions.js";
import { handleViewAction } from "../features/view-actions.js";
import { handleWebServerLogAction } from "../features/webserver-logs.js";
import { handleEnergyHistoryPointerMove, setEnergyHistoryPeriodValue } from "../views/energy.js";
import { handleHouseLearningChartPointerMove } from "../settings/house-learning-chart.js";
import { escapeHtml } from "./html.js";
import { render } from "./render-scheduler.js";
import { updateCurvePointDraft, updateSimpleCurveDraft } from "./simple-curve.js";
import { patchRunExtensionThresholds, renderSimpleCurvePreview } from "../settings/heating.js";

const actionDelegates = [
  handlePerformanceTelemetryPromptAction,
  handleViewAction,
  handleControlReplayAction,
  handleQuickStartAction,
  handleDebugRecordingAction,
  handleMeasurementArchiveAction,
  (action, launcher) => handleContractPlannerAction(action, launcher, openHistoricalReview),
  handleTariffCorrectionAction,
  (action, button) => handleHouseLearningAction(action, button, triggerNamedButton, refreshEntities),
  handleOduEepromDumpAction,
  handleOduDefrostAction,
  handleOduRuntimeFrequencyAction,
  handleOduSettingsAction,
  handleSecurityAction,
  handleMqttAction,
  handleCloudAction,
  (action, launcher) => handleStorageHistoryAction(action, { triggerNamedButton, launcher }),
  handleFirmwareAction,
  handleControlAction,
  handleWebServerLogAction,
  handleSystemAction,
  handleNamedButtonAction,
  handleShellAction,
];

function updateFrequencyRangeControl(input) {
  const control = input.closest('[data-oq-dual-range="true"]');
  if (!control) {
    return;
  }
  const minInput = control.querySelector('[data-oq-range-role="min"]');
  const maxInput = control.querySelector('[data-oq-range-role="max"]');
  if (!minInput || !maxInput) {
    return;
  }
  const inputValue = Number(input.value);
  if (inputValue === 0) {
    minInput.value = maxInput.value = "0";
  }
  if (inputValue > 0 && inputValue < 20) {
    input.value = "20";
  }
  let minValue = Number(minInput.value);
  let maxValue = Number(maxInput.value);
  if (input.dataset.oqRangeRole === "min" && minValue > 0 && maxValue > 0 && minValue > maxValue) {
    minValue = maxValue;
    minInput.value = String(minValue);
  } else if (input.dataset.oqRangeRole === "max" && minValue > 0 && maxValue > 0 && maxValue < minValue) {
    maxValue = minValue;
    maxInput.value = String(maxValue);
  }
  const scaleMin = Number(minInput.min);
  const scaleMax = Number(minInput.max);
  const span = Math.max(1, scaleMax - scaleMin);
  const disabled = minValue === 0 || maxValue === 0;
  control.classList.toggle("is-disabled", disabled);
  control.classList.toggle("is-invalid", !disabled && minValue > maxValue);
  control.classList.toggle("is-collapsed", minValue === maxValue);
  control.style.setProperty("--oq-range-start", `${((minValue - scaleMin) / span) * 100}%`);
  control.style.setProperty("--oq-range-end", `${((maxValue - scaleMin) / span) * 100}%`);
  const value = control.querySelector("[data-oq-range-value]");
  if (value) {
    value.textContent = formatFrequencyRangeLabel(minValue, maxValue);
  }
  patchFrequencyExclusionDetails(input.closest(".oq-settings-hp-group"), { MinHz: minValue, MaxHz: maxValue });
}

  export function requestElectricalLimitChange(rawValue) {
    const meta = getNumberMeta("electricalCurrentLimit");
    const plan = getElectricalLimitChangePlan(rawValue, getCommittedElectricalLimitRaw(), meta.min);
    if (!plan.valid) {
      state.inputDrafts.electricalCurrentLimit = String(rawValue ?? "");
      render();
      return false;
    }
    state.inputDrafts.electricalCurrentLimit = String(rawValue ?? "");
    state.drafts.electricalCurrentLimit = plan.clamped;
    if (plan.requiresConfirmation) {
      state.pendingElectricalLimit = { fromA: plan.fromA, toA: plan.clamped, standardA: plan.info.standardA };
      state.systemModal = "electrical-limit-confirm";
      render();
      return true;
    }
    state.pendingElectricalLimit = null;
    void commitNumber("electricalCurrentLimit", plan.clamped);
    return false;
  }

  export function refreshElectricalLimitLiveRegions() {
    // Live inline feedback tijdens het typen: alleen footer en herstelknop
    // worden bijgewerkt, het invoerveld zelf (en daarmee de focus) blijft
    // onaangeroerd. Geen volledige render(), die zou de focus stelen.
    if (!state.root || state.systemModal) {
      return;
    }
    const card = state.root.querySelector('[data-oq-settings-field="electricalCurrentLimit"]');
    if (!card) {
      return;
    }
    const view = resolveElectricalLimitView();
    const estimate = card.querySelector(".oq-settings-electrical-estimate");
    if (estimate) {
      estimate.outerHTML = renderElectricalLimitEstimate(view);
    }
    const restore = card.querySelector(".oq-settings-electrical-restore");
    if (restore) {
      restore.outerHTML = renderElectricalLimitRestore(view);
    }
    const body = card.querySelector(".oq-settings-electrical-body");
    if (body) {
      body.outerHTML = renderElectricalLimitFooter(view);
    }
  }

  function renderPendingWarmupSettings() {
    if (!state.focusedField
        && !document.activeElement?.closest?.("button, [data-oq-action]")
        && !state.settingsInteractionLock
        && !state.warmupSettingsPointerActive
        && !state.systemModal
        && state.warmupSettingsRenderPending
        && state.appView === "settings"
        && state.settingsGroup === "heating") {
      state.warmupSettingsRenderPending = false;
      render();
    }
  }

  export function handleFocusChange(event) {
    handleWeatherChartFocus(event);
    handleTimeInputFocus(event);
    handleHouseLearningChartPointerMove(event);
    window.setTimeout(() => {
      const active = document.activeElement;
      state.focusedField = active && active.dataset ? active.dataset.oqField || active.dataset.oqCurvePointInput || "" : "";
      state.settingsInteractionLock = Boolean(active && active.closest && active.closest(".oq-ph-concept-hotspot"));
      renderPendingWarmupSettings();
      if (!state.focusedField
          && state.incidentMonitoringRenderPending
          && state.appView === "settings"
          && state.settingsGroup === "service") {
        state.incidentMonitoringRenderPending = false;
        render();
      }
    }, 0);
  }

  export function handleSettingsInteractionStart(event) {
    if (event.target.closest(".oq-ph-concept-hotspot")) {
      state.settingsInteractionLock = true;
    }
  }

  export function handleSettingsInteractionEnd(event) {
    const hotspot = event.target.closest(".oq-ph-concept-hotspot");
    if (!hotspot) {
      return;
    }

    if (event.relatedTarget && hotspot.contains(event.relatedTarget)) {
      return;
    }

    const hoveredHotspot = state.root && state.root.querySelector(".oq-ph-concept-hotspot:hover");
    const focusedHotspot = document.activeElement && document.activeElement.closest
      ? document.activeElement.closest(".oq-ph-concept-hotspot")
      : null;

    state.settingsInteractionLock = Boolean(hoveredHotspot || focusedHotspot);
  }

  export function handleInput(event) {
    if (updateContractDraft(event.target) || updateCorrectionDraft(event.target)) return;
    if (event.target.dataset.oqChillPairingField) {
      // Pairing drafts live in state so a live re-render keeps what was typed.
      updateChillPairingDraft(event.target.dataset.oqChillPairingField, event.target.value);
      return;
    }
    if (event.target.dataset.oqCurvePointInput) {
      updateCurvePointDraft(event.target.dataset.oqCurvePointInput, event.target.value);
      return;
    }
    if (event.target.dataset.oqOduDefrostHp) {
      updateOduDefrostDraft(event.target);
      return;
    }
    if (event.target.dataset.oqSimpleCurve) {
      const part = event.target.dataset.oqSimpleCurve;
      if (updateSimpleCurveDraft(part, event.target.value)) {
        const editor = event.target.closest(".oq-simple-curve-editor");
        const output = editor?.querySelector(`[data-oq-simple-curve-value="${part}"]`);
        if (output) output.textContent = formatNumericState(event.target.value, 1, part === "slope" ? "K / 10°C" : "°C");
        const preview = editor?.querySelector("[data-oq-simple-curve-preview]");
        if (preview) preview.innerHTML = renderSimpleCurvePreview();
      }
      return;
    }
    if (event.target.dataset.oqOduSettingsHp) {
      updateOduSettingsDraft(event.target);
      return;
    }

    if (event.target.dataset.oqOduRuntimeHp) {
      updateOduRuntimeFrequencyDraft(event.target);
      return;
    }

    if (event.target.dataset.oqQuickstartSetupConfirm) {
      confirmQuickStartSetup(event.target.checked ? event.target.dataset.oqQuickstartSetupConfirm : "");
      render();
      return;
    }

    if (event.target.dataset.oqFirmwareDowngradeConfirm) {
      updateFirmwareState({
        firmwareDowngradeConfirmedVersion: event.target.checked ? getFirmwareLatestVersion() : "",
      });
      render();
      return;
    }

    if (event.target.dataset.oqFirmwareTopologyConfirm) {
      updateFirmwareState({ firmwareTopologySwitchConfirmed: Boolean(event.target.checked) });
      render();
      return;
    }

    if (event.target.dataset.oqFirmwareTestConfirm) {
      updateFirmwareState({
        updateTestFirmwareConfirmed: Boolean(event.target.checked),
        updateTestFirmwareError: "",
      });
      const section = event.target.closest(".oq-helper-modal-callout");
      const installButton = section?.querySelector('[data-oq-action="install-firmware-test"]');
      if (installButton) {
        installButton.disabled = !state.updateTestFirmwareConfirmed || !getFirmwareTestPrNumber();
      }
      section?.querySelector('[data-oq-firmware-test-runtime-error="true"]')?.remove();
      return;
    }

    if (event.target.dataset.oqFirmwareTestPr) {
      updateFirmwareState({
        updateTestFirmwarePr: String(event.target.value || ""),
        updateTestFirmwareConfirmed: false,
        updateTestFirmwareError: "",
        updateTestFirmwareBuild: null,
      });
      scheduleFirmwareTestPrTitleLookup(event.target.value);
      const section = event.target.closest(".oq-helper-modal-callout");
      const confirmInput = section?.querySelector('[data-oq-firmware-test-confirm="true"]');
      if (confirmInput) {
        confirmInput.checked = false;
      }
      const installButton = section?.querySelector('[data-oq-action="install-firmware-test"]');
      if (installButton) {
        installButton.disabled = true;
      }
      const target = getFirmwareTestTargetModel();
      const urls = getFirmwareTestAssetUrls(getFirmwareTestPrNumber(), target);
      const assetNote = section?.querySelector('[data-oq-firmware-test-asset-note="true"]');
      if (assetNote) {
        assetNote.textContent = urls ? target.otaFileName : t("firmware.testPrPrompt");
      }
      const titleNote = section?.querySelector('[data-oq-firmware-test-pr-title="true"]');
      if (titleNote) {
        titleNote.textContent = state.updateTestFirmwarePrTitleStatus === "loading"
          ? t("firmwareUpdate.testPrTitleLoading")
          : state.updateTestFirmwarePrTitleStatus === "unavailable"
          ? t("firmwareUpdate.testPrTitleUnavailable")
          : "";
      }
      section?.querySelector('[data-oq-firmware-test-build-row="true"]')?.remove();
      section?.querySelector('[data-oq-firmware-test-runtime-error="true"]')?.remove();
      return;
    }

    const mqttField = event.target.dataset.oqMqttField;
    if (mqttField) {
      syncMqttDraftFromInput(event.target);
      return;
    }

    if (event.target.dataset.oqBackupMqttPassword !== undefined) {
      state.settingsBackupMqttPassword = String(event.target.value || "");
      state.settingsBackupError = "";
      const restoreButton = event.target.closest(".oq-helper-modal")?.querySelector('[data-oq-action="confirm-settings-backup-restore"]');
      if (restoreButton) {
        restoreButton.disabled = state.settingsBackupBusy || !state.settingsBackupMqttPassword;
        restoreButton.textContent = state.settingsBackupMqttPassword ? t("installationBackup.restoreSelected") : t("settingsStorage.restoreNeedPass");
      }
      event.target.closest(".oq-helper-modal")?.querySelector(".oq-settings-backup-error")?.remove();
      return;
    }

    const field = event.target.dataset.oqField;
    if (!field) {
      if (event.target.dataset.oqQuickstartThermostatSource !== undefined) {
        state.quickStartThermostatSourceDraft = String(event.target.value || "");
        render();
        return;
      }
      const authField = event.target.dataset.oqAuthField;
      if (authField) {
        state.authNotice = "";
        state.authError = "";
        if (authField === "username") {
          state.authDraftUsername = String(event.target.value || "");
        } else if (authField === "currentPassword") {
          state.authDraftCurrentPassword = String(event.target.value || "");
        } else if (authField === "newPassword") {
          state.authDraftNewPassword = String(event.target.value || "");
        } else if (authField === "confirmPassword") {
          state.authDraftConfirmPassword = String(event.target.value || "");
        }
        return;
      }

      return;
    }

    if (event.target.dataset.oqPauseDraft) {
      state.pauseResumeDraft = String(event.target.value || "");
      return;
    }

    if (["text", "time"].includes(ENTITY_DEFS[field]?.domain)) {
      state.inputDrafts[field] = String(event.target.value || "");
      return;
    }

    if (event.target.type === "range" || event.target.type === "number") {
      if (event.target.dataset.oqRangeRole) {
        if (state.savingFrequencyRange) {
          event.target.value = event.target.defaultValue;
          return;
        }
        updateFrequencyRangeControl(event.target);
      }
      if (event.target.type === "number") {
        state.inputDrafts[field] = event.target.value;
      }

      const numeric = parseLooseNumber(event.target.value);
      if (!Number.isNaN(numeric)) {
        const normalized = normalizeNumber(field, event.target.value);
        state.drafts[field] = normalized;
        if (field === "silentMaxHz" || field === "dayMaxHz") {
          patchFrequencyLimitWarnings();
          patchFrequencyExclusionDetails();
        }
        if (event.target.type === "range") {
          if (field === "electricalCurrentLimit") {
            const sliderValue = event.target.closest("[data-oq-settings-field]")?.querySelector(".oq-helper-slider-meta strong");
            if (sliderValue) {
              sliderValue.textContent = formatAmps(normalized);
            }
            refreshElectricalLimitLiveRegions();
          } else {
            const sliderValue = event.target.closest(".oq-helper-slider-field")?.querySelector(".oq-helper-slider-meta strong");
            if (sliderValue) {
              sliderValue.textContent = formatValue(field, normalized);
            }
          }
        }
      }
      if (["roomSetpoint", "phComfortBelow", "phComfortAbove", "phRunExtensionStopMargin", "phRunExtensionRestartCooldown"].includes(field)) {
        patchRunExtensionThresholds();
      }
    }
  }

  export function handleKeyDown(event) {
    if (handleConfirmationKeyDown(event)) return;
    if (handleModalKeyNavigation(event, '[data-oq-modal="tariff-contracts"] [role="dialog"]',
      () => handleContractPlannerAction("close-tariff-contracts"))) return;
    if (handleModalKeyNavigation(event, '[data-oq-modal="tariff-corrections"] [role="dialog"]',
      () => handleTariffCorrectionAction("close-tariff-corrections"))) return;
    if (handleModalKeyNavigation(event, "[data-oq-history-storage-scroller]",
      () => handleSystemAction("close-system-modal"))) return;
    if (handleWeatherChartKeyDown(event)) return;
    if (handleModalKeyNavigation(event, "[data-oq-settings-backup-file-dialog], [data-oq-settings-backup-restore-scroller]",
      () => handleSystemAction("close-system-modal"))) return;
    if (handlePerformanceTelemetryPromptKeyDown(event)) return;
    if (event.key === "Enter" && event.target.type === "time") {
      event.preventDefault();
      event.target.blur();
      return;
    }
    handleOduRuntimeFrequencyInputKeyDown(event);
  }

  export function getWheelDeltaPixels(event, value) {
    if (event.deltaMode === 1) {
      return value * 16;
    }
    if (event.deltaMode === 2) {
      return value * window.innerHeight;
    }
    return value;
  }

  export function getWheelScrollContainer(element) {
    let node = element ? element.parentElement : null;
    while (node && node !== document.body && node !== document.documentElement) {
      const style = window.getComputedStyle(node);
      const canScrollY = /(auto|scroll)/.test(style.overflowY) && node.scrollHeight > node.clientHeight;
      const canScrollX = /(auto|scroll)/.test(style.overflowX) && node.scrollWidth > node.clientWidth;
      if (canScrollY || canScrollX) {
        return node;
      }
      node = node.parentElement;
    }
    return document.scrollingElement || document.documentElement;
  }

  export function handleWheel(event) {
    const input = event.target && event.target.closest
      ? event.target.closest('input[type="number"]')
      : null;
    if (!input || !state.root || !state.root.contains(input) || document.activeElement !== input) {
      return;
    }

    event.preventDefault();
    input.blur();

    const scroller = getWheelScrollContainer(input);
    if (scroller && typeof scroller.scrollBy === "function") {
      scroller.scrollBy({
        left: getWheelDeltaPixels(event, event.deltaX || 0),
        top: getWheelDeltaPixels(event, event.deltaY || 0),
        behavior: "auto",
      });
    }
  }

  export async function handleChange(event) {
    if (event.target.dataset.oqControlModeDuration !== undefined) {
      const choice = event.target.value;
      state.pendingControlModeOverrideChoice = choice;
      const button = event.target.closest("[data-oq-modal]")?.querySelector('[data-oq-action="confirm-control-mode-override"]');
      if (button) {
        const choices = getControlModeOverrideChoices(state.pendingControlModeOverride, state.entities.controlModeOverride);
        button.disabled = state.controlModeOverrideBusy || Boolean(state.unconfirmedControlModeOverride)
          || choice === getEntityValue("controlModeOverride")
          || !choices.some(({ value }) => value === choice);
      }
      return;
    }
    if (event.target.matches?.("[data-oq-house-capacity-supply]")) {
      changeHouseCapacitySupply(event.target);
      return;
    }
    if (event.target.dataset.oqOduDefrostHp) {
      updateOduDefrostDraft(event.target);
      return;
    }
    if (event.target.dataset.oqCurvePointInput) {
      const key = event.target.dataset.oqCurvePointInput;
      updateCurvePointDraft(key, event.target.value);
      render();
      return;
    }
    if (event.target.dataset.oqOduSettingsHp) {
      updateOduSettingsDraft(event.target);
      return;
    }

    if (__OQ_PREVIEW__ && event.target.dataset.oqDevControl === "boiler" && typeof window.__OQ_SET_MOCK_BOILER__ === "function") {
      window.__OQ_SET_MOCK_BOILER__(event.target.value);
      return;
    }

    const backupSection = event.target.dataset.oqBackupSection;
    if (backupSection) {
      setSettingsBackupRestoreSection(backupSection, event.target.checked);
      const passwordInput = state.root?.querySelector("[data-oq-backup-mqtt-password]");
      if (passwordInput) passwordInput.value = state.settingsBackupMqttPassword;
      return;
    }
    if (event.target.dataset.oqFirmwareUploadFileInput) {
      const file = event.target.files && event.target.files[0] ? event.target.files[0] : null;
      event.target.value = "";
      if (file) {
        updateFirmwareState({
          firmwareAdvancedOpen: true,
          updateManualUploadOpen: true,
          updateManualUploadFile: file,
          updateManualUploadFileName: file.name || "",
          updateManualUploadError: "",
        });
      } else {
        resetFirmwareManualUploadSelection();
      }
      render();
      return;
    }

    if (event.target.dataset.oqEnergyHistoryPeriodInput) {
      if (typeof setEnergyHistoryPeriodValue === "function") {
        setEnergyHistoryPeriodValue(event.target.dataset.oqEnergyHistoryPeriodInput, event.target.value);
      }
      return;
    }

    if (event.target.dataset.oqEnergyHistoryExportMode !== undefined) {
      updateEnergyHistoryState({
        energyHistoryExportMode: normalizeEnergyHistoryExportMode(event.target.value),
        energyHistoryExportError: "",
        energyHistoryExportNotice: "",
      });
      render();
      return;
    }

    const field = event.target.dataset.oqField;
    if (!field) {
      return;
    }

    const entity = ENTITY_DEFS[field];
    if (!entity) {
      return;
    }

    const exclusion = /^(hp[12])Exclude(Scope|MinHz|MaxHz)$/.exec(field);
    if (exclusion) {
      const [, hp, setting] = exclusion;
      const value = event.target.value;
      if (state.savingFrequencyRange) return;
      if (event.target.dataset.oqRangeRole && Number(value) > 0) {
        return commitFrequencyRangeBoundary(field, value);
      }
      if (!await confirmFrequencyExclusionChange(hp, { [setting]: value }, event.target)) {
        delete state.drafts[field];
        delete state.inputDrafts[field];
        event.target.value = String(getEntityValue(field));
        render();
        return;
      }
    }

    if (entity.domain === "select") {
      if (field === "firmwareUpdateChannel") {
        updateFirmwareState({ firmwareDowngradeConfirmedVersion: "" });
      }
      const value = String(event.target.value);
      if (field === "strategy" && state.quickStartModalOpen) {
        void commitQuickStartStrategySelection(value);
      } else {
        commitSelect(field, value);
      }
      return;
    }

    if (entity.domain === "number") {
      if (event.target.dataset.oqRangeRole && Number(event.target.value) === 0) {
        const minKey = field.replace("MaxHz", "MinHz");
        void disableRange(minKey, minKey.replace("MinHz", "MaxHz"));
        return;
      }
      if (field === "electricalCurrentLimit") {
        void requestElectricalLimitChange(event.target.value);
        return;
      }
      const rangeError = event.target.type === "number" ? getNumberRangeError(field, event.target.value) : "";
      if (rangeError) {
        state.controlNotice = "";
        state.controlError = rangeError;
        delete state.drafts[field];
        delete state.inputDrafts[field];
        event.target.value = String(getEntityValue(field));
        render();
        return;
      }
      commitNumber(field, event.target.value);
      return;
    }

    if (entity.domain === "text") {
      commitText(field, event.target.value);
      return;
    }

    if (entity.domain === "time") {
      state.inputDrafts[field] = event.target.value;
      if (document.activeElement !== event.target) finishTimeInput(event.target);
      return;
    }

    if (entity.domain === "datetime") {
      const normalized = normalizeDateTimeValue(event.target.value);
      if (!normalized) {
        state.controlError = t("actions.dateTimeExpected", { name: entity.name });
        render();
        return;
      }
      commitDateTime(field, normalized);
      return;
    }

  }

  export function handleClick(event) {
    if (handleConfirmationClick(event)) return;
    const localeButton = event.target.closest("[data-oq-locale]");
    if (localeButton) {
      setLocale(localeButton.dataset.oqLocale);
      render();
      return;
    }

    const dateTimeControl = event.target.closest(".oq-settings-control--time, .oq-settings-control--datetime");
    if (dateTimeControl) {
      const pickerInput = dateTimeControl.querySelector('input[data-oq-field]');
      if (pickerInput && (pickerInput.type === "time" || pickerInput.type === "datetime-local") && typeof pickerInput.showPicker === "function") {
        try {
          pickerInput.showPicker();
        } catch (_error) {
          // Ignore browsers that block this call.
        }
      }
    }

    const infoButton = event.target.closest('[data-oq-action="toggle-settings-info"]');
    const infoWrap = event.target.closest("[data-oq-settings-info]");
    const helperHub = event.target.closest(".oq-helper-hub");
    const controlReplayPeriodMenu = event.target.closest("[data-oq-control-replay-period-menu]");
    const modalBackdrop = event.target.closest("[data-oq-modal]");
    if (infoButton) {
      const infoId = infoButton.dataset.infoId || "";
      state.settingsInfoOpen = state.settingsInfoOpen === infoId ? "" : infoId;
      render();
      return;
    }

    const button = event.target.closest("[data-oq-action]");
    const clickedOutsideInterfacePanel = state.interfacePanelOpen && !helperHub;
    if (!button) {
      let shouldRender = false;
      if (state.settingsInfoOpen && !infoWrap) {
        state.settingsInfoOpen = "";
        shouldRender = true;
      }
      if (clickedOutsideInterfacePanel) {
        setInterfacePanelOpen(false);
        shouldRender = true;
      }
      if (state.controlReplayPeriodMenuOpen && !controlReplayPeriodMenu) {
        state.controlReplayPeriodMenuOpen = false;
        state.controlReplayCustomPeriodOpen = false;
        shouldRender = true;
      }
      if (modalBackdrop?.dataset.oqModal === "system" && event.target === modalBackdrop && isSettingsBackupDialog()) {
        handleSystemAction("close-system-modal");
        return;
      }
      if (modalBackdrop && event.target === modalBackdrop) {
        if (modalBackdrop.querySelector("[data-oq-history-storage-scroller]")) {
          handleSystemAction("close-system-modal");
          return;
        }
        if (state.systemModal === "performance-telemetry-prompt") {
          handlePerformanceTelemetryPromptAction("defer-performance-telemetry-prompt");
          return;
        }
        if (modalBackdrop.dataset.oqModal === "quickstart-forced") {
          return;
        }
        if (state.updateModalOpen) {
          cancelFirmwareTestPrTitleLookup();
          updateFirmwareState({
            updateModalOpen: false,
            firmwareAdvancedOpen: false,
            firmwareTopologySwitchOpen: false,
            updateManualUploadOpen: false,
            updateTestFirmwareOpen: false,
            firmwareTopologySwitchConfirmed: false,
            firmwareDowngradeConfirmedVersion: "",
          });
          resetFirmwareManualUploadSelection();
          resetFirmwareTestSelection();
          shouldRender = true;
        }
        if (state.systemModal) {
          const wasSystemRecorder = state.systemModal === "debug-recording";
          clearSettingsBackupDraft();
          stopLoginAuthStatusPolling();
          state.systemModal = "";
          if (wasSystemRecorder) {
            syncUrlAppView("replace");
          }
          shouldRender = true;
        }
      }
      if (shouldRender) {
        render();
      }
      return;
    }
    if (clickedOutsideInterfacePanel && button.dataset.oqAction !== "toggle-interface-panel") {
      setInterfacePanelOpen(false);
    }

    const action = button.dataset.oqAction;
    if (action === "disable-range") {
      const minKey = button.dataset.oqRangeKey || "";
      const maxKey = minKey.replace("MinHz", "MaxHz");
      if (ENTITY_DEFS[minKey]?.domain === "number" && ENTITY_DEFS[maxKey]?.domain === "number") {
        void disableRange(minKey, maxKey);
      }
      return;
    }
    if (actionDelegates.some((delegate) => delegate(action, button, event))) {
      return;
    }
    reportUnknownAction(action, button);

  }

  export function updateControlReplayGraphMinute(rawMinute) {
    const minute = Math.max(0, Math.min(1440, Math.round(rawMinute / 5) * 5));
    if (!Number.isNaN(minute) && state.controlReplayGraphMinute !== minute) {
      state.controlReplayGraphMinute = minute;
      render();
    }
  }

  export function updateControlReplayGraphMinuteFromPointer(clientX, scrubber) {
    const control = scrubber || state.root?.querySelector("[data-oq-control-replay-scrub]");
    if (!control) {
      return;
    }
    const rect = control.getBoundingClientRect();
    if (!rect.width) {
      return;
    }
    const ratio = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
    updateControlReplayGraphMinute(ratio * 1440);
  }

  export function handlePointerDown(event) {
    handleWeatherChartPointer(event);
    state.warmupSettingsPointerActive = state.appView === "settings" && state.settingsGroup === "heating";
    handleHouseLearningChartPointerMove(event);
    const replayScrubber = event.target.closest("[data-oq-control-replay-scrub]");
    if (replayScrubber) {
      state.controlReplayScrubbing = true;
      event.preventDefault();
      updateControlReplayGraphMinuteFromPointer(event.clientX, replayScrubber);
      return;
    }

    const point = event.target.closest("[data-curve-key]");
    if (!point || !isCurveMode() || state.simpleCurveApplying || state.loadingEntities) {
      return;
    }

    event.preventDefault();
    state.draggingCurveKey = point.dataset.curveKey || "";
    updateCurveDraftFromPointer(event.clientY);
  }

  export function handlePointerMove(event) {
    handleWeatherChartPointer(event);
    if (typeof handleEnergyHistoryPointerMove === "function") {
      handleEnergyHistoryPointerMove(event);
    }
    handleHouseLearningChartPointerMove(event);
    if (state.controlReplayScrubbing) {
      event.preventDefault();
      updateControlReplayGraphMinuteFromPointer(event.clientX);
      return;
    }
    if (!state.draggingCurveKey) {
      return;
    }
    updateCurveDraftFromPointer(event.clientY);
  }

  export function handlePointerUp(event) {
    const field = event?.type === "pointercancel" && event.target.dataset?.oqRangeRole && event.target.dataset.oqField;
    if (field && !state.savingFrequencyRange && Object.hasOwn(state.drafts, field)) {
      delete state.drafts[field];
      delete state.inputDrafts[field];
      render();
    }
    if (state.warmupSettingsPointerActive) {
      state.warmupSettingsPointerActive = false;
      // The click following pointerup must finish before replacing the root.
      window.setTimeout(renderPendingWarmupSettings, 0);
    }
    if (state.controlReplayScrubbing) {
      state.controlReplayScrubbing = false;
      return;
    }

    if (!state.draggingCurveKey) {
      return;
    }

    state.draggingCurveKey = "";
    render();
  }
