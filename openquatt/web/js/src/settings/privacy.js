import { getBinaryEntityState, hasEntity, isEntityActive } from "../core/app-shared.js";
import { CHILL_SLOT_CONFIGS, renderOqIcon } from "../core/config.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { getChillLinkState, getChillUnitLabel, isChillSlotPaired } from "../core/chill-slots.js";
import { renderPerformanceTelemetryConsent, renderPerformanceTelemetryDisclosure } from "../features/performance-telemetry.js";
import { renderUsageTelemetryConsent, renderUsageTelemetryDisclosure } from "../features/usage-telemetry.js";
import { renderSettingsSection } from "./controls.js";
import { t } from "../i18n/index.js";

export function renderSettingsPrivacySection() {
  const usageAvailable = hasEntity("usageTelemetryEnabled");
  const performanceAvailable = hasEntity("performanceTelemetryEnabled");
  const chillSlots = CHILL_SLOT_CONFIGS.filter(isChillSlotPaired);
  if (!usageAvailable && !performanceAvailable && !chillSlots.length) {
    return "";
  }
  const usageEnabled = isEntityActive("usageTelemetryEnabled");
  const usageBusy = state.loadingEntities || state.busyAction === "switch-usageTelemetryEnabled";
  const performanceEnabled = isEntityActive("performanceTelemetryEnabled");
  const performanceBusy = state.loadingEntities || state.busyAction === "switch-performanceTelemetryEnabled";

  return renderSettingsSection(
    t("settingsPrivacy.sectionGroup"),
    t("settingsPrivacy.sectionTitle"),
    t("settingsPrivacy.sectionCopy"),
    `<div class="oq-usage-settings">
      ${usageAvailable ? renderUsageTelemetryConsent({ enabled: usageEnabled, busy: usageBusy, settings: true, disclosure: renderUsageTelemetryDisclosure({ collapsible: true, idPrefix: "oq-settings-usage", open: state.usageTelemetryDetailsOpen }) }) : ""}
      ${performanceAvailable ? renderPerformanceTelemetryConsent({ enabled: performanceEnabled, busy: performanceBusy, settings: true, disclosure: renderPerformanceTelemetryDisclosure({ collapsible: true, idPrefix: "oq-settings-performance", open: state.performanceTelemetryDetailsOpen }) }) : ""}
      ${chillSlots.map(renderChillUsageChoice).join("")}
    </div>`,
  );
}

function renderChillUsageChoice(panel) {
  const { keys } = panel;
  const label = getChillUnitLabel(panel);
  const available = hasEntity(keys.usageStatistics) && hasEntity(keys.usageConfirmed);
  const connected = getChillLinkState(panel) === "connected";
  const value = getBinaryEntityState(keys.usageStatistics);
  const confirmed = getBinaryEntityState(keys.usageConfirmed) === true && value !== null;
  const synchronized = getBinaryEntityState(keys.installationIdSynchronized);
  const clearingId = getBinaryEntityState("usageTelemetryEnabled") === false;
  const idStatus = synchronized === null ? t("settingsPrivacy.chillIdUnavailable")
    : synchronized ? t("settingsPrivacy.chillIdSynchronized")
    : clearingId ? t("settingsPrivacy.chillIdClearPending") : t("settingsPrivacy.chillIdPending");
  const busy = state.busyAction === `switch-${keys.usageStatistics}`;
  const disabled = !available || !connected || state.loadingEntities || Boolean(state.busyAction);
  const status = busy ? t("settingsPrivacy.chillSaving")
    : !available ? t("settingsPrivacy.chillUnavailable")
    : !confirmed ? t("settingsPrivacy.chillUnconfirmed")
    : value ? t("settingsPrivacy.chillOn") : t("settingsPrivacy.chillOff");
  const enabled = value === true;
  return `<div class="oq-usage-consent${confirmed && enabled ? " is-enabled" : ""} oq-usage-consent--settings" data-oq-chill-usage="${panel.slot}">
    <div class="oq-usage-consent-copy">
      <span class="oq-usage-consent-icon" aria-hidden="true">${renderOqIcon("bar-chart", "oq-usage-consent-icon-svg")}</span>
      <div>
        <h3>${escapeHtml(t("settingsPrivacy.chillTitle", { name: label }))}</h3>
        <p>${escapeHtml(t("settingsPrivacy.chillCopy"))}</p>
        <p role="status">${escapeHtml(status)}</p>
        <p>${escapeHtml(idStatus)}</p>
        ${available && !connected ? `<p>${escapeHtml(t("settingsPrivacy.chillDisconnected"))}</p>` : ""}
      </div>
    </div>
    <div class="oq-usage-consent-action">
      <div class="oq-settings-compact-switch-row">
        ${confirmed ? `<span class="oq-settings-toggle-state${enabled ? " is-on" : ""}">${escapeHtml(enabled ? t("common.on") : t("common.off"))}</span>` : ""}
        <button class="oq-settings-toggle-switch${enabled ? " is-on" : ""}" type="button" role="switch" data-oq-action="choose-chill-usage" data-control-key="${escapeHtml(keys.usageStatistics)}" data-control-state="${enabled ? "off" : "on"}" aria-checked="${enabled}" aria-label="${escapeHtml(`${t("settingsPrivacy.chillTitle", { name: label })}: ${status}`)}" ${disabled ? "disabled" : ""}>
          <span class="oq-settings-toggle-switch-track" aria-hidden="true"><span class="oq-settings-toggle-switch-knob"></span></span>
        </button>
      </div>
      ${!confirmed ? `<button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="choose-chill-usage" data-control-key="${escapeHtml(keys.usageStatistics)}" data-control-state="${enabled ? "on" : "off"}" ${disabled ? "disabled" : ""}>${escapeHtml(enabled ? t("settingsPrivacy.chillConfirmOn") : t("settingsPrivacy.chillConfirmOff"))}</button>` : ""}
    </div>
  </div>`;
}

export function renderSettingsPrivacyUnavailable() {
  return renderSettingsSection(
    t("settingsPrivacy.sectionGroup"),
    t("settingsPrivacy.sectionTitle"),
    t("settingsPrivacy.unavailable"),
    "",
  );
}
