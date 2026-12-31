import { invokeActionMap } from "../core/action-router.js";
import { updateCloudState } from "../core/feature-state.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { shouldRefreshSupplementaryStatus } from "../core/supplementary-refresh.js";
import { isAccessSettingsGroupActive } from "../core/surface-state.js";
import { t } from "../i18n/index.js";
import {
  formatCloudCountdown,
  getCloudErrorText,
  getCloudStatusSignature,
  isCloudStatusSettling,
  normalizeCloudStatus,
} from "./cloud.js";

const SETTLE_POLL_MS = 1500;
const SETTLE_POLL_LIMIT = 40;
const PAIR_POLL_MS = 1500;
const PAIR_POLL_LIMIT = 20;

export function shouldRefreshCloudStatusForCurrentSurface() {
  return isAccessSettingsGroupActive();
}

export async function refreshCloudStatus(options = {}) {
  if (!shouldRefreshSupplementaryStatus(state.lastCloudStatusRefreshAt, options)) {
    return false;
  }
  state.lastCloudStatusRefreshAt = Date.now();
  const previous = getCloudStatusSignature(state.cloudStatus);
  try {
    const response = await fetch("/openquatt/cloud/status", { cache: "no-store" });
    if (response.status === 404) {
      // Firmware without the cloud component: the section stays hidden.
      updateCloudState({ cloudStatus: { supported: false } });
      return previous !== getCloudStatusSignature(state.cloudStatus);
    }
    if (!response.ok) {
      throw new Error(`HTTP ${response.status}`);
    }
    updateCloudState({ cloudStatus: normalizeCloudStatus(await response.json()), cloudLoadError: "" });
  } catch (error) {
    updateCloudState({ cloudLoadError: t("cloud.statusLoadFailed", { error: error.message }) });
    return true;
  }
  if (state.cloudStatus.state !== "registered" && !state.cloudStatus.switching) {
    clearCloudPairCode();
  }
  return previous !== getCloudStatusSignature(state.cloudStatus);
}

async function postCloud(path, fields) {
  const status = state.cloudStatus || {};
  const params = new URLSearchParams();
  params.set("csrf_token", status.csrfToken || "");
  Object.entries(fields).forEach(([key, value]) => params.set(key, value));
  const response = await fetch(path, {
    method: "POST",
    headers: { "Content-Type": "application/x-www-form-urlencoded" },
    body: params.toString(),
  });
  let payload = {};
  try {
    payload = await response.json();
  } catch {
    payload = {};
  }
  return { response, payload };
}

// Polls the status while the firmware registers or removes the registration.
function pollUntilSettled(remaining = SETTLE_POLL_LIMIT) {
  if (state.cloudStatusPollTimer) {
    window.clearTimeout(state.cloudStatusPollTimer);
  }
  state.cloudStatusPollTimer = window.setTimeout(async () => {
    state.cloudStatusPollTimer = null;
    if (!shouldRefreshCloudStatusForCurrentSurface()) {
      return;
    }
    const changed = await refreshCloudStatus({ force: true });
    if (changed) {
      render();
    }
    if (isCloudStatusSettling(state.cloudStatus) && remaining > 1) {
      pollUntilSettled(remaining - 1);
    }
  }, SETTLE_POLL_MS);
}

export async function commitCloudEnabled(enabled) {
  if (!state.cloudStatus?.csrfToken) {
    updateCloudState({ cloudError: t("cloud.statusStillLoading") });
    render();
    return;
  }
  updateCloudState({ cloudBusy: true, cloudError: "", cloudConfirmOff: false });
  render();
  try {
    const { response, payload } = await postCloud("/openquatt/cloud/save", { enabled: enabled ? "1" : "0" });
    if (!response.ok) {
      updateCloudState({ cloudError: getCloudErrorText(payload.error) || t("cloud.saveFailed", { error: `HTTP ${response.status}` }) });
    } else if (!enabled) {
      clearCloudPairCode();
    }
  } catch (error) {
    updateCloudState({ cloudError: t("cloud.saveFailed", { error: error.message }) });
  }
  updateCloudState({ cloudBusy: false });
  await refreshCloudStatus({ force: true });
  render();
  pollUntilSettled();
}

