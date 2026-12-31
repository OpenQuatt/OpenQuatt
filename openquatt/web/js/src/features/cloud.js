import { t } from "../i18n/index.js";

export const CLOUD_PRIVACY_URL = "https://cloud.openquatt.nl/privacy";
export const CLOUD_WEB_APP_URL = "https://cloud.openquatt.nl/paneel";
export const CLOUD_ANDROID_APP_URL = "https://play.google.com/store/apps/details?id=nl.openquatt.app";
export const CLOUD_IOS_APP_URL = "https://apps.apple.com/nl/app/openquatt/id6845551711";

// Firmware error keys from /openquatt/cloud/* mapped to the copy that explains them.
const CLOUD_ERROR_KEYS = {
  waiting_network: "cloud.errorWaitingNetwork",
  waiting_clock: "cloud.errorWaitingClock",
  waiting_pause: "cloud.errorWaitingPause",
  dns_failed: "cloud.errorUnreachable",
  tls_allocation_failed: "cloud.errorUnreachable",
  tls_connect_failed: "cloud.errorUnreachable",
  tls_write_failed: "cloud.errorUnreachable",
  tls_read_failed: "cloud.errorUnreachable",
  connection_closed: "cloud.errorUnreachable",
  connection_stale: "cloud.errorUnreachable",
  https_busy: "cloud.errorBusy",
  deadline: "cloud.errorUnreachable",
  rate_limited: "cloud.errorRateLimited",
  http_rejected: "cloud.errorRejected",
  response_invalid: "cloud.errorResponse",
  response_too_large: "cloud.errorResponse",
  request_too_large: "cloud.errorResponse",
  persistence_failed: "cloud.errorPersistence",
  stored_record_invalid: "cloud.errorStoredRecord",
  worker_unavailable: "cloud.errorWorker",
  cancelled: "cloud.errorCancelled",
  unauthorized: "cloud.errorUnauthorized",
  cloud_unreachable: "cloud.errorRemovedLocally",
  host_not_allowed: "cloud.hostNotAllowed",
  not_registered: "cloud.errorNotRegistered",
  forbidden: "cloud.errorForbidden",
  busy: "cloud.errorBusy",
  unavailable: "cloud.errorUnavailable",
};

export function getCloudErrorText(key) {
  const normalized = String(key || "");
  if (!normalized || normalized === "none") {
    return "";
  }
  return t(CLOUD_ERROR_KEYS[normalized] || "cloud.errorGeneric", { error: normalized });
}

export function normalizeCloudStatus(payload = {}) {
  const states = ["off", "registering", "registered", "unregistering"];
  const stateName = states.includes(payload.state) ? payload.state : "off";
  return {
    supported: true,
    enabled: payload.enabled === true,
    state: stateName,
    connected: payload.connected === true,
    error: String(payload.error || "none"),
    switching: payload.switching === true,
    pairPending: payload.pair_pending === true,
    // null: firmware that takes no commands from the cloud.
    remoteControl: typeof payload.remote_control === "boolean" ? payload.remote_control : null,
    remoteSwitching: payload.remote_switching === true,
    authEnabled: payload.auth_enabled === true,
    hostAllowed: payload.host_allowed !== false,
    host: String(payload.host || "cloud.openquatt.nl"),
    csrfToken: String(payload.csrf_token || ""),
  };
}

export function getCloudStatusSignature(status) {
  if (!status) {
    return "none";
  }
  if (!status.supported) {
    return "unsupported";
  }
  return [
    status.enabled ? "on" : "off",
    status.state,
    status.connected ? "connected" : "",
    status.error,
    status.switching ? "switching" : "",
    status.pairPending ? "pair" : "",
    status.remoteControl ? "remote" : "",
    status.remoteSwitching ? "remote-switching" : "",
    status.authEnabled ? "auth" : "open",
    status.hostAllowed ? "host" : "foreign",
    status.csrfToken,
  ].join(":");
}

// A transitional state the web app keeps polling for until the firmware settles.
export function isCloudStatusSettling(status) {
  return Boolean(status && status.supported && (status.switching || status.remoteSwitching || status.state === "registering" || status.state === "unregistering"));
}

export function getCloudStateLabel(status) {
  if (!status) {
    return t("cloud.stateLoading");
  }
  if (status.state === "registering" || (status.switching && status.enabled)) {
    return t("cloud.stateRegistering");
  }
  if (status.state === "unregistering" || (status.switching && !status.enabled)) {
    return t("cloud.stateUnregistering");
  }
  if (status.state === "registered") {
    return status.connected ? t("cloud.stateConnected") : t("cloud.stateOn");
  }
  return t("cloud.stateOff");
}

export function getCloudStateDetail(status) {
  if (!status) {
    return t("cloud.detailLoading");
  }
  const error = getCloudErrorText(status.error);
  if (error) {
    return error;
  }
  if (status.state === "registered") {
    return status.connected ? t("cloud.detailConnected") : t("cloud.detailOn");
  }
  if (status.state === "registering" || status.switching) {
    return t("cloud.detailBusy");
  }
  return t("cloud.detailOff");
}

// The public demo has no controller to link, so a pairing code shown there never works.
export function isCloudDemo() {
  return __OQ_PREVIEW__ && typeof window !== "undefined" && window.__OQ_PUBLIC_DEMO__ === true;
}

export function formatCloudCountdown(remainingMs) {
  const totalSeconds = Math.max(0, Math.ceil(Number(remainingMs || 0) / 1000));
  const minutes = Math.floor(totalSeconds / 60);
  const seconds = totalSeconds % 60;
  return `${minutes}:${String(seconds).padStart(2, "0")}`;
}

export function cloudPairLink(code) {
  return `openquatt://pair?code=${encodeURIComponent(String(code || ""))}`;
}
