import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;

const { DEBUG_RECORDING_KEYS, ENTITY_DEFS } = await import("../js/src/core/config.js");
await import("../js/src/core/feature-state.js");

const FIRMWARE_ENTITY_PACKAGES = [
  "../../oq_flow_control.yaml",
  "../../oq_installation_monitoring.yaml",
  "../../oq_boiler_control.yaml",
  "../../oq_boiler_opentherm.yaml",
  "../../oq_boiler_test.yaml",
  "../../oq_commissioning.yaml",
  "../../oq_heating_curve_strategy.yaml",
  "../../oq_sensor_sources.yaml",
  "../../oq_sensor_source_selects_opentherm.yaml",
  "../../oq_ot_slave.yaml",
  "../../oq_power_house_strategy.yaml",
  "../../oq_cooling_strategy.yaml",
  "../../oq_thermal_request_control.yaml",
  "../../oq_supervisory_controlmode.yaml",
];

const OBSERVABILITY_KEYS = [
  "flowOutputIpwm",
  "hp1CompressorStarts2h",
  "hp1CompressorStarts6h",
  "hp1CompressorStarts24h",
  "hp1CompressorStarts72h",
  "hp2CompressorStarts2h",
  "hp2CompressorStarts6h",
  "hp2CompressorStarts24h",
  "hp2CompressorStarts72h",
  "boilerActive",
  "boilerCommandValid",
  "boilerCommandActive",
  "boilerCommandSource",
  "boilerCommandTargetTemperature",
  "boilerBlockReason",
  "otbLinkAvailable",
  "otbConnectionState",
  "otbChCommand",
  "otbControlSetpointCommand",
  "otbFlameOn",
  "otbLastResponseAge",
  "otbTransportErrorCount",
  "otbMaxCapacity",
  "otbMinModulation",
];
const ODU_GENERATION_KEYS = ["hp1Generation", "hp2Generation"];
const ODU_FINGERPRINT_KEYS = [
  "hp1GenerationVariant",
  "hp2GenerationVariant",
  "hp1CustomerModelCode",
  "hp2CustomerModelCode",
];

const ISSUE_473_OBSERVABILITY_KEYS = [
  "curveRestartBlockedByRoom",
  "heatingEnableSource",
  "heatingEnableValid",
  "heatingEnableSelected",
  "otThermostatStatusValid",
  "otThermostatChEnable",
];

const ISSUE_489_OBSERVABILITY_KEYS = [
  "externalHeatDemandSource",
  "externalHeatDemandSelected",
  "powerHouseDemandSource",
];

const COOLING_MIN_OFF_OBSERVABILITY_KEYS = [
  "coolingRestartMode",
  "coolingMinimumOffTime",
  "coolingMinimumOffTimeRemaining",
];

const ISSUE_516_OBSERVABILITY_KEYS = [
  "boilerPowerTestStatus",
  "boilerCommandRequestedPower",
  "boilerHeatPower",
  "otbFaultIndication",
  "otbDhwActive",
  "otbRelativeModulation",
  "otbBoilerWaterTemp",
  "otbReturnWaterTemp",
  "otbStartHandshakeDetail",
];

const ISSUE_536_WARM_START_OBSERVABILITY_KEYS = [
  "boilerStartThermalGuard",
  "boilerStartThermalSafeCeiling",
];

const ISSUE_536_EMPIRICAL_APPLY_OBSERVABILITY_KEYS = [
  "boilerPowerTestResultQuality",
];

const ISSUE_649_OBSERVABILITY_KEYS = [
  "heatingSupplyTargetSource",
  "heatingSupplyTargetSelected",
  "heatingSupplyTargetActiveSource",
];

const V2_CHAIN_KEYS = [
  "hp1RequestedControlLevel",
  "hp1AppliedControlLevel",
  "hp1TableFrequency",
  "hp2RequestedControlLevel",
  "hp2AppliedControlLevel",
  "hp2TableFrequency",
  "phFastIntentCode",
  "lowLoadLatch",
  "lowLoadPminW",
  "lowLoadOffW",
  "lowLoadOnW",
  "debugStaticSnapshot",
];

