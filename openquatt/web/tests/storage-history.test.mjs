import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  clearTimeout: globalThis.clearTimeout,
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
};

const { SENSOR_CALIBRATION_KEYS, SETTINGS_BACKUP_SECTIONS, SUPPLY_CALIBRATION_BACKUP_KEYS, ENTITY_DEFS } = await import("../js/src/core/config.js");
const { normalizeSettingsBackupMqttConfig } = await import("../js/src/core/settings-backup-domain.js");
const { state } = await import("../js/src/core/state.js");
const { importEnergyHistoryRecords, isUsageTelemetrySetupCompletionSafe, parseDecisionLogStorageMetadata, parseTrendHistoryMetadata, restoreSettingsBackup, shouldDisableUsageTelemetryForSetupRestore } = await import("../js/src/features/storage-history.js");

test("a file import keeps its original token and stops if history is cleared between batches", async (context) => {
  const originalFetch = globalThis.fetch;
  const previousState = {};
  for (const key of [
    "energyHistoryCsrfToken", "energyHistoryImportBusy", "energyHistoryImportError",
    "energyHistoryImportHourRecords", "energyHistoryImportNotice", "energyHistoryImportProgressPercent",
    "energyHistoryImportRecords",
  ]) {
    previousState[key] = state[key];
  }
  context.after(() => {
    globalThis.fetch = originalFetch;
    Object.assign(state, previousState);
  });

  state.energyHistoryImportRecords = Array.from({ length: 31 }, (_, index) => ({
    dateKey: `202610${String(index + 1).padStart(2, "0")}`,
    electricalInputWh: 1200,
    heatpumpHeatOutputWh: 3600,
    boilerHeatOutputWh: 0,
  }));
  state.energyHistoryImportHourRecords = [];
  const requests = [];
  globalThis.fetch = async (url, options) => {
    if (url === "/energy/history?meta=1") {
      return new Response("@csrf|test-secret.0\n");
    }
    assert.equal(url, "/energy/history/import");
    requests.push(options.body.get("csrf_token"));
    assert.ok(String(options.body).length <= 850);
    if (requests.length === 1) {
      // A background refresh can see the new token while the import is in flight.
      state.energyHistoryCsrfToken = "test-secret.1";
      return Response.json({ ok: true, written: 1 });
    }
    return Response.json({ ok: false, error: "archive_cleared" });
  };

  await importEnergyHistoryRecords();

  assert.deepEqual(requests, ["test-secret.0", "test-secret.0"]);
  assert.equal(state.energyHistoryImportNotice, "");
  assert.match(state.energyHistoryImportError, /energiehistorie is gewist/);
  assert.equal(state.energyHistoryImportBusy, false);
});

test("trend history metadata exposes bounded flash timing evidence", () => {
  const metadata = parseTrendHistoryMetadata([
    "@now|1783851000000",
    "@flash|30 dagen|1 uur geleden|nu|nu|1.5|3",
    "@flash_io|2|0|83|91|0|2|4|97|103|5|7",
  ].join("\n"));

  assert.equal(metadata.writes, 3);
  assert.equal(metadata.eraseCount, 2);
  assert.equal(metadata.eraseFailures, 0);
  assert.equal(metadata.lastEraseDurationMs, 83);
  assert.equal(metadata.maxEraseDurationMs, 91);
  assert.equal(metadata.writeFailures, 0);
  assert.equal(metadata.lastWriteDurationMs, 2);
  assert.equal(metadata.maxWriteDurationMs, 4);
  assert.equal(metadata.lastFlushDurationMs, 97);
  assert.equal(metadata.maxFlushDurationMs, 103);
  assert.equal(metadata.lastIndexUpdateDurationMs, 5);
  assert.equal(metadata.maxIndexUpdateDurationMs, 7);
});

test("trend history flash metrics clamp malformed endpoint values", () => {
  const metadata = parseTrendHistoryMetadata(
    "@flash_io|Infinity|-1|not-a-number|3.9|4294967296|2|4|9.8|-3|4294967297|12",
  );

  assert.equal(metadata.eraseCount, 0);
  assert.equal(metadata.eraseFailures, 0);
  assert.equal(metadata.lastEraseDurationMs, 0);
  assert.equal(metadata.maxEraseDurationMs, 3);
  assert.equal(metadata.writeFailures, 4294967295);
  assert.equal(metadata.lastFlushDurationMs, 9);
  assert.equal(metadata.maxFlushDurationMs, 0);
  assert.equal(metadata.lastIndexUpdateDurationMs, 4294967295);
  assert.equal(metadata.maxIndexUpdateDurationMs, 12);
});

