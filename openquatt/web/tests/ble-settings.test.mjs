import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null } };
const { state } = await import("../js/src/core/state.js");
const { bleChangeConfirmed, bleSensorName, bleSourceReading, renderBleModal, renderBleReadings, renderBleSettings } = await import("../js/src/settings/ble.js");

test("BLE reads pause for firmware updates and hide stale readings until recovery", async t => {
  let Settings, timer, calls = 0;
  const previous = { document: globalThis.document, customElements: globalThis.customElements };
  const hostWindow = globalThis.window;
  const busy = state.updateInstallBusy;
  const quiet = state.firmwareOtaQuietUntil;
  t.after(() => {
    Object.assign(globalThis, previous, { window: hostWindow });
    state.updateInstallBusy = busy;
    state.firmwareOtaQuietUntil = quiet;
  });
  globalThis.document = { hidden: false, addEventListener() {}, removeEventListener() {} };
  globalThis.customElements = { get() {}, define(_tag, ctor) { Settings = ctor; } };
  globalThis.window = { ...hostWindow, location: { pathname: "/" }, setTimeout, clearTimeout };
  t.mock.method(globalThis, "setTimeout", fn => { timer = fn; });
  t.mock.method(globalThis, "fetch", async () => {
    if (++calls === 2) throw new Error("offline");
    return { ok: true, json: async () => ({ revision: 1, enabled: true, ready: true, room_mac: "01",
      sensors: [{ mac: "01", name: "Kamer", temperature_c: 20 }], discovered: [] }) };
  });
  await import("../js/src/settings/ble.js?polling");
  const view = new Settings();
  view.dataset = { context: "room" };
  state.updateInstallBusy = true;
  view.connectedCallback();
  await timer();
  state.updateInstallBusy = false;
  state.firmwareOtaQuietUntil = Date.now() + 10000;
  await timer();
  assert.equal(calls, 0);
  state.firmwareOtaQuietUntil = 0;
  await timer();
  assert.match(view.innerHTML, /20 °C/);
  await timer();
  assert.doesNotMatch(view.innerHTML, /20 °C/);
  await timer();
  assert.match(view.innerHTML, /20 °C/);
  view.disconnectedCallback();
});

test("a previous storage error cannot end a pending save retry", async t => {
  let Settings, timer;
  const previous = { document: globalThis.document, customElements: globalThis.customElements, window };
  t.after(() => Object.assign(globalThis, previous));
  globalThis.document = { hidden: false, addEventListener() {}, removeEventListener() {} };
  globalThis.customElements = { get() {}, define(_tag, ctor) { Settings = ctor; } };
  globalThis.window = { ...window, location: { pathname: "/" }, setTimeout, clearTimeout };
  t.mock.method(globalThis, "setTimeout", fn => { timer = fn; });
  const failed = { revision: 5, csrf_token: "test", sensors: [], discovered: [], storage_error: true, enabled: false };
  const replies = [failed, { ok: true, revision: 6, pending: true }, { ...failed, pending: true },
    { ...failed, revision: 6, pending: false, storage_error: false, enabled: true }];
  const methods = [];
  t.mock.method(globalThis, "fetch", async (_url, options) => {
    methods.push(options.method);
    return { ok: true, json: async () => replies.shift() };
  });
  await import("../js/src/settings/ble.js?retry");
  const view = new Settings();
  const message = {};
  const nodes = {
    "[data-ble-body]": { contains: () => false, querySelectorAll: () => [] },
    "[data-ble-editor]": { replaceChildren() {}, querySelectorAll: () => [] },
    "[data-ble-message]": message,
  };
  view.dataset = { context: "modal" };
  view.closest = () => null;
  view.getRootNode = () => ({});
  view.querySelector = selector => nodes[selector];
  view.connectedCallback();
  try {
    await timer();
    assert.equal(message.textContent, "Opslaan mislukt.");
    view.changeAction({ target: { dataset: { ble: "enable" }, checked: true } });
    await new Promise(resolve => setImmediate(resolve));
    await timer();
    assert.equal(message.textContent, "Opslaan…");
    await timer();
    assert.deepEqual(methods, ["GET", "POST", "GET", "GET"]);
    assert.equal(message.textContent, "Opgeslagen.");
  } finally {
    view.disconnectedCallback();
    await Promise.resolve();
  }
});