const ISSUE_642_OBSERVABILITY_KEYS = [
  "coolingStartBlockReason",
  "coolingStartBlockRemaining",
];

// Bestaande ODU-registervelden (geen nieuwe firmware-entities): gevraagde
// compressorfrequentie (register 2102) en aangestuurde silent-status
// (register 2006). Namen zijn getemplatet via ${prefix} in oq_HP_io.yaml,
// dus de generieke firmware-naamcheck hieronder slaat ze over; zie de
// dedicated test verderop.
const ODU_REGISTER_KEYS = [
  "hp1CompressorFrequencyDemand",
  "hp2CompressorFrequencyDemand",
  "hp1LowNoiseMode",
  "hp2LowNoiseMode",
];

const POWER_INPUT_KEYS = [
  "hp1PowerInputQuality",
  "hp1AcVoltage",
  "hp1AcCurrent",
  "hp1FanSpeed",
  "hp1PumpPower",
  "hp1PumpRelay",
  "hp1BottomPlate",
  "hp1Crankcase",
  "hp2PowerInputQuality",
  "hp2AcVoltage",
  "hp2AcCurrent",
  "hp2FanSpeed",
  "hp2PumpPower",
  "hp2PumpRelay",
  "hp2BottomPlate",
  "hp2Crankcase",
];

const ISSUE_746_FLOW_KEYS = [
  "flowSource",
  "qFlowSource",
  "controllerFlowMeter",
  "customFlowMeterPulsesPerLiter",
  "outdoorUnitFlowMode",
  "flowSelectedRoute",
  "flowLocal",
  "controllerFlow",
  "cicFlowrate",
  "hp1PumpIpwmCommand",
  "hp2PumpIpwmCommand",
  "hp1PumpIpwmFeedback",
  "hp2PumpIpwmFeedback",
];

// Bestaande getemplatete ODU-entities (geen nieuwe firmware-entities): de
// 4-way valve die de defrostdetectie draagt, plus de R1-doelregelvelden waarmee
// een recorder kan zien dat een commando wél om warmte vraagt terwijl het
// relais uit blijft omdat het gevraagde doel is bereikt.
const DEFROST_BOOILER_KEYS = ["hp1FourWay", "hp2FourWay", "boilerCommandHeatRequest", "boilerRelayTargetState"];

const ADDED_OBSERVABILITY_KEYS = [
  ...OBSERVABILITY_KEYS,
  ...ISSUE_473_OBSERVABILITY_KEYS,
  ...ISSUE_489_OBSERVABILITY_KEYS,
  ...COOLING_MIN_OFF_OBSERVABILITY_KEYS,
  ...ISSUE_516_OBSERVABILITY_KEYS,
  ...ISSUE_536_WARM_START_OBSERVABILITY_KEYS,
  ...ISSUE_536_EMPIRICAL_APPLY_OBSERVABILITY_KEYS,
  ...ISSUE_649_OBSERVABILITY_KEYS,
  ...ISSUE_642_OBSERVABILITY_KEYS,
  ...V2_CHAIN_KEYS,
  ...ODU_REGISTER_KEYS,
  ...POWER_INPUT_KEYS,
  ...ISSUE_746_FLOW_KEYS,
  ...DEFROST_BOOILER_KEYS,
];

