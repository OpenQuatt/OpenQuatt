import { formatNumericState } from "../core/formatting.js";
import { getBinaryEntityState, hasEntity, isEntityActive } from "../core/app-shared.js";
import { CHILL_PURGE_OFF, CHILL_PURGE_VALVE_CLOSED, CHILL_PURGE_VALVE_OPEN, CHILL_SLOT_CONFIGS, ENTITY_DEFS } from "../core/config.js";
import { buildEntityPath } from "../core/domain-helpers.js";
import { getEntityValue, parseLooseNumber } from "../core/entity-store.js";
import { getSettingsRefreshKeys, ownsBusyAction, refreshEntities, startEntityWriteAction } from "../core/entity-sync.js";
import { postSwitchState } from "../core/entity-write-actions.js";
import { escapeHtml } from "../core/html.js";
import { render } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { t } from "../i18n/index.js";
import {
  getChillLinkState,
  getChillLinkStateLabel,
  getChillPeerId,
  getChillTelemetry,
  getChillUnitLabel,
  getChillWaterTank,
  getChillWaterTankLabel,
} from "./chill-pairing.js";

// Commissioning wizard: a freshly paired Chill stays off (firmware switch "in bedrijf gesteld")
// until the user confirms it is ready for use. An already connected unit gets a short
// checklist. A new or reconnected unit gets a checklist, then bleeding the way the original
// controller does it: OpenQuatt's own air purge (service mode, heat pumps off) pushes the water
// round while the Chill sits with its compressor and pump off, first with its water-side valve
// closed, then open; then the pressure is checked again. Both routes end with the flow test:
// the controller circulates the Chill's water side with its own pump and reports whether water
// flowed; only a passed test commissions the unit.

const CHECKS = {
  connected: ["chillCommissioning.checkValves", "chillCommissioning.checkHookup", "chillCommissioning.checkPressure", "chillCommissioning.checkTank"],
  new: ["chillCommissioning.stepPipes", "chillCommissioning.checkHookup", "chillCommissioning.stepFill", "chillCommissioning.checkTank"],
};
const AFTER_PURGE_CHECKS = ["chillCommissioning.stepRecheck"];
const PURGE_RUN_S = 300;  // OpenQuatt's air purge
const PURGE_VALVE_CLOSED_S = 120;  // the first part, with the Chill's valve closed
const PURGE_PREPARE_MAX_MS = 5 * 60 * 1000;  // the Chill's compressor has to stop first
const PURGE_START_MAX_MS = 8 * 60 * 1000;  // the heat pumps have to stop before OpenQuatt accepts
const PURGE_TICK_MS = 2000;
const PURGE_RETRY_MS = 6000;
const PURGE_SERVICE_KEYS = ["commissioningStatus", "airPurgeActive", "airPurgeStatus", "airPurgeRemaining", "flowSelected"];
const PURGE_RUNNING_PHASES = ["preparing", "stopping", "closed", "open"];
// Service refusals that waiting will not fix.
const PURGE_FATAL_REFUSALS = ["OVERRIDE", "BOILER", "HARD TRIP"];
const purgeTimers = {};
const FLOW_TEST_RUN_S = 60;  // the controller circulates this long
const FLOW_FAILURES = {
  no_flow: "chillCommissioning.flowNoFlow",
  no_pump: "chillCommissioning.flowNoPump",
  aborted: "chillCommissioning.flowAborted",
};

function slotPanel(slot) {
  return CHILL_SLOT_CONFIGS.find((candidate) => candidate.slot === Number(slot)) || null;
}

function emptyWizard() {
  return {
    path: "",
    checks: [],
    afterChecks: [],
    purge: { phase: "", since: 0, runAt: 0, lastPress: 0, error: "" },
    purgeDone: false,
    flowStarted: false,
    flowRunningSeen: false,
  };
}

function wizardFor(slot) {
  return { ...emptyWizard(), ...(state.chillCommissioning?.[slot] || {}) };
}