// Whether commands for a Chill from the app are carried out: a switch of the controller itself.
export async function commitCloudRemoteControl(allowed) {
  if (!state.cloudStatus?.csrfToken) {
    updateCloudState({ cloudRemoteError: t("cloud.statusStillLoading") });
    render();
    return;
  }
  updateCloudState({ cloudRemoteBusy: true, cloudRemoteError: "" });
  render();
  try {
    const { response, payload } = await postCloud("/openquatt/cloud/remote", { enabled: allowed ? "1" : "0" });
    if (!response.ok) {
      updateCloudState({ cloudRemoteError: getCloudErrorText(payload.error) || t("cloud.saveFailed", { error: `HTTP ${response.status}` }) });
    }
  } catch (error) {
    updateCloudState({ cloudRemoteError: t("cloud.saveFailed", { error: error.message }) });
  }
  updateCloudState({ cloudRemoteBusy: false });
  await refreshCloudStatus({ force: true });
  render();
  pollUntilSettled();
}

function stopCountdown() {
  if (state.cloudCountdownTimer) {
    window.clearInterval(state.cloudCountdownTimer);
  }
  state.cloudCountdownTimer = null;
}

export function clearCloudPairCode() {
  stopCountdown();
  if (state.cloudPairPollTimer) {
    window.clearTimeout(state.cloudPairPollTimer);
  }
  updateCloudState({ cloudPairCode: "", cloudPairExpiresAt: 0, cloudPairBusy: false, cloudPairPollTimer: null });
}

// Updates only the countdown text, so the QR code and the rest of the page are not redrawn
// every second. Once the code expires it disappears and the web app can ask for a new one.
function startCountdown() {
  stopCountdown();
  state.cloudCountdownTimer = window.setInterval(() => {
    const remaining = state.cloudPairExpiresAt - Date.now();
    if (remaining <= 0 || !state.cloudPairCode) {
      clearCloudPairCode();
      render();
      return;
    }
    const node = state.root?.querySelector?.("[data-oq-cloud-countdown]");
    if (node) {
      node.textContent = t("cloud.pairValidFor", { time: formatCloudCountdown(remaining) });
    }
  }, 1000);
}

// The code only ever arrives in the answer to this POST. While the firmware fetches it from
// the cloud the answer is 202, and the web app asks again shortly after.
export async function requestCloudPairCode(fresh = false, attempt = 0) {
  if (!state.cloudStatus?.csrfToken) {
    updateCloudState({ cloudPairError: t("cloud.statusStillLoading") });
    render();
    return;
  }
  if (attempt === 0) {
    updateCloudState({ cloudPairBusy: true, cloudPairError: "" });
    render();
  }
  try {
    const { response, payload } = await postCloud("/openquatt/cloud/pair", { fresh: fresh && attempt === 0 ? "1" : "0" });
    if (response.status === 200 && payload.code) {
      updateCloudState({
        cloudPairCode: String(payload.code),
        cloudPairExpiresAt: Date.now() + Math.max(0, Number(payload.expires_in_s || 0)) * 1000,
        cloudPairBusy: false,
        cloudPairError: "",
      });
      startCountdown();
      render();
      return;
    }
    if (response.status === 202 && attempt + 1 < PAIR_POLL_LIMIT && shouldRefreshCloudStatusForCurrentSurface()) {
      state.cloudPairPollTimer = window.setTimeout(() => {
        state.cloudPairPollTimer = null;
        void requestCloudPairCode(fresh, attempt + 1);
      }, PAIR_POLL_MS);
      return;
    }
    updateCloudState({
      cloudPairBusy: false,
      cloudPairError: response.status === 202
        ? t("cloud.pairTimeout")
        : getCloudErrorText(payload.error) || t("cloud.pairFailed", { error: `HTTP ${response.status}` }),
    });
  } catch (error) {
    updateCloudState({ cloudPairBusy: false, cloudPairError: t("cloud.pairFailed", { error: error.message }) });
  }
  render();
}

const cloudActionHandlers = {
  "cloud-enable": () => commitCloudEnabled(true),
  "cloud-disable": () => {
    updateCloudState({ cloudConfirmOff: true, cloudError: "" });
    render();
  },
  "cloud-disable-cancel": () => {
    updateCloudState({ cloudConfirmOff: false });
    render();
  },
  "cloud-disable-confirm": () => commitCloudEnabled(false),
  "cloud-remote-on": () => commitCloudRemoteControl(true),
  "cloud-remote-off": () => commitCloudRemoteControl(false),
  "cloud-pair-show": () => requestCloudPairCode(false),
  "cloud-pair-new": () => requestCloudPairCode(true),
  "cloud-pair-hide": () => {
    clearCloudPairCode();
    render();
  },
};

export function handleCloudAction(action, button) {
  return invokeActionMap(cloudActionHandlers, action, button);
}