test("debugobservability wordt additief achter het bestaande opnamecontract geplaatst", async () => {
  const legacyTailIndex = DEBUG_RECORDING_KEYS.indexOf("otLinkProblem");
  const observabilityEndIndex = legacyTailIndex + 1 + OBSERVABILITY_KEYS.length;
  const issue473EndIndex = observabilityEndIndex + ISSUE_473_OBSERVABILITY_KEYS.length;
  const oduEndIndex = issue473EndIndex + ODU_GENERATION_KEYS.length;
  const fingerprintEndIndex = oduEndIndex + ODU_FINGERPRINT_KEYS.length;
  const issue489EndIndex = fingerprintEndIndex + ISSUE_489_OBSERVABILITY_KEYS.length;
  const coolingMinOffEndIndex = issue489EndIndex + COOLING_MIN_OFF_OBSERVABILITY_KEYS.length;
  const issue516EndIndex = coolingMinOffEndIndex + ISSUE_516_OBSERVABILITY_KEYS.length;
  const issue536WarmStartEndIndex = issue516EndIndex + ISSUE_536_WARM_START_OBSERVABILITY_KEYS.length;
  const issue536EmpiricalEndIndex = issue536WarmStartEndIndex + ISSUE_536_EMPIRICAL_APPLY_OBSERVABILITY_KEYS.length;
  const issue649EndIndex = issue536EmpiricalEndIndex + ISSUE_649_OBSERVABILITY_KEYS.length;
  const issue642EndIndex = issue649EndIndex + ISSUE_642_OBSERVABILITY_KEYS.length;
  const v2ChainEndIndex = issue642EndIndex + V2_CHAIN_KEYS.length;
  const oduRegisterEndIndex = v2ChainEndIndex + ODU_REGISTER_KEYS.length;
  const powerInputEndIndex = oduRegisterEndIndex + POWER_INPUT_KEYS.length;
  const issue746EndIndex = powerInputEndIndex + ISSUE_746_FLOW_KEYS.length;
  const defrostBoilerEndIndex = issue746EndIndex + DEFROST_BOOILER_KEYS.length;

  assert.equal(legacyTailIndex, 134);
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(legacyTailIndex + 1, observabilityEndIndex),
    OBSERVABILITY_KEYS,
  );
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(observabilityEndIndex, issue473EndIndex), ISSUE_473_OBSERVABILITY_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(issue473EndIndex, oduEndIndex), ODU_GENERATION_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(oduEndIndex, fingerprintEndIndex), ODU_FINGERPRINT_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(fingerprintEndIndex, issue489EndIndex), ISSUE_489_OBSERVABILITY_KEYS);
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(issue489EndIndex, coolingMinOffEndIndex),
    COOLING_MIN_OFF_OBSERVABILITY_KEYS,
  );
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(coolingMinOffEndIndex, issue516EndIndex), ISSUE_516_OBSERVABILITY_KEYS);
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(issue516EndIndex, issue536WarmStartEndIndex),
    ISSUE_536_WARM_START_OBSERVABILITY_KEYS,
  );
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(issue536WarmStartEndIndex, issue536EmpiricalEndIndex),
    ISSUE_536_EMPIRICAL_APPLY_OBSERVABILITY_KEYS,
  );
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(issue536EmpiricalEndIndex, issue649EndIndex),
    ISSUE_649_OBSERVABILITY_KEYS,
  );
  assert.deepEqual(
    DEBUG_RECORDING_KEYS.slice(issue649EndIndex, issue642EndIndex),
    ISSUE_642_OBSERVABILITY_KEYS,
  );
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(issue642EndIndex, v2ChainEndIndex), V2_CHAIN_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(v2ChainEndIndex, oduRegisterEndIndex), ODU_REGISTER_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(oduRegisterEndIndex, powerInputEndIndex), POWER_INPUT_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(powerInputEndIndex, issue746EndIndex), ISSUE_746_FLOW_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(issue746EndIndex, defrostBoilerEndIndex), DEFROST_BOOILER_KEYS);
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(defrostBoilerEndIndex, defrostBoilerEndIndex + 17), [
    "phRunExtensionStatus", "phRunExtensionBasePower", "phRunExtensionFloorPower",
    "phRunExtensionState", "phComfortMemory", "phRunExtensionComfortStop",
    "phRunExtensionWarmRestart", "roomTempEffectiveSource", "roomSetpointEffectiveSource",
    "warmupEnabled", "warmupTrigger", "warmupStep", "warmupStepTime",
    "warmupActive", "warmupIntermediateTarget", "warmupBoost", "warmupEffectiveTarget",
  ]);
  assert.equal(new Set(DEBUG_RECORDING_KEYS).size, DEBUG_RECORDING_KEYS.length);
  const recorderHeader = await readFile(
    new URL("../../../components/openquatt_debug_recorder/OpenQuattDebugRecorder.h", import.meta.url),
    "utf8",
  );
  const fieldCapacity = Number(recorderHeader.match(/FIELD_CAPACITY = (\d+)/)?.[1]);
  const systemFieldCount = Number(recorderHeader.match(/SYSTEM_FIELD_COUNT = (\d+)/)?.[1]);
  assert.equal(systemFieldCount, 14);
  assert.equal(fieldCapacity, 336);
  assert.ok(DEBUG_RECORDING_KEYS.length <= fieldCapacity - systemFieldCount);
  assert.ok(
    fieldCapacity - systemFieldCount - DEBUG_RECORDING_KEYS.length >= 12,
    "debugrecorder houdt minimaal 12 entityvelden groeiruimte",
  );
});