function setWizard(slot, next) {
  state.chillCommissioning = { ...(state.chillCommissioning || {}), [slot]: next };
}

// Paired, and the firmware explicitly reports the unit as not commissioned (an unknown
// state never opens the wizard).
export function chillNeedsCommissioning(panel) {
  return Boolean(getChillPeerId(panel)) && hasEntity(panel.keys.commissioned) && getBinaryEntityState(panel.keys.commissioned) === false;
}

export function chooseChillCommissioningPath(slot, path) {
  if (!slotPanel(slot) || !Object.hasOwn(CHECKS, path)) return;
  setWizard(slot, { ...emptyWizard(), path });
}

export function resetChillCommissioningPath(slot) {
  if (!slotPanel(slot) || purgeRunning(wizardFor(slot))) return;
  setWizard(slot, emptyWizard());
}

// group "after": the check after bleeding; otherwise the route's checklist.
export function toggleChillCommissioningCheck(slot, index, group = "") {
  const wizard = wizardFor(slot);
  const after = group === "after";
  if (after && !wizard.purgeDone) return;
  const field = after ? "afterChecks" : "checks";
  const count = after ? AFTER_PURGE_CHECKS.length : CHECKS[wizard.path]?.length || 0;
  const item = Number(index);
  if (!Number.isInteger(item) || item < 0 || item >= count || purgeRunning(wizard)) return;
  const list = wizard[field];
  setWizard(slot, { ...wizard, [field]: list.includes(item) ? list.filter((value) => value !== item) : [...list, item] });
}

function checksComplete(wizard) {
  const count = CHECKS[wizard.path]?.length || 0;
  return count > 0 && wizard.checks.length === count;
}

// Ready for the flow test: the checklist, and for a new unit also bleeding and the check after it.
function readyForFlowTest(wizard) {
  if (!checksComplete(wizard)) return false;
  return wizard.path !== "new" || (wizard.purgeDone && wizard.afterChecks.length === AFTER_PURGE_CHECKS.length);
}

function purgeRunning(wizard) {
  return PURGE_RUNNING_PHASES.includes(wizard.purge?.phase);
}

function flowRequested(panel) {
  return hasEntity(panel.keys.flowTest) && isEntityActive(panel.keys.flowTest);
}

// The flow test as this wizard sees it: "" (not started), "starting", "running",
// "passed", "no_flow", "no_pump", "aborted" or "unsupported". Only a run started from this
// wizard and seen running counts, so an older result never commissions the unit.
function flowStatus(panel, wizard) {
  const telemetry = getChillTelemetry(panel);
  if (telemetry.known && !telemetry.flowTest) return "unsupported";
  if (!wizard.flowStarted) return "";
  if (telemetry.flowTest === "running") return "running";
  if (flowRequested(panel)) return "starting";
  if (!wizard.flowRunningSeen) return "aborted";
  return ["passed", "no_flow", "no_pump", "aborted"].includes(telemetry.flowTest) ? telemetry.flowTest : "aborted";
}

// Remembers that this wizard's run was seen running (called on every render).
function noteFlowProgress(panel, wizard) {
  if (!wizard.flowStarted || wizard.flowRunningSeen || getChillTelemetry(panel).flowTest !== "running") return wizard;
  const next = { ...wizard, flowRunningSeen: true };
  setWizard(panel.slot, next);
  return next;
}

function readyToFinish(panel, wizard) {
  return readyForFlowTest(wizard) && flowStatus(panel, wizard) === "passed";
}

async function runSwitchWrite(panel, key, value, { notice = "", failure, after = null }) {
  const action = `chill-commission-${panel.slot}`;
  const revision = startEntityWriteAction(action);
  state.controlNotice = "";
  state.controlError = "";
  render();
  try {
    await postSwitchState(key, value);
    if (after) after();
    state.controlNotice = notice;
  } catch (error) {
    state.controlError = t(failure, { name: getChillUnitLabel(panel), error: error.message });
  } finally {
    if (ownsBusyAction(revision, action)) state.busyAction = "";
    render();
  }
  await refreshEntities(getSettingsRefreshKeys(), "state");
  render();
}

