import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import { setLocale, t } from "../js/src/i18n/index.js";

import { DEBUG_RECORDING_KEYS, ENTITY_DEFS, FAST_OVERVIEW_KEYS, HEADER_ENTITY_KEYS, OVERVIEW_KEYS, QUICK_STEPS, SETTINGS_KEYS } from "../js/src/core/config.js";

globalThis.__OQ_PREVIEW__ = false;

const { getPrimeBaseKeys } = await import("../js/src/core/entity-sync.js");
const {
  isUsageTelemetryChoiceConfirmed,
  shouldInitializeQuickStartUsageTelemetryChoice,
  waitForUsageTelemetryChoiceConfirmation,
} = await import("../js/src/core/usage-telemetry-domain.js");
const {
  createUsageTelemetryPreview,
  configuredSourceWireValue,
  flowSourceConfigWireValue,
  loadUsageTelemetryPreviewCloudEnabled,
  loadUsageTelemetryPreviewMqttEnabled,
  USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS,
  waterSupplySourceWireValue,
} = await import("../js/src/core/usage-telemetry-preview.js");

test("usage telemetry is hydrated before Quick Start filters optional steps", () => {
  const usageStep = QUICK_STEPS.find((step) => step.id === "usage-telemetry");

  assert.equal(usageStep?.optionalEntity, "usageTelemetryEnabled");
  assert.ok(getPrimeBaseKeys().includes("usageTelemetryEnabled"));
  assert.ok(getPrimeBaseKeys().includes("usageTelemetryChoiceConfigured"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("usageTelemetryEnabled"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("usageTelemetryChoiceConfigured"));
  assert.ok(OVERVIEW_KEYS.includes("usageTelemetryEnabled"));
  assert.ok(OVERVIEW_KEYS.includes("usageTelemetryChoiceConfigured"));
});

test("usage telemetry preview maps live entity values to the wire contract", () => {
  const preview = createUsageTelemetryPreview({
    usageTelemetryInstallationId: "7df1c1f8-fc47-4ac8-b0d7-94d8c42d772f",
    timeNowHhmm: "14:00",
    uptimeRaw: 86420.9,
    projectVersionText: "v0.48.0",
    releaseChannelText: "dev",
    hardwareProfileText: "heatpump_controller_q",
    hardwareRevisionText: "1.0 (batch 42)",
    hardwareSerial: 137,
    installationTopology: "duo",
    connectionText: "WiFi",
    preferredConnection: "Automatic",
    hpGeneration: "V1.5",
    waterSupplySource: "Local",
    localWaterSupplyTempSource: "PT1000",
    flowSource: "Outdoor unit",
    qFlowSource: "Local",
    strategy: "Power House",
    roomTempSource: "OT thermostat",
    roomSetpointSource: "HA input",
    outsideTempSource: "Auto",
    heatingEnableSource: "Disabled",
    coolingEnableSource: "CIC or HA input",
    coolingDewPointSource: "MQTT",
    externalHeatDemandSource: "API input",
    heatingSupplyTargetSource: "Heating curve",
    heapFree: 178432,
    heapMinFree: 151008,
    heapLargestBlock: 98304,
    psramFree: 7023616,
    loopTime: 14.4,
    espInternalTemp: 47.84,
    wifiSignal: -61.04,
    cicPollingEnabled: "ON",
    otEnabled: true,
    boilerCvAssistEnabled: true,
    boilerConnection: "OpenTherm",
    trendHistoryEnabled: true,
    trendHistoryFlashEnabled: false,
    decisionLogHistoryEnabled: false,
    lifetimeEnergyHistoryEnabled: true,
  }, {
    messageId: "preview-message-id",
    mqttEnabled: false,
    cloudEnabled: true,
    nowMs: 1784527200123,
  });

  assert.deepEqual(preview, {
    schema_version: 1,
    message_id: "preview-message-id",
    installation_id: "7df1c1f8-fc47-4ac8-b0d7-94d8c42d772f",
    timestamp_s: 1784527200,
    uptime_s: 86420,
    firmware_version: "v0.48.0",
    release_channel: "dev",
    hardware_profile: "heatpump_controller_q",
    hardware_revision: "1.0 (batch 42)",
    hardware_serial: 137,
    topology: "duo",
    connection: "wifi",
    connection_preference: "auto",
    quatt_hybrid_generation_config: "v1_5",
    water_supply_source: "pt1000",
    odu_fw: [null, null],
    flow_source_config: "controller_local",
    heating_strategy: "power_house",
    room_temperature_source: "opentherm",
    room_setpoint_source: "home_assistant",
    outside_temperature_source: "auto",
    heating_enable_source: "disabled",
    cooling_enable_source: "cic_or_home_assistant",
    cooling_dew_point_source: "mqtt",
    external_heat_demand_source: "api_input",
    heating_supply_target_source: "heating_curve",
    modbus_partial_response_count: null,
    modbus_parse_failed_count: null,
    modbus_recovered_response_count: null,
    modbus_offline_count: null,
    max31865_refin_low_fault_count: null,
    max31865_rtdin_low_fault_count: null,
    max31865_consecutive_errors_fault_count: null,
    heap_free_b: 178432,
    heap_min_free_b: 151008,
    heap_largest_block_b: 98304,
    psram_free_b: 7023616,
    loop_time_ms: 14,
    esp_internal_temp_c: 47.8,
    wifi_rssi_dbm: -61,
    reset_reason: null,
    cic_polling_enabled: null,
    cic_compatibility_enabled: null,
    ot_thermostat_enabled: true,
    boiler_assist_enabled: true,
    boiler_connection: "opentherm",
    mqtt_inputs_enabled: false,
    cloud_enabled: true,
    trend_ram_enabled: true,
    trend_flash_enabled: false,
    decision_log_flash_enabled: false,
    energy_history_flash_enabled: true,
    house_learning_enabled: null,
    ram_log_history_enabled: true,
  });
  const largeCounterPayload = {
    ...preview,
    message_id: "12345678-1234-1234-1234-123456789abc",
    house_learning_enabled: false,
    modbus_partial_response_count: 4294967295,
    modbus_parse_failed_count: 4294967295,
    modbus_recovered_response_count: 4294967295,
    modbus_offline_count: 4294967295,
  };
  assert.ok(Buffer.byteLength(JSON.stringify(largeCounterPayload)) < 2048);
  assert.equal(flowSourceConfigWireValue("Outdoor unit", "Auto", true), "outdoor_unit");
  assert.equal(flowSourceConfigWireValue("Outdoor unit", undefined, false), "outdoor_unit");
  assert.equal(waterSupplySourceWireValue("Local", "DS18B20", true, true), "ds18b20");
  assert.equal(waterSupplySourceWireValue("Local", undefined, false, false), "ds18b20");
  assert.equal(waterSupplySourceWireValue("Local", undefined, false, true), null);
  assert.equal(waterSupplySourceWireValue("CIC", undefined, false, false), "cic");
  assert.equal(waterSupplySourceWireValue("HA input", undefined, false, false), "home_assistant");
  assert.equal(waterSupplySourceWireValue("unknown", undefined, false, false), null);
  assert.equal(configuredSourceWireValue("Schedule"), "schedule");
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("psramFree"));
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("waterSupplySource"));
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("localWaterSupplyTempSource"));
  assert.ok(!USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("modbusPartialResponseCount"));
  assert.ok(!USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("modbusRecoveredResponseCount"));
  assert.ok(!USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("modbusOfflineCount"));
  assert.ok(!USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("webServerLogHistoryEnabled"));
});

