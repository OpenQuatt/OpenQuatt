import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { location: { pathname: "/" }, setTimeout, clearTimeout };

const { buildInstallationBackupFile, collectInstallationBackup, readInstallationBackup } = await import(
  "../js/src/features/installation-backup.js"
);
const { buildSettingsBackupSnapshot, fetchSettingsBackupMqttStatus, getSettingsBackupRestoreSelection, handleStorageHistoryAction, parseSettingsBackupPayload,
  restoreSettingsBackup, setSettingsBackupRestoreSection } = await import("../js/src/features/storage-history.js");
const { exportFlowCalibrationBackup, restoreFlowCalibrationBackup } = await import("../js/src/features/flow-calibration-backup.js");
const { renderSettingsBackupSection } = await import("../js/src/settings/storage.js");
const { renderSystemModal } = await import("../js/src/features/header-status.js");
const { handleSystemAction } = await import("../js/src/features/system-actions.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");
const { state } = await import("../js/src/core/state.js");
const { handleModalKeyNavigation, syncModalFocus } = await import("../js/src/core/modal-shell.js");
const { readArchiveRestoreEpoch, restoreNativeArchive } = await import("../js/src/features/native-history-backup.js");

const epoch = Date.UTC(2026, 10, 28, 12) / 1000;
const settings = { schema_version: 3, settings: { operation: {} }, mqtt: null };
const energy = {
  schema: "openquatt.quatt_insights_daily.v1",
  source: "openquatt.energy_history_export.v1",
  days: [{ date: "2026-11-28", energy_hp_electric: 800, energy_hp_heat: 2500 }],
  hourly: [],
};
const learning = {
  schema: 1, mode: "passive", record_columns: ["start_epoch_s", "end_epoch_s"], records: [[epoch - 86400, epoch]],
};
const archiveDay = {
  schema: 1,
  date_utc: "2026-11-28",
  measurement_fields: ["end_epoch_s", "heat_context_id"],
  measurements: [[epoch, 1]],
  heat_contexts: [{ id: 1, route: "heat_pumps" }],
  weather_fields: ["fetched_epoch_s"],
  weather_hour_fields: ["outside_centi_c"],
  weather: [[epoch]],
};

test("Een volledige back-up bewaart tariefgegevens en een flow-ijklijn bij de instellingen", async () => {
  const tariffs = { version: 1, catalog: "00".repeat(468), corrections: "00".repeat(536) };
  const curve = `2-${"1".repeat(112)}`;
  const file = buildInstallationBackupFile({ ...settings, tariffs, flow_calibration: curve }, energy, null, null);
  const text = await file.text();
  const parsed = parseSettingsBackupPayload(text, "backup.json");
  assert.deepEqual(parsed.tariffs, tariffs);
  assert.equal(parsed.flow_calibration, curve);
  assert.equal(parsed.settingsIncluded, true);
  assert.throws(() => parseSettingsBackupPayload(text.replace(tariffs.corrections, "ongeldig"), "backup.json"));

  const gasDay = { date: "2026-11-28", energy_boiler_heat: 8790, cost_v1: ["0", "1200000000000", 0, 0, 0, 1000000, 34] };
  const gasHour = { date: gasDay.date, hour: 8, energy_boiler_heat: 800, hour_cost_v1: [0, 14, 2] };
  const unpricedHour = { date: gasDay.date, hour: 9, energy_boiler_heat: 700 };
  const unpricedDay = { date: "2026-11-29", energy_boiler_heat: 1500 };
  const gasFile = buildInstallationBackupFile({ ...settings, tariffs },
    { ...energy, days: [gasDay, unpricedDay], hourly: [gasHour, unpricedHour] }, null, null);
  const gas = parseSettingsBackupPayload(await gasFile.text(), "backup.json").history.energy;
  const noMeasurements = buildInstallationBackupFile({ ...settings, tariffs },
    { ...energy, days: [{ date: gasDay.date, cost_v1: gasDay.cost_v1 }] }, null, null);
  const invalid = await noMeasurements.text();
  assert.throws(() => parseSettingsBackupPayload(invalid, "backup.json"));
  assert.equal(gas.invalid, 0);
  assert.equal(gas.records[0].electricalInputWh, 0xffffffff);
  assert.equal(gas.records[0].heatpumpHeatOutputWh, 0xffffffff);
  assert.deepEqual(gas.records[0].costFields, gasDay.cost_v1);
  assert.equal(gas.records[1].electricalInputWh, 0xffffffff);
  assert.equal(gas.records[1].boilerHeatOutputWh, 1500);
  assert.equal(gas.records[1].costFields, undefined);
  assert.deepEqual(gas.hourRecords.map(({ hour, electricalInputWh, heatpumpHeatOutputWh, boilerHeatOutputWh, hourCost }) =>
    [hour, electricalInputWh, heatpumpHeatOutputWh, boilerHeatOutputWh, hourCost]), [
    [8, 0xffffffff, 0xffffffff, 800, [0, 14, 2]],
    [9, 0xffffffff, 0xffffffff, 700, undefined],
  ]);
});

test("the curve survives both backup formats and is optional in older files", async () => {
  const curve = `2-${"1".repeat(112)}`;
  const snapshot = buildSettingsBackupSnapshot(null, {}, curve);
  const combined = buildInstallationBackupFile(snapshot, null, null, null);
  assert.equal(parseSettingsBackupPayload(JSON.stringify(snapshot)).flow_calibration, curve);
  assert.equal(parseSettingsBackupPayload(await combined.text()).flow_calibration, curve);
  assert.equal(Object.hasOwn(parseSettingsBackupPayload(JSON.stringify(settings)), "flow_calibration"), false);
});

test("the curve restore waits for the controller's acknowledgement of this request", async (testContext) => {
  const curve = `2-${"2".repeat(112)}`;
  let stateValue = `;${curve}`;
  let pending = "";
  let confirm = "saved";
  let submissions = 0;
  testContext.mock.method(globalThis, "fetch", async (path, { method }) => {
    const url = new URL(path, "http://localhost");
    if (method === "POST") {
      submissions++;
      assert.equal(url.pathname, "/openquatt/flow-calibration/backup");
      const [token, payload] = url.searchParams.get("value").split(":");
      assert.match(token, /^[0-9a-f]{16}$/);
      assert.equal(payload, curve);
      pending = `${token}:${confirm};${curve}`;
      return new Response();
    }
    const value = stateValue;
    if (pending) stateValue = pending;
    pending = "";
    return Response.json({ value });
  });

  assert.equal(await exportFlowCalibrationBackup(), curve);
  await restoreFlowCalibrationBackup(curve);
  confirm = "incompatible";
  await assert.rejects(restoreFlowCalibrationBackup(curve), (error) =>
    error.message === "De ijklijn past niet bij de huidige flowconfiguratie." ||
    error.message === "The pump flow curve does not match the current flow configuration.");
  confirm = "controller";
  const missingIdentity = /herkomst|origin/;
  await assert.rejects(restoreFlowCalibrationBackup(curve), missingIdentity);
  assert.equal(submissions, 3);
  const unbound = `1-${curve.slice(34)}`;
  await assert.rejects(restoreFlowCalibrationBackup(unbound), missingIdentity);
  await assert.rejects(restoreFlowCalibrationBackup(`2-${curve.slice(34)}`));
  await assert.rejects(restoreFlowCalibrationBackup(null));
  assert.equal(submissions, 3);
  stateValue = `;${unbound}`;
  assert.equal(await exportFlowCalibrationBackup(), null);
});