export async function startChillFlowTest(slot) {
  const panel = slotPanel(slot);
  const wizard = panel ? wizardFor(panel.slot) : null;
  if (!panel || !hasEntity(panel.keys.flowTest) || !readyForFlowTest(wizard) || getChillLinkState(panel) !== "connected") return;
  if (flowStatus(panel, wizard) === "unsupported" || flowRequested(panel)) return;
  await runSwitchWrite(panel, panel.keys.flowTest, true, {
    failure: "chillCommissioning.flowFailed",
    after: () => setWizard(panel.slot, { ...wizardFor(panel.slot), flowStarted: true, flowRunningSeen: false }),
  });
}

export async function stopChillFlowTest(slot) {
  const panel = slotPanel(slot);
  if (!panel || !hasEntity(panel.keys.flowTest)) return;
  await runSwitchWrite(panel, panel.keys.flowTest, false, { failure: "chillCommissioning.flowFailed" });
}

// --- Bleeding ---------------------------------------------------------------------------

async function pressServiceButton(key) {
  const entity = ENTITY_DEFS[key];
  const response = await fetch(buildEntityPath(entity.domain, entity.name, "press"), { method: "POST" });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
}

async function setPurgeOption(panel, option) {
  const entity = ENTITY_DEFS[panel.keys.purge];
  const response = await fetch(`${buildEntityPath(entity.domain, entity.name, "set")}?option=${encodeURIComponent(option)}`, { method: "POST" });
  if (!response.ok) throw new Error(`HTTP ${response.status}`);
  state.entities[panel.keys.purge] = { ...(state.entities[panel.keys.purge] || {}), value: option, state: option };
}

function setPurge(slot, patch) {
  const wizard = wizardFor(slot);
  setWizard(slot, { ...wizard, purge: { ...wizard.purge, ...patch } });
}

function stopPurgeTimer(slot) {
  if (purgeTimers[slot]) clearInterval(purgeTimers[slot]);
  delete purgeTimers[slot];
}

// The Chill back to normal; on a failure or stop also OpenQuatt out of its purge and service mode.
async function releasePurge(panel, endService) {
  try {
    await setPurgeOption(panel, CHILL_PURGE_OFF);
  } catch {
    // The firmware ends the request by itself after a while.
  }
  if (!endService) return;
  for (const key of ["airPurgeAbort", "commissioningCm100Stop"]) {
    try {
      await pressServiceButton(key);
    } catch {
      // Best effort: the air purge stops by itself after its 5 minutes.
    }
  }
}

async function endPurge(panel, phase, error = "") {
  stopPurgeTimer(panel.slot);
  setPurge(panel.slot, { phase, error });
  render();
  await releasePurge(panel, phase !== "done");
  render();
}

function chillPurgeSupported(panel) {
  const telemetry = getChillTelemetry(panel);
  return !telemetry.known || Boolean(telemetry.purge);
}

export async function startChillPurge(slot, now = Date.now()) {
  const panel = slotPanel(slot);
  const wizard = panel ? wizardFor(panel.slot) : null;
  if (!panel || !hasEntity(panel.keys.purge) || wizard.path !== "new" || !checksComplete(wizard) || purgeRunning(wizard)) return;
  if (getChillLinkState(panel) !== "connected" || !chillPurgeSupported(panel)) return;
  setWizard(panel.slot, {
    ...wizard,
    afterChecks: [],
    purgeDone: false,
    flowStarted: false,
    flowRunningSeen: false,
    purge: { phase: "preparing", since: now, runAt: 0, lastPress: 0, error: "" },
  });
  render();
  try {
    await setPurgeOption(panel, CHILL_PURGE_VALVE_CLOSED);
  } catch {
    await endPurge(panel, "failed", t("chillCommissioning.purgeFailChill"));
    return;
  }
  stopPurgeTimer(panel.slot);
  const timer = setInterval(() => void tickChillPurge(panel.slot), PURGE_TICK_MS);
  timer?.unref?.();
  purgeTimers[panel.slot] = timer;
}

