import { refreshTariffChart } from "../core/electricity-tariff-forecast.js";
import { isTariffHistoryOpen } from "../core/navigation.js";
import { patchTariffChart } from "./electricity-tariff-chart.js";
import { formatFrequencyRangeLabel, patchFrequencyExclusionDetails } from "../features/frequency-exclusion.js";
import { getBinaryEntityState, getEntityStateText, hasEntity, isEntityActive } from "../core/app-shared.js";
import { renderOqIcon, SETTINGS_GROUP_IDS, SETTINGS_GROUPS } from "../core/config.js";
import { isCurveMode } from "../core/domain-helpers.js";
import { getInputDraftValue } from "../core/control-drafts.js";
import { formatValue, getEntityValue, normalizeNumber, toTimeInputValue } from "../core/entity-store.js";
import { state } from "../core/state.js";
import { setSettingsRenderControls } from "../core/settings-render-controls.js";
import { formatDiagnosticsDateTime, formatUptimeFromMeta, getDeviceIpAddress, getInstallationLabel } from "../features/device-context.js";
import { getUpdateStatus } from "../features/firmware-update.js";
import { getEspTemperatureLabel } from "../features/header-status.js";
import { getWebAuthStatusDetail, getWebAuthStatusLabel } from "../features/security-access.js";
import { CHANGE_LOG_GROUP_ID, renderSettingsChangeLogSection } from "../features/settings-change-log.js";
import { getCommissioningStatusValue, patchSettingsChoiceOption, patchSettingsSelectControl } from "./controls.js";
import { t } from "../i18n/index.js";
import { renderSettingsCoolingSection } from "./cooling.js";
import { renderSettingsChillSection } from "./chill.js";
import { patchControlledWarmupField, patchRunExtensionThresholds, renderSettingsFlowSection, renderSettingsHeatingSection } from "./heating.js";
import { formatAmps, renderSettingsElectricalCurrentLimitSection } from "./electrical-limit.js";
import { getHeatingSourceChoiceStatus, renderSettingsAuxRelaySection, renderSettingsBoilerCvSection, renderSettingsCompressorSection, renderSettingsDiagnosticsSection, renderSettingsGenerationSection, renderHeatPumpOperationSection, renderSettingsInstallationMonitoringSection, renderSettingsOduRuntimeFrequencySection } from "./installation.js";
import { renderSettingsCloudSection } from "./cloud.js";
import { renderSettingsLocalUdpTelemetrySection, renderSettingsMqttSection, renderSettingsOpenThermSection, renderSettingsSensorSelectionSection } from "./integrations.js";
import { renderSettingsPrivacySection, renderSettingsPrivacyUnavailable } from "./privacy.js";
import { renderBleSettings } from "./ble.js";
import { getApiSecurityStatusDetail, getApiSecurityStatusLabel, renderSettingsAccessSecuritySection } from "./security.js";
import { renderSettingsCounterServiceSection, renderSettingsServiceSection } from "./service.js";
import { renderSettingsSilentSection } from "./silent.js";
import { renderSettingsBackupSection, renderSettingsTrendSection } from "./storage.js";
import { patchTariffSourceFields, renderSettingsTariffsSection } from "./tariffs.js";
import { patchTariffHistory } from "../features/tariff-corrections.js";
import { renderSettingsWaterSection } from "./water.js";
import { escapeHtml } from "../core/html.js";
import { getSettingsSelectModel, getSettingsSwitchModel } from "./field-models.js";

export { renderContractPlanner } from "./tariff-contract-planner.js";

export function patchTariffSettings() {
  const tariffs = state.appView === "settings" && state.settingsGroup === "tariffs";
  const history = isTariffHistoryOpen() ? state.root?.querySelector("[data-oq-tariff-history]") : null;
  if (tariffs) {
    if (!history) patchTariffSourceFields(state.root);
    patchTariffChart();
  }
  const summary = tariffs && !history ? state.root?.querySelector("[data-oq-tariff-history-summary]") : null;
  patchTariffHistory(history, summary);
  void refreshTariffChart();
}

