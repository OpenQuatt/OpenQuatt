import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  clearTimeout: globalThis.clearTimeout,
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
};

const { ENTITY_DEFS, SETTINGS_BACKUP_SCHEMA_VERSION } = await import("../js/src/core/config.js");
const { state } = await import("../js/src/core/state.js");
const { buildSettingsBackupSnapshot, parseSettingsBackupPayload, restoreSettingsBackup } = await import("../js/src/features/storage-history.js");

const liveInputs = {
  apiInputOutsideTemperature: -40,
  apiInputRoomTemperature: 0,
  apiInputRoomSetpoint: 5,
  apiInputHeatingEnable: true,
  apiInputCoolingEnable: true,
  apiInputCoolingDewPoint: -20,
  apiInputExternalHeatDemand: 9000,
  apiInputHeatingSupplyTarget: 60,
  apiInputHeatingCurveModifier: 10,
};

function withBackupState(run) {
  const previous = {
    drafts: state.drafts,
    entities: state.entities,
    nativeOpen: state.nativeOpen,
    settingsBackupBusy: state.settingsBackupBusy,
    settingsBackupDraft: state.settingsBackupDraft,
    settingsBackupError: state.settingsBackupError,
    settingsBackupMqttPassword: state.settingsBackupMqttPassword,
    settingsBackupRestoreResult: state.settingsBackupRestoreResult,
  };
  state.drafts = {};
  state.entities = {};
  state.nativeOpen = true;
  state.settingsBackupBusy = false;
  state.settingsBackupError = "";
  state.settingsBackupMqttPassword = "";
  state.settingsBackupRestoreResult = null;
  return Promise.resolve().then(run).finally(() => Object.assign(state, previous));
}

test("settings export excludes live API values regardless of their validity and retains source settings", async () => {
  await withBackupState(() => {
    state.entities = {
      ...Object.fromEntries(Object.entries(liveInputs).flatMap(([key, value]) => [
        [key, { value }],
        [`${key}Valid`, { value: key !== "apiInputOutsideTemperature" }],
      ])),
      outsideTempSource: { value: "Auto" },
      roomTempSource: { value: "HA input" },
      heatingEnableSource: { value: "API input" },
      housePower: { value: 8000 },
    };
    const snapshot = buildSettingsBackupSnapshot();
    const values = Object.assign({}, ...Object.values(snapshot.settings));
    for (const key of Object.keys(liveInputs)) {
      assert.equal(Object.hasOwn(values, key), false, `${key} is live input, not a setting`);
    }
    assert.equal(snapshot.settings.sensor_sources.outsideTempSource, "Auto");
    assert.equal(snapshot.settings.sensor_sources.roomTempSource, "HA input");
    assert.equal(snapshot.settings.sensor_sources.heatingEnableSource, "API input");
    assert.equal(snapshot.settings.powerHouse.housePower, 8000);
    assert.equal(snapshot.schema_version, SETTINGS_BACKUP_SCHEMA_VERSION);
  });
});

