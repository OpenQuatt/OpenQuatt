import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.document = { hidden: false, activeElement: null };
globalThis.window = {
  location: { pathname: "/" },
  localStorage: { getItem: () => null },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
};

const { state } = await import("../js/src/core/state.js");
const { getSettingsGroupHydrationKeys, refreshEntities, startEntityWriteAction } = await import("../js/src/core/entity-sync.js");
const { ENTITY_DEFS } = await import("../js/src/core/config.js");
const { buildEntityPath } = await import("../js/src/core/domain-helpers.js");
const { renderPendingConfirmation, resolveConfirmation } = await import("../js/src/core/confirmation.js");
const { handleNamedButtonAction } = await import("../js/src/core/named-button-actions.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { commitDateTime, commitFrequencyRangeBoundary, commitNumber, commitSelect, commitSwitch, commitText, confirmFrequencyExclusionChange } = await import("../js/src/core/entity-write-actions.js");
const { patchLearningDom } = await import("../js/src/core/view-patch-controls.js");
const { renderLearningView } = await import("../js/src/views/learning.js");
const { dismissSettingsFeedback } = await import("../js/src/features/settings-feedback.js");

function response(payload, status = 200) {
  return { ok: status === 200, status, json: async () => payload };
}

function bulkResponse(body) {
  const entities = {};
  for (const line of new URLSearchParams(body).get("entities").split("\n")) {
    const key = line.split("\t")[0];
    entities[key] = state.entities[key] ? { ...state.entities[key] } : { value: 1, state: "1" };
  }
  return response({ entities, missing: [] });
}

function learningStatus(enabled = false) {
  return { schema: 1, mode: "passive", enabled, status: "paused", records: 0, tick_epoch: Math.floor(Date.now() / 1000) };
}

function readback(value = false, extra = {}) {
  return { entities: { houseLearningEnabled: { value, state: value ? "ON" : "OFF" } }, missing: [], ...extra };
}

function resetState() {
  state.appView = "learning";
  state.entities = {};
  state.drafts = {};
  state.inputDrafts = {};
  state.busyAction = "";
  state.controlError = "";
  state.controlNotice = "";
  state.loadingEntities = false;
  state.root = null;
  state.deviceReconnectMode = "";
  state.entitySyncFailureCount = 0;
  state.optionalMissingEntities = {};
  state.houseLearningRequestId = 0;
  state.houseLearningFetchPromise = null;
  state.houseLearningLastFetchAt = 0;
  state.houseLearningStatus = null;
  state.houseLearningStatusError = "";
  state.houseLearningEndpointAvailable = true;
  state.houseLearningEndpointChecked = true;
  state.houseLearningEndpointChecking = false;
  state.houseLearningReset = "";
}

test.beforeEach(t => {
  resetState();
  t.mock.method(globalThis, "fetch", () => { throw new Error("unexpected unmocked request"); });
});
test.afterEach(() => {
  state.root = null;
  document.activeElement = null;
});

// Advance only the monotonic confirmation clock. Request timers fire explicitly;
// no test waits for a real controller or a real 20-second timeout.
function confirmationClock(t) {
  let now = 0;
  let nextId = 0;
  const timers = new Map();
  t.mock.method(performance, "now", () => now);
  t.mock.method(globalThis, "setTimeout", (callback, delay) => {
    now += delay;
    queueMicrotask(callback);
    return ++nextId;
  });
  t.mock.method(window, "setTimeout", (callback, delay) => {
    const id = ++nextId;
    timers.set(id, { callback, delay });
    return id;
  });
  t.mock.method(window, "clearTimeout", id => timers.delete(id));
  return {
    advance(ms) { now += ms; },
    get now() { return now; },
    expire() {
      const [id, timer] = [...timers].at(-1);
      timers.delete(id);
      now += timer.delay;
      queueMicrotask(timer.callback);
    },
  };
}

const defrostRecoveryKey = "phDefrostRecoveryEnabled";
const defrostRecoveryPath = "/switch/Power%20House%20-%20Defrost%20recovery";
const defrostRecoveryEntity = (value) => ({ value, state: value ? "ON" : "OFF" });
const defrostRecoveryReadback = (value) => response({
  entities: { [defrostRecoveryKey]: defrostRecoveryEntity(value) }, missing: [],
});

test("the defrost recovery switch confirms both choices before reporting success", async (t) => {
  confirmationClock(t);
  for (const requested of [true, false]) {
    state.entities[defrostRecoveryKey] = defrostRecoveryEntity(!requested);
    const writes = [];
    let reads = 0;
    t.mock.method(globalThis, "fetch", async (url, options) => {
      if (url === "/auth/status") return response({});
      if (url === "/openquatt/entities") {
        assert.equal(state.entities[defrostRecoveryKey].value, !requested);
        return defrostRecoveryReadback(++reads > 1 ? requested : !requested);
      }
      assert.equal(options.method, "POST");
      writes.push(url);
      return response({});
    });
    await commitSwitch(defrostRecoveryKey, requested);
    assert.deepEqual(writes, [defrostRecoveryPath + (requested ? "/turn_on" : "/turn_off")]);
    assert.equal(reads, 2);
    assert.equal(state.entities[defrostRecoveryKey].value, requested);
    assert.equal(state.controlError, "");
    assert.ok(state.controlNotice);
  }
});

test("a defrost recovery write acknowledged without a state change stays unconfirmed", async (t) => {
  confirmationClock(t);
  state.entities[defrostRecoveryKey] = defrostRecoveryEntity(true);
  let writes = 0;
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/openquatt/entities") return defrostRecoveryReadback(true);
    assert.equal(url, defrostRecoveryPath + "/turn_off");
    assert.equal(options.method, "POST");
    writes += 1;
    return response({});
  });
  await commitSwitch(defrostRecoveryKey, false);
  assert.equal(writes, 1);
  assert.equal(state.entities[defrostRecoveryKey].value, true);
  assert.match(state.controlError, /niet bevestigd/);
  assert.equal(state.controlNotice, "");
});