test("trend history flash metrics remain compatible with older firmware", () => {
  const metadata = parseTrendHistoryMetadata("@flash_io|2|0|3|4|0|1|2");

  assert.equal(metadata.maxWriteDurationMs, 2);
  assert.equal(metadata.lastFlushDurationMs, 0);
  assert.equal(metadata.maxFlushDurationMs, 0);
  assert.equal(metadata.lastIndexUpdateDurationMs, 0);
  assert.equal(metadata.maxIndexUpdateDurationMs, 0);
});

test("calibration records are restored before the supply source selection", () => {
  const keys = SETTINGS_BACKUP_SECTIONS.find(({ id }) => id === "sensor_sources").keys;
  assert.deepEqual(
    keys.slice(0, SENSOR_CALIBRATION_KEYS.length + SUPPLY_CALIBRATION_BACKUP_KEYS.length),
    [...SENSOR_CALIBRATION_KEYS, ...SUPPLY_CALIBRATION_BACKUP_KEYS],
  );
  assert.ok(keys.indexOf("waterSupplyHaInputCalibrationIdentity") < keys.indexOf("waterSupplyHaInputCalibrationOffset"));
});

test("installation backup includes the electrical current limit", () => {
  const keys = SETTINGS_BACKUP_SECTIONS.find(({ id }) => id === "installation").keys;
  assert.ok(keys.includes("electricalCurrentLimit"));
});

test("cooling backup contains both Schedule boundaries in restore order", () => {
  const keys = SETTINGS_BACKUP_SECTIONS.find(({ id }) => id === "cooling").keys;
  assert.deepEqual(keys.slice(0, 2), [
    "coolingScheduleStartTime",
    "coolingScheduleEndTime",
  ]);
});

function createCoolingScheduleRestoreFetch({
  currentSource = "Schedule",
  failEndTimeWrite = false,
  failWriteName = "",
  failInitialSourceRead = false,
  omitSourceFromBulk = false,
  reactivateAfterStartTimeWrite = false,
  simulateMqtt = false,
  failMqttModifierInput = false,
} = {}) {
  const values = new Map([
    ["Cooling Enable Source", currentSource],
    ["Cooling schedule start time", "00:00:00"],
    ["Cooling schedule end time", "00:00:00"],
  ]);
  const calls = [];
  let sourceReadFailed = false;

  const response = (payload = {}, ok = true, status = ok ? 200 : 500) => ({
    ok,
    status,
    json: async () => payload,
  });
  const defaultValue = (domain) => {
    if (domain === "switch" || domain === "binary_sensor") return false;
    if (domain === "number" || domain === "sensor") return 0;
    if (domain === "time") return "00:00:00";
    if (domain === "datetime") return "2000-01-01 00:00:00";
    if (domain === "select") return "Disabled";
    return "";
  };

  const fetch = async (rawUrl, options = {}) => {
    const url = new URL(String(rawUrl), "http://openquatt.local");
    if (url.pathname === "/openquatt/entities") {
      const rows = String(new URLSearchParams(options.body).get("entities") || "")
        .split("\n")
        .filter(Boolean);
      const entities = Object.fromEntries(rows.filter((row) =>
        !omitSourceFromBulk || !row.startsWith("coolingEnableSource\t")
      ).map((row) => {
        const [key, domain, name] = row.split("\t");
        const value = values.has(name) ? values.get(name) : defaultValue(domain);
        return [key, { value, state: value }];
      }));
      return response({ entities, missing: [] });
    }
    if (url.pathname === "/openquatt/service-status") {
      return response({ entities: {} });
    }
    if ((simulateMqtt || failMqttModifierInput) && url.pathname === "/mqtt/status") {
      return response({ csrf_token: "test-token" });
    }
    if ((simulateMqtt || failMqttModifierInput) && url.pathname === "/mqtt/save") {
      calls.push(`POST MQTT config enabled=${new URLSearchParams(options.body).get("enabled")}`);
      return response({ ok: true });
    }
    if ((simulateMqtt || failMqttModifierInput) && url.pathname === "/mqtt/input/save") {
      const params = new URLSearchParams(options.body);
      const input = params.get("input");
      calls.push(`POST MQTT input ${input} enabled=${params.get("enabled")}`);
      return input === "heating_curve_modifier"
        && failMqttModifierInput ? response({ ok: false }, false, 500)
        : response({ ok: true });
    }
    if ((simulateMqtt || failMqttModifierInput) && url.pathname === "/mqtt/input/retained/save") {
      return response({ ok: true });
    }

    const parts = url.pathname.split("/").filter(Boolean).map(decodeURIComponent);
    const [domain, name, action] = parts;
    if (options.method === "POST" && action === "set") {
      const value = domain === "select" ? url.searchParams.get("option") : url.searchParams.get("value");
      calls.push(`POST ${name}=${value}`);
      if ((failEndTimeWrite && name === "Cooling schedule end time") || name === failWriteName) {
        return response({}, false, 500);
      }
      values.set(name, value);
      if (reactivateAfterStartTimeWrite && name === "Cooling schedule start time") {
        values.set("Cooling Enable Source", "Schedule");
        calls.push("EXTERNAL Cooling Enable Source=Schedule");
      }
      return response();
    }
    if (failInitialSourceRead && !sourceReadFailed && name === "Cooling Enable Source") {
      sourceReadFailed = true;
      calls.push(`GET ${name}=HTTP 500`);
      return response({}, false, 500);
    }
    calls.push(`GET ${name}=${values.get(name)}`);
    const value = values.has(name) ? values.get(name) : defaultValue(domain);
    return response({ value, state: value });
  };

  return { calls, fetch, values };
}