function createRestoreController(frequencySettings = {}, ignoreWrite = "") {
  const calls = [];
  const sources = new Map();
  const frequencyWrites = [];
  const inputs = Object.fromEntries(Object.keys(liveInputs).map((key) => [key, {
    value: key === "apiInputOutsideTemperature" ? -40 : 21,
    valid: key === "apiInputRoomTemperature",
    lastUpdateMs: key === "apiInputRoomTemperature" ? 1000 : null,
  }]));
  const initialInputs = structuredClone(inputs);
  let housePower = 7020;
  const response = (payload = {}) => ({ ok: true, status: 200, json: async () => payload });
  const entityPayload = (key, domain, name) => {
    const value = inputs[key]?.value ?? frequencySettings[key] ?? sources.get(name)
      ?? (key === "housePower" ? housePower : domain === "select" ? "Disabled" : 0);
    return { value, state: value, min_value: -40, max_value: 30000, step: 0.1 };
  };
  const fetch = async (rawUrl, options = {}) => {
    const url = new URL(String(rawUrl), "http://openquatt.local");
    if (url.pathname === "/openquatt/entities") {
      const rows = String(new URLSearchParams(options.body).get("entities") || "").split("\n").filter(Boolean);
      return response({ entities: Object.fromEntries(rows.map((row) => {
        const [key, domain, name] = row.split("\t");
        return [key, entityPayload(key, domain, name)];
      })), missing: [] });
    }
    if (url.pathname === "/openquatt/service-status") return response({ entities: {} });
    if (url.pathname === "/mqtt/status") return response({ csrf_token: "mock-token" });
    if (url.pathname.startsWith("/mqtt/")) return response({ ok: true });
    const [domain, name, action] = url.pathname.split("/").filter(Boolean).map(decodeURIComponent);
    const key = Object.keys(ENTITY_DEFS).find((key) => ENTITY_DEFS[key].name === name);
    if (options.method === "POST") {
      calls.push(url.pathname);
      if (Object.hasOwn(frequencySettings, key)) {
        const write = domain === "select" ? url.searchParams.get("option") : Number(url.searchParams.get("value"));
        frequencyWrites.push([key, write]);
        if (key !== ignoreWrite) frequencySettings[key] = write;
      } else if (inputs[key]) {
        inputs[key] = { value: Number(url.searchParams.get("value")), valid: true, lastUpdateMs: 60000 };
      } else if (domain === "select" && action === "set") {
        if (key !== ignoreWrite) sources.set(name, url.searchParams.get("option"));
      } else if (key === "housePower") {
        housePower = Number(url.searchParams.get("value"));
      }
      return response();
    }
    return response(entityPayload(key, domain, name));
  };
  return { calls, fetch, inputs, initialInputs, sources, frequencyWrites, getHousePower: () => housePower };
}

test("legacy CiC settings are excluded from new backups and old source choices are migrated", async (t) => {
  const controller = createRestoreController();
  t.mock.method(globalThis, "fetch", controller.fetch);
  await withBackupState(async () => {
    state.entities = {
      cicCompatibilityMode: { value: true },
      cicPollingEnabled: { value: true },
    };
    const snapshot = buildSettingsBackupSnapshot();
    assert.equal(Object.hasOwn(snapshot.settings.integrations, "cicPollingEnabled"), false);
    assert.equal(Object.hasOwn(snapshot.settings.integrations, "cicCompatibilityMode"), false);
    state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
      schema_version: 3,
      settings: {
        integrations: { cicCompatibilityMode: true, cicPollingEnabled: true },
        sensor_sources: { roomTempSource: "CIC", heatingEnableSource: "CIC", coolingEnableSource: "CIC or HA input" },
        powerHouse: { housePower: 8000 },
      },
    }));
    await restoreSettingsBackup();
    const result = state.settingsBackupRestoreResult;
    assert.ok(result, state.settingsBackupError);
    assert.ok(result.unknown.some((item) => item.key === "cicCompatibilityMode"));
    assert.ok(result.unknown.some((item) => item.key === "cicPollingEnabled"));
    assert.equal(controller.sources.get("Room Temperature Source"), "OT thermostat");
    assert.equal(controller.sources.get("Heating Enable Source"), "OT thermostat");
    assert.equal(controller.sources.get("Cooling Enable Source"), "HA input");
    assert.ok(result.applied.includes("heatingEnableSource"));
    assert.ok(controller.calls.every((path) => !/compatibility/i.test(path)));
    assert.equal(controller.getHousePower(), 8000);
  });
});

