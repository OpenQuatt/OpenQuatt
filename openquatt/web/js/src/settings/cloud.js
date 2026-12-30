import { isChillConfigured } from "../core/app-shared.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import {
  CLOUD_ANDROID_APP_URL,
  CLOUD_IOS_APP_URL,
  CLOUD_PRIVACY_URL,
  CLOUD_WEB_APP_URL,
  cloudPairLink,
  formatCloudCountdown,
  getCloudStateDetail,
  getCloudStateLabel,
  isCloudDemo,
} from "../features/cloud.js";
import { renderQrCodeSvg } from "../features/qr-code.js";
import { t } from "../i18n/index.js";
import { renderSettingsSection } from "./controls.js";

function renderNote(text, tone = "") {
  return text ? `<p class="oq-settings-cloud-note${tone ? ` is-${tone}` : ""}" role="${tone === "error" ? "alert" : "note"}">${escapeHtml(text)}</p>` : "";
}

function renderSwitchActions(status) {
  const busy = state.cloudBusy || status.switching || status.state === "registering" || status.state === "unregistering";
  if (status.state === "registered" && state.cloudConfirmOff) {
    return `
      <div class="oq-settings-cloud-confirm">
        <p>${escapeHtml(t("cloud.disableConfirm"))}</p>
        <div class="oq-settings-cloud-actions">
          <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cloud-disable-cancel">${escapeHtml(t("cloud.disableCancel"))}</button>
          <button class="oq-helper-button oq-helper-button--warning" type="button" data-oq-action="cloud-disable-confirm"${busy ? " disabled" : ""}>${escapeHtml(t("cloud.disable"))}</button>
        </div>
      </div>
    `;
  }
  const on = status.state === "registered" || status.state === "registering";
  return `
    <button
      class="oq-helper-button ${on ? "oq-helper-button--ghost" : "oq-helper-button--primary"}"
      type="button"
      data-oq-action="${on ? "cloud-disable" : "cloud-enable"}"
      ${busy || isCloudDemo() || !status.hostAllowed ? " disabled" : ""}
    >
      ${escapeHtml(busy ? t("cloud.busy") : on ? t("cloud.disable") : t("cloud.enable"))}
    </button>
  `;
}

function renderPairPanel(status) {
  if (status.state !== "registered") {
    return "";
  }
  const code = state.cloudPairCode;
  if (!code) {
    return `
      <div class="oq-settings-flat-row">
        <div>
          <p class="oq-settings-quickstart-status-label">${escapeHtml(t("cloud.pairTitle"))}</p>
          <p class="oq-settings-quickstart-status-copy">${escapeHtml(t("cloud.pairCopy"))}</p>
          ${renderNote(state.cloudPairError, "error")}
        </div>
        <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="cloud-pair-show"${state.cloudPairBusy || !status.hostAllowed ? " disabled" : ""}>
          ${escapeHtml(state.cloudPairBusy ? t("cloud.pairLoading") : t("cloud.pairShow"))}
        </button>
      </div>
    `;
  }
  const remaining = state.cloudPairExpiresAt - Date.now();
  return `
    <div class="oq-settings-flat-row oq-settings-cloud-pair">
      <div class="oq-settings-cloud-qr">${renderQrCodeSvg(cloudPairLink(code), t("cloud.pairQrLabel", { code }))}</div>
      <div class="oq-settings-cloud-pair-copy">
        <p class="oq-settings-quickstart-status-label">${escapeHtml(t("cloud.pairTitle"))}</p>
        <p class="oq-settings-quickstart-status-copy">${escapeHtml(t("cloud.pairScan"))}</p>
        <p class="oq-settings-cloud-code" aria-label="${escapeHtml(t("cloud.pairCodeLabel"))}">${escapeHtml(code)}</p>
        <p class="oq-settings-cloud-countdown" data-oq-cloud-countdown aria-live="off">${escapeHtml(t("cloud.pairValidFor", { time: formatCloudCountdown(remaining) }))}</p>
        ${renderNote(state.cloudPairError, "error")}
        <div class="oq-settings-cloud-actions">
          <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cloud-pair-new"${state.cloudPairBusy ? " disabled" : ""}>${escapeHtml(t("cloud.pairNew"))}</button>
          <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cloud-pair-hide">${escapeHtml(t("cloud.pairHide"))}</button>
        </div>
      </div>
    </div>
  `;
}