test("MAX31865 counters appear only in the Q-controller preview", () => {
  const keys = [
    "max31865_refin_low_fault_count",
    "max31865_rtdin_low_fault_count",
    "max31865_consecutive_errors_fault_count",
  ];
  for (const hardwareProfileText of ["heatpump_controller_q", "ci_c", undefined]) {
    const preview = createUsageTelemetryPreview({ hardwareProfileText });
    for (const key of keys) {
      assert.equal(Object.hasOwn(preview, key), hardwareProfileText === "heatpump_controller_q");
      if (hardwareProfileText === "heatpump_controller_q") {
        assert.equal(preview[key], null);
      }
    }
  }
});

test("Q-board serial preview uses null for unknown, invalid or unsupported hardware", () => {
  for (const [hardwareSerial, expected] of [
    [1, 1], [137, 137], ["1023", 1023], [0, null], ["0", null],
    [undefined, null], [null, null], [NaN, null], ["unknown", null],
    [-1, null], [1024, null], [1.5, null],
  ]) {
    const preview = createUsageTelemetryPreview({ hardwareProfileText: "heatpump_controller_q", hardwareSerial });
    assert.equal(preview.hardware_serial, expected);
  }
  assert.equal(createUsageTelemetryPreview({ hardwareProfileText: "ci_c", hardwareSerial: 137 }).hardware_serial, null);
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("hardwareSerial"));
  assert.equal(ENTITY_DEFS.hardwareSerial.name, "OpenQuatt Hardware Serial");
  for (const locale of ["nl", "en"]) {
    setLocale(locale, { persist: false });
    assert.match(t("usage.inPlatformCopy"), locale === "nl" ? /printserienummer binnen de batch/ : /serial number within its batch/);
  }
  setLocale("nl", { persist: false });
});