test("an older entity refresh cannot overwrite confirmed defrost recovery", async (t) => {
  confirmationClock(t);
  state.entities[defrostRecoveryKey] = defrostRecoveryEntity(false);
  let started;
  const pollStarted = new Promise(resolve => { started = resolve; });
  let finish;
  const stale = new Promise(resolve => { finish = resolve; });
  let reads = 0;
  t.mock.method(globalThis, "fetch", async (url) => {
    if (url === "/auth/status" || url === defrostRecoveryPath + "/turn_on") return response({});
    assert.equal(url, "/openquatt/entities");
    if (++reads === 1) {
      started();
      return stale;
    }
    return defrostRecoveryReadback(true);
  });
  const refresh = refreshEntities([defrostRecoveryKey]);
  await pollStarted;
  await commitSwitch(defrostRecoveryKey, true);
  assert.equal(state.entities[defrostRecoveryKey].value, true);
  finish(defrostRecoveryReadback(false));
  await refresh;
  assert.equal(state.entities[defrostRecoveryKey].value, true);
});

const pt1000Key = "pt1000IgnoreFaults";
const pt1000Path = "/switch/PT1000%20Ignore%20Faults";
const pt1000Entity = (value) => ({ value, state: value ? "ON" : "OFF" });
const pt1000Readback = (value) => response({ entities: { [pt1000Key]: pt1000Entity(value) }, missing: [] });

test("PT1000-schakelaar bevestigt beide standen met één write", async (t) => {
  confirmationClock(t);
  for (const requested of [true, false]) {
    state.entities[pt1000Key] = pt1000Entity(!requested);
    let reads = 0;
    const writes = [];
    t.mock.method(globalThis, "fetch", async (url, options) => {
      if (url === "/auth/status") return response({});
      if (url === "/openquatt/entities") {
        assert.equal(state.entities[pt1000Key], undefined);
        assert.equal(state.controlNotice, "");
        return pt1000Readback(++reads > 1 ? requested : !requested);
      }
      assert.equal(options.method, "POST");
      writes.push(url);
      return response({});
    });
    await commitSwitch(pt1000Key, requested);
    assert.deepEqual(writes, [pt1000Path + (requested ? "/turn_on" : "/turn_off")]);
    assert.equal(state.entities[pt1000Key].value, requested);
    assert.equal(state.controlError, "");
    assert.ok(state.controlNotice);
  }
});

test("een ingehaalde PT1000-write laat geen verouderde stand zien", async (t) => {
  state.entities[pt1000Key] = pt1000Entity(false);
  const started = Promise.withResolvers();
  const pending = Promise.withResolvers();
  t.mock.method(globalThis, "fetch", async (url) => {
    assert.equal(url, pt1000Path + "/turn_on");
    started.resolve();
    return pending.promise;
  });
  const write = commitSwitch(pt1000Key, true);
  await started.promise;
  assert.equal(state.entities[pt1000Key], undefined);
  startEntityWriteAction("save-other");
  pending.resolve(response({}));
  await write;
  assert.equal(state.entities[pt1000Key], undefined);
  assert.equal(state.controlNotice, "");
  assert.equal(state.busyAction, "save-other");
});

test("PT1000-schakelaar meldt onbevestigde en mislukte writes als onbekend", async (t) => {
  confirmationClock(t);
  for (const failWrite of [false, true]) {
    state.entities[pt1000Key] = pt1000Entity(false);
    let writes = 0;
    t.mock.method(globalThis, "fetch", async (url) => {
      if (url === "/openquatt/entities") return pt1000Readback(false);
      assert.equal(url, pt1000Path + "/turn_on");
      writes += 1;
      return response({}, failWrite ? 500 : 200);
    });
    await commitSwitch(pt1000Key, true);
    assert.equal(writes, 1);
    assert.equal(state.entities[pt1000Key], undefined);
    assert.match(state.controlError, failWrite ? /HTTP 500/ : /niet bevestigd/);
    assert.equal(state.controlNotice, "");
  }
});

test("PT1000-schakelaar negeert verouderde polls en herstelt na een leesfout", async (t) => {
  confirmationClock(t);
  state.entities[pt1000Key] = pt1000Entity(false);
  const started = Promise.withResolvers();
  const stale = Promise.withResolvers();
  let reads = 0;
  t.mock.method(globalThis, "fetch", async (url) => {
    if (url === "/auth/status" || url === pt1000Path + "/turn_on") return response({});
    assert.equal(url, "/openquatt/entities");
    if (++reads === 1) {
      started.resolve();
      return stale.promise;
    }
    return pt1000Readback(true);
  });
  const refresh = refreshEntities([pt1000Key]);
  await started.promise;
  await commitSwitch(pt1000Key, true);
  stale.resolve(pt1000Readback(false));
  await refresh;
  assert.equal(state.entities[pt1000Key].value, true);

  t.mock.method(globalThis, "fetch", async () => { throw new Error("offline"); });
  await refreshEntities([pt1000Key]);
  assert.equal(state.entities[pt1000Key], undefined);
  assert.match(state.controlError, /offline/);
  t.mock.method(globalThis, "fetch", async () => pt1000Readback(true));
  await refreshEntities([pt1000Key]);
  assert.equal(state.entities[pt1000Key].value, true);
});

