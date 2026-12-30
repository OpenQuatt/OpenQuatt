import { getEntityStateText, hasEntity, isEntityActive, parseBinaryEntityState } from "../core/app-shared.js";
import { fetchWithTimeout } from "../core/browser-utils.js";
import { CHILL_CLEAR_CONFIRM_DELAYS, CHILL_CLEAR_CONFIRM_TIMEOUT_MS, CHILL_DISCOVERED_KEY, CHILL_FAN_OPTIONS, CHILL_MANUAL_MODE_OPTIONS, CHILL_MODE_OFF, CHILL_PAIRING_CODE_MAX, CHILL_PAIRING_CODE_MIN, CHILL_SLOT_CONFIGS, CHILL_WATER_TANK_STATES, ENTITY_DEFS } from "../core/config.js";
import { getChillLinkState, getChillPeerId, getChillUnitLabel, isChillSlotPaired } from "../core/chill-slots.js";
export { getChillLinkState, getChillPeerId, getChillUnitLabel, isChillSlotPaired } from "../core/chill-slots.js";
import { CHILL_FEATURE_STARTUP_SOUND } from "../core/chill-features.js";
import { escapeHtml } from "../core/html.js";
import { buildEntityPath } from "../core/domain-helpers.js";
import { getEntityValue } from "../core/entity-store.js";
import { buildBulkEntityChunks, ENTITY_REQUEST_TIMEOUT_MS, fetchBulkEntityChunk, getSettingsGroupHydrationKeys, getSettingsRefreshKeys, isEntityWriteActionCurrent, ownsBusyAction, refreshEntities, startEntityWriteAction } from "../core/entity-sync.js";
import { postSwitchState } from "../core/entity-write-actions.js";
import { setAppView } from "../core/navigation.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { t } from "../i18n/index.js";

// Pairing an external Chill controller: the firmware lists controllers it hears on
// the network (chillDiscovered); pairing stores that controller's id and the
// pairing code it shows in a free slot. Authentication and the link itself stay in
// firmware; the UI only writes the slot's entities and shows the link state.

const PEER_ID_PATTERN = /^[0-9a-f]{12}$/;
const IPV4_PATTERN = /^(25[0-5]|2[0-4]\d|1?\d?\d)(\.(25[0-5]|2[0-4]\d|1?\d?\d)){3}$/;
const LABEL_MAX = 24;
const PAIRING_CODE_KEYS = new Set(CHILL_SLOT_CONFIGS.map((panel) => panel.keys.pairingCode));

// Mirrors oq_chill_link::normalize_code: letters/digits, upper case, O->0, I/L->1.
export function normalizeChillPairingCode(code) {
  const normalized = String(code ?? "")
    .toUpperCase()
    .replace(/[^0-9A-Z]/g, "")
    .replace(/O/g, "0")
    .replace(/[IL]/g, "1");
  return normalized.length >= CHILL_PAIRING_CODE_MIN && normalized.length <= CHILL_PAIRING_CODE_MAX ? normalized : "";
}

function normalizePeerId(value) {
  return String(value ?? "").toLowerCase().replace(/[:-]/g, "").trim();
}

// Slots shown as units in settings: paired ones, plus enabled-but-unpaired leftovers.
export function getChillListedSlots() {
  return CHILL_SLOT_CONFIGS.filter((panel) => isChillSlotPaired(panel) || isEntityActive(panel.keys.enabled));
}

export function getFreeChillSlot() {
  return CHILL_SLOT_CONFIGS.find((panel) => hasEntity(panel.keys.peerId) && hasEntity(panel.keys.pairingCode) && !isChillSlotPaired(panel)) || null;
}

// Static t() keys so the compact i18n build can resolve every label.
const LINK_STATE_LABELS = {
  connected: () => t("chillView.linkConnected"),
  connecting: () => t("chillView.linkConnecting"),
  waiting: () => t("chillView.linkWaiting"),
  auth_failed: () => t("chillView.linkAuthFailed"),
  unpaired: () => t("chillView.linkUnpaired"),
  disabled: () => t("chillView.linkDisabled"),
};