test("ODU firmware preview preserves HP order, topology and unknown versions", () => {
  for (const [input, expected] of [
    [{ installationTopology: "single", hp1OduFirmware: "1.25", hp2OduFirmware: "2.02" }, ["1.25"]],
    [{ installationTopology: "duo", hp1OduFirmware: "2.02", hp2OduFirmware: "2.01" }, ["2.02", "2.01"]],
    [{ installationTopology: "duo", hp1OduFirmware: "1.34", hp2OduFirmware: "1.30" }, ["1.34", "1.30"]],
    [{ installationTopology: "duo", hp1OduFirmware: "3.7", hp2OduFirmware: "Unknown" }, ["3.07", null]],
    [{ installationTopology: "duo" }, [null, null]],
    [{}, [null]],
  ]) {
    const payload = createUsageTelemetryPreview({ hpGeneration: "V2", ...input });
    assert.deepEqual(payload.odu_fw, expected);
    assert.equal(payload.quatt_hybrid_generation_config, "v2");
  }
  for (const value of [null, undefined, "", "unknown", "unavailable", "NaN", "0.00", "255.255", "256.01", "2.256", "2.02x", "2e0.2"]) {
    assert.deepEqual(createUsageTelemetryPreview({ hp1OduFirmware: value }).odu_fw, [null]);
  }
  assert.deepEqual(createUsageTelemetryPreview({ hp1OduFirmware: "255.254" }).odu_fw, ["255.254"]);
  for (const key of ["hp1OduFirmware", "hp2OduFirmware"]) {
    assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes(key));
    assert.ok(ENTITY_DEFS[key]);
  }
});

test("passive learning telemetry contains only the optional switch state", () => {
  for (const [value, expected] of [["ON", true], ["OFF", false], [undefined, null]]) {
    const payload = createUsageTelemetryPreview({ houseLearningEnabled: value });
    assert.equal(payload.house_learning_enabled, expected);
    for (const key of ["h_batch", "t0_batch", "u_rls", "c_rls_wh_per_k", "records"]) {
      assert.ok(!(key in payload));
    }
  }
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("houseLearningEnabled"));
  for (const locale of ["nl", "en"]) {
    setLocale(locale, { persist: false });
    assert.match(t("usage.inFeaturesCopy"), locale === "nl" ? /passief leren/ : /passive learning/);
  }
  setLocale("nl", { persist: false });
});