export async function stopChillPurge(slot) {
  const panel = slotPanel(slot);
  if (!panel || !purgeRunning(wizardFor(panel.slot))) return;
  await endPurge(panel, "stopped");
}

// One step of the bleeding sequence (every PURGE_TICK_MS while it runs).
export async function tickChillPurge(slot, now = Date.now()) {
  const panel = slotPanel(slot);
  if (!panel) return;
  const wizard = wizardFor(panel.slot);
  if (!purgeRunning(wizard)) {
    stopPurgeTimer(panel.slot);
    return;
  }
  try {
    await refreshEntities([panel.keys.telemetry, panel.keys.purge, panel.keys.linkState, ...PURGE_SERVICE_KEYS], "state");
  } catch {
    // Keep the last known values; the timeouts below still apply.
  }
  const purge = wizardFor(panel.slot).purge;
  if (!PURGE_RUNNING_PHASES.includes(purge.phase)) return;
  if (getChillLinkState(panel) !== "connected") {
    await endPurge(panel, "failed", t("chillCommissioning.purgeFailLink"));
    return;
  }
  const telemetry = getChillTelemetry(panel);
  const status = String(getEntityValue("commissioningStatus") ?? "").toUpperCase();
  const purgeStatus = String(getEntityValue("airPurgeStatus") ?? "").toUpperCase();
  const serviceRunning = getBinaryEntityState("airPurgeActive") === true || status.includes("AIR PURGE");
  if (purge.phase === "preparing") {
    if (telemetry.purge === "valve_closed") {
      setPurge(panel.slot, { phase: "stopping", since: now, lastPress: 0 });
      try {
        await pressServiceButton("commissioningCm100Start");
      } catch {
        // Retried through the air purge start below; it reports why it refuses.
      }
    } else if (now - purge.since > PURGE_PREPARE_MAX_MS) {
      await endPurge(panel, "failed", t("chillCommissioning.purgeFailChill"));
      return;
    }
  } else if (purge.phase === "stopping") {
    const refusal = [status, purgeStatus].find((text) => text.startsWith("REFUSED") && PURGE_FATAL_REFUSALS.some((word) => text.includes(word)));
    if (serviceRunning) {
      setPurge(panel.slot, { phase: "closed", runAt: now });
    } else if (refusal) {
      await endPurge(panel, "failed", t("chillCommissioning.purgeFailStart", { status: refusal }));
      return;
    } else if (now - purge.since > PURGE_START_MAX_MS) {
      await endPurge(panel, "failed", t("chillCommissioning.purgeFailTimeout"));
      return;
    } else if (now - purge.lastPress >= PURGE_RETRY_MS) {
      setPurge(panel.slot, { lastPress: now });
      try {
        await pressServiceButton("airPurgeStart");
      } catch {
        // Next retry.
      }
    }
  } else if (!serviceRunning) {
    // OpenQuatt's purge ended: done when it ran its course, otherwise it stopped early.
    if ((now - purge.runAt) / 1000 >= PURGE_RUN_S - 30) {
      stopPurgeTimer(panel.slot);
      setWizard(panel.slot, { ...wizardFor(panel.slot), purgeDone: true, purge: { ...purge, phase: "done", error: "" } });
      await releasePurge(panel, false);
    } else {
      await endPurge(panel, "failed", t("chillCommissioning.purgeFailEnded", { status: purgeStatus || status || "—" }));
      return;
    }
  } else if (purge.phase === "closed" && now - purge.runAt >= PURGE_VALVE_CLOSED_S * 1000) {
    try {
      await setPurgeOption(panel, CHILL_PURGE_VALVE_OPEN);
      setPurge(panel.slot, { phase: "open" });
    } catch {
      // Next tick tries again.
    }
  }
  render();
}

