import { hasEntity, isEntityActive } from "../core/app-shared.js";
import { CHILL_MASTER_KEY, CHILL_PAIRING_CODE_MAX } from "../core/config.js";
import { getInputDraftValue } from "../core/control-drafts.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import {
  chillSupportsStartupSound,
  getChillControllerAddress,
  getChillLinkState,
  getChillListedSlots,
  getChillPeerId,
  getChillUnitLabel,
  getFreeChillSlot,
  getUnpairedChillControllers,
  renderChillLinkBadge,
} from "../features/chill-pairing.js";
import { renderChillCommissioningRestart, renderChillCommissioningSettings } from "../features/chill-commissioning.js";
import { t } from "../i18n/index.js";
import { renderSettingsFieldCard, renderSettingsNumberField, renderSettingsSection, renderSettingsSelectField, renderSettingsSwitchField } from "./controls.js";

  function renderChillControllerLink(peerId) {
    const ip = getChillControllerAddress(peerId);
    if (!ip) return "";
    return `<a class="oq-helper-button oq-helper-button--ghost oq-chill-controller-link" href="http://${escapeHtml(ip)}/" target="_blank" rel="noopener noreferrer">${escapeHtml(t("settingsChill.openController", { ip }))}</a>`;
  }

  function renderChillTextField(key, title, copy, { type = "text", maxLength = 24, placeholder = "" } = {}) {
    if (!hasEntity(key)) return "";
    const value = type === "password" ? "" : String(getInputDraftValue(key) ?? "");
    return renderSettingsFieldCard(
      key,
      title,
      copy,
      `
        <label class="oq-settings-control oq-settings-control--text">
          <input
            class="oq-helper-input"
            type="${type}"
            aria-label="${escapeHtml(title)}"
            data-oq-field="${escapeHtml(key)}"
            value="${escapeHtml(value)}"
            maxlength="${maxLength}"
            placeholder="${escapeHtml(placeholder)}"
            autocomplete="off"
            spellcheck="false"
            ${state.loadingEntities ? "disabled" : ""}
          >
        </label>
      `,
    );
  }

  function renderChillUnpairAction(panel) {
    const busy = Boolean(state.busyAction) && state.busyAction.startsWith("chill-");
    if (state.busyAction === `chill-unpair-${panel.slot}`) {
      return `<p role="status">${escapeHtml(t("settingsChill.clearIdPending"))}</p>`;
    }
    if (state.chillUnpairConfirm === panel.slot) {
      return `
        <div class="oq-chill-unpair">
          <p>${escapeHtml(t("settingsChill.unpairConfirmCopy", { name: getChillUnitLabel(panel) }))}</p>
          ${getChillPeerId(panel) && getChillLinkState(panel) !== "connected" ? `<p>${escapeHtml(t("settingsChill.unpairOfflineWarning"))}</p>` : ""}
          <div class="oq-chill-actions">
            <button class="oq-helper-button oq-helper-button--warning" type="button" data-oq-action="confirm-unpair-chill" data-chill-slot="${panel.slot}" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsChill.unpairConfirm"))}</button>
            <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cancel-unpair-chill">${escapeHtml(t("common.cancel"))}</button>
          </div>
        </div>
      `;
    }
    return `
      <div class="oq-chill-actions">
        ${renderChillCommissioningRestart(panel)}
        <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="unpair-chill" data-chill-slot="${panel.slot}" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsChill.unpairLabel"))}</button>
      </div>
    `;
  }

  function renderChillSlotCard(panel) {
    const { keys, slot } = panel;
    const peerId = getChillPeerId(panel);
    const linkState = getChillLinkState(panel);
    // A wrong code, or a paired controller whose key is missing, both need the code (again).
    const missingKey = Boolean(peerId) && linkState === "unpaired";
    const needsCode = linkState === "auth_failed" || missingKey;
    const fields = [
      renderChillTextField(keys.label, t("settingsChill.labelTitle"), t("settingsChill.labelCopy"), { placeholder: t("chillView.unitTitle", { n: slot }) }),
      renderSettingsSwitchField(keys.enabled, t("settingsChill.enabledTitle"), t("settingsChill.enabledCopy")),
      renderSettingsSwitchField(keys.heatAssist, t("settingsChill.heatAssistTitle"), t("settingsChill.heatAssistCopy")),
      renderSettingsNumberField(keys.waterMin, t("settingsChill.waterMinTitle"), t("settingsChill.waterMinCopy")),
      renderSettingsNumberField(keys.waterMax, t("settingsChill.waterMaxTitle"), t("settingsChill.waterMaxCopy")),
      chillSupportsStartupSound(panel)
        ? renderSettingsSelectField(keys.startupSound, t("settingsChill.startupSoundTitle"), t("settingsChill.startupSoundCopy"))
        : "",
      needsCode
        ? renderChillTextField(keys.pairingCode, t("settingsChill.codeTitle"), t("settingsChill.codeHint"), { type: "password", maxLength: CHILL_PAIRING_CODE_MAX, placeholder: t("settingsChill.codePlaceholder") })
        : "",
    ].filter(Boolean);
    const notice = !peerId
      ? t("settingsChill.slotUnpairedCopy")
      : missingKey
        ? t("settingsChill.slotMissingCodeCopy")
        : needsCode
          ? t("settingsChill.slotAuthFailedCopy")
        : linkState === "waiting"
          ? t("settingsChill.slotWaitingCopy")
          : "";
    return `
      <div class="oq-settings-subpanel oq-settings-subpanel--nested oq-chill-slot" data-oq-chill-slot="${slot}">
        <div class="oq-settings-subpanel-head oq-chill-slot-head">
          <div>
            <p class="oq-helper-label">${escapeHtml(t("settingsChill.slotKicker", { n: slot }))}</p>
            <h4>${escapeHtml(getChillUnitLabel(panel))}</h4>
            ${peerId ? `<p>${escapeHtml(t("settingsChill.slotController", { id: peerId }))}</p>` : ""}
          </div>
          ${renderChillLinkBadge(linkState)}
        </div>
        ${notice ? `<p class="oq-chill-slot-notice">${escapeHtml(notice)}</p>` : ""}
        ${needsCode ? renderChillControllerLink(peerId) : ""}
        ${renderChillCommissioningSettings(panel)}
        <div class="oq-settings-grid">
          ${fields.join("")}
        </div>
        ${renderChillUnpairAction(panel)}
      </div>
    `;
  }

  function renderChillPairingForm(draft) {
    const busy = Boolean(state.busyAction) && state.busyAction.startsWith("chill-pair-");
    return `
      <div class="oq-settings-subpanel oq-settings-subpanel--nested oq-chill-pairing" data-oq-chill-pairing="${escapeHtml(draft.peerId)}">
        <div class="oq-settings-subpanel-head">
          <p class="oq-helper-label">${escapeHtml(t("settingsChill.pairStart"))}</p>
          <h4>${escapeHtml(draft.name || draft.peerId)}</h4>
          <p>${escapeHtml(t("settingsChill.pairCopy", { id: draft.peerId }))}</p>
        </div>
        <div class="oq-chill-pairing-fields">
          <label class="oq-chill-pairing-field">
            <span>${escapeHtml(t("settingsChill.labelTitle"))}</span>
            <input class="oq-helper-input" type="text" maxlength="24" value="${escapeHtml(draft.label)}" data-oq-chill-pairing-field="label" data-oq-focus-key="chill-pairing-label" autocomplete="off" spellcheck="false">
          </label>
          <label class="oq-chill-pairing-field">
            <span>${escapeHtml(t("settingsChill.codeTitle"))}</span>
            <input class="oq-helper-input" type="text" maxlength="40" value="${escapeHtml(draft.code)}" placeholder="${escapeHtml(t("settingsChill.codePlaceholder"))}" data-oq-chill-pairing-field="code" data-oq-focus-key="chill-pairing-code" autocomplete="off" autocapitalize="characters" spellcheck="false">
          </label>
        </div>
        <p class="oq-chill-pairing-hint">${escapeHtml(t("settingsChill.codeHint"))}</p>
        ${renderChillControllerLink(draft.peerId)}
        ${draft.error ? `<p class="oq-chill-pairing-error" role="alert">${escapeHtml(draft.error)}</p>` : ""}
        <div class="oq-chill-actions">
          <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="confirm-chill-pairing" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsChill.pairConfirm"))}</button>
          <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cancel-chill-pairing" ${busy ? "disabled" : ""}>${escapeHtml(t("common.cancel"))}</button>
        </div>
      </div>
    `;
  }

  function renderChillDiscoveredList() {
    const controllers = getUnpairedChillControllers();
    if (!controllers.length) {
      return `<p class="oq-chill-discovery-empty">${escapeHtml(t("settingsChill.discoverySearching"))}</p>`;
    }
    const rows = controllers.map((entry) => `
      <li class="oq-chill-discovery-row">
        <div class="oq-chill-discovery-copy">
          <strong>${escapeHtml(entry.name || t("settingsChill.discoveryUnnamed"))}</strong>
          <span>${escapeHtml(t("settingsChill.discoveryMeta", { id: entry.id, fw: entry.fw || "—" }))}</span>
        </div>
        <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="start-chill-pairing" data-chill-peer-id="${escapeHtml(entry.id)}" data-chill-peer-name="${escapeHtml(entry.name)}">${escapeHtml(t("settingsChill.pairStart"))}</button>
      </li>
    `).join("");
    return `<ul class="oq-chill-discovery-list" aria-label="${escapeHtml(t("settingsChill.addLabel"))}">${rows}</ul>`;
  }

  function renderChillAddFlow() {
    if (!getFreeChillSlot()) {
      return "";
    }
    if (!isEntityActive(CHILL_MASTER_KEY)) {
      return `<div class="oq-settings-callout"><p>${escapeHtml(t("settingsChill.addNeedsSupport"))}</p></div>`;
    }
    const draft = state.chillPairing;
    return `
      <div class="oq-settings-subpanel oq-settings-subpanel--nested oq-chill-add">
        <div class="oq-settings-subpanel-head">
          <p class="oq-helper-label">${escapeHtml(t("settingsChill.addKicker"))}</p>
          <h4>${escapeHtml(t("settingsChill.addLabel"))}</h4>
          <p>${escapeHtml(t("settingsChill.addCopy"))}</p>
        </div>
        ${draft ? renderChillPairingForm(draft) : renderChillDiscoveredList()}
      </div>
    `;
  }

  function renderChillFirmwareNotice() {
    return `
      <div class="oq-settings-callout oq-chill-firmware-notice">
        <strong>${escapeHtml(t("settingsChill.firmwareTitle"))}</strong>
        <p>${escapeHtml(t("settingsChill.firmwareCopy"))}</p>
        <p><a href="https://github.com/OpenQuatt/OpenChill" target="_blank" rel="noopener noreferrer">${escapeHtml(t("settingsChill.firmwareLink"))}</a></p>
      </div>
    `;
  }

  export function renderSettingsChillSection() {
    // Guard on the master switch: the whole section disappears when the Chill
    // coordination package is not compiled into the firmware.
    if (!hasEntity(CHILL_MASTER_KEY)) {
      return "";
    }

    const master = renderSettingsSwitchField(
      CHILL_MASTER_KEY,
      t("settingsChill.masterTitle"),
      t("settingsChill.masterCopy"),
      t("settingsChill.masterOn"),
      t("settingsChill.masterOff"),
      "oq-settings-field--span-2",
    );
    const slotCards = getChillListedSlots().map((panel) => renderChillSlotCard(panel)).join("");

    return renderSettingsSection(
      t("settingsChill.sectionGroup"),
      t("settingsChill.sectionTitle"),
      t("settingsChill.sectionCopy"),
      `
        ${renderChillFirmwareNotice()}
        <div class="oq-settings-grid">
          ${master}
        </div>
        ${state.busyAction === `switch-${CHILL_MASTER_KEY}` ? `<p role="status">${escapeHtml(t("settingsChill.clearIdPending"))}</p>` : ""}
        ${slotCards}
        ${renderChillAddFlow()}
      `,
    );
  }