for (const { generation, backupFlow, qFlow, expected, refused } of [
  { generation: "V1", backupFlow: "CIC", expected: "Local" },
  { generation: "V1", backupFlow: "CIC", qFlow: "Outdoor unit", expected: "Local" },
  { generation: "V1.5", backupFlow: "CIC", qFlow: "Outdoor unit", expected: "Outdoor unit" },
  { generation: "V1", backupFlow: "Outdoor unit", qFlow: "Auto", expected: "Auto" },
  { generation: "V1", backupFlow: "CIC", expected: "Auto", refused: "qFlowSource" },
  { generation: "V1", backupFlow: "CIC", expected: "Auto", refused: "hpGeneration" },
]) {
  test(`restore flow for ${generation}, ${backupFlow}, Q ${qFlow ?? "omitted"}${refused ? ` (${refused} refused)` : ""}`, async (t) => {
    const settings = { hpGeneration: "V2", qFlowSource: "Auto" };
    const controller = createRestoreController(settings, refused ?? "");
    t.mock.method(globalThis, "fetch", controller.fetch);
    await withBackupState(async () => {
      state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
        schema_version: 3,
        settings: {
          installation: { hpGeneration: generation },
          sensor_sources: { flowSource: backupFlow, ...(qFlow ? { qFlowSource: qFlow } : {}) },
        },
      }));
      await restoreSettingsBackup();
      assert.equal(settings.hpGeneration, refused ? "V2" : generation);
      assert.equal(settings.qFlowSource, expected);
      if (refused) {
        assert.match(state.controlError || state.settingsBackupError, /CiC/);
        assert.equal(state.settingsBackupRestoreResult, null);
        assert.equal(controller.sources.has("Flow Source"), false);
        assert.ok(state.settingsBackupDraft);
      } else {
        const result = state.settingsBackupRestoreResult;
        assert.ok(result, state.settingsBackupError);
        assert.equal(controller.sources.get("Flow Source"), "Outdoor unit");
        assert.ok(result.applied.includes("qFlowSource"));
      }
    });
  });
}

for (const schemaVersion of [1, 2, 3]) {
  for (const outsideSource of ["Auto", "Outdoor unit", "HA input", "API input", "MQTT"]) {
    if (schemaVersion === 1 && outsideSource === "MQTT") continue;
    test(`schema ${schemaVersion} restore skips stale API inputs and preserves ${outsideSource}`, async () => {
      const controller = createRestoreController();
      const previousFetch = globalThis.fetch;
      try {
        globalThis.fetch = controller.fetch;
        await withBackupState(async () => {
          state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
            schema_version: schemaVersion,
            settings: {
              sensor_sources: {
                ...liveInputs,
                outsideTempSource: outsideSource,
                roomTempSource: "HA input",
                roomSetpointSource: "API input",
                heatingEnableSource: "Disabled",
              },
              powerHouse: { housePower: 8000 },
            },
            ...(outsideSource === "MQTT" ? { mqtt: { enabled: true, broker: "mqtt.local", port: 1883 } } : {}),
          }));
          await restoreSettingsBackup();
          const result = state.settingsBackupRestoreResult;
          assert.ok(result, state.settingsBackupError);
          assert.equal(controller.calls.some((path) => path.includes("api_input_")), false);
          assert.deepEqual(controller.inputs, controller.initialInputs, "restore must not refresh, validate or overwrite live inputs");
          assert.equal(controller.sources.get("Outside Temperature Source"), outsideSource);
          assert.equal(controller.sources.get("Room Temperature Source"), "HA input");
          assert.equal(controller.sources.get("Room Setpoint Source"), "API input");
          assert.equal(controller.getHousePower(), 8000);
          assert.ok(result.applied.includes("housePower"));
          for (const key of Object.keys(liveInputs)) {
            assert.equal(result.applied.includes(key), false);
            assert.ok(result.unknown.some((item) => item.key === key), `${key} must be reported as not restored`);
          }
        });
      } finally {
        globalThis.fetch = previousFetch;
      }
    });
  }
}

for (const [scope, failed] of [["Off", ""], ["Quiet hours", ""], ["Always", "hp1ExcludeMaxHz"]]) {
  test(`frequency restore confirms the band before changing scope to ${scope}`, async () => {
    const stored = { hp1ExcludeScope: "Always", hp1ExcludeMinHz: 55, hp1ExcludeMaxHz: 70 };
    const controller = createRestoreController(stored, failed);
    const previousFetch = globalThis.fetch;
    try {
      globalThis.fetch = controller.fetch;
      await withBackupState(async () => {
        state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
          schema_version: SETTINGS_BACKUP_SCHEMA_VERSION,
          settings: { compressor: { hp1ExcludeScope: scope, hp1ExcludeMinHz: 40, hp1ExcludeMaxHz: 43 } },
        }));
        await restoreSettingsBackup();
        const result = state.settingsBackupRestoreResult;
        assert.ok(result, state.settingsBackupError);
        assert.deepEqual(controller.frequencyWrites, [
          ["hp1ExcludeScope", "Off"], ["hp1ExcludeMinHz", 40], ["hp1ExcludeMaxHz", 43],
          ...(!failed && scope !== "Off" ? [["hp1ExcludeScope", scope]] : []),
        ]);
        assert.equal(stored.hp1ExcludeScope, failed ? "Off" : scope);
        assert.equal(result.applied.includes("hp1ExcludeScope"), !failed);
        assert.equal(result.applied.includes("hp1ExcludeMaxHz"), !failed);
      });
    } finally {
      globalThis.fetch = previousFetch;
    }
  });
}