test("time validity is derived from the device clock text entity", () => {
  assert.equal(ENTITY_DEFS.timeValid, undefined);
  assert.ok(HEADER_ENTITY_KEYS.includes("timeNowHhmm"));
  assert.ok(!HEADER_ENTITY_KEYS.includes("timeValid"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("timeNowHhmm"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("timeValid"));
  assert.ok(USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("timeNowHhmm"));
  assert.ok(!USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS.includes("timeValid"));

  const nowMs = 1784527200123;
  assert.equal(createUsageTelemetryPreview({ timeNowHhmm: "23:59" }, { nowMs }).timestamp_s, 1784527200);
  for (const timeNowHhmm of ["invalid", "", "24:00", "12:60", "unknown", "unavailable"]) {
    assert.equal(createUsageTelemetryPreview({ timeNowHhmm }, { nowMs }).timestamp_s, null);
  }
});

test("usage telemetry preview normalizes runtime connection states", () => {
  const preview = createUsageTelemetryPreview({
    connectionText: "Ethernet",
    preferredConnection: "WiFi",
  });
  assert.equal(preview.connection, "eth");
  assert.equal(preview.connection_preference, "wifi");
  assert.equal(createUsageTelemetryPreview({ connectionText: "Not connected" }).connection, "none");
});

test("usage telemetry preview bounds MQTT status and fails closed", async () => {
  let timeoutMs = 0;
  const enabled = await loadUsageTelemetryPreviewMqttEnabled(async (...args) => {
    timeoutMs = args[2];
    return { enabled: true };
  });

  assert.equal(enabled, true);
  assert.equal(timeoutMs, 3000);
  assert.equal(await loadUsageTelemetryPreviewMqttEnabled(async () => ({ enabled: "true" })), null);
  assert.equal(await loadUsageTelemetryPreviewMqttEnabled(async () => { throw new Error("offline"); }), null);
});

test("usage telemetry preview reports the cloud registration, not the requested state", async () => {
  for (const [status, expected] of [
    [{ state: "registered", enabled: false, switching: true }, true],
    [{ state: "unregistering", enabled: false }, true],
    [{ state: "off", enabled: true, switching: true }, false],
    [{ state: "registering", enabled: true }, null],
    [{ state: "unknown" }, null],
    [{}, null],
  ]) {
    assert.equal(await loadUsageTelemetryPreviewCloudEnabled(async (url, options, timeoutMs) => {
      assert.equal(url, "/openquatt/cloud/status");
      assert.equal(options.cache, "no-store");
      assert.equal(timeoutMs, 3000);
      return status;
    }), expected);
    assert.equal(createUsageTelemetryPreview({}, { cloudEnabled: expected }).cloud_enabled, expected);
  }
  assert.equal(await loadUsageTelemetryPreviewCloudEnabled(async () => { throw new Error("offline"); }), null);
});

test("telemetry choice confirmation requires persisted state and the expected value", () => {
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: "ON",
    choiceValue: "ON",
    expectedEnabled: true,
  }), true);
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: "OFF",
    choiceValue: "ON",
    expectedEnabled: false,
  }), true);
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: "OFF",
    choiceValue: "OFF",
    expectedEnabled: false,
  }), false);
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: "ON",
    choiceValue: "ON",
    expectedEnabled: false,
  }), false);
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: undefined,
    choiceValue: "ON",
    expectedEnabled: false,
  }), false);
  assert.equal(isUsageTelemetryChoiceConfirmed({
    telemetryValue: "unknown",
    choiceValue: "ON",
    expectedEnabled: false,
  }), false);
});

test("telemetry choice confirmation waits for a deferred controller write", async () => {
  let telemetryValue = "OFF";
  let choiceValue = "OFF";
  let refreshCount = 0;
  let waitCount = 0;

  const confirmed = await waitForUsageTelemetryChoiceConfirmation({
    refresh: async () => {
      refreshCount += 1;
      if (refreshCount === 3) {
        telemetryValue = "ON";
        choiceValue = "ON";
      }
      return [telemetryValue, choiceValue];
    },
    expectedEnabled: true,
    wait: async (delayMs) => {
      assert.equal(delayMs, 200);
      waitCount += 1;
    },
  });

  assert.equal(confirmed, true);
  assert.equal(refreshCount, 3);
  assert.equal(waitCount, 3);
});

test("telemetry choice confirmation retries a transient refresh failure", async () => {
  let telemetryValue = "OFF";
  let choiceValue = "OFF";
  let refreshCount = 0;

  const confirmed = await waitForUsageTelemetryChoiceConfirmation({
    refresh: async () => {
      refreshCount += 1;
      if (refreshCount === 1) {
        throw new Error("temporary read failure");
      }
      telemetryValue = "ON";
      choiceValue = "ON";
      return [telemetryValue, choiceValue];
    },
    expectedEnabled: true,
    wait: async () => {},
  });

  assert.equal(confirmed, true);
  assert.equal(refreshCount, 2);
});