function streamedEnergy(t) {
  let time = 0;
  let source;
  const deadlines = new Map();
  t.mock.method(window, "setTimeout", (callback, delay) => {
    const timer = Symbol();
    deadlines.set(timer, { time: time + delay, callback });
    return timer;
  });
  t.mock.method(window, "clearTimeout", (timer) => deadlines.delete(timer));
  t.mock.method(globalThis, "fetch", async (url, { signal }) => {
    assert.equal(url, "/energy/history/export?mode=days_and_hours");
    return new Response(new ReadableStream({ start(controller) {
      source = controller;
      signal.addEventListener("abort", () => source.error(signal.reason), { once: true });
    } }));
  });
  return {
    advance(ms) {
      const end = time + ms;
      for (const [timer, task] of [...deadlines].sort((a, b) => a[1].time - b[1].time)) {
        if (task.time > end || !deadlines.delete(timer)) continue;
        time = task.time;
        task.callback();
      }
      time = end;
    },
    async send(text) {
      source.enqueue(new TextEncoder().encode(text));
      await new Promise(setImmediate);
    },
    close() { source.close(); },
    deadlines,
  };
}

test("an active energy download can exceed the old total deadline without shortening or losing content", async (t) => {
  const stream = streamedEnergy(t);
  const signal = new AbortController().signal;
  const download = collectInstallationBackup(settings, signal, () => {}, "energy");
  const payload = JSON.stringify(energy);
  for (const part of payload.match(/.{1,50}/g)) {
    stream.advance(29000);
    await stream.send(part);
  }
  stream.close();
  const { file } = await download;
  assert.deepEqual(JSON.parse(await file.text()).energy, energy);
  assert.equal(stream.deadlines.size, 0);
});

test("an interrupted energy stream fails without a partial backup and honours cancellation", async (t) => {
  const stream = streamedEnergy(t);
  const caller = new AbortController();
  const load = () => collectInstallationBackup(settings, caller.signal, () => {}, "energy");
  const paused = assert.rejects(load(), /Energiehistorie kon niet worden opgehaald/);
  await stream.send('{"days":');
  stream.advance(30000);
  await paused;
  const cancelled = assert.rejects(load(), { name: "AbortError" });
  await stream.send('{"days":');
  caller.abort();
  await cancelled;
  assert.equal(stream.deadlines.size, 0);
});

test("a slow but active energy export has an absolute deadline", async (t) => {
  const stream = streamedEnergy(t);
  const download = collectInstallationBackup(settings, new AbortController().signal, () => {}, "energy");
  const rejected = assert.rejects(download, /Energiehistorie kon niet worden opgehaald/);
  await stream.send("{");
  for (let count = 0; count < 20; count += 1) {
    stream.advance(29000);
    await stream.send(" ");
  }
  stream.advance(20000);
  await rejected;
  assert.equal(stream.deadlines.size, 0);
});

test("installation download combines settings, daily energy, learning and the measurement archive as one JSON document", async (t) => {
  const responses = new Map([
    ["/energy/history/export?mode=days_and_hours", energy],
    ["/openquatt/learning/export", learning],
    ["/openquatt/learning/backup", null],
    ["/openquatt/measurement-archive/backup", null],
    ["/text_sensor/Meetarchief", { value: `off|${epoch}|${epoch}|1` }],
    ["/openquatt/measurement-archive/download?date=2026-11-28", archiveDay],
  ]);
  const requests = [];
  t.mock.method(globalThis, "fetch", async (url) => {
    requests.push(url);
    assert.ok(responses.has(url), url);
    return responses.get(url) === null ? new Response(null, { status: 404 }) : Response.json(responses.get(url));
  });
  const progress = [];
  const { file: blob, archiveOmitted } = await collectInstallationBackup(settings, new AbortController().signal,
    (...values) => progress.push(values));
  assert.equal(archiveOmitted, false);
  const text = await blob.text();
  const backup = readInstallationBackup(JSON.parse(text));
  assert.deepEqual(requests, [...responses.keys()]);
  assert.deepEqual(progress, [[0, 0, "energy"], [0, 1], [1, 1]]);
  assert.deepEqual(backup.settings, settings);
  assert.deepEqual(backup.energy, energy);
  assert.deepEqual(backup.learning, learning);
  assert.equal(backup.measurements.measurement_count, 1);
  assert.deepEqual(backup.measurements.days, [archiveDay]);
  const restore = parseSettingsBackupPayload(text);
  assert.equal(restore.history.energy.records.length, 1);
  assert.equal(restore.history.learning, 1);
  assert.equal(restore.history.measurements, 1);
});

test("unavailable features are distinct from transport errors, and an error prevents a partial download", async (t) => {
  let finalStatus = 404;
  t.mock.method(globalThis, "fetch", async (url) => (
    new Response(null, { status: url === "/text_sensor/Meetarchief" ? finalStatus : 404 })
  ));
  const signal = new AbortController().signal;
  const { file: blob, archiveOmitted } = await collectInstallationBackup(settings, signal,
    (_done, _total, section) => assert.equal(section, "energy"));
  assert.equal(archiveOmitted, false);
  const backup = readInstallationBackup(JSON.parse(await blob.text()));
  assert.equal(backup.energy, null);
  assert.equal(backup.learning, null);
  assert.equal(backup.measurements, null);
  finalStatus = 503;
  await assert.rejects(collectInstallationBackup(settings, signal, () => {}), /Meetarchief.*HTTP 503/);
});

test("only an explicitly unlinked archive can be omitted from a successful download", async (t) => {
  const manifestPath = "/openquatt/measurement-archive/backup";
  const statusPath = "/text_sensor/Meetarchief";
  const calls = [];
  let manifestCode = 410, manifestError = "archive_unlinked", archiveStatus = "archive_unlinked|0|0|0";
  t.mock.method(globalThis, "fetch", async (url, options) => {
    calls.push(url);
    if (url === manifestPath) return Response.json({ error: manifestError }, { status: manifestCode });
    if (url === statusPath) {
      assert.equal(options.cache, "no-store");
      return Response.json({ value: archiveStatus });
    }
    if (url === "/energy/history/export?mode=days_and_hours") return Response.json(energy);
    if (url === "/openquatt/learning/export") return Response.json(learning);
    assert.equal(url, "/openquatt/learning/backup");
    return new Response(null, { status: 404 });
  });
  const collect = () => collectInstallationBackup(settings, new AbortController().signal,
    (_done, _total, section) => assert.equal(section, "energy"));
  const verifyOmission = async (needsStatus) => {
    calls.length = 0;
    const { file, archiveOmitted } = await collect();
    assert.equal(archiveOmitted, true);
    const text = await file.text();
    const backup = readInstallationBackup(JSON.parse(text));
    assert.deepEqual(backup.settings, settings);
    assert.deepEqual(backup.energy, energy);
    assert.deepEqual(backup.learning, learning);
    assert.equal(backup.measurements, null);
    assert.equal(backup.measurement_archive_omitted, "archive_unlinked");
    assert.equal(parseSettingsBackupPayload(text).history.archiveOmitted, true);
    assert.deepEqual(calls.slice(3), needsStatus ? [manifestPath, statusPath] : [manifestPath]);
  };
  await verifyOmission(false);
  await assert.rejects(collectInstallationBackup(settings, new AbortController().signal,
    () => assert.fail("must not request archive days"), "measurements"), /Meetarchief is afgeschermd/);
  manifestCode = 404;
  await verifyOmission(true);
  manifestCode = 503;
  manifestError = "archive_unavailable";
  await verifyOmission(true);
  archiveStatus = "storage_error|0|0|0";
  await assert.rejects(collect(), /opslag van het Meetarchief is niet beschikbaar/);
  archiveStatus = "archive_unlinked|0|0|0";
  calls.length = 0;
  manifestError = "storage_unavailable";
  await assert.rejects(collect(), /opslag van het Meetarchief is niet beschikbaar/);
  assert.ok(!calls.includes(statusPath));
  manifestError = "archive_busy";
  await assert.rejects(collect(), /Meetarchief is tijdelijk bezig/);
  assert.ok(!calls.includes(statusPath));
  manifestError = "service_unavailable";
  await assert.rejects(collect(), /HTTP 503/);
  manifestCode = 410;
  await assert.rejects(collect(), /HTTP 410/);
});