async function runCoolingScheduleRestore(fetchImpl, {
  backupSource = "Schedule",
  includeEndTime = true,
  includeSource = true,
  includeStartTime = true,
  extraSensorSources = {},
  extraCooling = {},
  powerHouseSettings = {},
  mqtt = null,
} = {}) {
  const originalFetch = globalThis.fetch;
  const previousNativeOpen = state.nativeOpen;
  const previousEntities = state.entities;
  const previousDrafts = state.drafts;
  try {
    globalThis.fetch = fetchImpl;
    state.nativeOpen = true;
    state.entities = {};
    state.drafts = {};
    state.settingsBackupBusy = false;
    state.settingsBackupMqttPassword = "";
    state.settingsBackupRestoreResult = null;
    state.settingsBackupDraft = {
      schema_version: 2,
      settings: {
        powerHouse: powerHouseSettings,
        sensor_sources: { ...(includeSource ? { coolingEnableSource: backupSource } : {}), ...extraSensorSources },
        cooling: {
          ...(includeStartTime ? { coolingScheduleStartTime: "08:00:00" } : {}),
          ...(includeEndTime ? { coolingScheduleEndTime: "18:00:00" } : {}),
          ...extraCooling,
        },
      },
      mqtt,
    };
    await restoreSettingsBackup();
    return state.settingsBackupRestoreResult;
  } finally {
    globalThis.fetch = originalFetch;
    state.nativeOpen = previousNativeOpen;
    state.entities = previousEntities;
    state.drafts = previousDrafts;
    state.settingsBackupDraft = null;
    state.settingsBackupBusy = false;
  }
}

test("backup marks defrost recovery restored only after a confirmed boolean write", async () => {
  const name = "Power House - Defrost recovery";
  const key = "phDefrostRecoveryEnabled";
  for (const [value, changesOnWrite, expectedWrites, applied] of [
    [true, true, ["/turn_on"], true],
    [true, false, ["/turn_on"], false],
    ["false", true, [], false],
  ]) {
    const harness = createCoolingScheduleRestoreFetch();
    const writes = [];
    let reads = 0;
    const result = await runCoolingScheduleRestore(async (rawUrl, options = {}) => {
      const url = new URL(String(rawUrl), "http://openquatt.local");
      const switchPath = "/switch/" + encodeURIComponent(name);
      if (options.method === "POST" && url.pathname.startsWith(switchPath + "/")) {
        const action = url.pathname.slice(switchPath.length);
        writes.push(action);
        if (changesOnWrite) harness.values.set(name, action === "/turn_on");
        return { ok: true };
      }
      if (url.pathname === switchPath) reads += 1;
      return harness.fetch(rawUrl, options);
    }, {
      includeSource: false, includeStartTime: false, includeEndTime: false,
      powerHouseSettings: { [key]: value },
    });
    assert.deepEqual(writes, expectedWrites);
    assert.equal(result.applied.includes(key), applied);
    assert.equal(result.skipped.some((item) => item.key === key && item.severity === "error"), !applied);
    if (writes.length) assert.ok(reads > 0);
  }
});