test("PT1000-schakelaar accepteert geen ongeldige of tegenstrijdige uitlezing", async (t) => {
  for (const entity of [{}, { value: true, state: "OFF" }, { value: "unknown", state: "unknown" }]) {
    state.entities[pt1000Key] = pt1000Entity(false);
    t.mock.method(globalThis, "fetch", async () => response({ entities: { [pt1000Key]: entity }, missing: [] }));
    await refreshEntities([pt1000Key]);
    assert.equal(state.entities[pt1000Key], undefined);
    assert.ok(state.controlError);
  }
});

function frequencyDevice(t, values, hp = "hp1") {
  const keys = ["MinHz", "MaxHz", "Scope"].map(suffix => `${hp}Exclude${suffix}`);
  const snapshot = () => Object.fromEntries(keys.map((key, index) => [key, { value: values[index] }]));
  state.entities = snapshot();
  const device = {
    keys,
    writes: [],
    extra: {},
    beforeRead: () => {},
    write(index, value) {
      values[index] = value;
      return 200;
    },
    save: (index, value) => commitFrequencyRangeBoundary(keys[index], value),
  };
  t.mock.method(globalThis, "fetch", async url => {
    if (url === "/auth/status") return response({});
    if (url === "/openquatt/entities") {
      const entities = { ...snapshot(), ...device.extra };
      await device.beforeRead();
      return response({ entities, missing: [] });
    }
    const match = decodeURIComponent(url).match(/^\/number\/HP[12] - Excluded frequency (minimum|maximum)\/set\?value=(\d+)$/);
    assert.ok(match, url);
    const index = match[1] === "minimum" ? 0 : 1;
    const value = Number(match[2]);
    device.writes.push([index, value]);
    return response({}, await device.write(index, value));
  });
  return device;
}

for (const [hp, first] of [["hp1", 1], ["hp2", 0]]) {
  test(`${hp} schrijft één frequentiegrens per handeling in beide invoervolgordes`, async t => {
    const values = [0, 0, "Quiet hours"];
    const desired = [42, 60];
    const device = frequencyDevice(t, values, hp);
    assert.equal(await device.save(first, desired[first]), true);
    assert.deepEqual(device.writes, [[first, desired[first]]]);
    assert.equal(values[1 - first], 0);
    assert.equal(await device.save(1 - first, desired[1 - first]), true);
    assert.deepEqual(device.writes, [[first, desired[first]], [1 - first, desired[1 - first]]]);
    assert.deepEqual(device.keys.map(key => state.entities[key].value), [42, 60, "Quiet hours"]);
  });
}

test("een schrijfactie en een verlate poll verstoren de bevestiging van een frequentiegrens niet", async t => {
  const values = [0, 0, "Always"];
  const device = frequencyDevice(t, values);
  const pollStarted = Promise.withResolvers();
  const releasePoll = Promise.withResolvers();
  device.beforeRead = () => {
    device.beforeRead = () => {};
    pollStarted.resolve();
    return releasePoll.promise;
  };
  const poll = refreshEntities(device.keys);
  await pollStarted.promise;
  device.write = async (index, value) => {
    assert.equal(await device.save(0, 40), false);
    startEntityWriteAction("save-silentMaxHz");
    values[index] = value;
    return 200;
  };
  try {
    assert.equal(await device.save(1, 60), true);
  } finally {
    releasePoll.resolve();
    await poll;
  }
  assert.deepEqual(device.writes, [[1, 60]]);
  assert.equal(state.entities[device.keys[1]].value, 60);
  assert.equal(state.busyAction, "save-silentMaxHz");
  assert.equal(state.savingFrequencyRange, "");
});

for (const external of [false, true]) {
  test(`een ${external ? "externe" : "lokale"} wijziging tijdens de preflight voorkomt een frequentiewrite`, async t => {
    const values = [0, 60, "Off"];
    const device = frequencyDevice(t, values);
    if (external) {
      values[1] = 70;
      values[2] = "Always";
    } else {
      device.beforeRead = () => { startEntityWriteAction("save-dayMaxHz"); };
    }
    assert.equal(await device.save(0, 42), false);
    assert.match(state.controlError, /ondertussen gewijzigd/);
    assert.deepEqual(device.writes, []);
  });
}

for (const stored of [false, true]) {
  test(`de opgeslagen grens beslist bij ${stored ? "een verloren HTTP-antwoord" : "een ongevolgde HTTP-bevestiging"}`, async t => {
    confirmationClock(t);
    const values = [0, 0, "Always"];
    const device = frequencyDevice(t, values);
    device.write = (index, value) => {
      if (stored) values[index] = value;
      return stored ? 500 : 200;
    };
    assert.equal(await device.save(1, 45), stored);
    assert.equal(state.entities[device.keys[1]].value, stored ? 45 : 0);
    assert.equal(Boolean(state.controlNotice), stored);
    assert.equal(Boolean(state.controlError), !stored);
    assert.equal(device.writes.length, 1);
  });
}