test("the BLE editor locks both inputs until readback and retains the draft on failure", async t => {
  let Settings, timer;
  const previous = { document: globalThis.document, customElements: globalThis.customElements, window };
  t.after(() => Object.assign(globalThis, previous));
  globalThis.document = { hidden: false, addEventListener() {}, removeEventListener() {} };
  globalThis.customElements = { get() {}, define(_tag, ctor) { Settings = ctor; } };
  globalThis.window = { ...window, location: { pathname: "/" }, setTimeout, clearTimeout };
  t.mock.method(globalThis, "setTimeout", fn => { timer = fn; });
  const sensor = { name: "Garage", mac: "DA:11:22:33:44:01", protocol: "bthome", dew_point_c: 6, use_dew_point: false };
  const status = { revision: 3, csrf_token: "test", sensors: [sensor], discovered: [], enabled: true, ready: true };
  const ack = { ok: true, revision: 4, pending: true };
  const replies = [status, ack, { ...status, pending: true }, { ...status, storage_error: true }, ack,
    { ...status, revision: 4, sensors: [{ ...sensor, name: "Hal", use_dew_point: true }] }];
  const writes = [];
  t.mock.method(globalThis, "fetch", async (_url, options) => {
    if (options.method === "POST") writes.push(Object.fromEntries(options.body));
    return { ok: true, json: async () => replies.shift() };
  });
  await import("../js/src/settings/ble.js?lock");
  const view = new Settings();
  const name = { name: "bluetooth-sensor-name", type: "text", focus() {} };
  const dew = { name: "bluetooth-required-dew-point", type: "checkbox", dataset: {} };
  const area = { replaceChildren() {}, querySelectorAll: selector => selector === "input" && !area.hidden ? [name, dew] : [] };
  const nodes = {
    "[data-ble-body]": { contains: () => false, querySelectorAll: () => [] },
    "[data-ble-editor]": area,
    "[data-ble-message]": {},
    'input[name="bluetooth-sensor-name"]': name,
  };
  view.dataset = { context: "modal" };
  view.closest = () => null;
  view.getRootNode = () => ({});
  view.querySelector = selector => nodes[selector];
  view.querySelectorAll = () => [];
  const click = ble => view.clickAction({ target: { closest: () => ({ dataset: { ble, mac: sensor.mac } }) } });
  const locked = value => assert.deepEqual([name.disabled, dew.disabled], [value, value]);
  view.connectedCallback();
  try {
    await timer();
    click("edit");
    locked(false);
    view.oninput({ target: { ...name, value: "Hal" } });
    view.changeAction({ target: { ...dew, checked: true } });
    click("save");
    locked(true);
    await new Promise(resolve => setImmediate(resolve));
    await timer();
    locked(true);
    await timer();
    locked(false);
    assert.equal(area.hidden, false);
    click("save");
    await new Promise(resolve => setImmediate(resolve));
    await timer();
    assert.equal(area.hidden, true);
    assert.equal(writes[0].name, "Hal");
    assert.equal(writes[0].use_dew_point, "1");
    assert.deepEqual(writes[0], writes[1]);
  } finally {
    view.disconnectedCallback();
    await Promise.resolve();
  }
});