test("Schedule restore confirms Disabled and both times before reactivation", async () => {
  const harness = createCoolingScheduleRestoreFetch();
  const result = await runCoolingScheduleRestore(harness.fetch);

  const disabledWrite = harness.calls.indexOf("POST Cooling Enable Source=Disabled");
  const startWrite = harness.calls.indexOf("POST Cooling schedule start time=08:00:00");
  const startRead = harness.calls.indexOf("GET Cooling schedule start time=08:00:00");
  const endWrite = harness.calls.indexOf("POST Cooling schedule end time=18:00:00");
  const endRead = harness.calls.indexOf("GET Cooling schedule end time=18:00:00");
  const disabledRead = harness.calls.lastIndexOf("GET Cooling Enable Source=Disabled");
  const scheduleWrite = harness.calls.lastIndexOf("POST Cooling Enable Source=Schedule");
  assert.ok(disabledWrite >= 0 && disabledWrite < startWrite);
  assert.ok(startWrite < startRead && startRead < endWrite);
  assert.ok(endWrite < endRead && endRead < disabledRead && disabledRead < scheduleWrite);
  assert.equal(harness.values.get("Cooling Enable Source"), "Schedule");
  assert.ok(result.applied.includes("coolingScheduleStartTime"));
  assert.ok(result.applied.includes("coolingScheduleEndTime"));
  assert.ok(result.applied.includes("coolingEnableSource"));
});

const WEEKLY_COOLING_BACKUP = {
  coolingScheduleStartTimeB: "10:00:00",
  coolingScheduleEndTimeB: "16:00:00",
  coolingScheduleDaysA: 31,
  coolingScheduleDaysB: 96,
};

test("cooling backup keeps the weekly schedule keys after both boundaries", () => {
  const keys = SETTINGS_BACKUP_SECTIONS.find(({ id }) => id === "cooling").keys;
  assert.deepEqual(keys.slice(2, 6), Object.keys(WEEKLY_COOLING_BACKUP));
});

test("Schedule restore confirms the weekly schedule before reactivation", async () => {
  const harness = createCoolingScheduleRestoreFetch();
  const result = await runCoolingScheduleRestore(harness.fetch, { extraCooling: WEEKLY_COOLING_BACKUP });

  const daysWrite = harness.calls.indexOf("POST Cooling schedule 2 days=96");
  const daysRead = harness.calls.indexOf("GET Cooling schedule 2 days=96");
  const scheduleWrite = harness.calls.lastIndexOf("POST Cooling Enable Source=Schedule");
  assert.ok(daysWrite >= 0 && daysWrite < daysRead && daysRead < scheduleWrite);
  assert.ok(harness.calls.includes("GET Cooling schedule 2 start time=10:00:00"));
  assert.equal(harness.values.get("Cooling Enable Source"), "Schedule");
  for (const key of Object.keys(WEEKLY_COOLING_BACKUP)) assert.ok(result.applied.includes(key), key);
});

test("Schedule restore stays Disabled when a day mask cannot be confirmed", async () => {
  const harness = createCoolingScheduleRestoreFetch({ failWriteName: "Cooling schedule 1 days" });
  const result = await runCoolingScheduleRestore(harness.fetch, { extraCooling: WEEKLY_COOLING_BACKUP });

  assert.equal(harness.values.get("Cooling Enable Source"), "Disabled");
  assert.equal(result.applied.includes("coolingEnableSource"), false);
  assert.ok(result.skipped.some(({ key }) => key === "coolingScheduleDaysA"));
});

test("Schedule restore stays Disabled when one time cannot be confirmed", async () => {
  const harness = createCoolingScheduleRestoreFetch({ failEndTimeWrite: true });
  const result = await runCoolingScheduleRestore(harness.fetch);

  assert.equal(harness.values.get("Cooling Enable Source"), "Disabled");
  assert.equal(result.applied.includes("coolingEnableSource"), false);
  assert.ok(result.skipped.some(({ key, reason }) =>
    key === "coolingScheduleEndTime" && reason === "Schrijven mislukt"));
  assert.ok(result.skipped.some(({ key, reason }) =>
    key === "coolingEnableSource" && reason === "Bron niet toegepast"));
});