test("de waarschuwing voor de laatste compressorstand gebruikt de actuele daglimiet", async t => {
  const device = frequencyDevice(t, [0, 45, "Always"]);
  device.extra.hp1AutomaticFrequencies = { value: "45,50|45,50" };
  device.extra.dayMaxHz = { value: 45 };
  state.entities.dayMaxHz = { value: 90 };
  const root = state.root;
  t.after(() => {
    resolveConfirmation(false);
    setRenderCallback(null);
    state.root = root;
  });
  state.root = {};
  let confirmation = "";
  setRenderCallback(() => {
    const markup = renderPendingConfirmation();
    if (markup) {
      confirmation = markup;
      resolveConfirmation(false);
    }
  });
  assert.equal(await device.save(0, 45), false);
  assert.match(confirmation, /verwarmen \(overdag\)/);
  assert.deepEqual(device.writes, []);
});

test("een gewijzigde frequentiegrens vervalt terwijl de bevestiging openstaat", async t => {
  const values = [0, 45, "Always"];
  const device = frequencyDevice(t, values);
  device.extra.hp1AutomaticFrequencies = { value: "45,50|45,50" };
  device.extra.dayMaxHz = { value: 45 };
  const root = state.root;
  t.after(() => {
    resolveConfirmation(false);
    setRenderCallback(null);
    state.root = root;
  });
  state.root = {};
  setRenderCallback(() => {
    if (renderPendingConfirmation()) {
      values[1] = 50;
      resolveConfirmation(true);
    }
  });
  assert.equal(await device.save(0, 45), false);
  assert.deepEqual(device.writes, []);
  assert.match(state.controlError, /ondertussen gewijzigd/);
});

test("leerschakelaar bevestigt een trage verse bulkbody en schrijft eenmaal", async t => {
  const clock = confirmationClock(t);
  state.entities.houseLearningEnabled = { value: true, state: "ON" };
  let writes = 0;
  let reads = 0;
  t.mock.method(globalThis, "fetch", async url => {
    if (url === "/auth/status") return response({}); // Change-log logging; not a setting write.
    if (url === "/openquatt/entities") {
      reads += 1;
      return { ok: true, json: async () => { clock.advance(3500); return readback(); } };
    }
    if (url === "/openquatt/learning/status") return response(learningStatus());
    writes += 1;
    return response({});
  });
  await commitSwitch("houseLearningEnabled", false);
  assert.equal(writes, 1);
  assert.equal(reads, 1);
  assert.equal(state.entities.houseLearningEnabled.value, false);
  assert.equal(state.controlError, "");
  assert.match(state.controlNotice, /uitgeschakeld/);
});

test("een eerste read-timeout kan binnen dezelfde bevestigingsdeadline herstellen", async t => {
  const clock = confirmationClock(t);
  state.entities.houseLearningEnabled = { value: true, state: "ON" };
  let reads = 0;
  let writes = 0;
  t.mock.method(globalThis, "fetch", async (url, { signal } = {}) => {
    if (url === "/auth/status") return response({}); // Change-log logging; not a setting write.
    if (url === "/openquatt/entities") {
      if (++reads === 1) return { ok: true, json: () => new Promise((_resolve, reject) => {
        signal.addEventListener("abort", () => reject(signal.reason), { once: true });
        clock.expire();
      }) };
      return response(readback());
    }
    if (url === "/openquatt/learning/status") return response(learningStatus());
    writes += 1;
    return response({});
  });
  await commitSwitch("houseLearningEnabled", false);
  assert.equal(writes, 1);
  assert.equal(reads, 2);
  assert.equal(clock.now, 8250);
  assert.equal(state.controlError, "");
});

test("stilvallende readbodies respecteren de totale 20s en publiceren geen succes", async t => {
  const clock = confirmationClock(t);
  state.entities.houseLearningEnabled = { value: true, state: "ON" };
  let reads = 0;
  t.mock.method(globalThis, "fetch", async (url, { signal } = {}) => {
    if (url !== "/openquatt/entities") return response(url.includes("status") ? learningStatus() : {});
    reads += 1;
    return { ok: true, json: () => new Promise((_resolve, reject) => {
      signal.addEventListener("abort", () => reject(signal.reason), { once: true });
      clock.expire();
    }) };
  });
  await commitSwitch("houseLearningEnabled", false);
  assert.equal(clock.now, 20000);
  assert.equal(reads, 3);
  assert.equal(state.busyAction, "");
  assert.equal(state.controlNotice, "");
  assert.equal(state.entities.houseLearningEnabled.value, true);
  assert.match(state.controlError, /nog niet bevestigd/);
});

test("een goede response na de absolute deadline wordt niet bevestigd", async t => {
  const clock = confirmationClock(t);
  state.entities.houseLearningEnabled = { value: true, state: "ON" };
  t.mock.method(globalThis, "fetch", async url => {
    if (url === "/openquatt/entities") {
      clock.advance(20000);
      return response(readback());
    }
    return response(url.includes("status") ? learningStatus() : {});
  });
  await commitSwitch("houseLearningEnabled", false);
  assert.equal(state.entities.houseLearningEnabled.value, true);
  assert.equal(state.controlNotice, "");
  assert.match(state.controlError, /nog niet bevestigd/);
});

for (const [label, payload] of [
  ["ontbrekend veld", { entities: {}, missing: ["houseLearningEnabled"] }],
  ["tegenstrijdige missing", readback(false, { missing: ["houseLearningEnabled"] })],
  ["ongeldige bool", { entities: { houseLearningEnabled: { value: null, state: "OFF" } }, missing: [] }],
  ["tegenstrijdige state", { entities: { houseLearningEnabled: { value: false, state: "ON" } }, missing: [] }],
  ["ontbrekende missing-array", readback(false, { missing: undefined })],
]) {
  test(`leerschakelaar blijft onbevestigd bij ${label}`, async t => {
    confirmationClock(t);
    state.entities.houseLearningEnabled = { value: true, state: "ON" };
    t.mock.method(globalThis, "fetch", async url => response(url === "/openquatt/entities" ? payload : url.includes("status") ? learningStatus() : {}));
    await commitSwitch("houseLearningEnabled", false);
    assert.equal(state.entities.houseLearningEnabled.value, true);
    assert.equal(state.controlNotice, "");
    assert.match(state.controlError, /nog niet bevestigd/);
  });
}