for (const [ignoredField, actualScope, detail] of [
  ["hp1ExcludeMinHz", "Off", /staat op Uit na de mislukte herstelpoging/],
  ["hp1ExcludeScope", "Always", /is niet bevestigd/],
]) {
  test(`a partial frequency restore reports the implicit scope after a failed write to ${ignoredField}`, async () => {
    const stored = { hp1ExcludeScope: "Always", hp1ExcludeMinHz: 55, hp1ExcludeMaxHz: 70 };
    const controller = createRestoreController(stored, ignoredField);
    const previousFetch = globalThis.fetch;
    try {
      globalThis.fetch = controller.fetch;
      await withBackupState(async () => {
        state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
          schema_version: SETTINGS_BACKUP_SCHEMA_VERSION,
          settings: { compressor: { hp1ExcludeMinHz: 40 } },
        }));
        await restoreSettingsBackup();
        const result = state.settingsBackupRestoreResult;
        assert.ok(result, state.settingsBackupError);
        assert.equal(stored.hp1ExcludeScope, actualScope);
        assert.deepEqual(controller.frequencyWrites, [
          ["hp1ExcludeScope", "Off"],
          ...(ignoredField === "hp1ExcludeMinHz" ? [["hp1ExcludeMinHz", 40]] : []),
        ]);
        const scope = result.skipped.filter(({ key }) => key === "hp1ExcludeScope");
        assert.equal(scope.length, 1);
        assert.equal(scope[0].severity, "error");
        assert.match(scope[0].detail, detail);
      });
    } finally {
      globalThis.fetch = previousFetch;
    }
  });
}

test("an unconfirmed CiC heating permission migration stops the settings restore", async (t) => {
  const controller = createRestoreController({}, "heatingEnableSource");
  t.mock.method(globalThis, "fetch", controller.fetch);
  await withBackupState(async () => {
    state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
      schema_version: 3,
      settings: {
        sensor_sources: { heatingEnableSource: "CIC" },
        powerHouse: { housePower: 8000 },
        operation: { openquattEnabled: true },
        installation: { setupComplete: true },
      },
    }));
    await restoreSettingsBackup();
    assert.equal(state.settingsBackupRestoreResult, null);
    assert.match(state.controlError || state.settingsBackupError, /OpenTherm/);
    assert.ok(state.settingsBackupDraft);
    assert.ok(controller.calls.includes("/select/Heating%20Enable%20Source/set"));
    assert.ok(controller.calls.every((path) => !/enable|complete/i.test(path) || path.includes("Heating")));
    assert.equal(controller.getHousePower(), 7020);
  });
});

test("restoring only an active scope rejects a stored inverted band", async () => {
  const stored = { hp1ExcludeScope: "Off", hp1ExcludeMinHz: 55, hp1ExcludeMaxHz: 40 };
  const controller = createRestoreController(stored);
  const previousFetch = globalThis.fetch;
  try {
    globalThis.fetch = controller.fetch;
    await withBackupState(async () => {
      state.settingsBackupDraft = parseSettingsBackupPayload(JSON.stringify({
        schema_version: SETTINGS_BACKUP_SCHEMA_VERSION,
        settings: { compressor: { hp1ExcludeScope: "Always" } },
      }));
      await restoreSettingsBackup();
      const result = state.settingsBackupRestoreResult;
      assert.ok(result, state.settingsBackupError);
      assert.deepEqual(controller.frequencyWrites, []);
      assert.equal(stored.hp1ExcludeScope, "Off");
      assert.equal(result.applied.includes("hp1ExcludeScope"), false);
    });
  } finally {
    globalThis.fetch = previousFetch;
  }
});