test("only unreadable storage offers a reset and only verified empty settings confirm it", () => {
  const status = { revision: 4, storage_unknown: false, storage_error: false, pending: false,
    enabled: false, room_mac: "", sensors: [], discovered: [] };
  assert.doesNotMatch(renderBleReadings({ ...status, storage_error: true }), /data-ble="reset"/);
  const broken = { ...status, storage_unknown: true, storage_error: true };
  assert.match(renderBleReadings(broken, true), /<details>.*Koeling kan weer starten[\s\S]*data-ble="reset"[^>]*disabled/);
  assert.doesNotMatch(renderBleReadings(broken, false), /data-ble="(?:enable|scan|room-picker)"/);
  const confirm = change => bleChangeConfirmed({ ...status, ...change }, { action: "reset" }, 4);
  assert.equal(confirm({}), true);
  for (const change of [{ pending: true }, { revision: 3 }, { storage_unknown: true }, { storage_error: true },
    { storage_unknown: undefined }, { enabled: true }, { room_mac: "01" }, { sensors: [{ mac: "01" }] }]) {
    assert.equal(confirm(change), false);
  }
});

test("only firmware advertising BLE gets the management section", () => {
  state.entities = { roomTempSource: { option: ["MQTT"] } };
  assert.equal(renderBleSettings(), "");
  state.entities.coolingDewPointSource = { options: ["Auto", "BLE"] };
  assert.match(renderBleSettings(), /class="oq-settings-section"/);
  assert.match(renderBleSettings(), /class="oq-settings-quickstart-status-row oq-settings-mqtt-status-row"/);
  assert.match(renderBleSettings(), /data-oq-action="open-bluetooth-modal">Aanpassen/);
  assert.doesNotMatch(renderBleSettings(), /data-context="modal"/);
  assert.match(renderBleModal(), /role="dialog".*aria-modal="true"/);
  assert.match(renderBleModal(), /class="[^"]*oq-helper-modal--scrollable[^"]*"/);
  assert.match(renderBleModal(), /data-context="modal"/);
  for (const html of [renderBleSettings(), renderBleModal()]) {
    assert.match(html, /Meet de kamertemperatuur en bewaak het dauwpunt tijdens het koelen/);
    assert.doesNotMatch(html, /BTHome|ATC1441|PVVX|Xiaomi|LYWSD03MMC|Sensorselectie/);
  }
  assert.match(renderBleModal(), /href="https:\/\/openquatt\.github\.io\/OpenQuatt\/web-app\/bluetooth\.html#ondersteunde-bluetooth-sensoren" target="_blank" rel="noreferrer">Ondersteunde sensoren/);
});

test("the Bluetooth dialog gives guidance only where the corresponding action is available", t => {
  const previous = state.entities;
  t.after(() => { state.entities = previous; });
  state.entities = { roomTempSource: { value: "MQTT", option: ["MQTT", "BLE"] } };
  const status = { enabled: true, ready: true, sensors: [], discovered: [], max_sensors: 8 };
  const render = () => renderBleReadings(status, false, false);
  assert.match(render(), /kort verbinding maken met sensoren in de buurt[\s\S]*data-ble="scan"/);
  assert.match(render(), /id="ble-scan-hint"[\s\S]*data-ble="scan"[^>]*aria-describedby="ble-scan-hint"/);
  assert.doesNotMatch(render(), /oq-ble-table|via het menu|Sensorselectie/);
  const sensor = { mac: "DA:11:22:33:44:01", name: "Zolder", temperature_c: 18 };
  status.sensors.push(sensor);
  const html = render();
  assert.match(html, /<h3>Gekoppelde sensoren \(1\)<\/h3>/);
  assert.doesNotMatch(html, /oq-ble-group|Sensorselectie/);
  assert.match(html, /data-ble-live="room"><\/strong>[\s\S]*Sensor kiezen/);
  assert.match(html, /Kies sensoren via het menu/);
  assert.doesNotMatch(bleSourceReading(status, "dew").detail, /⋯/);
  status.room_mac = sensor.mac;
  assert.match(render(), /Kies Bluetooth bij Sensorselectie/);
  state.entities.roomTempSource.value = "BLE";
  assert.doesNotMatch(render(), /Sensorselectie/);
  state.entities.roomTempSource.value = undefined;
  assert.doesNotMatch(render(), /Sensorselectie/);
  state.entities.roomTempSource.value = "MQTT";
  sensor.temperature_c = null;
  sensor.age_s = 350;
  assert.match(render(), /data-ble-live="roomStatus">Meting verlopen/);
  assert.doesNotMatch(render(), /Sensorselectie/);
  status.enabled = false;
  assert.doesNotMatch(render(), /via het menu|Sensorselectie/);
});