test("telemetry choice confirmation stops after its bounded retry window", async () => {
  let refreshCount = 0;

  const confirmed = await waitForUsageTelemetryChoiceConfirmation({
    refresh: async () => {
      refreshCount += 1;
      return ["OFF", "ON"];
    },
    expectedEnabled: true,
    wait: async () => {},
  });

  assert.equal(confirmed, false);
  assert.equal(refreshCount, 10);
});

test("telemetry choice confirmation does not start more reads after its deadline", async () => {
  let nowMs = 0;
  let refreshCount = 0;

  const confirmed = await waitForUsageTelemetryChoiceConfirmation({
    refresh: async () => {
      refreshCount += 1;
      nowMs = 3000;
      return ["OFF", "ON"];
    },
    expectedEnabled: true,
    wait: async () => {},
    now: () => nowMs,
  });

  assert.equal(confirmed, false);
  assert.equal(refreshCount, 1);
});

test("Quick Start applies default-on only while no telemetry choice is recorded", () => {
  const base = {
    stepId: "usage-telemetry",
    telemetryAvailable: true,
    choiceAvailable: true,
  };
  assert.equal(shouldInitializeQuickStartUsageTelemetryChoice({ ...base, choiceValue: "OFF" }), true);
  assert.equal(shouldInitializeQuickStartUsageTelemetryChoice({ ...base, choiceValue: "ON" }), false);
  assert.equal(shouldInitializeQuickStartUsageTelemetryChoice({ ...base, choiceValue: "unknown" }), false);
  assert.equal(shouldInitializeQuickStartUsageTelemetryChoice({ ...base, stepId: "confirm", choiceValue: "OFF" }), false);
});

test("Quick Start locks telemetry consent before hydration starts", async () => {
  const quickStartSource = await readFile(new URL("../js/src/features/quickstart.js", import.meta.url), "utf8");
  const quickStartActionsSource = await readFile(new URL("../js/src/features/quickstart-actions.js", import.meta.url), "utf8");
  const quickStartUiActionsSource = await readFile(new URL("../js/src/features/quickstart-ui-actions.js", import.meta.url), "utf8");
  const preparationLockIndex = quickStartUiActionsSource.indexOf("state.busyAction = USAGE_TELEMETRY_PREPARATION_ACTION");
  const hydrationIndex = quickStartUiActionsSource.indexOf("await refreshQuickStartStepHydration(stepId)");

  assert.match(quickStartSource, /state\.loadingEntities \|\| Boolean\(state\.busyAction\)/);
  assert.ok(preparationLockIndex >= 0 && preparationLockIndex < hydrationIndex);
  assert.match(quickStartUiActionsSource, /preparationId !== quickStartPreparationId/);
  assert.match(quickStartUiActionsSource, /"close-quickstart-modal"[\s\S]*quickStartPreparationId \+= 1/);
  const initializeChoiceSource = quickStartActionsSource.slice(
    quickStartActionsSource.indexOf("export async function initializeQuickStartUsageTelemetryChoice"),
    quickStartActionsSource.indexOf("export async function applyQuickStartFlowSourceConfiguration"),
  );
  assert.match(initializeChoiceSource, /usageTelemetryInstallationId/);
});