function renderLearningSettingsLink() {
  if (!hasEntity("houseLearningEnabled")) return "";
  return `<div class="oq-settings-callout">
    <p>${escapeHtml(t("learning.openCopy"))}</p>
    <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-view" data-view-id="learning">${escapeHtml(t("learning.open"))}</button>
  </div>`;
}

function syncFrequencyRangeControl(control) {
  const minInput = control?.querySelector('[data-oq-range-role="min"]');
  const maxInput = control?.querySelector('[data-oq-range-role="max"]');
  if (!minInput || !maxInput) {
    return;
  }
  const minValue = Number(minInput.value);
  const maxValue = Number(maxInput.value);
  const scaleMin = Number(minInput.min);
  const scaleMax = Number(minInput.max);
  const span = Math.max(1, scaleMax - scaleMin);
  const disabled = minValue === 0 || maxValue === 0;
  const invalid = !disabled && minValue > maxValue;
  control.classList.toggle("is-disabled", disabled);
  control.classList.toggle("is-invalid", invalid);
  control.classList.toggle("is-collapsed", minValue === maxValue);
  for (const input of [minInput, maxInput]) {
    input.disabled = state.loadingEntities;
    input.setAttribute("aria-disabled", String(Boolean(state.savingFrequencyRange)));
  }
  const disableButton = control.closest("[data-oq-settings-field]")?.querySelector('[data-oq-action="disable-range"]');
  if (disableButton) disableButton.disabled = (minValue === 0 && maxValue === 0) || state.loadingEntities || state.savingFrequencyRange;
  control.style.setProperty("--oq-range-start", `${((minValue - scaleMin) / span) * 100}%`);
  control.style.setProperty("--oq-range-end", `${((maxValue - scaleMin) / span) * 100}%`);
  const value = control.querySelector("[data-oq-range-value]");
  if (value) {
    const savingThisRange = state.savingFrequencyRange === minInput.dataset.oqField || state.savingFrequencyRange === maxInput.dataset.oqField;
    value.textContent = savingThisRange ? t("settingsControls.savingRange") : formatFrequencyRangeLabel(minValue, maxValue);
  }
}



  export function renderSettingsGroupNav() {
    const activeGroup = SETTINGS_GROUP_IDS.has(state.settingsGroup) ? state.settingsGroup : SETTINGS_GROUPS[0].id;
    // Installation, heating and cooling lead; sources and then access close the list; the rest
    // follows shortest label first, per locale.
    // SETTINGS_GROUPS keeps its order because its first entry is the default group.
    const leading = ["installation", "heating", "cooling"];
    const trailing = ["integrations", "access"];
    const rank = (group) => (leading.includes(group.id)
      ? leading.indexOf(group.id)
      : trailing.includes(group.id) ? leading.length + 1 + trailing.indexOf(group.id) : leading.length);
    const groups = [...SETTINGS_GROUPS].sort((a, b) => rank(a) - rank(b) || t(a.labelKey).length - t(b.labelKey).length);
    return `
      <nav class="oq-settings-group-nav" aria-label="${escapeHtml(t("settingsGroups.navLabel"))}">
        ${groups.map((group) => `
          <button
            class="oq-settings-group-button${group.id === activeGroup ? " is-active" : ""}"
            type="button"
            data-oq-action="select-settings-group"
            data-group-id="${escapeHtml(group.id)}"
            aria-pressed="${group.id === activeGroup ? "true" : "false"}"
          >
            ${renderOqIcon(group.icon, "oq-settings-group-button-icon")}
            <span class="oq-settings-group-button-label">${escapeHtml(t(group.labelKey))}</span>
          </button>
        `).join("")}
      </nav>
    `;
  }

  export function renderSettingsGroupContent() {
    state.warmupSettingsRenderPending = false;
    const activeGroup = SETTINGS_GROUP_IDS.has(state.settingsGroup) ? state.settingsGroup : SETTINGS_GROUPS[0].id;
    const sections = activeGroup === "installation"
      ? [
          renderSettingsGenerationSection(),
          renderHeatPumpOperationSection(),
          renderSettingsBoilerCvSection(),
          renderSettingsAuxRelaySection(),
          renderSettingsFlowSection(),
          renderSettingsSilentSection(),
          renderSettingsWaterSection(),
          renderSettingsCompressorSection(),
          renderSettingsElectricalCurrentLimitSection(),
          renderSettingsOduRuntimeFrequencySection(),
        ]
      : activeGroup === "tariffs"
        ? [renderSettingsTariffsSection()]
      : activeGroup === "service"
        ? [
            renderSettingsInstallationMonitoringSection(),
            renderSettingsServiceSection(),
            renderSettingsCounterServiceSection(),
          ]
      : activeGroup === "heating"
        ? [renderSettingsHeatingSection(), renderLearningSettingsLink()]
      : activeGroup === "cooling"
        ? [renderSettingsCoolingSection()]
      : activeGroup === "chill"
        ? [renderSettingsChillSection()]
      : activeGroup === CHANGE_LOG_GROUP_ID
        ? [renderSettingsChangeLogSection()]
      : activeGroup === "sharing"
        ? [renderSettingsPrivacySection() || renderSettingsPrivacyUnavailable()]
      : activeGroup === "backup"
        ? [renderSettingsBackupSection()]
        : activeGroup === "integrations"
            ? [
                renderSettingsOpenThermSection(),
                renderSettingsMqttSection(),
                renderBleSettings(),
                renderSettingsLocalUdpTelemetrySection(),
                renderSettingsSensorSelectionSection(),
              ]
        : activeGroup === "access"
            ? [renderSettingsAccessSecuritySection(), renderSettingsCloudSection()]
            : [
                renderSettingsTrendSection(),
                renderSettingsDiagnosticsSection(),
              ];

    return `
      <div class="oq-settings-group-stack">
        ${sections.filter(Boolean).join("")}
      </div>
    `;
  }

  export function patchSettingsDom() {
    patchTariffSettings();
    if (!state.root || state.appView !== "settings") {
      return false;
    }

    const nav = state.root.querySelector(".oq-settings-group-nav");
    const stack = state.root.querySelector(".oq-settings-group-stack");
    if (!nav || !stack) {
      return false;
    }

    const activeGroup = SETTINGS_GROUP_IDS.has(state.settingsGroup) ? state.settingsGroup : SETTINGS_GROUPS[0].id;
    if (activeGroup === "service" || (activeGroup === "integrations" && state.focusedField)) {
      return false;
    }
    if (activeGroup === "integrations") {
      const unknownSwitch = stack.querySelector("[data-oq-pt1000-unknown]");
      const knownSwitch = stack.querySelector('[data-control-key="pt1000IgnoreFaults"]');
      if ((unknownSwitch && getBinaryEntityState("pt1000IgnoreFaults") !== null)
          || (knownSwitch && getBinaryEntityState("pt1000IgnoreFaults") === null)) return false;
    }

    const navButtons = nav.querySelectorAll(".oq-settings-group-button");
    if (navButtons.length !== SETTINGS_GROUPS.length) {
      return false;
    }

    navButtons.forEach((button) => {
      const groupId = String(button.dataset.groupId || "");
      const active = groupId === activeGroup;
      button.classList.toggle("is-active", active);
      button.setAttribute("aria-pressed", active ? "true" : "false");
    });

    stack.querySelectorAll(".oq-settings-info").forEach((info) => {
      const infoId = String(info.dataset.oqSettingsInfo || "");
      const open = state.settingsInfoOpen === infoId;
      info.classList.toggle("is-open", open);
      const popover = info.querySelector(".oq-settings-info-popover");
      if (popover) {
        popover.hidden = !open;
      }
      const button = info.querySelector(".oq-settings-info-button");
      if (button) {
        button.setAttribute("aria-expanded", open ? "true" : "false");
      }
    });

    // One snapshot per field keeps dropdowns and cards on the same live state.
    const selectModels = new Map();
    const selectModel = (key) => {
      if (!selectModels.has(key)) selectModels.set(key, getSettingsSelectModel(key));
      return selectModels.get(key);
    };

    stack.querySelectorAll("[data-oq-settings-field]").forEach((card) => {
      const key = String(card.dataset.oqSettingsField || "");
      if (!key) {
        return;
      }

      const staticValue = card.querySelector(".oq-settings-static-value");
      if (staticValue) {
        const text = getEntityStateText(key);
        if (staticValue.textContent !== text) {
          staticValue.textContent = text;
        }
      }

      card.querySelectorAll('select[data-oq-field]').forEach((select) => {
        const fieldKey = String(select.dataset.oqField || key);
        patchSettingsSelectControl(select, selectModel(fieldKey));
      });

      card.querySelectorAll('input[data-oq-field]').forEach((input) => {
        const fieldKey = String(input.dataset.oqField || key);
        if (input.type === "time" && input === document.activeElement) return;
        const value = input.type === "time"
          ? toTimeInputValue(getInputDraftValue(fieldKey))
          : String(getInputDraftValue(fieldKey) ?? "");
        if (input.type === "time") input.disabled = state.loadingEntities || state.savingTimeFields.has(fieldKey);
        if (input.value !== value) {
          input.value = value;
        }
      });

      const frequencyRange = card.querySelector('[data-oq-dual-range="true"]');
      if (frequencyRange) {
        syncFrequencyRangeControl(frequencyRange);
        return;
      }

      const sliderValue = card.querySelector(".oq-helper-slider-meta strong");
      const rangeInput = card.querySelector('input[type="range"][data-oq-field]');
      if (sliderValue && rangeInput) {
        const value = normalizeNumber(key, getEntityValue(key));
        const text = key === "electricalCurrentLimit" ? formatAmps(value) : formatValue(key, value);
        if (sliderValue.textContent !== text) {
          sliderValue.textContent = text;
        }
      }
    });

    stack.querySelectorAll('[data-select-key]').forEach((button) => {
      const key = String(button.dataset.selectKey || "");
      patchSettingsChoiceOption(button, selectModel(key));
    });

    const customProfileCard = stack.querySelector(".oq-settings-choice-card--static.oq-settings-choice-card--custom");
    if (customProfileCard) {
      const customActive = String(getEntityValue("phResponseProfile") || "") === "Custom";
      customProfileCard.classList.toggle("is-active", customActive);
      const numberInputs = customProfileCard.querySelectorAll("input[data-oq-field]");
      numberInputs.forEach((input) => {
        const key = String(input.dataset.oqField || "");
        const value = String(getInputDraftValue(key) || "");
        if (input.value !== value) {
          input.value = value;
        }
      });
    }

    stack.querySelectorAll('[data-oq-action="toggle-overview-control"][data-control-key]').forEach((button) => {
      const key = String(button.dataset.controlKey || "");
      const onLabel = String(button.dataset.onLabel || t("common.on"));
      const offLabel = String(button.dataset.offLabel || t("common.off"));
      const title = String(button.dataset.switchTitle || key);
      const model = getSettingsSwitchModel(key, { title, onLabel, offLabel });
      button.dataset.controlState = model.nextState;
      button.classList.toggle("is-on", model.enabled);
      button.setAttribute("aria-checked", model.enabled ? "true" : "false");
      button.setAttribute("aria-label", model.ariaLabel);
      button.disabled = model.busy;
    });

    stack.querySelectorAll("[data-oq-switch-pill]").forEach((pill) => {
      const key = String(pill.dataset.oqSwitchPill || "");
      const onLabel = String(pill.dataset.onLabel || t("common.on"));
      const offLabel = String(pill.dataset.offLabel || t("common.off"));
      const { enabled, label } = getSettingsSwitchModel(key, { onLabel, offLabel });
      pill.classList.toggle("is-on", enabled);
      if (pill.textContent !== label) {
        pill.textContent = label;
      }
    });

    stack.querySelectorAll("[data-oq-switch-copy]").forEach((copyNode) => {
      const key = String(copyNode.dataset.oqSwitchCopy || "");
      const enabled = Boolean(getEntityValue(key));
      const onCopy = String(copyNode.dataset.onCopy || "");
      const offCopy = String(copyNode.dataset.offCopy || "");
      const copy = enabled ? onCopy : offCopy;
      copyNode.hidden = !copy;
      if (copyNode.textContent !== copy) {
        copyNode.textContent = copy;
      }
    });

    const sourceChoiceStatus = stack.querySelector("[data-oq-heating-source-status]");
    if (sourceChoiceStatus) {
      const status = getHeatingSourceChoiceStatus();
      sourceChoiceStatus.hidden = !status;
      if (sourceChoiceStatus.textContent !== status) sourceChoiceStatus.textContent = status;
    }

    patchFrequencyExclusionDetails(stack);
    const warmupStructureMatches = patchControlledWarmupField(stack);
    const runExtensionStructureMatches = patchRunExtensionThresholds();
    state.warmupSettingsRenderPending = !warmupStructureMatches || !runExtensionStructureMatches;

    const generationStatus = stack.querySelector('button[data-oq-action="open-generation-modal"]')?.closest(".oq-settings-quickstart-status");
    if (generationStatus) {
      const valueNode = generationStatus.querySelector(".oq-settings-quickstart-status-value");
      const copyNode = generationStatus.querySelector(".oq-settings-quickstart-status-copy");
      const button = generationStatus.querySelector('button[data-oq-action="open-generation-modal"]');
      const currentLabel = getInstallationLabel();
      const model = selectModel("hpGeneration");
      const canEdit = model.available && model.options.length > 0;
      if (valueNode) {
        const value = currentLabel || t("common.unknown");
        if (valueNode.textContent !== value) {
          valueNode.textContent = value;
        }
      }
      if (copyNode) {
        const copy = t("settingsCore.generationCopy");
        if (copyNode.textContent !== copy) {
          copyNode.textContent = copy;
        }
      }
      if (button) {
        button.disabled = !canEdit || model.busy;
      }
    }

    const commissioningTeaser = stack.querySelector('button[data-oq-action="open-cm100-commissioning-modal"]')?.closest(".oq-settings-quickstart-status");
    if (commissioningTeaser) {
      const valueNode = commissioningTeaser.querySelector(".oq-settings-quickstart-status-value");
      const copyNode = commissioningTeaser.querySelector(".oq-settings-quickstart-status-copy");
      const button = commissioningTeaser.querySelector('button[data-oq-action="open-cm100-commissioning-modal"]');
      const cm100Status = getCommissioningStatusValue();
      const cm100Active = isEntityActive("cm100Active");
      if (valueNode && valueNode.textContent !== cm100Status) {
        valueNode.textContent = cm100Status;
      }
      const copy = cm100Active
        ? t("settings.cm100ActiveCopy")
        : t("settings.cm100StartCopy");
      if (copyNode && copyNode.textContent !== copy) {
        copyNode.textContent = copy;
      }
      if (button) {
        button.disabled = state.loadingEntities;
      }
    }

    const quickStartStatus = stack.querySelector('button[data-oq-action="reset"]')?.closest(".oq-settings-quickstart-status");
    if (quickStartStatus) {
      const valueNode = quickStartStatus.querySelector(".oq-settings-quickstart-status-value");
      const copyNode = quickStartStatus.querySelector(".oq-settings-quickstart-status-copy");
      const button = quickStartStatus.querySelector('button[data-oq-action="reset"]');
      const statusLabel = state.complete === true ? t("settings.qsDone") : state.complete === false ? t("settings.qsOpen") : t("settings.qsLoading");
      const statusCopy = state.complete === true
        ? t("settings.qsDoneCopy")
        : state.complete === false
          ? t("settings.qsOpenCopy")
          : t("settings.qsLoadingCopy");
      if (valueNode && valueNode.textContent !== statusLabel) {
        valueNode.textContent = statusLabel;
      }
      if (copyNode && copyNode.textContent !== statusCopy) {
        copyNode.textContent = statusCopy;
      }
      if (button) {
        button.disabled = state.busyAction === "reset";
      }
    }

    const accessRows = stack.querySelectorAll('[data-oq-access-security-item]');
    if (accessRows.length) {
      accessRows.forEach((row) => {
        const item = String(row.dataset.oqAccessSecurityItem || "");
        const valueNode = row.querySelector(".oq-settings-quickstart-status-value");
        const copyNode = row.querySelector(".oq-settings-quickstart-status-copy");
        const button = row.querySelector("button[data-oq-action]");
        if (item === "login") {
          const statusLabel = getWebAuthStatusLabel();
          const statusCopy = getWebAuthStatusDetail();
          if (valueNode && valueNode.textContent !== statusLabel) {
            valueNode.textContent = statusLabel;
          }
          if (copyNode && copyNode.textContent !== statusCopy) {
            copyNode.textContent = statusCopy;
          }
        } else if (item === "api") {
          const statusLabel = getApiSecurityStatusLabel();
          const statusCopy = getApiSecurityStatusDetail();
          if (valueNode && valueNode.textContent !== statusLabel) {
            valueNode.textContent = statusLabel;
          }
          if (copyNode && copyNode.textContent !== statusCopy) {
            copyNode.textContent = statusCopy;
          }
        }
        if (button) {
          button.disabled = false;
        }
      });
    }


    const systemSummary = stack.querySelector(".oq-settings-system-summary");
    if (systemSummary) {
      const rows = systemSummary.querySelectorAll(".oq-settings-system-row");
      const values = {
        uptime: formatUptimeFromMeta(),
        ip: getDeviceIpAddress(),
        updates: getUpdateStatus(),
        datetime: formatDiagnosticsDateTime(),
        espTemp: getEspTemperatureLabel(),
        restart: t("settingsCore.restartLabel"),
      };

      rows.forEach((row) => {
        const valueNode = row.querySelector(".oq-settings-system-row-value");
        const key = row.dataset.oqDiagnosticsRow || "";
        if (!valueNode) {
          return;
        }
        if (Object.prototype.hasOwnProperty.call(values, key)) {
          const nextValue = values[key];
          if (valueNode.textContent !== nextValue) {
            valueNode.textContent = nextValue;
          }
        }
      });

      const updateButton = systemSummary.querySelector('button[data-oq-action="open-update-modal"]');
      if (updateButton) {
        updateButton.disabled = false;
      }
      const restartButton = systemSummary.querySelector('button[data-oq-action="open-restart-confirm"]');
      if (restartButton) {
        const busyRestart = state.busyAction === "restartAction";
        restartButton.disabled = busyRestart;
        restartButton.textContent = busyRestart ? t("settingsCore.restartBusy") : t("settingsCore.restart");
      }
      const factoryResetButton = systemSummary.querySelector('button[data-oq-action="open-factory-reset-confirm"]');
      if (factoryResetButton) {
        const busyFactoryReset = state.busyAction === "factoryResetButton";
        factoryResetButton.disabled = busyFactoryReset;
        factoryResetButton.textContent = busyFactoryReset ? t("settingsCore.resetBusy") : t("settingsCore.factoryReset");
      }
    }

    const curveShell = stack.querySelector(".oq-settings-curve-shell");
    const currentCurveMode = isCurveMode();
    if (Boolean(curveShell) !== currentCurveMode) {
      return false;
    }

    const customCardExists = Boolean(customProfileCard);
    const customProfileActive = String(getEntityValue("phResponseProfile") || "") === "Custom";
    if (customCardExists !== customProfileActive) {
      return false;
    }

    return true;
  }

  setSettingsRenderControls({ patch: patchSettingsDom });