export function getChillLinkStateLabel(linkState) {
  return LINK_STATE_LABELS[linkState]?.() || "";
}

const LINK_STATE_BADGE_CLASSES = {
  connected: "oq-chill-link-badge oq-chill-link-badge--ok",
  connecting: "oq-chill-link-badge oq-chill-link-badge--pending",
  waiting: "oq-chill-link-badge oq-chill-link-badge--pending",
  auth_failed: "oq-chill-link-badge oq-chill-link-badge--error",
  unpaired: "oq-chill-link-badge",
  disabled: "oq-chill-link-badge",
};

export function renderChillLinkBadge(linkState) {
  if (!linkState) return "";
  const classes = LINK_STATE_BADGE_CLASSES[linkState] || "oq-chill-link-badge";
  return `<span class="${classes}" data-oq-chill-link-state="${escapeHtml(linkState)}">${escapeHtml(getChillLinkStateLabel(linkState))}</span>`;
}

// Condensate water tank as reported through the link ("unknown" when not connected).
export function getChillWaterTank(panel) {
  const value = String(getEntityValue(panel.keys.waterTank) ?? "");
  return CHILL_WATER_TANK_STATES.includes(value) ? value : "unknown";
}

const WATER_TANK_LABELS = {
  ok: () => t("chillView.tankOk"),
  half: () => t("chillView.tankHalf"),
  full: () => t("chillView.tankFull"),
  missing: () => t("chillView.tankMissing"),
  unknown: () => t("chillView.tankUnknown"),
};

export function getChillWaterTankLabel(tank) {
  return (WATER_TANK_LABELS[tank] || WATER_TANK_LABELS.unknown)();
}

// The unit's manual mode ("auto", "uit", "koelen", "verwarmen"), or "" when unknown.
export function getChillManualMode(panel) {
  const value = String(getEntityValue(panel.keys.manualMode) ?? "");
  return CHILL_MANUAL_MODE_OPTIONS.includes(value) ? value : "";
}

// The mode "aan" returns to, as the firmware remembers it ("auto", "koelen", "verwarmen"), or ""
// when unknown (older firmware).
export function getChillLastMode(panel) {
  const value = String(getEntityValue(panel.keys.lastMode) ?? "");
  return CHILL_MANUAL_MODE_OPTIONS.includes(value) && value !== CHILL_MODE_OFF ? value : "";
}

// The direction a unit was commanded in, from the firmware-published command text
// (language-agnostic substring match; never from register internals): "heating", "cooling" or "".
export function getChillCommandMode(panel) {
  const command = getEntityStateText(panel.keys.command, "").toLowerCase();
  if (/koel|cool/.test(command)) return "cooling";
  if (/verwarm|heat/.test(command)) return "heating";
  return "";
}

// Controllers the firmware hears; malformed entries are dropped, never guessed at.
export function getChillDiscovered() {
  let parsed = [];
  try {
    parsed = JSON.parse(String(getEntityValue(CHILL_DISCOVERED_KEY) ?? "") || "[]");
  } catch {
    return [];
  }
  if (!Array.isArray(parsed)) return [];
  return parsed
    .filter((entry) => entry && PEER_ID_PATTERN.test(String(entry.id)))
    .map((entry) => ({
      id: String(entry.id),
      name: String(entry.name ?? ""),
      fw: String(entry.fw ?? ""),
      updateAvailable: entry.up === 1,
      slot: Number.isInteger(entry.slot) ? entry.slot : 0,
      ip: IPV4_PATTERN.test(String(entry.ip)) && entry.ip !== "0.0.0.0" ? String(entry.ip) : "",
    }));
}

// The controller's own web page (where its pairing code is shown), if OpenQuatt hears it.
export function getChillControllerAddress(peerId) {
  return getChillDiscovered().find((entry) => entry.id === peerId)?.ip || "";
}

// Firmware version and address of the controller paired in this slot, if OpenQuatt hears it.
export function getChillControllerInfo(panel) {
  const id = normalizePeerId(getEntityValue(panel.keys.peerId));
  const entry = id ? getChillDiscovered().find((candidate) => candidate.id === id) : null;
  return { fw: entry?.fw || "", ip: entry?.ip || "", updateAvailable: entry?.updateAvailable === true };
}