export async function finishChillCommissioning(slot) {
  const panel = slotPanel(slot);
  if (!panel || !hasEntity(panel.keys.commissioned) || !readyToFinish(panel, wizardFor(panel.slot))) return;
  await runSwitchWrite(panel, panel.keys.commissioned, true, {
    notice: t("chillCommissioning.done", { name: getChillUnitLabel(panel) }),
    failure: "chillCommissioning.failed",
    after: () => setWizard(panel.slot, emptyWizard()),
  });
}

export async function restartChillCommissioning(slot) {
  const panel = slotPanel(slot);
  if (!panel || !hasEntity(panel.keys.commissioned)) return;
  await runSwitchWrite(panel, panel.keys.commissioned, false, {
    notice: t("chillCommissioning.restarted", { name: getChillUnitLabel(panel) }),
    failure: "chillCommissioning.failed",
    after: () => setWizard(panel.slot, emptyWizard()),
  });
}

function renderFacts(facts) {
  return `
    <dl class="oq-chill-commission-facts">
      ${facts.map(([label, value]) => `<div><dt>${escapeHtml(label)}</dt><dd>${escapeHtml(value)}</dd></div>`).join("")}
    </dl>
  `;
}

function renderLiveFacts(panel) {
  return renderFacts([
    [t("chillCommissioning.factLink"), getChillLinkStateLabel(getChillLinkState(panel))],
    [t("chillCommissioning.factTank"), getChillWaterTankLabel(getChillWaterTank(panel))],
  ]);
}

function degrees(value) {
  return formatNumericState(value, 1, "°C");
}

function renderFlowFacts(panel) {
  const telemetry = getChillTelemetry(panel);
  const flow = getBinaryEntityState(panel.keys.flowOk);
  return renderFacts([
    [t("chillCommissioning.factPump"), formatNumericState(telemetry.pumpRpm, 0, "rpm")],
    [t("chillCommissioning.factFlow"), flow === true ? t("chillCommissioning.flowYes") : flow === false ? t("chillCommissioning.flowNo") : "—"],
    [t("chillCommissioning.factWater"), `${degrees(telemetry.waterIn)} / ${degrees(getChillWaterOut(panel))}`],
  ]);
}

function getChillWaterOut(panel) {
  const entity = state.entities?.[panel.keys.waterOut];
  const value = Number(entity?.value);
  return entity && entity.value !== null && entity.value !== "" && Number.isFinite(value) ? value : NaN;
}

function renderQuestion(panel) {
  const option = (path, title, copy, duration) => `
    <button class="oq-chill-commission-option" type="button" data-oq-action="chill-commission-path" data-chill-slot="${panel.slot}" data-chill-commission-path="${path}">
      <strong>${escapeHtml(title)}</strong>
      <span>${escapeHtml(copy)}</span>
      <em class="oq-chill-commission-duration">${escapeHtml(duration)}</em>
    </button>
  `;
  return `
    <h4>${escapeHtml(t("chillCommissioning.question"))}</h4>
    <p class="oq-chill-control-hint">${escapeHtml(t("chillCommissioning.questionCopy"))}</p>
    <div class="oq-chill-commission-options">
      ${option("connected", t("chillCommissioning.connectedTitle"), t("chillCommissioning.connectedCopy"), t("chillCommissioning.connectedDuration"))}
      ${option("new", t("chillCommissioning.newTitle"), t("chillCommissioning.newCopy"), t("chillCommissioning.newDuration"))}
    </div>
  `;
}

const PROGRESS_CLASSES = {
  running: "oq-chill-commission-progress",
  waiting: "oq-chill-commission-progress is-waiting",
  done: "oq-chill-commission-progress is-done",
};

