import { getBinaryEntityState, hasEntity } from "../core/app-shared.js";
import { escapeHtml } from "../core/html.js";
import { t } from "../i18n/index.js";
import { getChillCommandMode, getChillControllerInfo, getChillLinkState, getChillTelemetry } from "./chill-pairing.js";

// What is wrong with a Chill and what the owner can do about it, from the link state, the fault
// flag and the attention the controller reports (oq_chill_link::Attention). Display only.

// A wait that usually clears by itself gets the power-cycle advice once it lasts this long.
export const CHILL_TROUBLE_ESCALATE_MIN = 15;

const pad = (value) => String(value).padStart(2, "0");

function clockAt(ms) {
  const date = new Date(ms);
  return `${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

// Static t() keys so the compact i18n build can resolve every text.
const TROUBLES = {
  waiting: () => ({
    tone: "error",
    title: t("chillTrouble.waitingTitle"),
    body: t("chillTrouble.waitingBody"),
    steps: [t("chillTrouble.stepPowerOn"), t("chillTrouble.stepWifi")],
  }),
  auth_failed: () => ({
    tone: "error",
    title: t("chillTrouble.authTitle"),
    body: t("chillTrouble.authBody"),
    steps: [t("chillTrouble.stepPairAgain")],
  }),
  unit_silent: () => ({
    tone: "error",
    title: t("chillTrouble.silentTitle"),
    body: t("chillTrouble.silentBody"),
    steps: [t("chillTrouble.stepCable"), t("chillTrouble.stepPowerCycle")],
  }),
  unit_fault: () => ({
    tone: "error",
    title: t("chillTrouble.faultTitle"),
    body: t("chillTrouble.faultBody"),
    steps: [t("chillTrouble.stepLastStop"), t("chillTrouble.stepPowerCycle"), t("chillTrouble.stepFaultReturns")],
  }),
  // Locked after repeated frost protections: the cause first, then the restart that unlocks it.
  unit_locked: () => ({
    tone: "error",
    title: t("chillTrouble.lockedTitle"),
    body: t("chillTrouble.lockedBody"),
    steps: [t("chillTrouble.stepPumpSpeed"), t("chillTrouble.stepInlet"), t("chillTrouble.stepPowerCycleAfter")],
  }),
  // Waiting long means the water side stays cold: a restart would start it straight into that.
  frost_wait: (escalated) => ({
    tone: "error",
    title: t("chillTrouble.frostWaitTitle"),
    body: t("chillTrouble.frostWaitBody"),
    note: escalated ? t("chillTrouble.frostLongNote", { min: CHILL_TROUBLE_ESCALATE_MIN }) : t("chillTrouble.noActionNeeded"),
    steps: escalated ? [t("chillTrouble.stepPumpSpeed"), t("chillTrouble.stepInlet"), t("chillTrouble.stepFlowTest")] : [],
  }),
  frost_pause: (escalated, until) => ({
    tone: "error",
    title: t("chillTrouble.frostPauseTitle"),
    body: until ? t("chillTrouble.frostPauseUntil", { time: until }) : t("chillTrouble.frostPauseBody"),
    steps: [t("chillTrouble.stepPumpSpeed"), t("chillTrouble.stepInlet")],
  }),
  // Operating status 7: often too little flow, sometimes a wait that is still running.
  unit_protection: (escalated) => ({
    tone: "warn",
    title: t("chillTrouble.protectionTitle"),
    body: t("chillTrouble.protectionBody"),
    note: escalated ? t("chillTrouble.longNote", { min: CHILL_TROUBLE_ESCALATE_MIN }) : t("chillTrouble.noActionNeeded"),
    steps: escalated
      ? [t("chillTrouble.stepFlowTest"), t("chillTrouble.stepPumpSpeed"), t("chillTrouble.stepPowerCycleLast")]
      : [],
  }),
  // A fault without a reason: older firmware, or the reason has not arrived yet.
  legacy: () => ({
    tone: "error",
    title: t("chillTrouble.legacyTitle"),
    body: t("chillTrouble.legacyBody"),
    steps: [t("chillTrouble.stepProtection"), t("chillTrouble.stepPowerCycle")],
  }),
  unknown: () => ({
    tone: "error",
    title: t("chillTrouble.legacyTitle"),
    body: t("chillTrouble.unknownBody"),
    steps: [t("chillTrouble.stepProtection"), t("chillTrouble.stepPowerCycle")],
  }),
  // A reason from newer controller firmware: this OpenQuatt is the side to update.
  other: () => ({
    tone: "error",
    title: t("chillTrouble.legacyTitle"),
    body: t("chillTrouble.otherBody"),
    steps: [t("chillTrouble.stepProtection")],
  }),
};

// The trouble of one slot, or null. A broken link comes first (nothing else is current then),
// then a fault, then a unit that was asked to run but holds a protection.
export function getChillTrouble(panel, now = Date.now()) {
  const linkState = getChillLinkState(panel);
  if (linkState === "waiting" || linkState === "auth_failed") return { kind: linkState, ...TROUBLES[linkState]() };
  if (linkState !== "connected") return null;
  const telemetry = getChillTelemetry(panel);
  const faulted = hasEntity(panel.keys.fault) && getBinaryEntityState(panel.keys.fault) === true;
  const minutes = telemetry.attentionMinutes;
  const since = minutes === null ? "" : clockAt(now - minutes * 60000);
  const escalated = minutes !== null && minutes >= CHILL_TROUBLE_ESCALATE_MIN;
  const until = telemetry.releaseMinutes === null ? "" : clockAt(now + telemetry.releaseMinutes * 60000);
  let kind = "";
  if (faulted) {
    if (!telemetry.attention) kind = "legacy";
    else kind = telemetry.attention === "none" || telemetry.attention === "unit_protection" ? "unknown" : telemetry.attention;
  } else if (telemetry.attention === "unit_protection" && (getChillCommandMode(panel) || "off") !== "off") {
    kind = "unit_protection";
  }
  if (!kind) return null;
  const reasoned = kind !== "legacy" && kind !== "unknown" && kind !== "other";
  return { kind, since: reasoned ? since : "", ...TROUBLES[kind](escalated, until) };
}

const TONE_CLASSES = { error: "oq-chill-trouble", warn: "oq-chill-trouble oq-chill-trouble--warn" };

export function renderChillTrouble(panel, now = Date.now()) {
  const trouble = getChillTrouble(panel, now);
  if (!trouble) return "";
  const { ip } = getChillControllerInfo(panel);
  const since = trouble.since ? `<span class="oq-chill-trouble-since">${escapeHtml(t("chillTrouble.since", { time: trouble.since }))}</span>` : "";
  const steps = trouble.steps.length
    ? `<ol class="oq-chill-trouble-steps">${trouble.steps.map((step) => `<li>${escapeHtml(step)}</li>`).join("")}</ol>`
    : "";
  const note = trouble.note ? `<p class="oq-chill-trouble-note">${escapeHtml(trouble.note)}</p>` : "";
  const link = ip
    ? `<p class="oq-chill-trouble-link"><a href="http://${escapeHtml(ip)}/" target="_blank" rel="noopener noreferrer">${escapeHtml(t("chillTrouble.openController"))}</a></p>`
    : "";
  return `
    <div class="${TONE_CLASSES[trouble.tone]}" role="status" data-oq-chill-trouble="${escapeHtml(trouble.kind)}">
      <p class="oq-chill-trouble-head"><strong>${escapeHtml(trouble.title)}</strong>${since}</p>
      <p class="oq-chill-trouble-body">${escapeHtml(trouble.body)}</p>
      ${note}${steps}${link}
    </div>
  `;
}