test("the first scan keeps its status visible without empty columns or a paired group", () => {
  const status = { enabled: true, ready: true, sensors: [], discovered: [], max_sensors: 8 };
  for (const scanning of [true, false]) {
    const html = renderBleReadings({ ...status, scanning }, false, true);
    assert.equal(html.match(/role="status"/g)?.length, 1);
    assert.match(html, scanning ? /Zoeken naar sensoren…/ : /Geen nieuwe sensoren gevonden/);
    assert.doesNotMatch(html, /oq-ble-table-head|Gekoppelde sensoren|oq-ble-row/);
  }
});

test("the room button escapes the alias in both labels and keeps a zero reading", () => {
  const sensor = { mac: "DA:11:22:33:44:01", name: 'Hal "A" & <B>', temperature_c: 0, age_s: 0 };
  const status = { enabled: true, ready: true, sensors: [sensor], room_mac: sensor.mac, discovered: [] };
  const html = renderBleReadings(status, false, false);
  assert.match(html, /data-ble-live="room">0 °C/);
  assert.ok(html.includes('aria-label="Sensor voor kamertemperatuur wijzigen (Hal &quot;A&quot; &amp; &lt;B&gt;)"'));
  assert.ok(html.includes("<span>Hal &quot;A&quot; &amp; &lt;B&gt;</span>"));
  assert.doesNotMatch(html, /<B>/);
});

test("the shared measurement cells distinguish zero, stale and missing readings", () => {
  const found = { mac: "DA:11:22:33:44:01", name: "Garage", temperature_c: 0, humidity_pct: 0, age_s: 0 };
  const stale = { mac: "DA:11:22:33:44:02", name: "Zolder", age_s: 312 };
  const missing = { mac: "DA:11:22:33:44:03", name: "Badkamer" };
  const status = { enabled: true, ready: true, sensors: [stale, missing], discovered: [found], max_sensors: 8 };
  const markup = renderBleReadings(status, false, false);
  const cells = sensor => markup.split('data-ble-sensor-reading="' + sensor.mac + '">')[1].split("</div>")[0];
  const olderPair = renderBleReadings({ ...status, discovered: [{ ...found, dew_point_c: 3, age_s: 2, pair_age_s: 80 }] }, false, true);
  assert.match(olderPair, /3 °C · 1 min 20 s geleden/);
  assert.match(cells(found), /Temp\.<\/span><span>0 °C/);
  assert.match(cells(found), /Vocht<\/span><span>0 %/);
  assert.match(cells(found), /Dauwpunt<\/span><span>—/);
  assert.match(cells(found), /Laatste meting<\/span><span>0 s geleden/);
  assert.match(cells(stale), /Meting verlopen · 5 min 12 s geleden/);
  assert.match(cells(missing), /Nog geen meting/);
});

test("degraded dew coverage, disabled reception and untrusted names have distinct safe output", () => {
  const sensor = { mac: "DA:11:22:33:44:01", name: '<img src=x onerror="bad()">', protocol: "bthome_v2",
    use_dew_point: true, dew_point_c: 6 };
  const stale = { mac: "DA:11:22:33:44:02", name: "Zolder", use_dew_point: true, dew_point_c: null, pair_age_s: 312 };
  const status = { enabled: true, ready: true, room_mac: sensor.mac, dew_required: true, dew_valid: true,
    dew_max_mac: sensor.mac, dew_point_c: 6, valid_count: 1, required_count: 2, max_sensors: 8,
    sensors: [sensor, stale], discovered: [] };
  const partial = renderBleReadings(status, false, false);
  assert.match(partial, /data-ble-live="dew">6 °C/);
  assert.match(partial, /1 van 2 meetparen geldig/);
  assert.doesNotMatch(partial, /<img/);
  assert.match(partial, /&lt;img/);
  assert.match(renderBleReadings({ ...status, enabled: false }, false, false), /Ontvangst uit/);
  assert.match(renderBleReadings({ ...status, ready: false }, false, false), /Ontvanger niet gereed/);
  const failed = { ...status, driver_error: true, ready: false, enabled: false };
  assert.match(renderBleReadings(failed, false, false), /Ontvangerfout/);
  assert.doesNotMatch(renderBleReadings(failed, false, false), /Ontvangst uit/);
  assert.match(bleSourceReading(failed, "room").detail, /Herstart de controller/);
  assert.doesNotMatch(renderBleReadings({ ...status, dew_required: false }, false, false), /1 van 2/);
});