test("systeemrecorder bewaart bronkeuzes, aanvoerfallback en ruwe sensormetingen", async () => {
  const keys = [
    "waterSupplySource",
    "localWaterSupplyTempSource",
    "waterSupplyTempEffectiveSource",
    "waterSupplyTempFallbackActive",
    "pt1000ReadProblem",
    "waterSupplyTempEsp",
    "waterSupplyTempPt1000",
    "waterSupplyTempDs18b20",
    "cicWaterSupplyTemp",
    "waterSupplyTempHa",
    "waterSupplyTempHaValid",
    "waterSupplyCalibrationOffset",
    "waterSupplyCalibrationRequired",
    "waterSupplyCalibrationStatus",
    "coolingDewPointSource",
    "coolingEnableSource",
    "coolingEnableValid",
    "heatingEnableEffectiveSource",
    "coolingEnableEffectiveSource",
    "heatingCurveModifierSource",
    "heatingCurveModifierHaEffectiveValid",
    "curveModifier",
    "cicPollingEnabled",
    "cicJsonFeedOk",
    "cicLastSuccessAge",
    "outsideTempHaValid",
    "roomTempHaValid",
    "roomSetpointHaValid",
    "cicRoomTemp",
    "cicRoomSetpoint",
    "outsideTempHa",
    "roomTempHa",
    "roomSetpointHa",
    "coolingDewPointHa",
    "coolingDewPointHaValid",
    "heatingCurveModifierHa",
  ];
  assert.deepEqual(DEBUG_RECORDING_KEYS.slice(-keys.length), keys);
  const packages = [...FIRMWARE_ENTITY_PACKAGES,
    "../../oq_local_sensors.yaml", "../../oq_cic.yaml", "../../oq_ha_inputs.yaml",
    "../../oq_hp_water_calibration.yaml", "../../oq_cooling_safety.yaml",
    "../../profiles/heatpump_controller_q/local_sensors.yaml",
    "../../profiles/heatpump_controller_q/status_leds.yaml",
  ];
  const firmware = (await Promise.all(packages.map((path) => readFile(new URL(path, import.meta.url), "utf8")))).join("\n");
  for (const key of keys) {
    assert.ok(ENTITY_DEFS[key], key);
    assert.ok(firmware.includes(`name: "${ENTITY_DEFS[key].name}"`), key);
  }
  for (const key of ["cicFeedUrl", "mqttPassword", "apiKey"]) {
    assert.ok(!DEBUG_RECORDING_KEYS.includes(key), key);
  }
});

