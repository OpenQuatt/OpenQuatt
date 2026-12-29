import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import vm from "node:vm";
import test from "node:test";
import { ENTITY_DEFS } from "../js/src/core/config.js";
globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
const { state } = await import("../js/src/core/state.js");
const { getInitialSettingsReadyKeys, isInitialSettingsReady } = await import("../js/src/core/entity-sync.js");

test("default preview supplies every installation readiness value", async () => {
  const window = {
    crypto: globalThis.crypto,
    location: { href: "http://localhost/dev.html?view=settings&section=installation", search: "?view=settings&section=installation" },
    addEventListener() {}, dispatchEvent() {}, setInterval() {}, setTimeout() {},
    localStorage: { getItem() { return null; }, setItem() {} },
  };
  const context = { window, document: { querySelector() { return null; }, querySelectorAll() { return []; } }, URL, URLSearchParams, CustomEvent: class {}, console };
  for (const file of ["mock-scenarios.js", "mock-incident-scenarios.js", "mock-entity-defs.js", "mock-fixtures.js", "mock-device.js"]) {
    vm.runInNewContext(await readFile(new URL(`../js/${file}`, import.meta.url), "utf8"), context, { filename: file });
  }
  const previous = { appView: state.appView, settingsGroup: state.settingsGroup, entities: state.entities };
  try {
    state.appView = "settings";
    state.settingsGroup = "installation";
    const keys = getInitialSettingsReadyKeys();
    const body = new URLSearchParams({ detail: "all", entities: keys.map((key) => [key, ENTITY_DEFS[key].domain, ENTITY_DEFS[key].name].join("\t")).join("\n") });
    const response = await window.fetch("/openquatt/entities", { method: "POST", body: body.toString() });
    const payload = await response.json();
    state.entities = payload.entities;
    assert.deepEqual(Array.from(payload.missing), []);
    assert.equal(state.entities.otbConnectionState.value, "ot_verified");
    assert.equal(isInitialSettingsReady(), true, "preview must not exhaust the five-second readiness fallback");
  } finally {
    Object.assign(state, previous);
  }
});

async function loadPreviewMock(search) {
  const window = {
    crypto: globalThis.crypto,
    location: { href: `http://localhost/dev.html${search}`, search },
    addEventListener() {}, dispatchEvent() {}, setInterval() {}, setTimeout() {},
    localStorage: { getItem() { return null; }, setItem() {} },
  };
  const context = { window, document: { querySelector() { return null; }, querySelectorAll() { return []; } }, URL, URLSearchParams, TextEncoder, Event: class {}, CustomEvent: class {}, console };
  for (const file of ["mock-scenarios.js", "mock-incident-scenarios.js", "mock-entity-defs.js", "mock-fixtures.js", "mock-device.js"]) {
    vm.runInNewContext(await readFile(new URL(`../js/${file}`, import.meta.url), "utf8"), context, { filename: file });
  }
  return window;
}

async function readPerformancePromptHandled(window) {
  const definition = ENTITY_DEFS.performanceTelemetryPromptHandled;
  const body = new URLSearchParams({ detail: "all", entities: ["performanceTelemetryPromptHandled", definition.domain, definition.name].join("\t") });
  const response = await window.fetch("/openquatt/entities", { method: "POST", body: body.toString() });
  return (await response.json()).entities.performanceTelemetryPromptHandled.value;
}

test("demo does not invite visitors to share performance data unless requested", async () => {
  assert.equal(await readPerformancePromptHandled(await loadPreviewMock("?view=overview")), true);
  assert.equal(await readPerformancePromptHandled(await loadPreviewMock("?view=overview&performancePrompt=1")), false);
});

test("preview toont Flowpad en houdt de fysieke flowbron gelijk bij een bronwissel", async () => {
  const window = await loadPreviewMock("?view=settings&section=integrations");
  const entities = ["qFlowPath", "qFlowSource"].map((key) => [key, ENTITY_DEFS[key].domain, ENTITY_DEFS[key].name].join("\t")).join("\n");
  const body = new URLSearchParams({ detail: "all", entities }).toString();
  for (const option of ["Auto", "Local", "Outdoor unit", "Emergency pump curve"]) {
    if (option !== "Auto") await window.fetch(`/select/Q%20Flow%20Path/set?option=${encodeURIComponent(option)}`, { method: "POST" });
    const read = await window.fetch("/openquatt/entities", { method: "POST", body });
    const { qFlowPath, qFlowSource } = (await read.json()).entities;
    assert.ok(qFlowPath.option.includes(option));
    assert.equal(qFlowPath.value, option === "Emergency pump curve" ? "Outdoor unit" : option);
    assert.equal(qFlowSource.value, qFlowPath.value);
  }
});