test("the room picker opens above the flat measurement list and keeps related actions local", () => {
  const room = { mac: "DA:11:22:33:44:01", name: "Werkkamer", use_dew_point: true, temperature_c: 19.4, age_s: 5 };
  const other = { mac: "DA:11:22:33:44:02", name: "Garage", temperature_c: null, age_s: 312 };
  const status = { enabled: true, ready: true, room_mac: room.mac, sensors: [other, room],
    discovered: [], max_sensors: 8, dew_required: true, dew_valid: false, valid_count: 0, required_count: 1 };
  const html = renderBleReadings(status, false, false);
  const roomValue = html.match(/<div class="oq-ble-room-value">([\s\S]*?)<\/div>/)?.[1];
  assert.match(roomValue, /<strong data-ble-live="room">19,4 °C<\/strong>\s*<button/);
  assert.match(roomValue, /data-ble="room-picker"[\s\S]*aria-label="Sensor voor kamertemperatuur wijzigen \(Werkkamer\)"[\s\S]*aria-expanded="false"/);
  assert.match(roomValue, /<span>Werkkamer<\/span><span aria-hidden="true">▾<\/span>/);
  assert.doesNotMatch(html, /data-ble="room-back"|<select/);
  assert.match(html, /aria-label="Werkkamer bewerken"/);
  assert.match(html, /Meting verlopen · 5 min 12 s geleden/);
  assert.match(html, /Actuele metingen · 1 van 2/);
  assert.match(html, /data-ble-live="room">19,4 °C/);
  const open = renderBleReadings(status, false, false, true, false, true);
  assert.doesNotMatch(open, /oq-ble-role|<select/);
  assert.match(open, /data-ble="room-picker"[\s\S]*aria-expanded="true" aria-controls="oq-ble-room-picker"/);
  assert.match(open, /<section id="oq-ble-room-picker"/);
  assert.match(open, /data-ble="room-back"[^>]*>Terug/);
  assert.match(open, /data-ble="room" data-mac=""[^>]*>Wis keuze/);
  assert.match(open, /data-mac="DA:11:22:33:44:01"[^>]*aria-current="true"[^>]*>\s*<span><strong>Werkkamer<\/strong><small>Huidige keuze/);
  assert.ok(open.indexOf("Huidige keuze") < open.indexOf("Sensoren zoeken"));
  const locked = renderBleReadings(status, true, false, true, false, true);
  assert.match(locked, /data-ble="room" data-mac="DA:11:22:33:44:01"[^>]*disabled/);
  assert.doesNotMatch(locked, /data-ble="room-back"[^>]*disabled/);
  const none = renderBleReadings({ ...status, room_mac: "" }, false, false, true, false, true);
  assert.match(none, /<span>Sensor kiezen<\/span><span aria-hidden="true">▾<\/span>/);
  assert.doesNotMatch(none, /Wis keuze|aria-current="true"/);
});