test("restore uses the localized picker, keeps validation and opens the comparison on selection", async (t) => {
  const previous = { ...state };
  const locale = getLocale();
  const events = new Map();
  let clicked = false, removed = 0;
  const input = {
    style: {},
    addEventListener(name, callback) { events.set(name, callback); },
    click() { clicked = true; },
    remove() { removed += 1; },
  };
  t.mock.method(globalThis, "fetch", async () => Response.json({ entities: {}, missing: [] }));
  const previousDocument = globalThis.document;
  globalThis.document = {
    createElement(tag) { assert.equal(tag, "input"); return input; },
    querySelector() { return null; },
    body: { appendChild(child) { assert.equal(child, input); } },
  };
  t.after(() => {
    Object.assign(state, previous);
    globalThis.document = previousDocument;
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  });
  assert.equal(handleStorageHistoryAction("open-settings-backup-import"), true);
  for (const [language, label] of [["nl", "Bestand kiezen"], ["en", "Choose file"]]) {
    setLocale(language, { persist: false, applyDocument: false, notify: false });
    const html = renderSystemModal();
    assert.match(html, /data-oq-action="select-settings-backup-file"/);
    assert.ok(html.includes(label));
    assert.doesNotMatch(html, /type="file"/);
  }
  assert.equal(handleStorageHistoryAction("select-settings-backup-file"), true);
  assert.ok(clicked);
  assert.equal(input.accept, ".json,application/json");
  events.get("cancel")();
  assert.equal(removed, 1);
  assert.equal(state.systemModal, "settings-backup-import");
  assert.equal(handleStorageHistoryAction("select-settings-backup-file"), true);
  input.files = [{ name: "broken.json", text: async () => "{" }];
  await events.get("change")();
  assert.equal(removed, 2);
  assert.ok(state.settingsBackupError);
  assert.equal(state.systemModal, "settings-backup-import");
  assert.equal(handleStorageHistoryAction("select-settings-backup-file"), true);
  input.files = [{ name: "openquatt.json", text: async () => JSON.stringify({
    format: "openquatt.installation_backup", version: 2, settings: { schema_version: 3, settings: { operation: {} } },
    energy: null, learning: null, measurements: null, measurement_archive_omitted: "archive_unlinked",
  }) }];
  await events.get("change")();
  assert.equal(removed, 3);
  assert.equal(state.systemModal, "settings-backup-restore");
  assert.equal(state.settingsBackupDraft.file_name, "openquatt.json");
  assert.match(renderSystemModal(), /The protected measurement archive was omitted/);
});

test("settings-only imports stay compatible, and unsupported or missing installation sections are rejected", async () => {
  const standalone = parseSettingsBackupPayload(JSON.stringify(settings));
  assert.equal(standalone.schema_version, 3);
  assert.equal(standalone.history, undefined);
  const payload = JSON.parse(await buildInstallationBackupFile(settings, null, null, null).text());
  assert.throws(() => parseSettingsBackupPayload(JSON.stringify({ ...payload, version: 3 })), /onbekende versie/);
  assert.throws(() => parseSettingsBackupPayload(JSON.stringify({ ...payload, measurements: undefined })), /onvolledig/);
  assert.throws(() => readInstallationBackup({ ...payload, measurement_archive_omitted: "archive_busy" }), /onvolledig/);
  assert.throws(() => readInstallationBackup({ ...payload, measurement_archive_omitted: "archive_unlinked",
    measurements: { schema: 1, measurement_count: 1, days: [archiveDay] } }), /onvolledig/);
});

test("individual energy backup requests only energy and can be reopened without settings", async (t) => {
  const requests = [];
  let exported = energy;
  let download;
  t.mock.method(globalThis, "fetch", async (url) => {
    requests.push(url);
    assert.equal(url, "/energy/history/export?mode=days_and_hours");
    return Response.json(exported);
  });
  t.mock.method(URL, "createObjectURL", (blob) => {
    download = blob.text();
    return "blob:energy-fixture";
  });
  const documentBefore = globalThis.document;
  const previousState = { ...state };
  globalThis.document = {
    createElement(tag) {
      assert.equal(tag, "a");
      return { click() { assert.match(this.download, /-energy-backup-/); }, remove() {} };
    },
    body: { appendChild() {} },
  };
  t.after(() => {
    globalThis.document = documentBefore;
    Object.assign(state, previousState);
  });
  assert.equal(handleStorageHistoryAction("download-energy-backup"), true);
  while (state.settingsBackupBusy) await new Promise(setImmediate);
  const text = await download;
  const file = readInstallationBackup(JSON.parse(text));
  assert.deepEqual(requests, ["/energy/history/export?mode=days_and_hours"]);
  assert.deepEqual(file.settings.settings, {});
  assert.ok(!Object.hasOwn(file.settings, "mqtt"));
  assert.deepEqual(file.energy, energy);
  assert.equal(file.learning, null);
  assert.equal(file.measurements, null);
  const draft = parseSettingsBackupPayload(text);
  assert.deepEqual(getSettingsBackupRestoreSelection(draft), {
    settings: false, energy: true, learning: false, measurements: false,
  });
  exported = { ...energy, days: [] };
  download = undefined;
  assert.equal(handleStorageHistoryAction("download-energy-backup"), true);
  while (state.settingsBackupBusy) await new Promise(setImmediate);
  assert.equal(download, undefined);
  assert.match(state.controlError, /geen gegevens opgeslagen/);
});