test("usage telemetry disclosure matches the hourly payload scope", async () => {
  const quickStartSource = await readFile(new URL("../js/src/features/quickstart.js", import.meta.url), "utf8");
  const quickStartActionsSource = await readFile(new URL("../js/src/features/quickstart-actions.js", import.meta.url), "utf8");
  const entityWriteSource = await readFile(new URL("../js/src/core/entity-write-actions.js", import.meta.url), "utf8");
  const settingsSource = await readFile(new URL("../js/src/settings/privacy.js", import.meta.url), "utf8");
  const disclosureSource = await readFile(new URL("../js/src/features/usage-telemetry.js", import.meta.url), "utf8");
  const previewSource = await readFile(new URL("../js/src/core/usage-telemetry-preview.js", import.meta.url), "utf8");
  const entitySyncSource = await readFile(new URL("../js/src/core/entity-sync.js", import.meta.url), "utf8");
  const telemetryYaml = await readFile(new URL("../../oq_usage_telemetry.yaml", import.meta.url), "utf8");
  const telemetryCpp = await readFile(new URL("../../../components/openquatt_usage_telemetry/OpenQuattUsageTelemetry.cpp", import.meta.url), "utf8");

  assert.match(quickStartSource, /renderUsageTelemetryDisclosure\(\)/);
  assert.match(quickStartSource, /data-oq-action="confirm-no-usage-telemetry"/);
  assert.match(entityWriteSource, /commitUsageTelemetrySwitch/);
  assert.match(entityWriteSource, /waitForUsageTelemetryChoiceConfirmation/);
  assert.match(quickStartActionsSource, /waitForUsageTelemetryChoiceConfirmation/);
  assert.match(quickStartActionsSource, /USAGE_TELEMETRY_PREVIEW_ENTITY_KEYS/);
  assert.match(entityWriteSource, /"turn_off"/);
  assert.match(settingsSource, /renderUsageTelemetryDisclosure\(\{ collapsible: true/);
  assert.match(settingsSource, /usageTelemetryDetailsOpen/);
  assert.deepEqual(ENTITY_DEFS.usageTelemetryInstallationId, {
    domain: "text_sensor",
    name: "Usage statistics installation ID",
    optional: true,
  });
  assert.ok(SETTINGS_KEYS.includes("usageTelemetryInstallationId"));
  assert.match(telemetryYaml, /name: "Usage statistics installation ID"[\s\S]*internal: true/);
  assert.match(disclosureSource, /settings && enabled && hasEntity\("usageTelemetryInstallationId"\)/);
  assert.match(disclosureSource, /oq-usage-consent-installation-id/);
  for (const key of ["oftenCopy", "networkNote", "inStatusCopy", "inFeaturesCopy", "inPlatformCopy", "inCrashCopy", "exLocalCopy", "exIdentityCopy", "exampleTitle", "exampleLive", "exampleCounters"]) {
    assert.match(disclosureSource, new RegExp(`usage\\.${key}`));
  }
  setLocale("nl", { persist: false, notify: false });
  assert.match(t("usage.oftenCopy"), /vrijwel direct en daarna ongeveer elk uur/);
  assert.match(t("usage.networkNote"), /OpenQuatt-loggingserver/);
  setLocale("en", { persist: false, notify: false });
  assert.match(t("usage.oftenCopy"), /almost immediately and then about every hour/);
  assert.match(t("usage.networkNote"), /OpenQuatt logging server/);
  setLocale("nl", { persist: false, notify: false });
  assert.match(previewSource, /captureUsageTelemetryPreview/);
  assert.match(previewSource, /schema_version/);
  assert.match(previewSource, /timestamp_s/);
  assert.match(entitySyncSource, /shouldCaptureUsageTelemetryPreview/);
  const configFields = [
    "quatt_hybrid_generation_config",
    "water_supply_source",
    "flow_source_config",
    "heating_strategy",
    "room_temperature_source",
    "room_setpoint_source",
    "outside_temperature_source",
    "heating_enable_source",
    "cooling_enable_source",
    "cooling_dew_point_source",
    "external_heat_demand_source",
    "heating_supply_target_source",
    "modbus_partial_response_count",
    "modbus_parse_failed_count",
    "modbus_recovered_response_count",
    "modbus_offline_count",
  ];
  for (const field of configFields) {
    assert.match(previewSource, new RegExp(field));
    assert.match(telemetryCpp, new RegExp(`"${field}"`));
  }
  assert.match(disclosureSource, /oq-usage-consent-details/);
  assert.match(disclosureSource, /data-oq-action="toggle-usage-telemetry-details"/);
  assert.match(disclosureSource, /usage\.networkNote/);
  setLocale("nl", { persist: false, notify: false });
  assert.match(t("usage.networkNote"), /technisch wel het bron-IP-adres zien/);
  assert.match(t("usage.networkNote"), /OpenQuatt slaat dit IP-adres niet op/);
  assert.doesNotMatch(disclosureSource, /poort 1883|brokercredential|MQTT-broker|startvertraging|jitter/);
});