test("een ingehaalde leerschakelaar-readback publiceert de oude stand niet", async t => {
  confirmationClock(t);
  state.entities.houseLearningEnabled = { value: true, state: "ON" };
  t.mock.method(globalThis, "fetch", async url => {
    if (url === "/openquatt/entities") {
      state.houseLearningRequestId += 1;
      return response(readback());
    }
    return response(url.includes("status") ? learningStatus() : {});
  });
  await commitSwitch("houseLearningEnabled", false);
  assert.equal(state.entities.houseLearningEnabled.value, true);
  assert.equal(state.controlNotice, "");
});

test("aanvoerbron gebruikt dezelfde trage, begrensde bevestiging zonder tweede write", async t => {
  const clock = confirmationClock(t);
  let writes = 0;
  let reads = 0;
  t.mock.method(globalThis, "fetch", async (url, options = {}) => {
    if (url === "/auth/status") return response({}); // Change-log logging; not a setting write.
    if (url === "/openquatt/entities") return bulkResponse(options.body);
    if (options.method === "POST") { writes += 1; return response({}); }
    reads += 1;
    clock.advance(3500);
    return response({ value: "Local", state: "Local" });
  });
  await commitSelect("waterSupplySource", "Local");
  assert.equal(writes, 1);
  assert.equal(reads, 1);
  assert.equal(state.entities.waterSupplySource.value, "Local");
  assert.equal(state.controlError, "");
});

for (const key of ["roomTempSource", "coolingDewPointSource"]) {
  test(`${key} confirms a BLE selection by readback`, async t => {
    confirmationClock(t);
    state.entities[key] = { value: "MQTT", state: "MQTT", option: ["MQTT", "BLE"] };
    let writes = 0;
    t.mock.method(globalThis, "fetch", async (_url, options = {}) => {
      if (options.method === "POST") writes += 1;
      return response({ value: "MQTT", state: "MQTT" });
    });
    await commitSelect(key, "BLE");
    assert.equal(writes, 1);
    assert.equal(state.entities[key].value, "MQTT");
    assert.match(state.controlError, /niet worden bevestigd/);
  });
}

test("aanvoerbron blijft onbevestigd als de responsebody ontbreekt", async t => {
  confirmationClock(t);
  state.entities.waterSupplySource = { value: "Home Assistant", state: "Home Assistant" };
  let writes = 0;
  t.mock.method(globalThis, "fetch", async (_url, options = {}) => {
    if (options.method === "POST") writes += 1;
    return response({});
  });
  await commitSelect("waterSupplySource", "Local");
  assert.equal(writes, 1);
  assert.equal(state.entities.waterSupplySource.value, "Home Assistant");
  assert.equal(state.controlNotice, "");
  assert.match(state.controlError, /niet worden bevestigd/);
});

for (const allowed of [false, true]) {
  test(`handmatige woninglijnwijziging ${allowed ? "wacht op verse bevestiging" : "meldt geweigerde opslag"}`, async t => {
    confirmationClock(t);
    state.entities.housePower = { value: 7020, state: "7020", min_value: 1000, max_value: 15000, step: 10 };
    let writes = 0;
    let reads = 0;
    t.mock.method(globalThis, "fetch", async (url, options = {}) => {
      if (url === "/auth/status") return response({});
      if (url === "/openquatt/entities") {
        const payload = await bulkResponse(options.body).json();
        if (payload.entities.housePower) {
          const value = ++reads > 1 && allowed ? 6800 : 7020;
          payload.entities.housePower = { value, state: String(value) };
        }
        return response(payload);
      }
      assert.equal(options.method, "POST");
      assert.match(url, /\/number\/Rated%20maximum%20house%20power\/set\?value=6800$/);
      writes += 1;
      return response({});
    });
    assert.equal(await commitNumber("housePower", 6800), allowed);
    assert.equal(writes, 1);
    assert.equal(state.entities.housePower.value, allowed ? 6800 : 7020);
    if (allowed) {
      assert.notEqual(state.controlNotice, "");
      assert.equal(state.controlError, "");
    } else {
      assert.equal(state.controlNotice, "");
      assert.match(state.controlError, /opgeslagen keuze niet bevestigd/);
      assert.equal(state.inputDrafts.housePower, "6800");
    }
  });
}