// Progress of the flow test: indeterminate while it starts or the compressor stops, then the
// 60 seconds of circulation. The fill animates on to the end over the remaining time, so it
// moves smoothly between refreshes and each refresh corrects it to the reported seconds.
function renderProgressBar(kind, seconds, total, ariaKey) {
  if (!kind) return "";
  const shown = kind === "waiting" ? 0 : Math.max(0, Math.min(total, Math.round(seconds)));
  const percent = (shown / total) * 100;
  const value = kind === "waiting" ? "" : ` aria-valuenow="${shown}"`;
  const meta = kind === "running"
    ? `<div class="oq-chill-commission-progress-meta"><span>${escapeHtml(t("chillCommissioning.flowSeconds", { s: shown }))}</span><span>${escapeHtml(t("chillCommissioning.flowSeconds", { s: total }))}</span></div>`
    : "";
  return `
    <div class="${PROGRESS_CLASSES[kind]}" role="progressbar" aria-label="${escapeHtml(t(ariaKey))}" aria-valuemin="0" aria-valuemax="${total}"${value}>
      <span class="oq-chill-commission-progress-fill" style="--oq-chill-progress:${percent.toFixed(1)}%;--oq-chill-progress-left:${total - shown}s"></span>
    </div>
    ${meta}
  `;
}

function renderFlowProgress(status, telemetry) {
  let kind = "";
  let seconds = 0;
  if (status === "passed") {
    kind = "done";
    seconds = FLOW_TEST_RUN_S;
  } else if (status === "starting" || (status === "running" && telemetry.compressor === true)) {
    kind = "waiting";
  } else if (status === "running") {
    kind = "running";
    seconds = Math.max(0, Math.min(FLOW_TEST_RUN_S, telemetry.flowTestSeconds ?? 0));
  }
  return renderProgressBar(kind, seconds, FLOW_TEST_RUN_S, "chillCommissioning.flowProgressAria");
}

const BUTTON_CLASSES = { primary: "oq-helper-button oq-helper-button--primary", ghost: "oq-helper-button oq-helper-button--ghost" };

function renderPurgeStep(panel, wizard, busy) {
  const { phase, error } = wizard.purge;
  const connected = getChillLinkState(panel) === "connected";
  const button = (action, label, tone, disabled = false) =>
    `<button class="${BUTTON_CLASSES[tone]}" type="button" data-oq-action="${action}" data-chill-slot="${panel.slot}" ${busy || disabled ? "disabled" : ""}>${escapeHtml(t(label))}</button>`;
  const running = PURGE_RUNNING_PHASES.includes(phase);
  let message = t("chillCommissioning.purgeExplain");
  let tone = "";
  let actions = button("chill-purge-start", "chillCommissioning.purgeStart", "primary", !connected);
  let progress = "";
  if (!chillPurgeSupported(panel)) {
    message = t("chillCommissioning.purgeUnsupported");
    tone = " is-error";
    actions = "";
  } else if (running) {
    message = t({ preparing: "chillCommissioning.purgePreparing", stopping: "chillCommissioning.purgeStopping", closed: "chillCommissioning.purgeClosed", open: "chillCommissioning.purgeOpen" }[phase]);
    actions = button("chill-purge-stop", "chillCommissioning.purgeStop", "ghost");
    if (phase === "closed" || phase === "open") {
      const remaining = Number(getEntityValue("airPurgeRemaining"));
      const elapsed = Number.isFinite(remaining) && remaining > 0 ? PURGE_RUN_S - remaining : (Date.now() - wizard.purge.runAt) / 1000;
      progress = renderProgressBar("running", elapsed, PURGE_RUN_S, "chillCommissioning.purgeTitle");
    } else {
      progress = renderProgressBar("waiting", 0, PURGE_RUN_S, "chillCommissioning.purgeTitle");
    }
  } else if (phase === "done") {
    message = t("chillCommissioning.purgeDone");
    tone = " is-ok";
    actions = button("chill-purge-start", "chillCommissioning.purgeAgain", "ghost", !connected || flowRequested(panel));
  } else if (phase === "failed" || phase === "stopped") {
    message = phase === "failed" ? t("chillCommissioning.purgeFailed", { reason: error }) : t("chillCommissioning.purgeStopped");
    tone = phase === "failed" ? " is-error" : "";
    actions = button("chill-purge-start", "chillCommissioning.purgeAgain", "primary", !connected);
  } else if (!connected) {
    message = t("chillCommissioning.flowNeedsLink");
  }
  const flow = parseLooseNumber(getEntityValue("flowSelected"));
  const telemetry = getChillTelemetry(panel);
  const facts = running && (phase === "closed" || phase === "open")
    ? renderFacts([
      [t("chillCommissioning.factServiceFlow"), formatNumericState(flow, 0, "L/h")],
      [t("chillCommissioning.factValve"), telemetry.solenoid === true ? t("chillCommissioning.valveOpen") : telemetry.solenoid === false ? t("chillCommissioning.valveClosed") : "—"],
      [t("chillCommissioning.factWater"), `${degrees(telemetry.waterIn)} / ${degrees(getChillWaterOut(panel))}`],
    ])
    : "";
  return `
    <div class="oq-chill-commission-flow${tone}" role="status">
      <strong>${escapeHtml(t("chillCommissioning.purgeTitle"))}</strong>
      <p>${escapeHtml(message)}</p>
      ${progress}
      ${facts}
      ${actions ? `<div class="oq-chill-actions">${actions}</div>` : ""}
    </div>
  `;
}