// The unit's fan preset ("laag", "normaal", "hoog"), or "" when unknown.
export function getChillFanMode(panel) {
  const value = String(getEntityValue(panel.keys.fanMode) ?? "");
  return CHILL_FAN_OPTIONS.includes(value) ? value : "";
}

const TELEMETRY_NUMBERS = {
  waterIn: "wi",
  room: "rt",
  airCoil: "ac",
  discharge: "td",
  suction: "ts",
  suctionBar: "ps",
  fanRpm: "fr",
  fanTargetRpm: "ft",
  pumpRpm: "pr",
  humidity: "rh",
  eev: "ev",
};
const TELEMETRY_FLAGS = { compressor: "co", fourWay: "4w", solenoid: "sv" };
// Speeds and humidity are never negative; a negative value is malformed, not a reading.
const TELEMETRY_COUNTS = new Set(["fanRpm", "fanTargetRpm", "pumpRpm", "humidity", "eev"]);
const TELEMETRY_FAN_MODES = ["low", "normal", "high"];
// Flow test states in the order the firmware numbers them (oq_chill_link::FlowTest).
export const CHILL_FLOW_TEST_STATES = ["idle", "running", "passed", "no_flow", "no_pump", "aborted"];
// Purge states as the firmware numbers them (oq_chill_link::PurgeState).
export const CHILL_PURGE_STATES = ["none", "stopping", "valve_closed", "valve_open"];
// Why the controller holds the unit off or the unit waits (Attention in oq_chill_link_logic.h).
export const CHILL_ATTENTION_STATES = ["none", "unit_silent", "unit_fault", "unit_locked", "frost_wait", "frost_pause", "unit_protection"];

// Display telemetry the controller reports (temperatures, speeds, humidity, valve states).
// Unknown or malformed values read as null; nothing is guessed.
export function getChillTelemetry(panel) {
  let raw = {};
  try {
    raw = JSON.parse(String(getEntityValue(panel.keys.telemetry) ?? "") || "{}");
  } catch {
    raw = {};
  }
  if (!raw || typeof raw !== "object" || Array.isArray(raw)) raw = {};
  const telemetry = {};
  for (const [field, key] of Object.entries(TELEMETRY_NUMBERS)) {
    const value = raw[key];
    const counted = TELEMETRY_COUNTS.has(field);
    const valid = typeof value === "number" && Number.isFinite(value) && (!counted || value >= 0) &&
      ((field !== "humidity" && field !== "eev") || value <= 100);
    telemetry[field] = valid ? value : null;
  }
  for (const [field, key] of Object.entries(TELEMETRY_FLAGS)) {
    telemetry[field] = raw[key] === 1 ? true : raw[key] === 0 ? false : null;
  }
  telemetry.fanMode = TELEMETRY_FAN_MODES.includes(raw.fm) ? raw.fm : "";
  // Flow test: "" when the controller does not report it (older firmware).
  telemetry.flowTest = Number.isInteger(raw.xt) ? CHILL_FLOW_TEST_STATES[raw.xt] || "" : "";
  telemetry.flowTestSeconds = telemetry.flowTest && Number.isInteger(raw.xs) && raw.xs >= 0 ? raw.xs : null;
  telemetry.purge = Number.isInteger(raw.pg) ? CHILL_PURGE_STATES[raw.pg] || "" : "";
  // Attention: "" when the controller does not report it (older firmware).
  // A value this version does not know comes from newer firmware: "other".
  telemetry.attention = Number.isInteger(raw.at) && raw.at >= 0 ? CHILL_ATTENTION_STATES[raw.at] || "other" : "";
  telemetry.attentionMinutes = telemetry.attention && Number.isInteger(raw.am) && raw.am >= 0 ? raw.am : null;
  telemetry.releaseMinutes = telemetry.attention && Number.isInteger(raw.aw) && raw.aw >= 0 ? raw.aw : null;
  // Features (bit 0: the controller takes a startup sound); 0 from older firmware.
  telemetry.features = Number.isInteger(raw.fe) && raw.fe > 0 ? raw.fe : 0;
  telemetry.known = Object.keys(raw).length > 0;
  return telemetry;
}