test("MQTT-herstel activeert de stooklijn-offsetbron niet als het inputtopic faalt", async () => {
  const harness = createCoolingScheduleRestoreFetch({ failMqttModifierInput: true });
  const mqtt = normalizeSettingsBackupMqttConfig({
    enabled: true,
    broker: "mqtt.local",
    port: 1883,
    input_enabled: { heating_curve_modifier: false },
  });
  const result = await runCoolingScheduleRestore(harness.fetch, {
    includeSource: false,
    includeStartTime: false,
    includeEndTime: false,
    extraSensorSources: { heatingCurveModifierSource: "MQTT" },
    mqtt,
  });

  assert.ok(harness.calls.includes("POST MQTT input heating_curve_modifier enabled=false"));
  assert.ok(!harness.calls.includes("POST Heating Curve Modifier Source=MQTT"));
  assert.equal(result.applied.includes("heatingCurveModifierSource"), false);
  assert.ok(result.skipped.some(({ key }) => key === "heatingCurveModifierSource"));
});

test("MQTT-herstel schrijft het uitgeschakelde modifiertopic vóór bronactivatie", async () => {
  const harness = createCoolingScheduleRestoreFetch({ simulateMqtt: true });
  const mqtt = normalizeSettingsBackupMqttConfig({
    enabled: true,
    broker: "mqtt.local",
    port: 1883,
    input_enabled: { heating_curve_modifier: false },
  });
  const result = await runCoolingScheduleRestore(harness.fetch, {
    includeSource: false,
    includeStartTime: false,
    includeEndTime: false,
    extraSensorSources: { heatingCurveModifierSource: "MQTT" },
    mqtt,
  });

  const topicWrite = harness.calls.indexOf("POST MQTT input heating_curve_modifier enabled=false");
  const mqttEnable = harness.calls.indexOf("POST MQTT config enabled=true");
  const sourceWrite = harness.calls.indexOf("POST Heating Curve Modifier Source=MQTT");
  assert.ok(topicWrite >= 0 && topicWrite < mqttEnable && mqttEnable < sourceWrite);
  assert.ok(result.applied.includes("mqtt.input_enabled.heating_curve_modifier"));
  assert.ok(result.applied.includes("heatingCurveModifierSource"));
});

test("restore defers a non-Schedule cooling source while the current Schedule is active", async () => {
  const harness = createCoolingScheduleRestoreFetch();
  const result = await runCoolingScheduleRestore(harness.fetch, { backupSource: "HA input" });

  const disabledWrite = harness.calls.indexOf("POST Cooling Enable Source=Disabled");
  const startWrite = harness.calls.indexOf("POST Cooling schedule start time=08:00:00");
  const endWrite = harness.calls.indexOf("POST Cooling schedule end time=18:00:00");
  const restoredSourceWrite = harness.calls.lastIndexOf("POST Cooling Enable Source=HA input");
  const finalGuardWrite = harness.calls.lastIndexOf("POST Cooling Enable Source=Disabled");
  assert.ok(disabledWrite >= 0 && disabledWrite < startWrite);
  assert.ok(startWrite < endWrite && endWrite < restoredSourceWrite);
  assert.ok(endWrite < finalGuardWrite && finalGuardWrite < restoredSourceWrite);
  assert.equal(harness.values.get("Cooling Enable Source"), "HA input");
  assert.ok(result.applied.includes("coolingEnableSource"));
});

test("Schedule restore fails closed across a missing bulk source and failed initial read", async () => {
  const harness = createCoolingScheduleRestoreFetch({
    failInitialSourceRead: true,
    omitSourceFromBulk: true,
  });
  await runCoolingScheduleRestore(harness.fetch, {
    backupSource: "HA input",
    includeEndTime: false,
    includeStartTime: false,
  });

  const failedRead = harness.calls.indexOf("GET Cooling Enable Source=HTTP 500");
  const disabledWrite = harness.calls.indexOf("POST Cooling Enable Source=Disabled");
  assert.ok(failedRead >= 0 && failedRead < disabledWrite);
  assert.equal(harness.values.get("Cooling Enable Source"), "HA input");
});

test("Schedule restore trims the selected source before applying its safety gate", async () => {
  const harness = createCoolingScheduleRestoreFetch({ currentSource: "HA input" });
  const result = await runCoolingScheduleRestore(harness.fetch, { backupSource: " Schedule " });

  assert.ok(harness.calls.indexOf("POST Cooling Enable Source=Disabled") >= 0);
  assert.equal(harness.values.get("Cooling Enable Source"), "Schedule");
  assert.ok(result.applied.includes("coolingEnableSource"));
});