// Only commands for a Chill exist, so the row appears with a Chill, or while the switch is still on.
function renderRemoteControl(status) {
  if (status.state !== "registered" || status.remoteControl === null || (!isChillConfigured() && !status.remoteControl)) {
    return "";
  }
  const on = status.remoteControl;
  const busy = state.cloudRemoteBusy || status.remoteSwitching;
  return `
    <div class="oq-settings-flat-row">
      <div>
        <p class="oq-settings-quickstart-status-label">${escapeHtml(t("cloud.remoteTitle"))}</p>
        <strong class="oq-settings-quickstart-status-value">${escapeHtml(t(on ? "cloud.stateOn" : "cloud.stateOff"))}</strong>
        <p class="oq-settings-quickstart-status-copy">${escapeHtml(t("cloud.remoteCopy"))}</p>
        ${renderNote(state.cloudRemoteError, "error")}
      </div>
      <button class="oq-helper-button ${on ? "oq-helper-button--ghost" : "oq-helper-button--primary"}" type="button" data-oq-action="${on ? "cloud-remote-off" : "cloud-remote-on"}"${busy || !status.hostAllowed ? " disabled" : ""}>
        ${escapeHtml(t(busy ? "cloud.busy" : on ? "cloud.remoteOff" : "cloud.remoteOn"))}
      </button>
    </div>
  `;
}

function renderAppLinks() {
  const links = [
    [CLOUD_WEB_APP_URL, t("cloud.appsWeb")],
    [CLOUD_ANDROID_APP_URL, t("cloud.appsAndroid")],
    [CLOUD_IOS_APP_URL, t("cloud.appsIos")],
  ];
  return `
    <div class="oq-settings-flat-row">
      <div>
        <p class="oq-settings-quickstart-status-label">${escapeHtml(t("cloud.appsTitle"))}</p>
        <p class="oq-settings-quickstart-status-copy">${escapeHtml(t("cloud.appsCopy"))}</p>
      </div>
      <div class="oq-settings-cloud-actions oq-settings-cloud-links">
        ${links.map(([href, label]) => `<a class="oq-helper-button oq-helper-button--ghost" href="${href}" target="_blank" rel="noopener noreferrer">${escapeHtml(label)}</a>`).join("")}
      </div>
    </div>
  `;
}

export function renderSettingsCloudSection() {
  const status = state.cloudStatus;
  if (status && status.supported === false) {
    return "";
  }
  const body = !status
    ? `<p class="oq-settings-cloud-copy">${escapeHtml(state.cloudLoadError || t("cloud.detailLoading"))}</p>`
    : `
      <div class="oq-settings-flat-list">
        <div class="oq-settings-flat-row">
          <div>
            <p class="oq-settings-quickstart-status-label">${escapeHtml(t("cloud.statusLabel"))}</p>
            <strong class="oq-settings-quickstart-status-value">${escapeHtml(getCloudStateLabel(status))}</strong>
            <p class="oq-settings-quickstart-status-copy">${escapeHtml(getCloudStateDetail(status))}</p>
            ${renderNote(state.cloudError, "error")}
            ${status.hostAllowed ? "" : renderNote(t("cloud.hostNotAllowed"), "warning")}
            ${isCloudDemo() ? renderNote(t("cloud.demo"), "warning") : status.authEnabled ? "" : renderNote(t("cloud.authAdvice"), "warning")}
            ${renderNote(state.cloudLoadError, "error")}
          </div>
          ${renderSwitchActions(status)}
        </div>
        ${renderPairPanel(status)}
        ${renderRemoteControl(status)}
        ${renderAppLinks()}
      </div>
      <p class="oq-settings-cloud-privacy">
        ${escapeHtml(t("cloud.privacy"))}
        <a href="${CLOUD_PRIVACY_URL}" target="_blank" rel="noopener noreferrer">${escapeHtml(t("cloud.privacyLink"))}</a>
      </p>
    `;
  return renderSettingsSection(t("cloud.group"), t("cloud.title"), t("cloud.copy"), body);
}