for (const [key, next, destination] of [
  ["electricityFixedTariff", 0.31, "tariffs"],
  ["electricityOffPeakTariff", 0.24, "tariffs"],
  ["electricityOffPeakStart", 22, "tariffs"],
  ["electricityOffPeakEnd", 8, "tariffs"],
  ["gasFixedTariff", 1.21, "tariffs"],
  ["electricityPurchaseFee", 0.03, "tariffs"],
  ["gasPurchaseFee", 0.11, "tariffs"],
  ["gasFixedTariff", 1.22, "installation"],
  ["maxWater", 45, "tariffs"],
]) {
  test(`numerieke instelling ${key}: passende vervolgreads in ${destination}`, async t => {
    const previousGroup = state.settingsGroup;
    t.after(() => { state.settingsGroup = previousGroup; });
    state.appView = "settings";
    state.settingsGroup = "tariffs";
    const previous = 1;
    state.entities[key] = { value: previous, state: String(previous), max_value: 60, step: next % 1 ? 0.000001 : 1 };
    let stored = previous;
    const reads = new Set();
    let writes = 0;
    const entity = ENTITY_DEFS[key];
    const path = buildEntityPath(entity.domain, entity.name, "set");
    t.mock.method(globalThis, "fetch", async (url, options) => {
      if (url === "/openquatt/entities") {
        const payload = await bulkResponse(options.body).json();
        Object.keys(payload.entities).forEach(field => reads.add(field));
        if (payload.entities[key]) payload.entities[key] = { value: stored, state: String(stored) };
        return response(payload);
      }
      if (url.startsWith(`${path}?`)) {
        assert.equal(options.method, "POST");
        stored = Number(new URLSearchParams(url.split("?")[1]).get("value"));
        writes += 1;
        // Navigation can occur while the write response is still pending.
        state.settingsGroup = destination;
      }
      return response({});
    });

    assert.equal(await commitNumber(key, next), true);
    assert.equal(writes, 1);
    assert.equal(stored, next);
    assert.equal(state.entities[key].value, next);
    assert.equal(state.entities[key].max_value, 60);
    assert.equal(state.controlError, "");
    if (destination === "tariffs" && key !== "maxWater") {
      assert.deepEqual(reads, new Set(getSettingsGroupHydrationKeys("tariffs")));
      assert.equal(reads.has("flowKp"), false);
    } else {
      assert.ok(reads.has(key) && reads.has("flowKp") && reads.has("electricityFixedTariff"));
    }
  });
}

for (const [label, action] of [
  ["number", () => commitNumber("maxWater", 45)],
  ["select", () => commitSelect("strategy", "Power House")],
  ["text", () => commitText("waterSupplyHaInputCalibrationIdentity", "woning")],
  ["datetime", () => commitDateTime("openquattResumeAt", "2026-11-07T18:30")],
]) {
  test(`${label}-write behoudt een waarschuwing bij onvolledige readback`, async t => {
    t.mock.method(globalThis, "fetch", async url => {
      if (url === "/openquatt/entities") throw new Error("readback unavailable");
      return response({});
    });
    await action();
    assert.match(state.controlError, /readback unavailable/);
    assert.notEqual(state.controlNotice, "");
    assert.equal(state.busyAction, "");
  });
}

test("telemetriewrite verbergt geen mislukte statusread achter een cached consentstand", async t => {
  confirmationClock(t);
  state.entities.usageTelemetryEnabled = { value: true, state: "ON" };
  state.entities.usageTelemetryChoiceConfigured = { value: true, state: "ON" };
  t.mock.method(globalThis, "fetch", async url => {
    if (url === "/openquatt/entities") throw new Error("readback unavailable");
    return response({});
  });
  await commitSwitch("usageTelemetryEnabled", true);
  assert.match(state.controlError, /readback unavailable/);
  assert.equal(state.busyAction, "");
});

for (const succeeds of [false, true]) {
  test(`een oude ${succeeds ? "goede" : "foute"} poll wist of vervangt geen nieuwe identieke actiefout`, async t => {
    state.entities.boilerSupportStopThreshold = { value: 20 };
    await commitNumber("boilerSupportStartThreshold", 10);
    const validationError = state.controlError;
    assert.notEqual(validationError, "");
    let complete;
    const started = new Promise(resolve => {
      t.mock.method(globalThis, "fetch", () => { resolve(); return new Promise(done => { complete = done; }); });
    });
    const poll = refreshEntities(["maxWater"]);
    await started;
    // Same message string after a distinct action: comparing strings alone is not a fence.
    await commitNumber("boilerSupportStartThreshold", 10);
    complete(succeeds ? response({ entities: { maxWater: { value: 45 } }, missing: [] }) : response({}, 500));
    await poll;
    assert.equal(state.controlError, validationError);
  });
}

test("de leerschakelaar houdt de eigen waarschuwing gescheiden van parallelle bulkreads", async t => {
  state.busyAction = "switch-houseLearningEnabled";
  state.controlError = "nieuwe leerstand nog niet bevestigd";
  t.mock.method(globalThis, "fetch", async () => response({}, 500));
  await refreshEntities(["maxWater"]);
  assert.equal(state.controlError, "nieuwe leerstand nog niet bevestigd");
});

for (const key of ["maxWater", "warmupStatus"]) {
  test(`een write-refresh van ${key} bevestigt velden zonder OTA/reconnect-zijeffecten`, async t => {
    state.busyAction = "save-maxWater";
    state.lastEntitySyncSuccessAt = 123;
    state.controlError = "eerdere leeswaarschuwing";
    t.mock.method(globalThis, "fetch", async () => response({ entities: { [key]: { value: 45, state: "45" } }, missing: [] }));
    await refreshEntities([key]);
    assert.equal(state.lastEntitySyncSuccessAt, 123, "de bestaande busy-gate voor refresh-success blijft behouden");
    assert.equal(state.controlError, "", "een eigen geslaagde read mag de leeswaarschuwing wel wissen");
  });
}

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((done, fail) => { resolve = done; reject = fail; });
  return { promise, resolve, reject };
}