test("restore uses the checked sections and never asks for MQTT credentials for history alone", async (t) => {
  const previous = { ...state };
  t.after(() => Object.assign(state, previous));
  const withSettings = {
    ...settings, settings: { operation: { openquattEnabled: false } },
    mqtt: { enabled: true, broker: "mqtt.local", port: 1883, password_was_set: true },
  };
  const text = await buildInstallationBackupFile(withSettings, energy, learning, null).text();
  state.systemModal = "settings-backup-restore";
  state.settingsBackupDraft = parseSettingsBackupPayload(text);
  state.settingsBackupMqttPassword = "";
  state.settingsBackupSelection = null;
  assert.match(renderSystemModal(), /data-oq-backup-mqtt-password/);
  assert.match(renderSystemModal(), /Voor herstel is een nieuwere back-up nodig/);
  setSettingsBackupRestoreSection("energy", false);
  setSettingsBackupRestoreSection("settings", false);
  assert.doesNotMatch(renderSystemModal(), /data-oq-backup-mqtt-password/);
  assert.doesNotMatch(renderSystemModal(), /Backupinstellingen/);
  assert.match(renderSystemModal(), /data-oq-action="confirm-settings-backup-restore" disabled/);
  const writes = [];
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/openquatt/entities") return Response.json({ entities: {}, missing: [] });
    if (url === "/energy/history?meta=1") {
      const dialog = renderSystemModal();
      assert.match(dialog, /Energiehistorie herstellen… 0 van 1 importregels verwerkt/);
      assert.match(dialog, /<progress aria-label="Energiehistorie herstellen…" value="0" max="1">/);
      return new Response("@csrf|example\n@restore_preserve|1\n");
    }
    assert.equal(url, "/energy/history/import");
    assert.equal(options.body.get("preserve"), "1");
    writes.push(url);
    // The selection is frozen for the active restore, including during network callbacks.
    setSettingsBackupRestoreSection("settings", true);
    assert.equal(state.settingsBackupRestoreRunning, true);
    assert.doesNotMatch(renderSystemModal(), /oq-helper-modal-close/);
    handleSystemAction("close-system-modal");
    assert.equal(state.systemModal, "settings-backup-restore");
    return Response.json({ ok: true, written: 1 });
  });
  await restoreSettingsBackup();
  assert.deepEqual(writes, []);
  assert.equal(state.systemModal, "settings-backup-restore");
  setSettingsBackupRestoreSection("energy", true);
  await restoreSettingsBackup();
  assert.deepEqual(writes, ["/energy/history/import"]);
  assert.equal(state.settingsBackupRestoreResult.settingsSelected, false);
  assert.deepEqual(state.settingsBackupRestoreResult.applied, []);
  assert.deepEqual(state.settingsBackupRestoreResult.skipped, []);
  assert.match(state.settingsBackupRestoreResult.historyResults[0].detail, /1 dagrecords geïmporteerd/);
  assert.match(state.controlNotice, /Volledig: 1.*Gedeeltelijk: 0.*Niet hersteld: 0/);
  assert.equal(state.settingsBackupRestoreRunning, false);
  assert.equal(state.installationBackupRestoreProgress, null);
  assert.doesNotMatch(renderSystemModal(), /<progress/);
});

test("installation restore passes energy to the duplicate-aware controller and reports its result", async (t) => {
  let acknowledged = true;
  let capacityExhausted = false;
  const saved = new Set();
  const archive = new Blob([JSON.stringify({ schema: 1, measurement_count: 1, days: [archiveDay] })]);
  const text = await buildInstallationBackupFile(settings, energy, learning, archive).text();
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/openquatt/entities") return Response.json({ entities: {}, missing: [] });
    if (url === "/energy/history?meta=1") return new Response("@csrf|example\n@restore_preserve|1\n");
    assert.equal(url, "/energy/history/import");
    assert.equal(options.body.get("csrf_token"), "example");
    assert.equal(options.body.get("preserve"), "1");
    const record = options.body.get("records").split("\n")[1];
    assert.match(record, /^day\|20261128\|/);
    if (!acknowledged) return new Response("No receipt");
    if (capacityExhausted) return Response.json({ ok: true, written: 0, skipped: 1 });
    const written = saved.has(record) ? 0 : 1;
    saved.add(record);
    return Response.json({ ok: true, written, duplicates: 1 - written });
  });
  const restore = async () => {
    state.settingsBackupDraft = parseSettingsBackupPayload(text);
    await restoreSettingsBackup();
    return state.settingsBackupRestoreResult;
  };
  const first = await restore();
  assert.match(first.historyResults[0].detail, /1 dagrecords geïmporteerd/);
  assert.deepEqual(first.skipped, []);
  const repeated = await restore();
  assert.match(repeated.historyResults[0].detail, /al aanwezig/);
  assert.equal(saved.size, 1);
  capacityExhausted = true;
  const incomplete = await restore();
  assert.equal(incomplete.historyResults[0].complete, false);
  assert.match(state.controlNotice, /Volledig: 0.*Gedeeltelijk: 0.*Niet hersteld: 1/);
  acknowledged = false;
  const uncertain = await restore();
  assert.deepEqual(uncertain.historyResults, []);
  assert.match(uncertain.skipped.find(({ key }) => key === "energy").detail, /opslag niet bevestigd/);
});

test("installation restore preserves target corrections after failed or incomplete energy import", async (t) => {
  const previous = { ...state };
  t.after(() => Object.assign(state, previous));
  const days = Array.from({ length: 150 }, (_, offset) => ({
    ...energy.days[0],
    date: new Date((epoch - offset * 86400) * 1000).toISOString().slice(0, 10),
  }));
  const gasHour = { date: energy.days[0].date, hour: 9, energy_boiler_heat: 800, hour_cost_v1: [0, 14, 2] };
  const tariffs = { version: 1, catalog: "01".repeat(468), corrections: "02".repeat(536) };
  const originalCorrection = "03".repeat(536);
  const target = { version: 1, catalog: "00".repeat(468), corrections: originalCorrection,
    catalog_revision: 3, correction_revision: 7, csrf_token: "mock-token" };
  const text = await buildInstallationBackupFile({ ...settings, tariffs }, { ...energy, days, hourly: [gasHour] }, null, null).text();

  let writing = "fail-first";
  let batch = 0;
  let firstBatch = 0;
  const stored = new Set();
  const phases = [];
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/openquatt/entities") {
      assert.match(renderSystemModal(), /<progress aria-label="Gegevens verversen…">/);
      return Response.json({ entities: {}, missing: [] });
    }
    if (url === "/energy/contracts?backup=1") return Response.json(target);
    if (url === "/energy/contracts?ticket=1") return Response.json({ status: "saved" });
    if (url === "/energy/contracts") {
      assert.equal(options.body.get("csrf_token"), "mock-token");
      const kind = options.body.has("restore_catalog") ? "catalog" : "corrections";
      assert.equal(options.body.get("restore_" + kind), tariffs[kind]);
      assert.equal(options.body.get("revision"), String(target[kind === "catalog" ? "catalog_revision" : "correction_revision"]));
      phases.push(kind);
      target[kind] = tariffs[kind];
      target[kind === "catalog" ? "catalog_revision" : "correction_revision"] += 1;
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (url === "/energy/history?meta=1") return new Response("@csrf|example\n@restore_preserve|1\n");
    assert.equal(url, "/energy/history/import");
    assert.equal(options.body.get("preserve"), "1");
    assert.equal(target.catalog, tariffs.catalog);
    phases.push("energy");
    batch += 1;
    const records = options.body.get("records").split("\n").slice(1);
    if (writing === "fail-first" || (writing === "fail-later" && batch === 2)) {
      if (batch === 2) assert.match(renderSystemModal(), new RegExp(`value="${firstBatch}" max="${days.length + 1}"`));
      return new Response(null, { status: 503 });
    }
    if (writing === "capacity") return Response.json({ ok: true, skipped: records.length });
    let written = 0;
    let hour_written = 0;
    let duplicates = 0;
    for (const record of records) {
      if (stored.has(record)) duplicates += 1;
      else if (record.startsWith("hourdaycost")) hour_written += 1;
      else written += 1;
      stored.add(record);
    }
    if (batch === 1 && writing === "fail-later") firstBatch = written;
    return Response.json({ ok: true, written, hour_written, duplicates });
  });

  async function restore() {
    batch = 0;
    state.systemModal = "settings-backup-restore";
    state.settingsBackupSelection = null;
    state.settingsBackupDraft = parseSettingsBackupPayload(text);
    await restoreSettingsBackup();
    return state.settingsBackupRestoreResult;
  }

  for (const attempt of ["fail-first", "fail-later", "capacity"]) {
    writing = attempt;
    const result = await restore();
    assert.equal(target.corrections, originalCorrection);
    assert.equal(target.correction_revision, 7);
    assert.ok(!result.applied.includes("tariffs.corrections"));
    assert.match(result.skipped.find(item => item.key === "tariffs.corrections").reason, /behouden/);
    if (attempt === "fail-later") {
      assert.equal(batch, 2);
      assert.ok(firstBatch > 0 && firstBatch < days.length);
      assert.equal(result.historyResults[0].partial, true);
      assert.equal(stored.size, firstBatch);
    }
  }

  writing = "retry";
  const result = await restore();
  assert.ok(result.historyResults[0].complete);
  assert.ok(!result.skipped.some(({ key }) => key.startsWith("tariffs.")));
  assert.equal(target.corrections, tariffs.corrections);
  assert.equal(target.correction_revision, 8);
  assert.deepEqual(phases.filter(phase => phase !== "energy"), ["catalog", "corrections"]);
  assert.deepEqual(phases.slice(-2), ["energy", "corrections"]);
  assert.equal(stored.size, days.length + 1);
  const hourLine = [...stored].find(record => record.startsWith("hourdaycost"));
  assert.deepEqual(hourLine.split("|").slice(3 + 9 * 7, 3 + 10 * 7),
    ["4294967295", "4294967295", "4294967295", "4294967295", "4294967295", "800", "4294967295"]);
  assert.equal(state.installationBackupRestoreProgress, null);
});