test("preview bevestigt beide PT1000-schakelstanden met hetzelfde formaat als de firmware", async () => {
  const window = await loadPreviewMock("?view=settings&section=integrations");
  const definition = ENTITY_DEFS.pt1000IgnoreFaults;
  const body = new URLSearchParams({ detail: "all", entities: ["pt1000IgnoreFaults", definition.domain, definition.name].join("\t") });
  for (const [action, expected] of [["turn_on", true], ["turn_off", false]]) {
    const write = await window.fetch(`/switch/PT1000%20Ignore%20Faults/${action}`, { method: "POST" });
    assert.equal(write.ok, true);
    const read = await window.fetch("/openquatt/entities", { method: "POST", body: body.toString() });
    const entity = (await read.json()).entities.pt1000IgnoreFaults;
    assert.equal(entity.value, expected);
    assert.equal(entity.state, expected ? "ON" : "OFF");
  }
});

for (const installation of ["single", "duo"]) {
  test(`Q ${installation} BLE validates CSRF, revision and humidity and keeps the room selection independent`, async () => {
    const window = await loadPreviewMock("?view=settings");
    const selector = {};
    const controls = {
      querySelector: key => key === '[data-oq-dev-control="installation"]' ? selector : null,
      querySelectorAll: () => [],
    };
    window.__OQ_DEV_CONTROLS__.bind({ querySelector: () => controls });
    selector.value = installation;
    selector.onchange();
    assert.equal(window.__OQ_DEV_META.installation, installation);
    const readSelectors = async () => {
      const keys = ["roomTempSource", "coolingDewPointSource"];
      const body = new URLSearchParams({ detail: "all", entities: keys.map(key =>
        [key, ENTITY_DEFS[key].domain, ENTITY_DEFS[key].name].join("\t")).join("\n") });
      return (await (await window.fetch("/openquatt/entities", { method: "POST", body })).json()).entities;
    };
    const selectors = await readSelectors();
    assert.ok(selectors.roomTempSource.option.includes("BLE"));
    assert.ok(selectors.coolingDewPointSource.option.includes("BLE"));
    const status = async () => (await window.fetch("/openquatt/ble/status")).json();
    const initial = await status();
    assert.equal(initial.enabled, false);
    assert.equal(initial.driver_error, false);
    let revision = initial.revision;
    const post = (path, values) => window.fetch("/openquatt/ble/" + path, { method: "POST",
      body: new URLSearchParams({ csrf_token: initial.csrf_token, revision, ...values }) });
    assert.equal((await post("save", { action: "enable", enabled: 1, csrf_token: "" })).status, 403);
    assert.equal((await post("save", { action: "enable", enabled: 1, revision: 0 })).status, 409);
    revision = (await (await post("save", { action: "enable", enabled: 1 })).json()).revision;
    assert.equal((await post("scan", { active: 1 })).status, 202);
    const devices = (await status()).discovered;
    const save = (device, useDew) => post("save", { action: "upsert", mac: device.mac, protocol: device.protocol,
      name: device.name, use_dew_point: useDew });
    const thermometer = devices.find(device => device.humidity_pct == null);
    assert.equal((await save(thermometer, 1)).status, 400);
    revision = (await (await save(thermometer, 0)).json()).revision;
    revision = (await (await post("save", { action: "room", mac: thermometer.mac })).json()).revision;
    for (const sensor of devices.filter(device => device.humidity_pct != null)) {
      revision = (await (await save(sensor, 1)).json()).revision;
    }
    const saved = await status();
    assert.equal(saved.room_mac, thermometer.mac);
    assert.equal(saved.required_count, 2);
    assert.equal(saved.dew_point_c, 13);
    assert.deepEqual(await readSelectors(), selectors);
    revision = (await (await post("save", { action: "enable", enabled: 0 })).json()).revision;
    assert.equal((await status()).dew_valid, false);
    assert.equal((await status()).dew_required, true);
    await post("save", { action: "remove", mac: thermometer.mac });
    assert.equal((await status()).room_mac, "");
  });
}