function renderFlowStep(panel, wizard, busy) {
  const status = flowStatus(panel, wizard);
  const connected = getChillLinkState(panel) === "connected";
  const telemetry = getChillTelemetry(panel);
  const button = (action, label, tone, disabled = false) =>
    `<button class="${BUTTON_CLASSES[tone]}" type="button" data-oq-action="${action}" data-chill-slot="${panel.slot}" ${busy || disabled ? "disabled" : ""}>${escapeHtml(t(label))}</button>`;
  let message = t("chillCommissioning.flowExplain");
  let tone = "";
  let actions = button("chill-flow-start", "chillCommissioning.flowStart", "primary", !connected);
  if (status === "unsupported") {
    message = t("chillCommissioning.flowUnsupported");
    tone = " is-error";
    actions = "";
  } else if (status === "starting" || status === "running") {
    const seconds = telemetry.flowTestSeconds ?? 0;
    message = status === "starting"
      ? t("chillCommissioning.flowStarting")
      : telemetry.compressor === true
        ? t("chillCommissioning.flowWaitCompressor")
        : t("chillCommissioning.flowRunning", { s: Math.min(seconds, FLOW_TEST_RUN_S), total: FLOW_TEST_RUN_S });
    actions = button("chill-flow-stop", "chillCommissioning.flowStop", "ghost");
  } else if (status === "passed") {
    message = t("chillCommissioning.flowPassed");
    tone = " is-ok";
    actions = "";
  } else if (FLOW_FAILURES[status]) {
    message = t(FLOW_FAILURES[status]);
    tone = " is-error";
    actions = button("chill-flow-start", "chillCommissioning.flowRetry", "primary", !connected);
  } else if (!connected) {
    message = t("chillCommissioning.flowNeedsLink");
  }
  return `
    <div class="oq-chill-commission-flow${tone}" role="status">
      <strong>${escapeHtml(t("chillCommissioning.flowTitle"))}</strong>
      <p>${escapeHtml(message)}</p>
      ${renderFlowProgress(status, telemetry)}
      ${status === "starting" || status === "running" || FLOW_FAILURES[status] ? renderFlowFacts(panel) : ""}
      ${actions ? `<div class="oq-chill-actions">${actions}</div>` : ""}
    </div>
  `;
}

function renderCheckItems(panel, keys, checked, group, disabled) {
  return keys.map((key, index) => {
    const on = checked.includes(index);
    return `
      <li>
        <button class="oq-chill-commission-check${on ? " is-checked" : ""}" type="button" role="checkbox" aria-checked="${on}" data-oq-action="chill-commission-check" data-chill-slot="${panel.slot}" data-chill-commission-check="${index}"${group ? ` data-chill-commission-group="${group}"` : ""} ${disabled ? "disabled" : ""}>
          <span class="oq-chill-commission-box" aria-hidden="true"></span>
          <span>${escapeHtml(t(key))}</span>
        </button>
      </li>
    `;
  }).join("");
}