test("backup MQTT read cancels even while its response body is pending", async (t) => {
  const bodyStarted = Promise.withResolvers();
  t.mock.method(globalThis, "fetch", async (url, options) => {
    assert.equal(url, "/mqtt/status");
    return {
      status: 200,
      ok: true,
      json() {
        bodyStarted.resolve();
        return new Promise((resolve, reject) => {
          options.signal.addEventListener("abort", () => reject(options.signal.reason), { once: true });
        });
      },
    };
  });
  const controller = new AbortController();
  const request = fetchSettingsBackupMqttStatus(controller.signal);
  await bodyStarted.promise;
  controller.abort();
  await assert.rejects(request, { name: "AbortError" });
});

function hex(bytes) {
  return [...bytes].map((value) => value.toString(16).padStart(2, "0")).join("");
}

function archiveRestoreFixture() {
  const record = (timestamp, size, context) => {
    const bytes = new Uint8Array(size);
    new DataView(bytes.buffer).setUint32(0, timestamp, true);
    return [timestamp, context, hex(bytes)];
  };
  return { days: [{
    contexts: [[1, "abcd"]],
    measurements: [epoch, epoch + 1, epoch + 2, epoch + 3].map((timestamp) => record(timestamp, 28, 1)),
    weather: [], solar: [record(epoch, 20, 49)],
  }] };
}

function skipRetryWaits(t) {
  const clock = window.setTimeout;
  return t.mock.method(window, "setTimeout", (fn, delay) => {
    if (delay < 1000) return queueMicrotask(fn);
    return clock(fn, delay);
  });
}

test("archive restore continues after a confirmed prefix and keeps the original counts and recovery epoch", async (t) => {
  skipRetryWaits(t);
  const receipts = [
    [503, { ok: false, error: "archive_busy", recovery_epoch: 7, written: 1, existing: 0, skipped: 0 }],
    [503, { ok: false, error: "archive_busy", recovery_epoch: 7, written: 0, existing: 1, skipped: 1 }],
    [200, { ok: true, recovery_epoch: 7, written: 1, existing: 0, skipped: 0 }],
    [200, { ok: true, recovery_epoch: 7, written: 1, existing: 0, skipped: 0 }],
  ];
  const calls = [];
  t.mock.method(globalThis, "fetch", async (url, options) => {
    assert.equal(url, "/openquatt/measurement-archive/restore");
    assert.equal(options.headers["X-OpenQuatt-CSRF"], "token");
    assert.equal(options.headers["X-OpenQuatt-Archive-Write-Epoch"], "0");
    const [schema, kind, context, high] = options.body;
    assert.equal(schema, 2);
    assert.equal(high, 0);
    assert.equal(context, kind === 0 ? 2 : 0);
    if (context) assert.deepEqual(Array.from(options.body.slice(4, 6)), [0xab, 0xcd]);
    const rowSize = kind === 0 ? 28 : 20;
    const view = new DataView(options.body.buffer);
    const timestamps = [];
    for (let offset = 4 + context; offset < options.body.length; offset += rowSize) {
      timestamps.push(view.getUint32(offset, true));
    }
    calls.push([options.headers["X-OpenQuatt-Recovery-Epoch"], kind, timestamps]);
    const [status, payload] = receipts.shift();
    return Response.json(payload, { status });
  });
  const totals = await restoreNativeArchive(archiveRestoreFixture(), "token", () => {}, 0);
  assert.deepEqual(totals, { written: 3, existing: 1, skipped: 1 });
  assert.deepEqual(calls, [
    [undefined, 0, [epoch, epoch + 1, epoch + 2, epoch + 3]],
    ["7", 0, [epoch + 1, epoch + 2, epoch + 3]],
    ["7", 0, [epoch + 3]],
    ["7", 2, [epoch]],
  ]);
});

test("confirmed progress renews the archive restore's stalled retry budget", async (t) => {
  const timer = skipRetryWaits(t);
  const archive = archiveRestoreFixture();
  const day = archive.days[0];
  const measurements = 9;
  const context = day.measurements[0][1];
  day.solar = [];
  day.measurements = Array.from({ length: measurements }, (_, index) => {
    const bytes = new Uint8Array(28);
    new DataView(bytes.buffer).setUint32(0, epoch + index, true);
    return [epoch + index, context, hex(bytes)];
  });
  let confirmed = 0;
  let attempts = 0;
  t.mock.method(globalThis, "fetch", async (_url, { body, headers }) => {
    assert.equal(headers["X-OpenQuatt-Recovery-Epoch"], attempts ? "7" : undefined);
    attempts += 1;
    assert.equal((body.length - 6) / 28, measurements - confirmed);
    assert.equal(new DataView(body.buffer).getUint32(6, true), epoch + confirmed);
    const receipt = { ok: false, error: "archive_busy", recovery_epoch: 7, written: 0, existing: 0, skipped: 0 };
    if (attempts === 1 || attempts === 6) return Response.json(receipt, { status: 503 });
    if (confirmed === measurements - 1) {
      return Response.json({ ok: true, recovery_epoch: 7, written: 1, existing: 0, skipped: 0 });
    }
    receipt[confirmed === 1 ? "existing" : confirmed === 2 ? "skipped" : "written"] = 1;
    confirmed += 1;
    return Response.json(receipt, { status: 503 });
  });
  assert.deepEqual(await restoreNativeArchive(archive, "token", () => {}), { written: 7, existing: 1, skipped: 1 });
  assert.equal(attempts, measurements + 2);
  assert.deepEqual(timer.mock.calls.map(({ arguments: args }) => args[1]).filter((delay) => delay < 1000),
    Array(attempts - 1).fill(80));
});