for (const owner of ["learning", "supply"]) {
  for (const newerAction of ["pending", "success", "failure", "validation"]) {
    test(`${owner}-bevestiging na een nieuwere ${newerAction}-actie behoudt diens feedback en busy-eigendom`, async t => {
      confirmationClock(t);
      state.entities.houseLearningEnabled = { value: true, state: "ON" };
      state.entities.waterSupplySource = { value: "Home Assistant", state: "Home Assistant" };
      state.entities.boilerSupportStopThreshold = { value: 20 };
      const readStarted = deferred();
      const heldRead = deferred();
      const writeStarted = deferred();
      const heldWrite = deferred();
      let firstRead = true;
      let statusReads = 0;
      let newerWrites = 0;
      t.mock.method(globalThis, "fetch", async (url, options = {}) => {
        const ownerRead = owner === "learning" ? url === "/openquatt/entities" : options.method !== "POST" && url.startsWith("/select/");
        if (ownerRead && firstRead) {
          firstRead = false;
          readStarted.resolve();
          return heldRead.promise;
        }
        if (url.startsWith("/number/")) {
          newerWrites += 1;
          writeStarted.resolve();
          if (newerAction === "pending") return heldWrite.promise;
          return response({}, newerAction === "failure" ? 500 : 200);
        }
        if (url === "/openquatt/entities") return bulkResponse(options.body);
        if (url === "/openquatt/learning/status") { statusReads += 1; return response(learningStatus()); }
        return response({ entities: {} });
      });
      const first = owner === "learning" ? commitSwitch("houseLearningEnabled", false) : commitSelect("waterSupplySource", "Local");
      await readStarted.promise;
      state.appView = "settings";
      const second = newerAction === "validation"
        ? commitNumber("boilerSupportStartThreshold", 10)
        : commitNumber("maxWater", 45);
      if (newerAction === "pending") await writeStarted.promise;
      else await second;
      const feedback = { notice: state.controlNotice, error: state.controlError };
      heldRead.resolve(response(owner === "learning" ? readback() : { value: "Local", state: "Local" }));
      await first;
      assert.deepEqual({ notice: state.controlNotice, error: state.controlError }, feedback);
      assert.equal(state.busyAction, newerAction === "pending" ? "save-maxWater" : "");
      assert.equal(statusReads, 0, "een ingehaalde actie start geen nieuwe statusread");
      assert.equal(newerWrites, newerAction === "validation" ? 0 : 1);
      if (newerAction === "pending") {
        heldWrite.resolve(response({}, 500));
        await second;
        assert.match(state.controlError, /HTTP 500/);
      }
    });
  }

  test(`${owner}-bevestiging met late leesfout vervangt geen nieuwere validatiefout`, async t => {
    confirmationClock(t);
    state.entities.houseLearningEnabled = { value: true, state: "ON" };
    state.entities.waterSupplySource = { value: "Home Assistant", state: "Home Assistant" };
    state.entities.boilerSupportStopThreshold = { value: 20 };
    const readStarted = deferred();
    const heldRead = deferred();
    t.mock.method(globalThis, "fetch", async (url, options = {}) => {
      if (url === "/openquatt/entities" || options.method !== "POST") {
        readStarted.resolve();
        return heldRead.promise;
      }
      return response({});
    });
    const first = owner === "learning" ? commitSwitch("houseLearningEnabled", false) : commitSelect("waterSupplySource", "Local");
    await readStarted.promise;
    await commitNumber("boilerSupportStartThreshold", 10);
    const error = state.controlError;
    heldRead.reject(new Error("late read failure"));
    await first;
    assert.equal(state.controlError, error);
    assert.equal(state.controlNotice, "");
    assert.equal(state.busyAction, "");
  });
}

// Stands in for the toast stack the last render mounted; it records the toasts a patch adds.
function createToastStack() {
  const toasts = [];
  return {
    toasts,
    style: { setProperty() {} },
    classList: { toggle() {} },
    replaceChildren() { toasts.length = 0; },
    insertAdjacentHTML(_position, markup) {
      const toast = { id: markup.match(/data-toast-id="(\d+)"/)[1], markup, leaving: false, style: { setProperty() {} },
        classList: { add(name) { if (name === "is-leaving") toast.leaving = true; }, toggle() {} },
        offsetHeight: 0, clientHeight: 0, firstElementChild: null, remove() {} };
      toasts.push(toast);
    },
    querySelector(selector) {
      const id = selector.match(/data-toast-id="(\d+)"/)?.[1];
      return toasts.find(toast => toast.id === id && !toast.leaving) || null;
    },
  };
}

test("achtergrondsync toont Leren-meldingen als toast zonder focus of de omringende DOM te vervangen", () => {
  state.appView = "learning";
  state.entities.houseLearningEnabled = { value: false, state: "OFF" };
  const focus = { id: "grafiekknop" };
  document.activeElement = focus;
  const stack = createToastStack();
  const status = { innerHTML: "" };
  const panel = { querySelector: selector => selector === "[data-oq-house-learning-status]" ? status : null };
  state.root = {
    scrollTop: 412,
    querySelector: selector => selector === "[data-oq-feedback-stack]" ? stack : selector === "[data-oq-house-learning]" ? panel : null,
    set innerHTML(_value) { assert.fail("de hele pagina mag niet worden vervangen"); },
  };
  const visible = () => stack.toasts.filter(toast => !toast.leaving);
  try {
    state.controlError = "Schrijven <mislukt>";
    assert.equal(patchLearningDom(), true);
    assert.equal(visible().length, 1);
    assert.match(visible()[0].markup, /role="alert".*Schrijven &lt;mislukt&gt;/);
    assert.equal(document.activeElement, focus);
    assert.equal(state.root.scrollTop, 412);
    patchLearningDom();
    assert.equal(stack.toasts.length, 1, "dezelfde melding geeft geen tweede toast");
    state.controlError = "";
    state.controlNotice = "Opnieuw bevestigd";
    patchLearningDom();
    assert.equal(visible().length, 1, "de fouttoast verdwijnt zodra de fout weg is");
    assert.match(visible()[0].markup, /Opnieuw bevestigd/);
    assert.doesNotMatch(visible()[0].markup, /role="alert"/);
    assert.equal(document.activeElement, focus);
    assert.equal(state.root.scrollTop, 412);
    const markup = renderLearningView();
    assert.match(markup, /data-oq-feedback-stack/);
    assert.doesNotMatch(markup, /data-oq-learning-messages|oq-helper-notice|oq-helper-error/);
  } finally {
    state.controlNotice = "";
    dismissSettingsFeedback();
  }
});

