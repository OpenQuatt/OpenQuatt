import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null } };
const { state } = await import("../js/src/core/state.js");
const { getSettingsServiceModel, getCommissioningProgressModel, getAirPurgeTerminalStatus, renderSettingsServiceTaskModal } = await import("../js/src/settings/service.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const initial = structuredClone(state);
const tasks = [
  ["boiler", "boilerPowerTest"], ["autotune", "flowAutotune"], ["purge", "airPurge"],
  ["manual-flow", "manualFlow"], ["manual-hp", "manualHp"], ["hp-water-calibration", "hpWaterCalibration"],
];

function reset() {
  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  Object.assign(state, structuredClone(initial));
  state.loadingEntities = false;
  const entity = (key, value) => { state.entities[key] = { value, state: value }; };
  entity("cm100Active", true);
  entity("commissioningStatus", "CM100 READY");
  entity("auxHeatSourcePresent", true);
  for (const [, prefix] of tasks) {
    entity(prefix + "Status", "IDLE");
    for (const suffix of ["Start", "Abort", "Apply"]) entity(prefix + suffix, false);
  }
}
test.beforeEach(reset);

function startButton(task, prefix) {
  const button = task.renderCard().match(new RegExp(`<button\\b[^>]*data-oq-button-key="${prefix}Start"[^>]*>`));
  assert.ok(button, `${task.key} start button exists`);
  return button[0];
}

test("service task list skips hidden modal controls and only the selected card builds them", () => {
  let reads = 0;
  Object.defineProperty(state.entities, "manualFlowTargetIpwm", {
    get() { reads++; return { value: 42 }; }, configurable: true,
  });
  const model = getSettingsServiceModel();
  assert.equal(model.tasks.length, 6);
  assert.equal(reads, 0);
  model.tasks.find(task => task.key === "boiler").renderCard();
  assert.equal(reads, 0);
  model.tasks.find(task => task.key === "manual-flow").renderCard();
  assert.ok(reads > 0);
});

test("each service task blocks other starts while pending, locked or running", () => {
  for (const [activeKey, activePrefix] of tasks) {
    for (const phase of ["pending", "locked", "running"]) {
      reset();
      if (phase === "locked") state.commissioningTaskLock = activeKey;
      if (phase === "pending") state[`pending${activePrefix[0].toUpperCase()}${activePrefix.slice(1)}Start`] = true;
      if (phase === "running") state.entities[activePrefix + "Status"] = { state: "RUNNING", value: "RUNNING" };
      const model = getSettingsServiceModel();
      for (const [key, prefix] of tasks) {
        if (key !== activeKey) assert.match(startButton(model.tasks.find(task => task.key === key), prefix), /\bdisabled\b/, `${activeKey}/${phase} blocks ${key}`);
      }
    }
  }
});

test("service start controls remain disabled until CM100 is ready", () => {
  state.entities.cm100Active = { value: false };
  state.entities.commissioningStatus = { state: "IDLE", value: "IDLE" };
  const model = getSettingsServiceModel();
  for (const [key, prefix] of tasks) assert.match(startButton(model.tasks.find(task => task.key === key), prefix), /\bdisabled\b/);
});

test("completed task clears pending and lock state without rendering any modal", () => {
  for (const [key, prefix] of tasks) {
    reset();
    const pendingKey = `pending${prefix[0].toUpperCase()}${prefix.slice(1)}Start`;
    state[pendingKey] = true;
    state.commissioningTaskLock = key;
    state.entities[prefix + "Status"] = { value: "DONE", state: "DONE" };
    getSettingsServiceModel();
    assert.equal(state[pendingKey], false, key);
    assert.equal(state.commissioningTaskLock, "", key);
  }
});

test("purge failure remains visible after CM100 ends and overrides a stale phase", () => {
  state.entities.cm100Active = { value: false };
  state.entities.commissioningStatus = { state: "CM100 STOPPED" };
  state.entities.airPurgeStatus = { state: "FAILED: no flow detected" };
  state.entities.airPurgePhase = { value: 2 };
  const task = getSettingsServiceModel().tasks.find(task => task.key === "purge");
  assert.equal(task.status, "Mislukt: geen flow gedetecteerd");
  const card = task.renderCard();
  assert.match(card, /Mislukt/);
  assert.doesNotMatch(card, /Pomp-pulsen/);
  assert.match(startButton(task, "airPurge"), /\bdisabled\b/);
});

test("purge terminal outcomes are distinct and translated when the locale changes", () => {
  assert.equal(getCommissioningProgressModel("FAILED: no flow detected", "purge").phase, "Mislukt");
  assert.equal(getAirPurgeTerminalStatus("ABORTED"), "Afgebroken");
  assert.equal(getAirPurgeTerminalStatus("ABORT: not CM100"), "Afgebroken: CM100 niet actief");
  assert.equal(getAirPurgeTerminalStatus("REFUSED: boiler active"), "Niet gestart: ketel actief");
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.equal(getAirPurgeTerminalStatus("FAILED: no flow detected"), "Failed: no flow detected");
  assert.equal(getAirPurgeTerminalStatus("ABORTED"), "Aborted");
  assert.equal(getAirPurgeTerminalStatus("ABORT: not CM100"), "Aborted: CM100 not active");
  assert.equal(getAirPurgeTerminalStatus("FAILED: new firmware reason"), "Failed: new firmware reason");
});

test("purge renders requested iPWM only when supplied by the firmware and escapes unknown reasons", () => {
  state.entities.airPurgeStatus = { state: "FAILED: <unsafe>" };
  let card = getSettingsServiceModel().tasks.find(task => task.key === "purge").renderCard();
  assert.match(card, /&lt;unsafe&gt;/);
  assert.doesNotMatch(card, /Gevraagde iPWM/);
  state.entities.airPurgeTargetIpwm = { value: 800, state: "800" };
  card = getSettingsServiceModel().tasks.find(task => task.key === "purge").renderCard();
  assert.match(card, /Gevraagde iPWM/);
  assert.match(card, /800/);
});

test("a new purge start hides the previous failure while its request is in flight", () => {
  state.entities.airPurgeStatus = { state: "FAILED: no flow detected" };
  state.busyAction = "airPurgeStart";
  const task = getSettingsServiceModel().tasks.find(task => task.key === "purge");
  assert.equal(task.status, getCommissioningProgressModel("REQUESTED", "purge").phase);
  assert.doesNotMatch(task.renderCard(), /Mislukt/);
});

test("autotune preserves failure and advice after CM100 ends and clears the task lock", () => {
  state.entities.cm100Active = { value: false };
  state.entities.commissioningStatus = { state: "CM100 STOPPED" };
  state.entities.flowAutotuneStatus = { state: "ABORT: NO_STEADY_STATE" };
  state.pendingFlowAutotuneStart = true;
  state.commissioningTaskLock = "autotune";
  const task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
  assert.equal(task.status, "Afgebroken: flow stabiliseert niet");
  assert.match(task.renderCard(), /Houd kleppen en pompen/);
  assert.doesNotMatch(task.renderCard(), /CM100 staat klaar/);
  assert.equal(state.pendingFlowAutotuneStart, false);
  assert.equal(state.commissioningTaskLock, "");
  assert.match(startButton(task, "flowAutotune"), /\bdisabled\b/);
});

test("autotune terminal reasons and advice translate without losing failure or enabling apply", () => {
  for (const [wire, expected] of [
    ["ABORT: FLOW_INVALID", "Afgebroken: flowmeting ongeldig"],
    ["FAILED: INVALID_GAIN", "Mislukt: geen bruikbare pomprespons"],
    ["REFUSED: BUSY", "Niet gestart: andere servicetaak actief"],
    ["ABORTED", "Afgebroken"],
    ["FAILED: <unsafe>", "Mislukt: <unsafe>"],
  ]) {
    state.entities.flowAutotuneStatus = { state: wire };
    const task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
    assert.equal(task.status, expected);
    assert.match(task.renderCard().match(/<button\b[^>]*data-oq-button-key="flowAutotuneApply"[^>]*>/)[0], /\bdisabled\b/);
    assert.doesNotMatch(task.renderCard(), /<unsafe>/);
  }
  state.entities.flowAutotuneStatus = { state: "ABORT: NO_STEADY_STATE" };
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  let task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
  assert.equal(task.status, "Aborted: flow did not stabilise");
  assert.match(task.renderCard(), /Keep valves and pumps/);
  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
  assert.equal(task.status, "Afgebroken: flow stabiliseert niet");
});

test("autotune shows current gains and hides old suggestions until a result is ready", () => {
  state.entities.flowKp = { value: 0.03 };
  state.entities.flowKi = { value: 0.0008 };
  state.entities.flowKpSuggested = { value: 0.12345 };
  state.entities.flowKiSuggested = { value: 0.00678 };
  for (const wire of ["IDLE", "STEP", "STEP2", "ABORT: NO_STEADY_STATE"]) {
    state.entities.flowAutotuneStatus = { state: wire };
    const card = getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard();
    assert.match(card, /Huidige Kp/);
    assert.match(card, /Huidige Ki/);
    assert.match(card, /0,03/);
    assert.match(card, /0,0008/);
    assert.doesNotMatch(card, /0,12345|0,00678/);
  }
  state.entities.flowAutotuneStatus = { state: "DONE (CLOSED-LOOP)" };
  const card = getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard();
  assert.match(card, /0,12345/);
  assert.match(card, /0,00678/);
  delete state.entities.flowKp;
  delete state.entities.flowKi;
  assert.doesNotMatch(getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard(), /0,03|0,0008/);
});

test("autotune result copy explains applying the proposal and distinguishes an applied result", () => {
  for (const [locale, resultCopy, appliedStatus, appliedCopy, idleCopy] of [
    ["nl", "Bekijk de voorgestelde Kp/Ki en kies Toepassen", "Voorstel toegepast", "zijn toegepast als regelinstellingen", "CM100 is actief. Je kunt de test starten."],
    ["en", "Review the suggested Kp/Ki and select Apply", "Suggestion applied", "have been applied as controller settings", "CM100 is active. You can start the test."],
  ]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    state.entities.flowAutotuneStatus = { state: "IDLE" };
    assert.ok(getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard().includes(idleCopy));
    for (const wire of ["DONE (CLOSED-LOOP)", "DONE (LIMITED)", "DONE (CLAMPED)"]) {
      state.entities.flowAutotuneStatus = { state: wire };
      const card = getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard();
      assert.ok(card.includes(resultCopy));
      assert.ok(!card.includes(idleCopy));
    }
    state.entities.flowAutotuneStatus = { state: "APPLIED" };
    const task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
    assert.equal(task.status, appliedStatus);
    assert.ok(task.renderCard().includes(appliedCopy));
    assert.ok(!task.renderCard().includes(resultCopy));
    for (const wire of ["IDLE", "ABORTED"]) {
      state.entities.flowAutotuneStatus = { state: wire };
      assert.ok(!getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard().includes(resultCopy));
    }
    state.entities.flowAutotuneStatus = { state: "DONE (CLOSED-LOOP)" };
    state.busyAction = "flowAutotuneStart";
    assert.ok(!getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard().includes(resultCopy));
    state.busyAction = "";
  }
});

test("autotune missing or empty gains are unavailable while a real zero remains valid", () => {
  for (const locale of ["nl", "en"]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    state.entities.flowAutotuneStatus = { state: "DONE (CLOSED-LOOP)" };
    for (const key of ["flowKp", "flowKi", "flowKpSuggested", "flowKiSuggested"]) {
      const valueFor = () => {
        const card = getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard();
        return card.match(new RegExp(`data-oq-settings-field="${key}"[\\s\\S]*?oq-settings-static-value">([^<]+)`))[1];
      };
      delete state.entities[key];
      assert.equal(valueFor(), "—", `${locale}/${key}/missing`);
      for (const raw of ["", "   ", null, "unknown", "NaN", "unavailable"]) {
        state.entities[key] = { value: raw };
        assert.equal(valueFor(), "—", `${locale}/${key}/${raw}`);
      }
      state.entities[key] = { value: 0 };
      assert.equal(valueFor(), "0", `${locale}/${key}/real zero`);
    }
  }
});

test("autotune identifies both step tests and hides the previous failure during a new start", () => {
  for (const [wire, expected] of [["STEP", "Staptest 1 van 2"], ["STEP2", "Staptest 2 van 2"]]) {
    state.entities.flowAutotuneStatus = { state: wire };
    assert.equal(getSettingsServiceModel().tasks.find(task => task.key === "autotune").status, expected);
  }
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.equal(getCommissioningProgressModel("STEP2", "autotune").phase, "Step test 2 of 2");
  state.entities.flowAutotuneStatus = { state: "FAILED: INVALID_GAIN" };
  state.busyAction = "flowAutotuneStart";
  const task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
  assert.equal(task.status, getCommissioningProgressModel("REQUESTED", "autotune").phase);
  assert.doesNotMatch(task.renderCard(), /Failed/);
});

test("autotune translates validation preparation and visibly identifies temporary gains", () => {
  for (const [locale, phase, kpLabel, kiLabel, explanation, currentLabel] of [
    ["nl", "Doelflow bereiken vóór validatie", "Tijdelijke test-Kp", "Tijdelijke test-Ki", "De eerdere instellingen worden na afloop hersteld", "Huidige Kp"],
    ["en", "Reaching target flow before validation", "Temporary test Kp", "Temporary test Ki", "The previous settings are restored afterwards", "Current Kp"],
  ]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    state.entities.flowKp = { value: 0.0971 };
    state.entities.flowKi = { value: 0.0016 };
    state.entities.flowKpSuggested = { value: 0.12345 };
    for (const wire of ["VALIDATION_RECOVER", "VALIDATION_RETRY: UNDER_TARGET", "VALIDATION_RETRY: OVERSHOOT", "VALIDATING_SETTLING", "VALIDATING"]) {
      state.entities.flowAutotuneStatus = { state: wire };
      const task = getSettingsServiceModel().tasks.find(task => task.key === "autotune");
      if (/^VALIDATION_/.test(wire)) assert.equal(task.status, phase);
      const card = task.renderCard();
      assert.ok(card.includes(kpLabel) && card.includes(kiLabel), `${locale}/${wire}`);
      assert.ok(card.includes(explanation));
      assert.doesNotMatch(card, /VALIDATION_RECOVER|VALIDATION_RETRY|0[,.]12345/);
      assert.match(card.match(/<button\b[^>]*data-oq-button-key="flowAutotuneApply"[^>]*>/)[0], /\bdisabled\b/);
    }
    state.entities.flowAutotuneStatus = { state: "FAILED: VALIDATION_BASELINE" };
    const card = getSettingsServiceModel().tasks.find(task => task.key === "autotune").renderCard();
    assert.ok(card.includes(currentLabel));
    assert.ok(!card.includes(kpLabel));
    assert.ok(!card.includes(explanation));
  }
});

test("flow calibration shows stored points and reserves the service while measuring", () => {
  const put = (key, value) => { state.entities[key] = { value, state: value }; };
  const flowTask = () => getSettingsServiceModel().tasks.find(task => task.key === "flow-calibration");
  assert.equal(flowTask(), undefined);
  put("flowCalibrationStart", false);
  put("flowCalibrationAbort", false);
  put("flowCalibrationStatus", "IDLE");
  state.systemModal = "service-task-flow-calibration";
  assert.match(renderSettingsServiceTaskModal(), /Na een geslaagde meting/);

  put("cm100Active", false);
  put("commissioningStatus", "IDLE");
  assert.match(flowTask().renderModalActions(), /\bdisabled\b/);
  put("cm100Active", true);
  assert.doesNotMatch(flowTask().renderModalActions(), /\bdisabled\b/);

  put("flowCalibrationPoints", "850=0, 750=335, 650=450");
  put("flowCalibrationStatus", "RUNNING 2/9 (iPWM 750)");
  assert.doesNotMatch(flowTask().renderCard(), /Nog ongeveer/);
  put("flowCalibrationRemaining", 325);
  const model = getSettingsServiceModel();
  const runningModal = renderSettingsServiceTaskModal();
  assert.match(runningModal, /data-oq-button-key="flowCalibrationAbort"/);
  assert.doesNotMatch(runningModal, /\bundefined\b/);
  assert.match(runningModal, /aria-valuenow="1" aria-valuemax="9"/);
  assert.match(runningModal, /Stap 2 van 9/);
  assert.match(runningModal, /Nog ongeveer 6 min/);
  assert.match(runningModal, /Eerder opgeslagen ijklijn/);
  assert.match(runningModal, /<th scope="row">850<\/th><td>0<\/td>/);
  assert.match(runningModal, /<th scope="row">750<\/th><td>335<\/td>/);
  assert.equal((runningModal.match(/>Flowschatting<\/h2>/g) || []).length, 1);
  assert.doesNotMatch(runningModal, />Flowschatting<\/h3>/);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.match(flowTask().renderCard(), /Step 2 of 9/);
  assert.match(flowTask().renderCard(), /About 6 min left/);
  put("flowCalibrationRemaining", 38);
  assert.match(flowTask().renderCard(), /About 1 minute left/);
  for (const [key, prefix] of tasks) {
    assert.match(startButton(model.tasks.find(task => task.key === key), prefix), /\bdisabled\b/);
  }
  put("flowCalibrationStatus", "FAILED: no stable flow or unconfirmed pump command");
  assert.match(flowTask().renderCard(), /Flow did not stabilise/);
  assert.match(flowTask().renderCard(), /Previously saved curve/);
  put("flowCalibrationStatus", "FAILED: missing flow (iPWM 750)");
  assert.match(flowTask().renderCard(), /No recent flow reading at iPWM 750/);
  put("flowCalibrationStatus", "FAILED: pump unconfirmed (iPWM 650)");
  assert.match(flowTask().renderCard(), /Pump unconfirmed at iPWM 650/);
  put("flowCalibrationStatus", "FAILED: unstable flow (iPWM 550)");
  assert.match(flowTask().renderCard(), /No three stable readings at iPWM 550/);
  put("flowCalibrationStatus", "FAILED: pump fault");
  assert.match(flowTask().renderCard(), /pump reported a fault/);
  put("flowCalibrationStatus", "RUNNING 1/8 (iPWM 750)");
  assert.match(flowTask().renderCard(), /Step 1 of 8/);
  put("flowCalibrationPoints", "750=335, 650=450, 550=600, 450=700, 350=820, 250=940, 150=1050, 50=1170");
  put("flowCalibrationStatus", "DONE");
  assert.doesNotMatch(flowTask().renderCard(), /<th scope="row">850<\/th>/);
  assert.match(flowTask().renderCard(), /<th scope="row">750<\/th>/);
  assert.match(flowTask().renderCard(), /Curve saved/);
  assert.doesNotMatch(flowTask().renderCard(), /minute left/);
  assert.match(flowTask().renderCard(), /id="oq-flow-calibration-result-title">Saved curve/);
});