test("the archive selection keeps its original generation until confirmation", async (t) => {
  const previous = { ...state };
  const doc = globalThis.document;
  let choose;
  const input = {
    style: {},
    addEventListener(name, callback) { if (name === "change") choose = callback; },
    click() {},
    remove() {},
  };
  globalThis.document = {
    createElement() { return input; }, querySelector() { return null; }, body: { appendChild() {} },
  };
  t.after(() => { globalThis.document = doc; Object.assign(state, previous); });
  const periods = { schema: 2, measurements: [epoch, epoch + 3, 4], weather: [0, 0, 0], solar: [epoch, epoch, 1] };
  const [day] = archiveRestoreFixture().days;
  const archive = new Blob([JSON.stringify({ schema: 2, periods, days: [{ ...day, schema: 2, date_utc: "2026-11-28" }] })]);
  const file = buildInstallationBackupFile(settings, null, null, archive);
  const requests = [];
  let generation = 18;
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/openquatt/entities") return Response.json({ entities: {}, missing: [] });
    if (url === "/auth/status") return Response.json({ csrf_token: "mock-token" });
    requests.push(url);
    if (url === "/openquatt/measurement-archive/backup") return Response.json({ ...periods, archive_write_epoch: generation });
    assert.equal(url, "/openquatt/measurement-archive/restore");
    assert.equal(generation, 19);
    assert.equal(options.headers["X-OpenQuatt-Archive-Write-Epoch"], "18");
    return Response.json({ error: "archive_changed" }, { status: 409 });
  });
  assert.equal(handleStorageHistoryAction("open-settings-backup-import"), true);
  assert.equal(handleStorageHistoryAction("select-settings-backup-file"), true);
  input.files = [{ name: "archive.json", text: () => file.text() }];
  await choose();
  assert.equal(state.systemModal, "settings-backup-restore");
  assert.deepEqual(requests, ["/openquatt/measurement-archive/backup"]);
  generation = 19;
  await restoreSettingsBackup();
  assert.deepEqual(requests, ["/openquatt/measurement-archive/backup", "/openquatt/measurement-archive/restore"]);
  assert.match(state.settingsBackupRestoreResult.skipped[0].detail, /sinds het kiezen van de back-up gewijzigd/);
  assert.deepEqual(state.settingsBackupRestoreResult.historyResults, []);
});

test("archive restore accepts a known legacy manifest and rejects invalid generations", async (t) => {
  const periods = { schema: 2, measurements: [0, 0, 0], weather: [0, 0, 0], solar: [0, 0, 0] };
  skipRetryWaits(t);
  let manifest = periods;
  let busy = false;
  t.mock.method(globalThis, "fetch", async () => {
    if (busy) {
      busy = false;
      return Response.json({ error: "archive_busy" }, { status: 503 });
    }
    return Response.json(manifest);
  });
  assert.equal(await readArchiveRestoreEpoch(), undefined);
  manifest = { ...periods, archive_write_epoch: 0 };
  busy = true;
  assert.equal(await readArchiveRestoreEpoch(), 0);
  for (const epoch of [null, -1, "7", 0x100000000]) {
    manifest = { ...periods, archive_write_epoch: epoch };
    await assert.rejects(readArchiveRestoreEpoch(), /niet bevestigd/);
  }
  manifest = { schema: 2 };
  await assert.rejects(readArchiveRestoreEpoch(), /niet bevestigd/);
});

test("archive restore stops at a changed generation even after a confirmed prefix", async (t) => {
  skipRetryWaits(t);
  let calls = 0;
  const fetch = t.mock.method(globalThis, "fetch", async (_url, { headers }) => {
    assert.equal(headers["X-OpenQuatt-Archive-Write-Epoch"], "8");
    if (++calls === 1) return Response.json({
      ok: false, error: "archive_busy", recovery_epoch: 7, written: 1, existing: 0, skipped: 0,
    }, { status: 503 });
    return Response.json({ error: "archive_changed" }, { status: 409 });
  });
  await assert.rejects(restoreNativeArchive(archiveRestoreFixture(), "token", () => {}, 8), (error) => {
    assert.match(error.message, /sinds het kiezen van de back-up gewijzigd/);
    assert.equal(error.cause, undefined);
    return true;
  });
  assert.equal(fetch.mock.callCount(), 2);
});

test("archive download divides dense days, retries temporary reads, and checks all slices", async (t) => {
  skipRetryWaits(t);
  const date = "2026-11-28";
  const midnight = epoch - 43200;
  const backup = new AbortController();
  const calls = [];
  let first = true;
  let conflictingContext = false;
  const records = [midnight + 10, epoch].map((stamp) => {
    const bytes = new Uint8Array(28);
    new DataView(bytes.buffer).setUint32(0, stamp, true);
    return [stamp, 1, hex(bytes)];
  });
  const periods = { schema: 2, measurements: [records[0][0], epoch, 2], weather: [0, 0, 0], solar: [0, 0, 0] };
  t.mock.method(globalThis, "fetch", async (url) => {
    url = new URL(url, "http://openquatt.test");
    if (url.pathname.endsWith("/backup")) return Response.json(periods);
    const from = url.searchParams.get("from_s");
    const until = url.searchParams.get("until_s");
    calls.push([from, until]);
    if (from === null) return Response.json({ error: "archive_range_too_large" }, { status: 413 });
    if (first) {
      first = false;
      throw new TypeError("transient fetch failure");
    }
    return Response.json({ schema: 2, date_utc: date,
      measurements: [records[from === "0" ? 0 : 1]], weather: [], solar: [],
      contexts: [[1, conflictingContext && from !== "0" ? "aced" : "abcd"]],
    });
  });
  const download = () => collectInstallationBackup(settings, backup.signal, () => {}, "measurements");
  const { file } = await download();
  const { measurements } = readInstallationBackup(JSON.parse(await file.text()));
  assert.deepEqual(measurements.days, [{ schema: 2, date_utc: date, measurements: records,
    weather: [], solar: [], contexts: [[1, "abcd"]],
  }]);
  assert.deepEqual(calls, [[null, null], ["0", "43200"], ["0", "43200"], ["43200", "86400"]]);
  conflictingContext = true;
  await assert.rejects(download(), /onvolledig/);
});

test("archive export discards collected slices when the snapshot changes", async (t) => {
  const date = "2026-11-28";
  const records = [epoch - 1, epoch].map((stamp) => {
    const bytes = new Uint8Array(28);
    new DataView(bytes.buffer).setUint32(0, stamp, true);
    return [stamp, 1, hex(bytes)];
  });
  let revision = 6;
  const days = [];
  t.mock.method(globalThis, "fetch", async (url) => {
    url = new URL(url, "http://openquatt.test");
    if (url.pathname.endsWith("/backup")) return Response.json({
      schema: 2, snapshot_revision: ++revision, archive_write_epoch: 12,
      measurements: [epoch - 1, epoch, 2], weather: [0, 0, 0], solar: [0, 0, 0],
    });
    const snapshot = url.searchParams.get("snapshot");
    const from = url.searchParams.get("from_s");
    days.push([snapshot, from]);
    if (from === null) return Response.json({ error: "archive_range_too_large" }, { status: 413 });
    if (snapshot === "7" && from === "43200") return Response.json({ error: "archive_changed" }, { status: 409 });
    return Response.json({ schema: 2, date_utc: date,
      measurements: [records[from === "0" ? 0 : 1]], weather: [], solar: [],
      contexts: [[1, snapshot === "7" ? "6666" : "7777"]],
    });
  });
  const { file } = await collectInstallationBackup(settings, new AbortController().signal, () => {}, "measurements");
  const { measurements } = readInstallationBackup(JSON.parse(await file.text()));
  assert.deepEqual(days, [["7", null], ["7", "0"], ["7", "43200"], ["8", null], ["8", "0"], ["8", "43200"]]);
  assert.deepEqual(measurements.days[0].contexts, [[1, "7777"]]);
  assert.equal(measurements.periods.snapshot_revision, undefined);
  assert.equal(measurements.periods.archive_write_epoch, undefined);
});