// Only a controller that reports the feature (OpenChill with a buzzer) takes a startup sound.
export function chillSupportsStartupSound(panel) {
  return (getChillTelemetry(panel).features & CHILL_FEATURE_STARTUP_SOUND) !== 0;
}

export function getUnpairedChillControllers() {
  const paired = new Set(CHILL_SLOT_CONFIGS.map((panel) => getChillPeerId(panel)).filter(Boolean));
  return getChillDiscovered().filter((entry) => entry.slot === 0 && !paired.has(entry.id));
}

export function startChillPairing(peerId, name) {
  const id = normalizePeerId(peerId);
  if (!PEER_ID_PATTERN.test(id)) return;
  const label = String(name ?? "").slice(0, LABEL_MAX);
  state.chillPairing = { peerId: id, name: label, label, code: "", error: "" };
}

export function cancelChillPairing() {
  state.chillPairing = null;
}

export function updateChillPairingDraft(field, value) {
  if (!state.chillPairing || (field !== "label" && field !== "code")) return;
  state.chillPairing[field] = String(value ?? "");
  state.chillPairing.error = "";
}

async function postText(key, value) {
  const entity = ENTITY_DEFS[key];
  const response = await fetch(`${buildEntityPath(entity.domain, entity.name, "set")}?value=${encodeURIComponent(value)}`, { method: "POST" });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  // A password entity never echoes its value back; keep the local copy empty too.
  const shown = PAIRING_CODE_KEYS.has(key) ? "" : value;
  state.entities[key] = { ...(state.entities[key] || {}), value: shown, state: shown };
}

export async function confirmChillPairing() {
  const draft = state.chillPairing;
  if (!draft) return;
  const panel = getFreeChillSlot();
  if (!panel) {
    draft.error = t("settingsChill.pairNoSlot");
    render();
    return;
  }
  const code = normalizeChillPairingCode(draft.code);
  if (!code) {
    draft.error = t("settingsChill.pairCodeInvalid", { min: CHILL_PAIRING_CODE_MIN, max: CHILL_PAIRING_CODE_MAX });
    render();
    return;
  }
  const label = draft.label.trim().slice(0, LABEL_MAX) || draft.name || t("chillView.unitTitle", { n: panel.slot });
  const action = `chill-pair-${panel.slot}`;
  const revision = startEntityWriteAction(action);
  state.controlNotice = "";
  state.controlError = "";
  draft.error = "";
  render();
  try {
    // The code goes first so the slot is never paired to an id without its key.
    await postText(panel.keys.pairingCode, code);
    if (hasEntity(panel.keys.label)) await postText(panel.keys.label, label);
    // Not commissioned before the id lands, so the unit is never commanded before the wizard.
    if (hasEntity(panel.keys.commissioned)) await postSwitchState(panel.keys.commissioned, false);
    await postText(panel.keys.peerId, draft.peerId);
    if (hasEntity(panel.keys.enabled)) await postSwitchState(panel.keys.enabled, true);
    state.chillPairing = null;
    state.chillCommissioning = { ...(state.chillCommissioning || {}), [panel.slot]: { path: "", checks: [] } };
    state.controlNotice = t("settingsChill.pairDone", { name: label });
    // The commissioning wizard waits on the unit's card in the Chill tab.
    if (hasEntity(panel.keys.commissioned)) setAppView("chill", { syncMode: "push" });
  } catch (error) {
    if (state.chillPairing === draft) draft.error = t("settingsChill.pairFailed", { error: error.message });
  } finally {
    if (ownsBusyAction(revision, action)) state.busyAction = "";
    render();
  }
  await refreshEntities(getSettingsRefreshKeys(), "state");
  render();
}

export function requestChillUnpair(slot) {
  state.chillUnpairConfirm = Number(slot) || 0;
}

export function cancelChillUnpair() {
  state.chillUnpairConfirm = 0;
}