test("Schedule restore disables again when the source changes between time writes", async () => {
  const harness = createCoolingScheduleRestoreFetch({
    currentSource: "HA input",
    reactivateAfterStartTimeWrite: true,
  });
  await runCoolingScheduleRestore(harness.fetch, { backupSource: "HA input" });

  const startWrite = harness.calls.indexOf("POST Cooling schedule start time=08:00:00");
  const externalChange = harness.calls.indexOf("EXTERNAL Cooling Enable Source=Schedule");
  const secondDisable = harness.calls.indexOf("POST Cooling Enable Source=Disabled", externalChange);
  const endWrite = harness.calls.indexOf("POST Cooling schedule end time=18:00:00");
  assert.ok(startWrite < externalChange && externalChange < secondDisable);
  assert.ok(secondDisable < endWrite);
});

test("backup without cooling window values preserves the current Schedule source", async () => {
  const harness = createCoolingScheduleRestoreFetch();
  await runCoolingScheduleRestore(harness.fetch, {
    includeEndTime: false,
    includeSource: false,
    includeStartTime: false,
  });

  assert.equal(harness.values.get("Cooling Enable Source"), "Schedule");
  assert.equal(harness.calls.some((call) => call.startsWith("POST Cooling Enable Source=")), false);
});

test("requested Schedule with one boundary stays Disabled", async () => {
  const harness = createCoolingScheduleRestoreFetch();
  const result = await runCoolingScheduleRestore(harness.fetch, { includeEndTime: false });

  assert.equal(harness.values.get("Cooling Enable Source"), "Disabled");
  assert.equal(harness.calls.includes("POST Cooling Enable Source=Schedule"), false);
  assert.ok(result.skipped.some(({ key, reason }) =>
    key === "coolingEnableSource" && reason === "Bron niet toegepast"));
});

test("completed backup restore disables telemetry only for incomplete setup", () => {
  assert.equal(shouldDisableUsageTelemetryForSetupRestore(true, false), true);
  assert.equal(shouldDisableUsageTelemetryForSetupRestore(true, true), false);
  assert.equal(shouldDisableUsageTelemetryForSetupRestore(false, false), false);
  assert.equal(isUsageTelemetrySetupCompletionSafe(true, false, false), false);
  assert.equal(isUsageTelemetrySetupCompletionSafe(true, false, true), true);
  assert.equal(isUsageTelemetrySetupCompletionSafe(true, true, false), true);
});

test("decision log storage metadata normalizes firmware values", () => {
  const metadata = parseDecisionLogStorageMetadata({
    enabled: true,
    available: true,
    stored_events: 420,
    capacity_events: 5120,
    retention_days: 7,
    oldest_epoch_s: 1783700000,
    newest_epoch_s: 1783850000,
    last_flush_epoch_s: 1783851000,
    storage_bytes: 131072,
    write_count: 44,
  });

  assert.deepEqual(metadata, {
    enabled: true,
    available: true,
    storedEvents: 420,
    capacityEvents: 5120,
    retentionDays: 7,
    oldestEpochS: 1783700000,
    newestEpochS: 1783850000,
    lastFlushEpochS: 1783851000,
    storageBytes: 131072,
    writeCount: 44,
  });
});

test("decision log storage metadata clamps invalid counters", () => {
  const metadata = parseDecisionLogStorageMetadata({
    stored_events: -3,
    capacity_events: 0,
    storage_bytes: "invalid",
  });

  assert.equal(metadata.enabled, false);
  assert.equal(metadata.available, false);
  assert.equal(metadata.storedEvents, 0);
  assert.equal(metadata.capacityEvents, 5120);
  assert.equal(metadata.retentionDays, 7);
  assert.equal(metadata.storageBytes, 0);
});

test("Power House backup includes the optional restart cooldown without changing its schema", () => {
  const keys = SETTINGS_BACKUP_SECTIONS.find(({ id }) => id === "powerHouse").keys;
  assert.ok(keys.includes("phRunExtensionRestartCooldown"));
  assert.equal(ENTITY_DEFS.phRunExtensionRestartCooldown.name, "Power House run extension restart cooldown");
  assert.equal(ENTITY_DEFS.phRunExtensionRestartCooldown.optional, true);
});