test("ontbrekende lokale bannercontainer vraagt de bestaande volledige renderfallback", () => {
  state.root = { querySelector: () => null };
  assert.equal(patchLearningDom(), false);
});

for (const outcome of ["stale cache", "external change", "local write", "unchanged"]) {
  test(`frequency exclusion scope confirmation checks live controller values: ${outcome}`, async (t) => {
    state.root = {};
    const values = {
      hp1ExcludeScope: "Off", hp1ExcludeMinHz: 1, hp1ExcludeMaxHz: outcome === "stale cache" ? 20 : 110,
      dayMaxHz: 90, silentMaxHz: 65, hp1AutomaticFrequencies: "25,30|25,30",
    };
    state.entities = Object.fromEntries(Object.entries(values).map(([field, value]) => [field, { value }]));
    let reads = 0;
    t.mock.method(globalThis, "fetch", async (url, options) => {
      assert.equal(url, "/openquatt/entities");
      reads += 1;
      const payload = await bulkResponse(options.body).json();
      payload.entities.hp1ExcludeMaxHz.value = outcome === "external change" && reads === 2 ? 109 : 110;
      return response(payload);
    });
    const action = confirmFrequencyExclusionChange("hp1", { Scope: "Always" }, {});
    await new Promise(setImmediate);
    assert.ok(renderPendingConfirmation());
    if (outcome === "local write") {
      startEntityWriteAction("test-local-write");
      state.busyAction = "";
    }
    assert.equal(resolveConfirmation(outcome !== "stale cache"), true);
    assert.equal(await action, outcome === "unchanged");
    assert.equal(reads, outcome === "stale cache" ? 1 : 2);
    if (outcome === "external change" || outcome === "local write") assert.match(state.controlError, /ondertussen gewijzigd/);
  });
}

test("ODU power-cycle confirmation requires the same incident, firmware boot and a readable status", async (t) => {
  const { incidentMonitoringSnapshot, incidentMonitoringError, incidentMonitoringFailureCount,
    incidentAction, controlError, root, deviceReconnectMode } = state;
  t.after(() => {
    resolveConfirmation(false);
    Object.assign(state, { incidentMonitoringSnapshot, incidentMonitoringError, incidentMonitoringFailureCount,
      incidentAction, controlError, root, deviceReconnectMode });
  });
  state.root = {};
  state.deviceReconnectMode = "";
  state.incidentAction = null;
  state.incidentMonitoringError = "";
  state.incidentMonitoringFailureCount = 0;
  const incident = {
    id: "195", latched: true, recoveryCondition: "confirmed_odu_power_cycle",
    occurrenceCount: 1, firstSeenMs: 2000, lastSeenMs: 4000,
  };
  const snapshot = {
    actionCsrfToken: "same-boot", heatPumps: [{ index: 1, powerCycleConfirmationRevision: 7, incidents: [incident] }],
  };
  const launcher = { dataset: { oqHpIndex: "1" } };
  state.incidentMonitoringSnapshot = snapshot;
  const fetchRequest = t.mock.method(globalThis, "fetch", async () => { assert.fail("stale confirmation posted"); });
  assert.equal(handleNamedButtonAction("confirm-hp-power-cycle", launcher), true);
  assert.ok(renderPendingConfirmation());
  state.incidentMonitoringSnapshot = {
    ...snapshot, heatPumps: [{ ...snapshot.heatPumps[0], powerCycleConfirmationRevision: 8 }],
  };
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  assert.ok(state.controlError.includes("HP1"));
  state.incidentMonitoringSnapshot = snapshot;
  assert.equal(handleNamedButtonAction("confirm-hp-power-cycle", launcher), true);
  assert.ok(renderPendingConfirmation());
  state.incidentMonitoringSnapshot = { ...snapshot, actionCsrfToken: "new-boot" };
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  assert.ok(state.controlError.includes("HP1"));
  state.incidentMonitoringSnapshot = snapshot;
  assert.equal(handleNamedButtonAction("confirm-hp-power-cycle", launcher), true);
  assert.ok(renderPendingConfirmation());
  state.incidentMonitoringFailureCount = 1;
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  assert.equal(handleNamedButtonAction("confirm-hp-power-cycle", launcher), true);
  assert.equal(renderPendingConfirmation(), "");
  state.incidentMonitoringFailureCount = 0;
  state.incidentMonitoringSnapshot = { ...snapshot, heatPumps: [{ index: 1, incidents: [incident] }] };
  assert.equal(handleNamedButtonAction("confirm-hp-power-cycle", launcher), true);
  assert.equal(renderPendingConfirmation(), "");
  assert.equal(fetchRequest.mock.callCount(), 0);
});