async function clearChillInstallationId(panel, peer, revision) {
  const { keys } = panel;
  if (!hasEntity(keys.clearInstallationId) || !hasEntity(keys.installationIdCleared)) {
    throw new Error(t("settingsChill.clearIdUnavailable"));
  }
  const response = await fetchWithTimeout(buildEntityPath("button", ENTITY_DEFS[keys.clearInstallationId].name, "press"),
    { method: "POST" }, ENTITY_REQUEST_TIMEOUT_MS);
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  const [chunk] = buildBulkEntityChunks([keys.peerId, keys.linkState, keys.installationIdCleared], "all");
  const deadline = performance.now() + CHILL_CLEAR_CONFIRM_TIMEOUT_MS;
  let observedPending = false;
  for (const delay of CHILL_CLEAR_CONFIRM_DELAYS) {
    const remainingBeforeDelay = deadline - performance.now();
    if (remainingBeforeDelay <= 0) break;
    if (delay) await new Promise(resolve => setTimeout(resolve, Math.min(delay, remainingBeforeDelay)));
    if (!isEntityWriteActionCurrent(revision) || getChillPeerId(panel) !== peer || getChillLinkState(panel) !== "connected") break;
    const remaining = deadline - performance.now();
    if (remaining <= 0) break;
    try {
      const payload = await fetchBulkEntityChunk(chunk, Math.min(ENTITY_REQUEST_TIMEOUT_MS, remaining));
      if (!isEntityWriteActionCurrent(revision) || getChillPeerId(panel) !== peer || getChillLinkState(panel) !== "connected") break;
      if (performance.now() >= deadline) break;
      if (!Array.isArray(payload?.missing) || chunk.keys.some(key => payload.missing.includes(key))) continue;
      const entities = payload.entities || {};
      const readPeer = normalizePeerId(entities[keys.peerId]?.value ?? entities[keys.peerId]?.state);
      const link = String(entities[keys.linkState]?.value ?? entities[keys.linkState]?.state ?? "");
      if (readPeer !== peer || link !== "connected") continue;
      const cleared = parseBinaryEntityState(entities[keys.installationIdCleared]);
      if (cleared === false) observedPending = true;
      if (observedPending && cleared === true) return;
    } catch (_error) {
      // Retry reads only; the clear request must not be sent twice.
    }
  }
  throw new Error(t("settingsChill.clearIdFailed"));
}

export async function confirmChillUnpair(slot) {
  const panel = CHILL_SLOT_CONFIGS.find((candidate) => candidate.slot === Number(slot));
  if (!panel || state.chillUnpairConfirm !== panel.slot || state.busyAction) return;
  const label = getChillUnitLabel(panel);
  const peer = getChillPeerId(panel);
  const online = getChillLinkState(panel) === "connected";
  const action = `chill-unpair-${panel.slot}`;
  const revision = startEntityWriteAction(action);
  state.chillUnpairConfirm = 0;
  state.controlNotice = "";
  state.controlError = "";
  render();
  let unpairError = "";
  try {
    if (peer && online) await clearChillInstallationId(panel, peer, revision);
    if (!isEntityWriteActionCurrent(revision) || getChillPeerId(panel) !== peer) throw new Error(t("settingsChill.clearIdFailed"));
    // Disable first so the coordination stops commanding the unit before it is forgotten.
    if (hasEntity(panel.keys.enabled)) await postSwitchState(panel.keys.enabled, false);
    if (hasEntity(panel.keys.peerId)) await postText(panel.keys.peerId, "");
    if (hasEntity(panel.keys.pairingCode)) await postText(panel.keys.pairingCode, "");
    state.controlNotice = peer && !online
      ? t("settingsChill.unpairOfflineDone", { name: label })
      : t("settingsChill.unpairDone", { name: label });
  } catch (error) {
    unpairError = t("settingsChill.unpairFailed", { name: label, error: error.message });
    state.controlError = unpairError;
  } finally {
    if (ownsBusyAction(revision, action)) state.busyAction = "";
    render();
  }
  await refreshEntities(getSettingsGroupHydrationKeys("chill"), "state");
  if (unpairError && isEntityWriteActionCurrent(revision)) state.controlError = unpairError;
  render();
}