test("archive restore retries only bounded, unambiguous busy receipts", async (t) => {
  skipRetryWaits(t);
  const busy = { ok: false, error: "archive_busy", recovery_epoch: 3, written: 0, existing: 0, skipped: 0 };
  const cases = [
    { payload: { ...busy, error: "storage_unavailable" }, status: 503, attempts: 1, error: /opslag.*niet beschikbaar/ },
    { payload: { error: "archive_unavailable" }, status: 503, attempts: 1, error: /niet beschikbaar voor herstel/ },
    { payload: { error: "unknown" }, status: 503, attempts: 1, error: /HTTP 503/ },
    { payload: { ...busy, error: undefined }, status: 503, attempts: 1, error: /HTTP 503/ },
    { payload: { ...busy, recovery_epoch: undefined }, status: 503, attempts: 1, error: /bevestigd/ },
    { payload: { ...busy, written: 4 }, status: 503, attempts: 1, error: /bevestigd/ },
    { payload: busy, status: 503, attempts: 5, error: /tijdelijk bezig/ },
  ];
  for (const { payload, status, attempts, error } of cases) {
    const fetch = t.mock.method(globalThis, "fetch", async () => Response.json(payload, { status }));
    await assert.rejects(restoreNativeArchive(archiveRestoreFixture(), "token", () => {}), error);
    assert.equal(fetch.mock.callCount(), attempts);
    fetch.mock.restore();
  }
});

test("archive restore keeps recurring contexts in source order", async (t) => {
  const archive = archiveRestoreFixture();
  const [day] = archive.days;
  day.contexts.push([2, "cdef"]);
  day.measurements[1][1] = 2;
  const calls = [];
  t.mock.method(globalThis, "fetch", async (_url, { body }) => {
    const [schema, kind, context] = body;
    assert.equal(schema, 2);
    if (kind === 0) calls.push(body[4]);
    const written = (body.length - 4 - context) / (kind === 0 ? 28 : 20);
    return Response.json({ ok: true, written, existing: 0, skipped: 0, recovery_epoch: 7 });
  });
  const totals = await restoreNativeArchive(archive, "token", () => {});
  assert.deepEqual(totals, { written: 5, existing: 0, skipped: 0 });
  assert.deepEqual(calls, [0xab, 0xcd, 0xab]);
});

test("archive reports an acknowledged prefix on a hard failure without retrying", async (t) => {
  const fetch = t.mock.method(globalThis, "fetch", async () => Response.json({
    ok: false, error: "storage_unavailable", recovery_epoch: 7, written: 1, existing: 1, skipped: 0,
  }, { status: 503 }));
  await assert.rejects(restoreNativeArchive(archiveRestoreFixture(), "token", () => {}), {
    message: /opslag.*niet beschikbaar/, cause: { written: 1, existing: 1, skipped: 0 },
  });
  assert.equal(fetch.mock.callCount(), 1);
});

test("older archive restore receipts keep only their acknowledged prefix and are never retried", async (t) => {
  for (const [written, expected] of [[2, 2], [4, 0]]) {
    const fetch = t.mock.method(globalThis, "fetch", async () => Response.json({
      ok: false, written, existing: 0, skipped: 0,
    }, { status: 503 }));
    await assert.rejects(restoreNativeArchive(archiveRestoreFixture(), "token", () => {}), {
      message: expected ? /HTTP 503/ : /niet bevestigd/, cause: { written: expected, existing: 0, skipped: 0 },
    });
    assert.equal(fetch.mock.callCount(), 1);
    fetch.mock.restore();
  }
});

test("archive retries stop after recovery and never accept a receipt from a different epoch", async (t) => {
  skipRetryWaits(t);
  const receipt = { ok: false, error: "archive_busy", recovery_epoch: 7, written: 0, existing: 0, skipped: 0 };
  for (const denied of [true, false]) {
    let calls = 0;
    const fetch = t.mock.method(globalThis, "fetch", async (_url, { headers }) => {
      calls += 1;
      if (calls === 1) return Response.json(receipt, { status: 503 });
      assert.equal(headers["X-OpenQuatt-Recovery-Epoch"], "7");
      if (denied) return Response.json({ error: "forbidden" }, { status: 403 });
      return Response.json({ ...receipt, recovery_epoch: 8 }, { status: 503 });
    });
    await assert.rejects(restoreNativeArchive(archiveRestoreFixture(), "token", () => {}), denied ? /HTTP 403/ : /bevestigd/);
    assert.equal(calls, 2);
    fetch.mock.restore();
  }
});