test("OpenTherm-opname bewaart signalen zonder afleidbare doublures", () => {
  assert.ok(DEBUG_RECORDING_KEYS.includes("boilerActive"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("otbLinkAvailable"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("otbConnectionState"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("otbLastResponseAge"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("otbTransportErrorCount"));
  assert.ok(DEBUG_RECORDING_KEYS.includes("otbStartHandshakeDetail"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbChActive"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbResponseCount"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbResponseTimeoutCount"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("boilerCommandAge"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("commissioningStatus"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbDiagnosticIndication"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbServiceRequest"));
  assert.ok(!DEBUG_RECORDING_KEYS.includes("otbStartHandshakeState"));
});

test("ODU-generaties worden achter het bestaande debugcontract toegevoegd", async () => {
  const [hpPackage, recorderSource] = await Promise.all([
    readFile(new URL("../../oq_HP_io.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../../components/openquatt_debug_recorder/OpenQuattDebugRecorder.cpp", import.meta.url), "utf8"),
  ]);

  for (const [index, key] of ODU_GENERATION_KEYS.entries()) {
    assert.deepEqual(ENTITY_DEFS[key], {
      domain: "text_sensor",
      name: `HP${index + 1} - ODU generation`,
      optional: true,
    });
    assert.match(recorderSource, new RegExp(`std::strcmp\\(field\\.key, "${key}"\\)`));
  }
  for (const [index, key] of ODU_FINGERPRINT_KEYS.entries()) {
    const hp = (index % 2) + 1;
    const suffix = index < 2 ? "ODU generation variant" : "ODU customer model code";
    assert.deepEqual(ENTITY_DEFS[key], {
      domain: "text_sensor",
      name: `HP${hp} - ${suffix}`,
      optional: true,
    });
  }
  assert.match(hpPackage, /id: \$\{hp_id\}_control_board_item/);
  assert.match(hpPackage, /id: \$\{hp_id\}_generation/);
  assert.match(hpPackage, /name: "\$\{prefix\}ODU generation"/);
  assert.match(hpPackage, /name: "\$\{prefix\}ODU generation variant"/);
  assert.match(hpPackage, /name: "\$\{prefix\}ODU customer model code"/);
});

test("elk nieuw debugveld heeft een opneembare entitydefinitie", () => {
  for (const key of ADDED_OBSERVABILITY_KEYS) {
    assert.ok(ENTITY_DEFS[key], `entitydefinitie ontbreekt voor ${key}`);
    assert.match(ENTITY_DEFS[key].domain, /^(binary_sensor|number|select|sensor|switch|text_sensor)$/);
    assert.ok(key.length < 40, `debugsleutel past niet in DebugField.key: ${key}`);
    assert.ok(ENTITY_DEFS[key].name.length < 48, `entitynaam past niet in DebugField.name: ${ENTITY_DEFS[key].name}`);
  }
});

test("elk nieuw debugveld verwijst naar een echte firmware-entity", async () => {
  const packages = await Promise.all(
    FIRMWARE_ENTITY_PACKAGES.map((path) => readFile(new URL(path, import.meta.url), "utf8")),
  );
  const firmwareSource = packages.join("\n");

  for (const key of ADDED_OBSERVABILITY_KEYS) {
    if (
      [...ODU_REGISTER_KEYS, ...POWER_INPUT_KEYS, ...ISSUE_746_FLOW_KEYS, "hp1FourWay", "hp2FourWay"].includes(key)
    ) {
      continue;
    }
    assert.ok(firmwareSource.includes(`name: "${ENTITY_DEFS[key].name}"`), `firmware-entity ontbreekt voor ${key}`);
  }
});

test("defrost- en R1-doelregelvelden verwijzen naar bestaande entities", async () => {
  const [hpPackage, boilerPackage, dispatchPackage] = await Promise.all([
    readFile(new URL("../../oq_HP_io.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../oq_boiler_control.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../oq_boiler_dispatch.yaml", import.meta.url), "utf8"),
  ]);

  // De 4-way valve is de basis van de defrostdetectie en is al een ODU-entity;
  // alleen de opname ontbrak nog. HP2 ontbreekt in een single-opstelling.
  assert.deepEqual(ENTITY_DEFS.hp1FourWay, { domain: "binary_sensor", name: "HP1 - 4-Way valve" });
  assert.deepEqual(ENTITY_DEFS.hp2FourWay, {
    domain: "binary_sensor",
    name: "HP2 - 4-Way valve",
    optional: true,
  });
  assert.match(hpPackage, /id: \$\{hp_id\}_4_way_valve/);
  assert.match(hpPackage, /name: "\$\{prefix\}4-Way valve"/);
  assert.match(hpPackage, /id\(\$\{hp_id\}_4_way_valve\)\.publish_state/);

  // Het commando blijft transport-neutraal zichtbaar naast de fysieke uitgang,
  // zodat een recorder kan onderscheiden dat de R1-doelregeling de oorzaak is
  // van een inactief relais in plaats van een blokkade.
  assert.deepEqual(ENTITY_DEFS.boilerCommandHeatRequest, {
    domain: "binary_sensor",
    name: "Boiler command heat request",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.boilerRelayTargetState, {
    domain: "text_sensor",
    name: "Boiler relay target state",
    optional: true,
  });
  assert.match(dispatchPackage, /id: oq_boiler_command_heat_request/);
  assert.match(boilerPackage, /id: oq_boiler_relay_target_state_code/);
  assert.match(boilerPackage, /return id\(oq_boiler_command_heat_request\);/);
  assert.match(boilerPackage, /return \{oq_boiler::relay_target_state_text\(id\(oq_boiler_relay_target_state_code\)\)\};/);
});

test("ODU-registervelden verwijzen naar bestaande getemplatete HP-entities", async () => {
  const hpPackage = await readFile(new URL("../../oq_HP_io.yaml", import.meta.url), "utf8");

  assert.deepEqual(ENTITY_DEFS.hp1CompressorFrequencyDemand, {
    domain: "sensor",
    name: "HP1 - Compressor frequency demand",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp2CompressorFrequencyDemand, {
    domain: "sensor",
    name: "HP2 - Compressor frequency demand",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp1LowNoiseMode, {
    domain: "select",
    name: "HP1 - Silent Mode",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp2LowNoiseMode, {
    domain: "select",
    name: "HP2 - Silent Mode",
    optional: true,
  });
  assert.match(hpPackage, /id: \$\{hp_id\}_compressor_frequency_demand/);
  assert.match(hpPackage, /name: "\$\{prefix\}Compressor frequency demand"/);
  assert.match(hpPackage, /address: 2102/);
  assert.match(hpPackage, /id: \$\{hp_id\}_low_noise_mode/);
  assert.match(hpPackage, /name: "\$\{prefix\}Silent Mode"/);
  assert.match(hpPackage, /address: 2006/);
});

test("issue 746 legt flowbron en pompdiagnostiek volledig vast", async () => {
  const [sensorSources, flowPackage, cicPackage, qProfile, hpPackage] = await Promise.all([
    readFile(new URL("../../oq_sensor_sources.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../oq_flow_control.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../oq_cic.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../profiles/heatpump_controller_q/local_sensors.yaml", import.meta.url), "utf8"),
    readFile(new URL("../../oq_HP_io.yaml", import.meta.url), "utf8"),
  ]);

  assert.deepEqual(ENTITY_DEFS.flowSource, { domain: "select", name: "Flow Source", optional: true });
  assert.deepEqual(ENTITY_DEFS.qFlowSource, { domain: "select", name: "Q Flow Source", optional: true });
  assert.deepEqual(ENTITY_DEFS.controllerFlowMeter, {
    domain: "select",
    name: "Controller Flow Meter",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.customFlowMeterPulsesPerLiter, {
    domain: "number",
    name: "Custom Flow Meter Pulses Per Liter",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.outdoorUnitFlowMode, {
    domain: "select",
    name: "Outdoor Unit Flow Mode",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.flowSelectedRoute, {
    domain: "text_sensor",
    name: "Flow Selected Route",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.flowLocal, {
    domain: "sensor",
    name: "Flow average (local)",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.controllerFlow, { domain: "sensor", name: "Controller Flow", optional: true });
  assert.deepEqual(ENTITY_DEFS.cicFlowrate, {
    domain: "sensor",
    name: "CIC - Flowrate (filtered)",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp1PumpIpwmCommand, {
    domain: "sensor",
    name: "HP1 - Pump iPWM command",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp2PumpIpwmCommand, {
    domain: "sensor",
    name: "HP2 - Pump iPWM command",
    optional: true,
  });

  assert.deepEqual(ENTITY_DEFS.hp1PumpIpwmFeedback, {
    domain: "sensor",
    name: "HP1 - Pump iPWM feedback",
    optional: true,
  });
  assert.deepEqual(ENTITY_DEFS.hp2PumpIpwmFeedback, {
    domain: "sensor",
    name: "HP2 - Pump iPWM feedback",
    optional: true,
  });

  assert.match(sensorSources, /name: "Flow Source"/);
  assert.match(sensorSources, /name: "Flow Selected Route"/);
  assert.match(sensorSources, /name: "Outdoor Unit Flow Mode"/);
  assert.match(qProfile, /name: "Q Flow Source"/);
  assert.match(qProfile, /name: "Controller Flow Meter"/);
  assert.match(qProfile, /name: "Custom Flow Meter Pulses Per Liter"/);
  assert.match(qProfile, /name: "Controller Flow"/);
  assert.match(flowPackage, /name: "Flow average \(local\)"/);
  assert.match(cicPackage, /name: "CIC - Flowrate \(filtered\)"/);
  assert.match(sensorSources, /return oq_sensor_source::runtime\(\)\.flow_route\(\);/);
  assert.match(sensorSources, /id: flow_route_selected\r?\n    name: "Flow Selected Route"\r?\n    internal: true/);
  assert.match(hpPackage, /id: \$\{hp_id\}_pump_ipwm_command/);
  assert.match(hpPackage, /name: "\$\{prefix\}Pump iPWM command"/);
  assert.match(hpPackage, /id: \$\{hp_id\}_pump_ipwm_feedback/);
  assert.match(hpPackage, /name: "\$\{prefix\}Pump iPWM feedback"/);
  assert.match(hpPackage, /if \(!id\(\$\{hp_id\}_is_online\)\) return NAN/);

  assert.match(hpPackage, /id: \$\{hp_id\}_pump_power/);
  assert.match(hpPackage, /return feedback\.power_valid \? feedback\.power_w : NAN/);
  for (const key of ISSUE_746_FLOW_KEYS) {
    assert.ok(DEBUG_RECORDING_KEYS.includes(key), `debugset mist ${key}`);
    assert.ok(ENTITY_DEFS[key].optional !== false, `${key} moet missing-safe zijn`);
  }
});

test("flowOutputIpwm publiceert de bestaande actuatoruitgang zonder tweede regelstate", async () => {
  const flowPackageRaw = await readFile(new URL("../../oq_flow_control.yaml", import.meta.url), "utf8");
  const flowRuntimeRaw = await readFile(
    new URL("../../includes/control/oq_flow_runtime.h", import.meta.url),
    "utf8",
  );
  const flowPackage = flowPackageRaw.replace(/\r\n/g, "\n");
  const flowRuntime = flowRuntimeRaw.replace(/\r\n/g, "\n");
  const flowOutputSensor = flowPackage.match(
    /  - platform: template\n    id: oq_flow_output_ipwm\n[\s\S]*?(?=\n  - platform: template\n)/,
  )?.[0];

  assert.ok(flowOutputSensor, "flowOutputIpwm-sensorblok ontbreekt");
  assert.match(flowOutputSensor, /name: "Flow Output iPWM"/);
  assert.match(flowOutputSensor, /internal: true/);
  assert.match(flowOutputSensor, /update_interval: never/);
  assert.doesNotMatch(flowOutputSensor, /update_interval: 1s/);
  assert.equal((flowRuntime.match(/id\(oq_flow_last_pwm\) = pwm;/g) || []).length, 1);
  assert.equal((flowRuntime.match(/id\(oq_flow_output_ipwm\)\.publish_state\(\(float\)pwm\);/g) || []).length, 1);
  assert.equal((flowRuntime.match(/id\(oq_flow_last_pwm\)\s*=(?!=)/g) || []).length, 1);
  // A boot handoff may seed the existing regulator output without sending a pump command.
  const handoff = flowRuntime.match(/start_auto_\(config, "boot handoff", seed\);([\s\S]*?)\breturn;/)?.[1];
  assert.ok(handoff, "de overnameroute moet na het initialiseren van de regelaar terugkeren");
  assert.doesNotMatch(handoff, /\bwrite_pump\w*\s*\(/);
  assert.match(flowRuntime, /const int pwm = resumed_pwm > 0 \? resumed_pwm/);
  assert.match(flowRuntime, /void start_auto_\([\s\S]*?set_output_pwm_\(pwm\);/);
  assert.doesNotMatch(flowPackage, /id\(oq_flow_last_pwm\)\s*=/);
  assert.doesNotMatch(flowPackage, /id\(oq_flow_output_ipwm\)\.publish_state/);
  assert.equal(ENTITY_DEFS.flowOutputIpwm.domain, "sensor");
  assert.equal(ENTITY_DEFS.flowOutputIpwm.name, "Flow Output iPWM");
});