test("assignment markers follow the configured roles and survive missing dew readings", () => {
  const room = { mac: "DA:11:22:33:44:01", name: "Werkkamer", temperature_c: 19.4, dew_point_c: 6 };
  const dew = { mac: "DA:11:22:33:44:02", name: "Zolder", use_dew_point: true, dew_point_c: null };
  const status = { enabled: true, ready: true, room_mac: room.mac, sensors: [room, dew], discovered: [] };
  const html = renderBleReadings(status, false, false);
  assert.match(html, /Temp\.<\/span><span>19,4 °C<\/span> <span role="img" aria-label="Sensor voor kamertemperatuur"/);
  assert.doesNotMatch(html, /(?:Werkkamer|Zolder) <span role="img"/);
  assert.match(html, /Dauwpunt<\/span><span>6 °C<\/span><\/span>/);
  for (const readings of [true, false]) {
    assert.match(renderBleReadings(status, false, false, readings),
      /data-ble-cell>\s*<span class="oq-ble-cell-label">Dauwpunt<\/span><span>—<\/span> <span role="img" aria-label="Toegewezen aan dauwpuntbewaking"/);
  }
  const unavailable = renderBleReadings({ ...status, sensors: [{ ...room, temperature_c: null }, dew] }, false, false);
  assert.match(unavailable,
    /data-ble-cell>\s*<span class="oq-ble-cell-label">Temp\.<\/span><span>—<\/span> <span role="img" aria-label="Sensor voor kamertemperatuur"/);
});

test("search has one status inside the measurement list and adds only new discoveries", () => {
  const stored = { mac: "DA:11:22:33:44:01", name: "Werkkamer" };
  const discovered = { mac: "DA:11:22:33:44:02", name: "Garage" };
  const status = { enabled: true, ready: true, sensors: [stored], discovered: [stored, discovered], max_sensors: 8 };
  const markup = renderBleReadings({ ...status, scanning: true }, false, true);
  assert.equal(markup.match(/role="status"/g)?.length, 1);
  assert.match(markup, /Zoeken naar sensoren… 1 gevonden/);
  assert.equal(markup.match(/data-ble="add"/g)?.length, 1);
  assert.ok(markup.indexOf("data-ble-search-status") < markup.indexOf('data-ble="add"'));
  assert.ok(markup.indexOf('data-ble="add"') < markup.indexOf('data-ble="edit"'));
  const combined = renderBleReadings(status, false, true);
  assert.match(combined, /Gevonden · 1/);
  assert.match(combined, /Gekoppelde sensoren \(1\)/);
  assert.equal(combined.match(/class="oq-ble-table-head"/g)?.length, 1);
  assert.equal(combined.match(/class="oq-ble-row"/g)?.length, 2);
  assert.equal(combined.match(/data-ble-sensor-reading=/g)?.length, 2);
  assert.equal(combined.match(/data-ble-cell>/g)?.length, 8);
  assert.match(renderBleReadings(status, false, true, true, true), /Gevonden · 1 · Zoeken gestopt\./);
  assert.match(renderBleReadings({ ...status, discovered: [] }, false, true), /Geen nieuwe sensoren gevonden\./);
  assert.match(renderBleReadings(status, true, false, false, false, false, "0"), /Gevonden · 1 · Zoeken wordt gestopt…/);
});

test("discovery names are escaped and a local alias stays authoritative", () => {
  const sensor = { mac: "DA:11:22:33:44:01", advertised_name: "<script>", protocol: "bthome_v2" };
  assert.equal(bleSensorName(sensor), "<script>");
  assert.equal(bleSensorName({ ...sensor, name: "Werkkamer" }), "Werkkamer");
  assert.equal(bleSensorName({ ...sensor, advertised_name: "" }), "Sensor …44:01");
  const status = { enabled: true, ready: true, sensors: [], discovered: [sensor], max_sensors: 8 };
  assert.match(renderBleReadings(status, false, true), /&lt;script&gt;/);
  assert.doesNotMatch(renderBleReadings(status, false, true), /<script>/);
});