test("native backup retains and restores learning state and each measurement series with independent receipts", async (t) => {
  const journal = new Uint8Array(64);
  const header = new DataView(journal.buffer);
  header.setUint32(0, 0x4f514c4a, true);
  header.setUint16(4, 9, true);
  header.setUint16(6, 32, true);
  header.setUint32(8, journal.length, true);
  const record = (bytes, context) => {
    const data = new Uint8Array(bytes);
    new DataView(data.buffer).setUint32(0, epoch, true);
    return [epoch, context, hex(data)];
  };
  const archive = {
    schema: 2, date_utc: "2026-11-28",
    measurements: [record(28, 1)], weather: [record(48, 1)], solar: [record(20, 49)], contexts: [[1, "abcd"]],
  };
  const periods = { schema: 2, measurements: [epoch, epoch, 1], weather: [epoch, epoch, 1], solar: [epoch, epoch, 1] };
  const saved = new Set();
  let capacityExhausted = false;
  let failArchive = false;
  let learningRequests = 0;
  t.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/energy/history/export?mode=days_and_hours") return new Response(null, { status: 404 });
    if (url === "/openquatt/learning/export") return Response.json(learning);
    if (url === "/openquatt/learning/backup") return new Response(journal);
    if (url === "/openquatt/measurement-archive/backup") return Response.json(periods);
    if (url === "/openquatt/measurement-archive/download?backup=1&date=2026-11-28") return Response.json(archive);
    if (url === "/openquatt/entities") return Response.json({ entities: {}, missing: [] });
    if (url === "/auth/status") return Response.json({ csrf_token: "mock-token" });
    if (url === "/openquatt/learning/restore?ticket=7")
      return Response.json({ ok: true, written: learningRequests === 1 ? 1 : 0,
        existing: learningRequests === 1 ? 0 : 1, skipped: 0, thermal: learningRequests === 1 });
    assert.equal(options.headers["X-OpenQuatt-CSRF"], "mock-token");
    if (url === "/openquatt/learning/restore") {
      assert.match(renderSystemModal(), /<progress aria-label="Leerdata herstellen…">/);
      learningRequests += 1;
      assert.deepEqual(options.body, journal);
      return Response.json({ ticket: 7 }, { status: 202 });
    }
    assert.equal(url, "/openquatt/measurement-archive/restore");
    assert.match(renderSystemModal(), /Meetarchief herstellen… 0 van 1 dagen verwerkt/);
    const [schema, kind, contextSize, high] = options.body;
    if (failArchive && kind === 2) return Response.json({ error: "storage_unavailable" }, { status: 503 });
    assert.equal(schema, 2);
    assert.equal(contextSize, kind === 2 ? 0 : 2);
    assert.equal(high, 0);
    assert.equal(options.body.byteLength, 4 + contextSize + [28, 48, 20][kind]);
    if (capacityExhausted && kind === 1) {
      return Response.json({ ok: true, written: 0, existing: 0, skipped: 1 });
    }
    const existing = saved.has(kind) ? 1 : 0;
    saved.add(kind);
    return Response.json({ ok: true, written: 1 - existing, existing, skipped: 0 });
  });
  for (const section of ["learning", "measurements"]) {
    const emptySettings = { schema_version: 3, settings: {} };
    const { file: partial } = await collectInstallationBackup(emptySettings, new AbortController().signal, () => {}, section);
    const partialText = await partial.text();
    const parsed = readInstallationBackup(JSON.parse(partialText));
    assert.deepEqual(parsed.settings, emptySettings);
    assert.equal(parsed.energy, null);
    assert.equal(Boolean(parsed.learning?.journal), section === "learning");
    assert.equal(Boolean(parsed.measurements?.days.length), section === "measurements");
    const selected = getSettingsBackupRestoreSelection(parseSettingsBackupPayload(partialText));
    assert.deepEqual(selected, { settings: false, energy: false, learning: section === "learning", measurements: section === "measurements" });
  }
  const { file: blob } = await collectInstallationBackup(settings, new AbortController().signal, () => {});
  const text = await blob.text();
  const file = JSON.parse(text);
  assert.equal(file.version, 2);
  assert.deepEqual(file.measurements.days, [archive]);
  assert.equal(file.learning.journal, hex(journal));
  assert.throws(() => parseSettingsBackupPayload(JSON.stringify({
    ...file, measurements: { ...file.measurements, days: [{ ...archive, weather: [...archive.weather, ...archive.weather] }] },
  })), /onvolledig/);
  const previous = { ...state };
  t.after(() => Object.assign(state, previous));
  for (const index of [0, 1]) {
    state.systemModal = "settings-backup-restore";
    state.settingsBackupDraft = parseSettingsBackupPayload(text);
    await restoreSettingsBackup();
    const { historyResults } = state.settingsBackupRestoreResult;
    assert.equal(historyResults.length, 2);
    assert.match(historyResults[0].detail, index === 0 ? /geleerde model is teruggezet/ : /al aanwezig 1/);
    assert.match(historyResults[1].detail, index === 0 ? /Toegevoegd 3/ : /al aanwezig 3/);
    assert.doesNotMatch(historyResults[1].detail, /opslagruimte/);
  }
  capacityExhausted = true;
  state.systemModal = "settings-backup-restore";
  state.settingsBackupDraft = parseSettingsBackupPayload(text);
  await restoreSettingsBackup();
  assert.match(renderSystemModal(), /al aanwezig 2, 1 overgeslagen wegens onvoldoende opslagruimte/);
  assert.deepEqual(state.settingsBackupRestoreResult.skipped, []);
  failArchive = true;
  state.systemModal = "settings-backup-restore";
  state.settingsBackupDraft = parseSettingsBackupPayload(text);
  await restoreSettingsBackup();
  const partial = state.settingsBackupRestoreResult;
  assert.equal(partial.historyResults[1].partial, true);
  assert.match(partial.historyResults[1].detail, /al aanwezig 1, 1 overgeslagen wegens onvoldoende opslagruimte/);
  assert.match(state.controlNotice, /Volledig: 1.*Gedeeltelijk: 1.*Niet hersteld: 0/);
  assert.ok(partial.skipped.some(({ key, detail }) => key === "measurements" && /opslag.*niet beschikbaar/.test(detail)));
});

test("backup displays the full download and each individual export in both languages", () => {
  const previous = { settingsBackupBusy: state.settingsBackupBusy, settingsBackupExportSection: state.settingsBackupExportSection };
  const locale = getLocale();
  try {
    state.settingsBackupBusy = false;
    state.settingsBackupExportSection = null;
    for (const [language, heading, energy, learning, archive] of [
      ["nl", "Losse back-ups", "Energiehistorie downloaden", "Leerdata downloaden", "Meetarchief downloaden"],
      ["en", "Individual backups", "Download Energy history", "Download Learning data", "Download Measurement archive"],
    ]) {
      setLocale(language, { persist: false, applyDocument: false, notify: false });
      const html = renderSettingsBackupSection();
      for (const action of ["installation", "settings", "energy", "learning", "measurements"]) {
        assert.ok(html.includes(`data-oq-action="download-${action}-backup"`));
      }
      for (const label of [heading, energy, learning, archive]) assert.ok(html.includes(label), label);
      assert.match(html, /open-settings-backup-import/);
      assert.doesNotMatch(html, /open-history-storage-modal/);
    }
    state.settingsBackupBusy = true;
    state.settingsBackupExportSection = "learning";
    assert.match(renderSettingsBackupSection(), /data-oq-action="download-learning-backup"\s+aria-label="Download Learning data" disabled>Working/);
  } finally {
    Object.assign(state, previous);
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  }
});

test("busy backup dialog focuses the dialog and keeps keyboard focus inside", () => {
  const previousDocument = globalThis.document;
  const page = {};
  const document = { body: page, activeElement: page };
  const dialog = {
    closest: (selector) => selector === "[data-oq-modal]" ? { dataset: { oqModal: "system" } } : dialog,
    contains: (element) => element === dialog,
    querySelector: (selector) => {
      assert.match(selector, /:not\(:disabled\)/);
      return null;
    },
    querySelectorAll: () => [],
    focus: () => { document.activeElement = dialog; },
  };
  const root = { querySelector: () => dialog };
  globalThis.document = document;
  try {
    syncModalFocus(root);
    assert.equal(document.activeElement, dialog);
    let prevented = false;
    const event = {
      key: "Tab",
      target: dialog,
      preventDefault: () => { prevented = true; },
    };
    assert.equal(handleModalKeyNavigation(event, "[data-oq-settings-backup-file-dialog]", assert.fail), true);
    assert.equal(prevented, true);
    assert.equal(document.activeElement, dialog);
  } finally {
    syncModalFocus({ querySelector: () => null });
    if (previousDocument === undefined) delete globalThis.document;
    else globalThis.document = previousDocument;
  }
});

test("clearing energy history cannot interrupt an import or export", (t) => {
  const { energyHistoryImportBusy, energyHistoryExportBusy } = state;
  t.after(() => Object.assign(state, { energyHistoryImportBusy, energyHistoryExportBusy }));
  for (const [importing, exporting] of [[true, false], [false, true]]) {
    state.energyHistoryImportBusy = importing;
    state.energyHistoryExportBusy = exporting;
    assert.equal(handleStorageHistoryAction("clear-lifetime-energy-history", { triggerNamedButton: assert.fail }), true);
  }
});