function renderChecklist(panel, wizard, busy) {
  const isNew = wizard.path === "new";
  const purging = purgeRunning(wizard);
  const items = renderCheckItems(panel, CHECKS[wizard.path], wizard.checks, "", purging);
  const testing = flowRequested(panel);
  const afterPurge = isNew && wizard.purgeDone && !purging
    ? `<ol class="oq-chill-commission-list">${renderCheckItems(panel, AFTER_PURGE_CHECKS, wizard.afterChecks, "after", false)}</ol>`
    : "";
  return `
    <h4>${escapeHtml(t(isNew ? "chillCommissioning.newTitle" : "chillCommissioning.connectedTitle"))}</h4>
    <p class="oq-chill-control-hint">${escapeHtml(t(isNew ? "chillCommissioning.newIntro" : "chillCommissioning.connectedIntro"))}</p>
    <ol class="oq-chill-commission-list${isNew ? " is-numbered" : ""}">${items}</ol>
    ${isNew && checksComplete(wizard) ? renderPurgeStep(panel, wizard, busy) : ""}
    ${afterPurge}
    ${readyForFlowTest(wizard) && !purging ? renderFlowStep(panel, wizard, busy) : ""}
    <div class="oq-chill-actions">
      <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="chill-commission-finish" data-chill-slot="${panel.slot}" ${busy || !readyToFinish(panel, wizard) ? "disabled" : ""}>${escapeHtml(t("chillCommissioning.finish"))}</button>
      <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="chill-commission-back" data-chill-slot="${panel.slot}" ${busy || testing || purging ? "disabled" : ""}>${escapeHtml(t("chillCommissioning.back"))}</button>
    </div>
  `;
}

// The wizard for a paired, not yet commissioned unit ("" otherwise). It lives on the unit's
// card in the Chill tab, which refreshes the live readings the flow test needs.
export function renderChillCommissioning(panel) {
  if (!chillNeedsCommissioning(panel)) return "";
  const wizard = noteFlowProgress(panel, wizardFor(panel.slot));
  const busy = Boolean(state.busyAction) && state.busyAction.startsWith("chill-");
  return `
    <section class="oq-chill-commission" data-oq-chill-commission="${panel.slot}" aria-label="${escapeHtml(t("chillCommissioning.kicker"))}">
      <p class="oq-helper-label">${escapeHtml(t("chillCommissioning.kicker"))}</p>
      ${wizard.path ? renderChecklist(panel, wizard, busy) : renderQuestion(panel)}
      ${renderLiveFacts(panel)}
    </section>
  `;
}

// Settings: a pointer to the wizard while the unit waits, or the action to run it again.
export function renderChillCommissioningSettings(panel) {
  if (!getChillPeerId(panel) || !hasEntity(panel.keys.commissioned)) return "";
  if (chillNeedsCommissioning(panel)) {
    return `
      <div class="oq-settings-callout oq-chill-commission-pending">
        <p>${escapeHtml(t("chillCommissioning.settingsPending"))}</p>
        <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="select-view" data-view-id="chill">${escapeHtml(t("chillCommissioning.settingsOpen"))}</button>
      </div>
    `;
  }
  return "";
}

export function renderChillCommissioningRestart(panel) {
  if (!getChillPeerId(panel) || !hasEntity(panel.keys.commissioned) || getBinaryEntityState(panel.keys.commissioned) !== true) return "";
  const busy = Boolean(state.busyAction) && state.busyAction.startsWith("chill-");
  return `<button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="chill-commission-restart" data-chill-slot="${panel.slot}" ${busy ? "disabled" : ""}>${escapeHtml(t("chillCommissioning.restart"))}</button>`;
}