test("saved and discovered sensors show the received signal under the name when available", () => {
  const saved = { mac: "DA:11:22:33:44:01", name: "Werkkamer", rssi_dbm: -67 };
  const found = { mac: "DA:11:22:33:44:02", name: "Garage", rssi_dbm: -82 };
  const missing = { mac: "DA:11:22:33:44:03", name: "Zolder", rssi_dbm: null };
  const status = { enabled: true, ready: true, sensors: [saved, missing], discovered: [found], max_sensors: 8 };
  const markup = renderBleReadings(status, false, true);
  assert.match(markup, /<strong>Werkkamer<\/strong>\s*<small[^>]+data-ble-signal[^>]*>\s*<svg[^>]+aria-hidden="true"[^>]*>.*?<\/svg><span>-67 dBm<\/span>/);
  assert.match(markup, /<strong>Garage<\/strong>\s*<small[^>]+data-ble-signal[^>]*>\s*<svg[^>]+aria-hidden="true"[^>]*>.*?<\/svg><span>-82 dBm<\/span>/);
  assert.match(markup, /<strong>Zolder<\/strong>\s*<small[^>]+data-ble-signal[^>]* hidden>/);
  assert.doesNotMatch(renderBleReadings(status, false, true, false), /-\d+ dBm/);
});

test("available measurements retain the highest dew point with partial coverage", () => {
  const room = { mac: "DA:11:22:33:44:01", name: "Werkkamer", temperature_c: 19.4, age_s: 5 };
  const dew = { mac: "DA:11:22:33:44:02", name: "Bijkeuken", dew_point_c: 6, pair_age_s: 12 };
  const status = { enabled: true, ready: true, sensors: [room, dew], room_mac: room.mac, dew_required: true,
    dew_valid: true, dew_max_mac: dew.mac, dew_point_c: 6, valid_count: 2, required_count: 2 };
  assert.deepEqual(bleSourceReading(status, "room"), { value: "19,4 °C", detail: "Werkkamer", age: 5 });
  assert.deepEqual(bleSourceReading(status, "dew"), { value: "6 °C", detail: "Bijkeuken", age: 12 });
  assert.deepEqual(bleSourceReading({ ...status, sensors: [{ ...room, temperature_c: null, age_s: 312 }] }, "room"), {
    detail: "Werkkamer · Meting verlopen · 5 min 12 s geleden",
  });
  assert.deepEqual(bleSourceReading({ ...status, valid_count: 1 }, "dew"), {
    value: "6 °C", detail: "Bijkeuken · 1 van 2 meetparen geldig", age: 12,
  });
  const unavailable = bleSourceReading({ ...status, dew_valid: false, dew_point_c: null, valid_count: 0 }, "dew");
  assert.equal(unavailable.value, undefined);
  assert.match(unavailable.detail, /Dauwpunt via Bluetooth niet beschikbaar · 0 van 2/);
});

test("save confirmation requires the stored configuration at the expected revision", () => {
  const sensor = { mac: "DA:11:22:33:44:01", name: "Kamer", protocol: "bthome_v2", use_dew_point: true };
  const params = { ...sensor, use_dew_point: "1", action: "upsert" };
  const status = { revision: 4, sensors: [sensor] };
  assert.equal(bleChangeConfirmed(status, params, 4), true);
  assert.equal(bleChangeConfirmed({ ...status, pending: true }, params, 4), false);
  assert.equal(bleChangeConfirmed(status, params, 5), false);
  assert.equal(bleChangeConfirmed(status, { ...params, use_dew_point: "0" }, 4), false);
  assert.equal(bleChangeConfirmed(status, { action: "room", mac: sensor.mac }, 4), false);
  assert.equal(bleChangeConfirmed({ ...status, room_mac: sensor.mac }, { action: "room", mac: sensor.mac }, 4), true);
  assert.equal(bleChangeConfirmed({ ...status, room_mac: sensor.mac }, { action: "room", mac: "" }, 4), false);
  assert.equal(bleChangeConfirmed({ ...status, room_mac: "" }, { action: "room", mac: "" }, 4), true);
  assert.equal(bleChangeConfirmed(status, { action: "remove", mac: sensor.mac }, 4), false);
  assert.equal(bleChangeConfirmed({ ...status, scanning: false }, { active: "1" }, 4), false);
});
