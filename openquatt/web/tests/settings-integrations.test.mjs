import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  requestAnimationFrame: (callback) => callback(),
  localStorage: {
    getItem: () => null,
  },
};

const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { SETTINGS_GROUP_KEY_MAP } = await import("../js/src/core/entity-sync.js");
const { handleViewAction } = await import("../js/src/features/view-actions.js");
const { captureSettingsFocusContinuity, restoreSettingsFocusContinuity } = await import("../js/src/core/settings-focus-continuity.js");
const { renderSettingsOpenThermSection, renderSettingsSensorSelectionSection } = await import("../js/src/settings/integrations.js");

const MQTT_SOURCE_SELECTS = [
  ["roomTempSource", "room-temperature"],
  ["roomSetpointSource", "room-setpoint"],
  ["outsideTempSource", "outside-temperature"],
  ["heatingEnableSource", "heating-enable"],
  ["coolingEnableSource", "cooling-enable"],
  ["coolingDewPointSource", "cooling-dew-point"],
  ["heatingSupplyTargetSource", "heating-supply-target"],
];

function getSelectMarkup(markup, key) {
  const match = markup.match(new RegExp(`<select[^>]+data-oq-field="${key}"[^>]*>([\\s\\S]*?)<\\/select>`));
  assert.ok(match, `select ${key} ontbreekt`);
  return match[1];
}

function getInspectorMarkup(markup) {
  const match = markup.match(/<article\s+[\s\S]*?data-oq-source-inspector[\s\S]*?<\/article>/);
  assert.ok(match, "focus-inspector ontbreekt");
  return match[0];
}

function getCategoryMarkup(markup, key) {
  const match = markup.match(new RegExp(`<section[^>]+data-source-category="${key}"[\\s\\S]*?<\\/section>`));
  assert.ok(match, `broncategorie ${key} ontbreekt`);
  return match[0];
}

function getSignalMarkup(markup, key) {
  const match = markup.match(new RegExp(`<button[^>]+data-source-key="${key}"[\\s\\S]*?<\\/button>`));
  assert.ok(match, `bronsignaal ${key} ontbreekt`);
  return match[0];
}

function assertMarkupOrder(markup, values) {
  let previousIndex = -1;
  values.forEach((value) => {
    const index = markup.indexOf(value);
    assert.ok(index > previousIndex, `${value} staat niet in de verwachte volgorde`);
    previousIndex = index;
  });
}

function renderFocusedSource(key) {
  state.settingsSourceFocusKey = key;
  return renderSettingsSensorSelectionSection();
}

test("BLE appears independently in room and dew inspectors on capable firmware", () => {
  setSourceSelectionState(true);
  state.entities.roomTempSource.option.push("BLE");
  state.entities.coolingDewPointSource.option.push("BLE");
  for (const [signal, key] of [["room-temperature", "roomTempSource"], ["cooling-dew-point", "coolingDewPointSource"]]) {
    const markup = renderFocusedSource(signal);
    assert.match(getSelectMarkup(markup, key), /<option value="BLE"[^>]*>Bluetooth<\/option>/);
    assert.match(markup, /<oq-ble-settings data-context="(?:room|dew)"/);
    state.busyAction = "save-" + key;
    assert.match(renderFocusedSource(signal), new RegExp(`<select[^>]+data-oq-field="${key}"[^>]+disabled`));
    state.busyAction = "";
  }
});

test("Auto uses the controller's BLE guard and never labels blocked or approximate cooling as HA", () => {
  setSourceSelectionState(true);
  for (const key of ["coolingGuardMode", "coolingBlockReason"]) assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes(key));
  state.entities.coolingDewPointSource.option.push("BLE");
  state.entities.coolingDewPointHa = valueEntity(10);
  state.entities.coolingDewPointHaValid = binaryEntity(true);
  state.entities.mqttCoolingDewPointValid = binaryEntity(false);
  const summary = (mode, value) => {
    state.entities.coolingGuardMode = valueEntity(mode);
    state.entities.coolingDewPointSelected = valueEntity(value);
    return getSignalMarkup(renderFocusedSource("cooling-dew-point"), "cooling-dew-point");
  };
  assert.match(summary("Dew point (BLE)", 13), /Bluetooth/);
  assert.doesNotMatch(summary("Blocked", null), /HA-invoer/);
  assert.match(summary("Fallback", null), /Dauwpuntsbenadering/);
  assert.doesNotMatch(summary("Dew point", null), /HA-invoer/);
  assert.match(summary("Dew point", 10), /HA-invoer/);
  assert.match(summary("Dew point (BLE)", 13), /Bluetooth/);
});

function binaryEntity(active) {
  return { value: active, state: active ? "ON" : "OFF" };
}

function valueEntity(value, uom = "") {
  return { value, state: value == null ? "nan" : String(value), uom };
}

function setSourceSelectionState(mqttEnabled) {
  state.loadingEntities = false;
  state.drafts = {};
  state.settingsInfoOpen = "";
  state.settingsSourceFocusKey = "room-temperature";
  state.settingsSourceDetailOpen = true;
  state.mqttStatus = {
    enabled: mqttEnabled,
    input_enabled: {
      cooling_dew_point: true,
      outside_temperature: true,
      room_temperature: true,
      room_setpoint: true,
      heating_supply_target: true,
      heating_enable: true,
      cooling_enable: true,
    },
  };
  state.entities = {
    otEnabled: binaryEntity(true),
    roomTempSource: { value: "OT thermostat", option: ["OT thermostat", "HA input", "API input", "MQTT"] },
    roomSetpointSource: { value: "OT thermostat", option: ["OT thermostat", "HA input", "API input", "MQTT"] },
    waterSupplySource: { value: "Local", option: ["Local", "HA input"] },
    localWaterSupplyTempSource: { value: "PT1000", option: ["PT1000", "DS18B20"] },
    pt1000IgnoreFaults: binaryEntity(false),
    flowSource: { value: "Outdoor unit", option: ["Outdoor unit"] },
    qFlowSource: { value: "Auto", option: ["Auto", "Local", "Outdoor unit"] },
    controllerFlowMeter: { value: "Huba Control", option: ["Huba Control", "Custom"] },
    customFlowMeterPulsesPerLiter: { value: 476, min_value: 1, max_value: 10000, step: 0.1, uom: "pulses/L" },
    outdoorUnitFlowMode: { value: "Local aggregate HP1/HP2", option: ["Flowmeter HP1", "Flowmeter HP2", "Local aggregate HP1/HP2"] },
    outsideTempSource: { value: "Outdoor unit", option: ["Auto", "Outdoor unit", "HA input", "API input", "MQTT"] },
    heatingEnableSource: { value: "Disabled", option: ["Disabled", "OT thermostat", "HA input", "API input", "MQTT"] },
    coolingEnableSource: { value: "Disabled", option: ["Disabled", "OT thermostat", "HA input", "API input", "MQTT", "Schedule"] },
    coolingDewPointSource: { value: "Auto", option: ["Auto", "Home Assistant", "API input", "MQTT"] },
    externalHeatDemandSource: { value: "Disabled", option: ["Disabled", "HA input", "API input"] },
    heatingSupplyTargetSource: { value: "Heating curve", option: ["Heating curve", "OT thermostat", "HA input", "API input", "MQTT"] },
    curveSupplyTarget: valueEntity(33.0, "°C"),
    heatingSupplyTargetSelected: valueEntity(33.0, "°C"),
    heatingSupplyTargetActiveSource: valueEntity("curve"),
    heatingSupplyTargetHa: valueEntity(42.0, "°C"),
    heatingSupplyTargetHaValid: binaryEntity(false),
    apiInputHeatingSupplyTarget: valueEntity(42.0, "°C"),
    apiInputHeatingSupplyTargetValid: binaryEntity(false),
    mqttHeatingSupplyTarget: { value: 42.0, uom: "°C" },
    mqttHeatingSupplyTargetValid: { value: false, state: "OFF" },
    otControlSetpoint: valueEntity(30.0, "°C"),
    otThermostatControlSetpointValid: binaryEntity(false),
    roomTemp: valueEntity(21.8, "°C"),
    roomTempEffectiveSource: valueEntity("OT thermostat"),
    roomSetpoint: valueEntity(20, "°C"),
    roomSetpointEffectiveSource: valueEntity("OT thermostat"),
    supplyTemp: valueEntity(31.4, "°C"),
    waterSupplyTempEffectiveSource: valueEntity("PT1000"),
    waterSupplyTempEsp: valueEntity(31.4, "°C"),
    waterSupplyTempPt1000: valueEntity(31.4, "°C"),
    waterSupplyTempDs18b20: valueEntity(31.2, "°C"),
    flowSelected: valueEntity(788, "L/h"),
    controllerFlow: valueEntity(782, "L/h"),
    flowLocal: valueEntity(788, "L/h"),
    hp1Flow: valueEntity(790, "L/h"),
    hp2Flow: valueEntity(786, "L/h"),
    outsideTempSelected: valueEntity(17.2, "°C"),
    outsideTempLocalAggregated: valueEntity(17.2, "°C"),
    heatingEnableSelected: binaryEntity(true),
    heatingEnableEffectiveSource: valueEntity("None"),
    coolingEnableSelected: binaryEntity(false),
    coolingEnableEffectiveSource: valueEntity("Manual"),
    manualCoolingEnable: binaryEntity(false),
    coolingDewPointSelected: valueEntity(15.8, "°C"),
    externalHeatDemandSelected: valueEntity(0, "kW"),
    powerHouseDemandSource: valueEntity("model"),
    otRoomTemp: valueEntity(21.8, "°C"),
    otRoomSetpoint: valueEntity(20, "°C"),
    otThermostatChEnable: binaryEntity(true),
    otThermostatDhwEnable: binaryEntity(true),
    otThermostatCoolingEnable: binaryEntity(false),
    roomTempHa: valueEntity(21.6, "°C"),
    roomTempHaValid: binaryEntity(true),
    apiInputRoomTemperature: valueEntity(0, "°C"),
    apiInputRoomTemperatureValid: binaryEntity(false),
    mqttRoomTemperature: { value: 20, uom: "°C" },
    mqttRoomTemperatureValid: { value: true, state: "ON" },
    mqttRoomSetpoint: { value: 20, uom: "°C" },
    mqttRoomSetpointValid: { value: true, state: "ON" },
    mqttOutsideTemperature: { value: 8, uom: "°C" },
    mqttOutsideTemperatureValid: { value: true, state: "ON" },
    mqttHeatingEnable: { value: true, state: "ON" },
    mqttHeatingEnableValid: { value: true, state: "ON" },
    mqttCoolingEnable: { value: false, state: "OFF" },
    mqttCoolingEnableValid: { value: true, state: "ON" },
    mqttCoolingDewPoint: { value: 14, uom: "°C" },
    mqttCoolingDewPointValid: { value: true, state: "ON" },
  };
}

test("aanvoerbron en lokale sensor zijn geblokkeerd tijdens het bevestigen van een bronwissel", () => {
  setSourceSelectionState(false);
  try {
    state.busyAction = "save-waterSupplySource";
    const pending = renderFocusedSource("water-supply");
    for (const key of ["waterSupplySource", "localWaterSupplyTempSource"]) {
      assert.match(pending, new RegExp(`<select[^>]+data-oq-field="${key}"[^>]*disabled`));
    }
    state.busyAction = "";
    const ready = renderFocusedSource("water-supply");
    for (const key of ["waterSupplySource", "localWaterSupplyTempSource"]) {
      assert.doesNotMatch(ready, new RegExp(`<select[^>]+data-oq-field="${key}"[^>]*disabled`));
    }
  } finally {
    state.busyAction = "";
  }
});

test("integraties laden de aanvoerkalibratiestatus direct", () => {
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("pt1000IgnoreFaults"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("waterSupplyCalibrationOffset"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("waterSupplyCalibrationRequired"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("waterSupplyCalibrationStatus"));
});

test("PT1000-foutschakelaar volgt de bronkeuze en behoudt zijn stand", () => {
  setSourceSelectionState(false);
  let markup = getInspectorMarkup(renderFocusedSource("water-supply"));
  assertMarkupOrder(markup, ['data-oq-field="localWaterSupplyTempSource"', "PT1000-fouten negeren", 'data-control-key="pt1000IgnoreFaults"']);
  assert.match(markup, /RTDIN- en REFIN-/);
  assert.match(markup, /onbetrouwbare temperatuur/);
  assert.match(markup, /data-control-key="pt1000IgnoreFaults"[\s\S]*?aria-checked="false"/);

  state.entities.pt1000IgnoreFaults = binaryEntity(true);
  assert.match(getInspectorMarkup(renderFocusedSource("water-supply")), /data-control-key="pt1000IgnoreFaults"[\s\S]*?aria-checked="true"/);
  state.entities.localWaterSupplyTempSource.value = "DS18B20";
  assert.doesNotMatch(getInspectorMarkup(renderFocusedSource("water-supply")), /PT1000-fouten negeren/);
  state.entities.localWaterSupplyTempSource.value = "PT1000";
  state.entities.waterSupplySource.value = "HA input";
  assert.doesNotMatch(getInspectorMarkup(renderFocusedSource("water-supply")), /PT1000-fouten negeren/);
  state.entities.waterSupplySource.value = "Local";
  assert.match(getInspectorMarkup(renderFocusedSource("water-supply")), /data-control-key="pt1000IgnoreFaults"[\s\S]*?aria-checked="true"/);
  assert.equal(state.entities.pt1000IgnoreFaults.value, true);

  try {
    setLocale("en");
    markup = getInspectorMarkup(renderFocusedSource("water-supply"));
    assert.match(markup, /Ignore PT1000 faults/);
    assert.match(markup, /unreliable temperature/);
  } finally {
    setLocale("nl");
  }
});

test("PT1000-schakelaar toont een onbekende stand en blokkeert tijdens acties", () => {
  setSourceSelectionState(false);
  try {
    delete state.entities.pt1000IgnoreFaults;
    let markup = getInspectorMarkup(renderFocusedSource("water-supply"));
    assert.match(markup, /data-oq-pt1000-unknown[\s\S]*?Onbekend[\s\S]*?<button[^>]*disabled/);
    assert.doesNotMatch(markup, /data-control-key="pt1000IgnoreFaults"/);

    state.entities.pt1000IgnoreFaults = binaryEntity(false);
    for (const busy of ["save-waterSupplySource", "save-localWaterSupplyTempSource", "switch-pt1000IgnoreFaults"]) {
      state.busyAction = busy;
      markup = getInspectorMarkup(renderFocusedSource("water-supply"));
      assert.match(markup, /data-control-key="pt1000IgnoreFaults"[\s\S]*?disabled/);
      assert.match(markup, /data-oq-field="waterSupplySource"[^>]*disabled/);
      assert.match(markup, /data-oq-field="localWaterSupplyTempSource"[^>]*disabled/);
    }
  } finally {
    state.busyAction = "";
  }
});

test("stooklijn-offset toont de gebruikte API-correctie en de meting in °C", () => {
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("curveModifier"));
  setSourceSelectionState(false);
  Object.assign(state.entities, {
    heatingCurveModifierSource: { value: "API input", option: ["Disabled", "HA input", "API input", "MQTT"] },
    curveModifier: valueEntity(1.5, "K"),
    apiInputHeatingCurveModifier: valueEntity(1.5),
    apiInputHeatingCurveModifierValid: binaryEntity(true),
    apiInputHeatingCurveModifierAge: valueEntity(2, "s"),
  });

  const markup = renderFocusedSource("heating-curve-modifier");
  assert.match(getSignalMarkup(markup, "heating-curve-modifier"), /Stooklijn-offset/);
  assert.match(getSignalMarkup(markup, "heating-curve-modifier"), /1,5 °C/);
  assert.equal((getInspectorMarkup(markup).match(/1,5 °C/g) || []).length, 2);
  try {
    setLocale("en");
    assert.equal((getInspectorMarkup(renderFocusedSource("heating-curve-modifier")).match(/1\.5 °C/g) || []).length, 2);
  } finally {
    setLocale("nl");
  }
});

test("stooklijn-offset toont HA niet als geldig of gebruikt na verlopen heartbeat", () => {
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("heatingCurveModifierHaEffectiveValid"));
  setSourceSelectionState(false);
  Object.assign(state.entities, {
    heatingCurveModifierSource: { value: "HA input", option: ["Disabled", "HA input", "API input", "MQTT"] },
    curveModifier: valueEntity(0, "K"),
    heatingCurveModifierHa: valueEntity(2.5, "K"),
    heatingCurveModifierHaValid: binaryEntity(true),
    heatingCurveModifierHaEffectiveValid: binaryEntity(false),
  });

  const markup = renderFocusedSource("heating-curve-modifier");
  assert.match(getSignalMarkup(markup, "heating-curve-modifier"), /HA-bron ongeldig/);
  const inspector = getInspectorMarkup(markup);
  assert.match(inspector, /data-source-kind="ha"\s+data-source-state="invalid"/);
  assert.doesNotMatch(inspector, /data-source-kind="ha"[^>]*data-source-effective="true"/);
  assert.match(inspector, /<strong>—<\/strong>/);

  state.entities.heatingCurveModifierHaEffectiveValid = binaryEntity(true);
  const fresh = getInspectorMarkup(renderFocusedSource("heating-curve-modifier"));
  assert.match(fresh, /data-source-kind="ha"\s+data-source-state="valid"\s+data-source-effective="true"/);
  assert.match(fresh, /2,5 °C/);

  delete state.entities.heatingCurveModifierHaEffectiveValid;
  const unavailable = getInspectorMarkup(renderFocusedSource("heating-curve-modifier"));
  assert.match(unavailable, /data-source-kind="ha"\s+data-source-state="missing"/);
  assert.match(unavailable, /<span>Onbekend<\/span>/);
  assert.doesNotMatch(unavailable, /data-source-kind="ha"[^>]*data-source-effective="true"/);
});

test("OpenTherm-codes blijven letterlijk terwijl meetwaarden volgen wat de gebruiker als taal kiest", () => {
  const previous = state.entities;
  state.entities = {
    boilerConnection: { value: "OpenTherm" },
    otbLinkAvailable: { value: true },
    otbOemFaultCode: { value: 0 },
    otbOemDiagnosticCode: { value: 1234 },
    otbLastResponseId: { value: 115 },
    otbChPressure: { value: 2.2, uom: "bar" },
  };
  try {
    for (const [locale, diag, pressure] of [
      ["nl", "OEM-diagnosecode", "2,2 bar"], ["en", "OEM diagnostic code", "2.2 bar"],
    ]) {
      setLocale(locale);
      const html = renderSettingsOpenThermSection();
      assert.match(html, new RegExp(`<dt>${diag}</dt>\\s*<dd>1234</dd>`));
      assert.ok(html.includes(`<dd>${pressure}</dd>`));
      assert.match(html, /<dd>0<\/dd>/);
      assert.match(html, /<dd>115<\/dd>/);
      assert.doesNotMatch(html, /<dd>1[.,]234<\/dd>/);
    }
  } finally {
    state.entities = previous;
    setLocale("nl");
  }
});

test("OpenTherm-diagnostiek negeert de oude CiC-status", () => {
  state.entities = {
    otEnabled: { value: true },
    cicPollingEnabled: { value: true },
    cicJsonFeedOk: { value: true },
    cicBoilerWaterPressure: { value: 1.7, uom: "bar" },
  };
  assert.doesNotMatch(renderSettingsOpenThermSection(), /CiC-feed|Waterdruk/);
  assert.ok(!SETTINGS_GROUP_KEY_MAP.integrations.includes("cicBoilerWaterPressure"));
});

test("focuspaneel groepeert alle signalen in vaste volgorde en rendert één inspector", () => {
  setSourceSelectionState(true);
  Object.assign(state.entities, {
    outsideTempSource: { value: "Auto", option: ["Auto", "Outdoor unit", "HA input", "API input", "MQTT"] },
    outsideTempHa: valueEntity(16.6, "°C"),
    outsideTempHaValid: binaryEntity(true),
  });
  state.mqttStatus.input_enabled.outside_temperature = false;
  const markup = renderSettingsSensorSelectionSection();

  assert.match(markup, /data-oq-source-workspace/);
  assert.equal((markup.match(/data-source-category=/g) || []).length, 4);
  assert.equal((markup.match(/data-oq-action="select-settings-source"/g) || []).length, 11);
  assert.equal((markup.match(/data-oq-focus-key="settings-source-[^"]+"/g) || []).length, 12);
  assert.equal((markup.match(/\sdata-oq-source-inspector(?:\s|>)/g) || []).length, 1);
  const expectedSources = [
    ["room-outside", ["room-temperature", "room-setpoint", "outside-temperature"]],
    ["water-circuit", ["water-supply", "flow-source"]],
    ["heating", ["external-heat-demand", "heating-supply-target", "heating-curve-modifier", "heating-enable"]],
    ["cooling", ["cooling-enable", "cooling-dew-point"]],
  ];
  assertMarkupOrder(markup, expectedSources.map(([category]) => `data-source-category="${category}"`));
  expectedSources.forEach(([category, sources]) => {
    assertMarkupOrder(getCategoryMarkup(markup, category), sources.map((source) => `data-source-key="${source}"`));
  });
  assert.match(getInspectorMarkup(markup), /data-source-key="room-temperature"/);
  assert.match(getInspectorMarkup(markup), /data-oq-focus-key="settings-source-detail-back"/);
  assert.match(getCategoryMarkup(markup, "room-outside"), /aria-label="Ingesteld: Auto\. Gebruikt: HA-invoer"/);
  assert.match(getCategoryMarkup(markup, "room-outside"), /<span>Auto<\/span>[\s\S]*?<span class="oq-settings-source-signal-source-arrow" aria-hidden="true">→<\/span>[\s\S]*?<span>HA-invoer<\/span>/);
  const heatingEnableMarkup = getSignalMarkup(markup, "heating-enable");
  assert.match(heatingEnableMarkup, /aria-label="Ingesteld: Niet gebruiken"/);
  assert.doesNotMatch(heatingEnableMarkup, /oq-settings-source-signal-source-arrow|>—<\/span>/);
  const externalHeatDemandMarkup = getSignalMarkup(markup, "external-heat-demand");
  assert.match(externalHeatDemandMarkup, /<strong>Niet gebruikt<\/strong>[\s\S]*?<span>Niet gebruiken<\/span>/);
  assert.doesNotMatch(externalHeatDemandMarkup, /<strong>0(?: kW)?<\/strong>/);
  assert.doesNotMatch(markup, /oq-settings-source-category-index/);
  assert.doesNotMatch(markup, /Bronwaarden tonen|>Relevant<|>Alles</);
});

test("Noodbedrijf staat alleen in Flowpad en vereist een geldige ijklijn", () => {
  setSourceSelectionState(true);
  setLocale("nl");
  Object.assign(state.entities, {
    flowSource: valueEntity("Outdoor unit"),
    qFlowSource: { value: "Auto", option: ["Auto", "Outdoor unit", "Local"] },
    qFlowPath: { value: "Auto", option: ["Auto", "Outdoor unit", "Local", "Emergency pump curve"] },
    flowEmergencyStatus: valueEntity("IDLE"),
    flowEmergencyRange: valueEntity("—"),
  });
  let markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(getSelectMarkup(markup, "qFlowPath"), /<option value="Emergency pump curve" +disabled>Noodbedrijf via ijklijn/);
  assert.doesNotMatch(markup, /flowEmergencySetpoint|Noodbedrijf inschakelen/);
  assert.doesNotMatch(markup, /Sla eerst een ijklijn op|Service → Flowschatting/);

  state.settingsInfoOpen = "qFlowSource-info";
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(markup, /class="oq-settings-info-popover" >[\s\S]*?<p>Sla eerst een ijklijn op via <a href="\?view=settings&amp;section=service&amp;modal=service-task-flow-calibration" data-oq-action="open-service-task-modal" data-service-task="flow-calibration">Service → Flowschatting<\/a>\.<\/p>/);

  delete state.entities.flowEmergencyRange;
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.doesNotMatch(markup, /Sla eerst een ijklijn op/);

  state.entities.flowEmergencyRange = valueEntity("0-1140");
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(getSelectMarkup(markup, "qFlowPath"), /<option value="Auto" selected>/);
  assert.match(getSelectMarkup(markup, "qFlowPath"), /<option value="Emergency pump curve" +>Noodbedrijf via ijklijn/);
  assert.doesNotMatch(markup, /Sla eerst een ijklijn op/);

  state.entities.qFlowPath.value = "Emergency pump curve";
  state.entities.flowEmergencyStatus = valueEntity("ACTIVE 450");
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(getSelectMarkup(markup, "qFlowPath"), /<option value="Emergency pump curve" selected>Noodbedrijf via ijklijn/);
  assert.match(markup, /<strong>Noodbedrijf via ijklijn<\/strong>/);
  assert.match(markup, /Pompaansturing 450 iPWM/);
  state.entities.flowSelectedRoute = valueEntity("Emergency pump curve");
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(markup, /Noodbedrijf actief · Flow geschat via ijklijn/);
  state.entities.flowSelectedRoute = valueEntity("Local");

  state.entities.flowEmergencyStatus = valueEntity("BLOCKED_CURVE");
  state.entities.flowEmergencyRange = valueEntity("—");
  state.entities.qFlowPath.value = "Auto";
  markup = getInspectorMarkup(renderFocusedSource("flow-source"));
  assert.match(markup, /De flowinstellingen zijn gewijzigd. De gewone pompregeling is actief/);
  assert.match(getSelectMarkup(markup, "qFlowPath"), /<option value="Auto" selected>Auto/);
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("flowEmergencyStatus"));
});

test("focus blijft behouden bij nieuwe bronwaarden en valt veilig terug wanneer het signaal ontbreekt", () => {
  setSourceSelectionState(true);
  state.settingsInfoOpen = "mqttRoomTemperature-info";
  assert.equal(handleViewAction("select-settings-source", { dataset: { sourceKey: "cooling-dew-point" } }), true);
  assert.equal(state.settingsSourceFocusKey, "cooling-dew-point");
  assert.equal(state.settingsSourceDetailOpen, true);
  assert.equal(state.settingsInfoOpen, "");

  let markup = renderSettingsSensorSelectionSection();
  assert.match(getInspectorMarkup(markup), /data-source-key="cooling-dew-point"/);
  assert.match(getSelectMarkup(markup, "coolingDewPointSource"), /<option value="Auto" selected>/);
  assert.equal((getInspectorMarkup(markup).match(/<select\b/g) || []).length, 1);

  state.entities.coolingDewPointSelected = valueEntity(16.1, "°C");
  markup = renderSettingsSensorSelectionSection();
  assert.equal(state.settingsSourceFocusKey, "cooling-dew-point");
  assert.match(getInspectorMarkup(markup), /data-source-key="cooling-dew-point"/);
  assert.match(getInspectorMarkup(markup), /16,1 °C/);

  state.settingsSourceFocusKey = "niet-bestaand-signaal";
  markup = renderSettingsSensorSelectionSection();
  assert.equal(state.settingsSourceFocusKey, "room-temperature");
  assert.match(getInspectorMarkup(markup), /data-source-key="room-temperature"/);
});

test("mobiele bronnavigatie draagt focus en scroll over tussen lijst en inspector", () => {
  setSourceSelectionState(true);
  const originalRequestAnimationFrame = window.requestAnimationFrame;
  let queuedFrame = null;
  const events = [];
  const backButton = {
    offsetParent: {},
    focus: (options) => events.push(["back-focus", options]),
  };
  const inspector = {
    querySelector: () => backButton,
    scrollIntoView: (options) => events.push(["inspector-scroll", options]),
  };
  const signal = {
    focus: (options) => events.push(["signal-focus", options]),
    scrollIntoView: (options) => events.push(["signal-scroll", options]),
  };
  state.root = {
    querySelector: (selector) => selector === "[data-oq-source-inspector]" ? inspector : signal,
  };
  setRenderCallback(() => {});
  window.requestAnimationFrame = (callback) => {
    queuedFrame = callback;
  };

  handleViewAction("select-settings-source", { dataset: { sourceKey: "water-supply" } });
  queuedFrame();
  assert.deepEqual(events, [
    ["inspector-scroll", { block: "start", behavior: "auto" }],
    ["back-focus", { preventScroll: true }],
  ]);

  events.length = 0;
  handleViewAction("close-settings-source-detail", { dataset: {} });
  queuedFrame();
  assert.deepEqual(events, [
    ["signal-focus", { preventScroll: true }],
    ["signal-scroll", { block: "nearest", behavior: "auto" }],
  ]);

  state.root = null;
  window.requestAnimationFrame = originalRequestAnimationFrame;
});

test("bronnavigatiefocus wordt over een poll-render hersteld zonder invoervelden te blokkeren", () => {
  setSourceSelectionState(true);
  const originalDocument = globalThis.document;
  const focusEvents = [];
  const activeSignal = {
    dataset: { oqFocusKey: "settings-source-room-temperature" },
    closest: () => null,
  };
  const replacementSignal = {
    disabled: false,
    focus: (options) => focusEvents.push(options),
  };
  state.appView = "settings";
  state.focusedField = "";
  state.root = {
    contains: (element) => element === activeSignal,
    querySelector: (selector) => selector === '[data-oq-focus-key="settings-source-room-temperature"]'
      ? replacementSignal
      : null,
  };
  globalThis.document = { activeElement: activeSignal };

  const continuity = captureSettingsFocusContinuity(state.root, state.appView, globalThis.document);
  assert.equal(continuity.focusKey, "settings-source-room-temperature");
  assert.equal(continuity.field, "");
  assert.equal(state.focusedField, "");

  state.entities.roomTemp = valueEntity(22.1, "°C");
  assert.match(renderFocusedSource("room-temperature"), /22,1 °C/);
  globalThis.document.activeElement = { closest: () => null };
  restoreSettingsFocusContinuity(state.root, continuity, globalThis.document);
  assert.deepEqual(focusEvents, [{ preventScroll: true }]);

  state.root = null;
  if (originalDocument === undefined) {
    delete globalThis.document;
  } else {
    globalThis.document = originalDocument;
  }
});

test("buitenbron toont Open-Meteo en de effectieve route uit de firmware", () => {
  setSourceSelectionState(true);
  Object.assign(state.entities, {
    outsideTempSource: { value: "Auto", option: ["Auto", "Outdoor unit", "HA input", "API input", "MQTT", "Open-Meteo"] },
    outsideTempSelected: valueEntity(-1.2, "°C"),
    outsideTempOpenMeteo: valueEntity(-1.2, "°C"),
    outsideTempEffectiveSourceCode: valueEntity(13),
  });
  let inspector = getInspectorMarkup(renderFocusedSource("outside-temperature"));
  assert.match(getSelectMarkup(inspector, "outsideTempSource"), /value="Open-Meteo"/);
  assert.match(inspector, /data-source-kind="open-meteo"\s+data-source-state="valid"\s+data-source-effective="true"/);
  assert.match(inspector, /-1,2 °C/);
  state.entities.outsideTempEffectiveSourceCode = valueEntity(3);
  state.entities.outsideTempOpenMeteo = { value: null, state: "nan", uom: "°C" };
  inspector = getInspectorMarkup(renderFocusedSource("outside-temperature"));
  assert.match(inspector, /data-source-kind="outdoor"\s+data-source-state="available"\s+data-source-effective="true"/);
  assert.match(inspector, /data-source-kind="open-meteo"\s+data-source-state="invalid"\s*>/);
  state.entities.outsideTempSource.option.pop();
  inspector = getInspectorMarkup(renderFocusedSource("outside-temperature"));
  assert.doesNotMatch(inspector, /Open-Meteo|data-source-kind="open-meteo"/);
});

test("Auto zonder geldige kandidaat toont een bronprobleem", () => {
  setSourceSelectionState(true);
  const missing = { value: Number.NaN, state: "nan", uom: "°C" };
  Object.assign(state.entities, {
    outsideTempSource: { value: "Auto", option: ["Auto", "Outdoor unit", "HA input", "API input", "MQTT"] },
    outsideTempSelected: missing,
    outsideTempLocalAggregated: missing,
    outsideTempHa: missing,
    outsideTempHaValid: binaryEntity(false),
    apiInputOutsideTemperature: missing,
    apiInputOutsideTemperatureValid: binaryEntity(false),
    mqttOutsideTemperature: missing,
    mqttOutsideTemperatureValid: binaryEntity(false),
  });

  const markup = renderFocusedSource("outside-temperature");
  assert.match(getInspectorMarkup(markup), /data-oq-source-warning/);
  assert.match(markup, /aria-label="Bronprobleem: De ingestelde bron levert momenteel geen geldige waarde\."/);
});

test("Relevant toont geldige bronnen en pint een ongeldige ingestelde of effectieve bron", () => {
  setSourceSelectionState(true);
  let inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-source-kind="ha"\s+data-source-state="valid"/);
  assert.match(inspector, /data-source-kind="mqtt"\s+data-source-state="valid"/);
  assert.match(inspector, /data-source-kind="ot"\s+data-source-state="available"\s+data-source-effective="true"/);
  assert.doesNotMatch(inspector, /data-source-kind="api"/);

  state.entities.roomTempHaValid = binaryEntity(false);
  state.entities.mqttRoomTemperatureValid = binaryEntity(false);
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.doesNotMatch(inspector, /data-source-kind="ha"|data-source-kind="api"|data-source-kind="mqtt"/);

  state.entities.roomTempSource.value = "API input";
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-oq-source-warning/);
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="missing"/);
  assert.match(inspector, /data-source-kind="ot"\s+data-source-state="available"\s+data-source-effective="true"/);

  state.entities.roomTempSource.value = "MQTT";
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-oq-source-warning/);
  assert.match(inspector, /data-source-kind="mqtt"\s+data-source-state="invalid"/);

  state.entities.roomTempSource.value = "HA input";
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-oq-source-warning/);
  assert.match(inspector, /data-source-kind="ha"\s+data-source-state="invalid"/);

  state.entities.roomTempSource.value = "OT thermostat";
  state.entities.roomTempEffectiveSource = valueEntity("API input");
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="missing"\s+data-source-effective="true"/);
  assert.doesNotMatch(inspector, /data-oq-source-warning/);
});

test("API-invoer onderscheidt wachten van verouderde data en behoudt geldige false/0-waarden", () => {
  setSourceSelectionState(true);
  state.entities.roomTempSource.value = "API input";

  let inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="missing"/);
  assert.match(inspector, /Wacht op data/);

  state.entities.apiInputRoomTemperatureAge = valueEntity(180, "s");
  inspector = getInspectorMarkup(renderFocusedSource("room-temperature"));
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="stale"/);
  assert.match(inspector, /Verouderd/);

  Object.assign(state.entities, {
    apiInputCoolingEnable: binaryEntity(false),
    apiInputCoolingEnableValid: binaryEntity(true),
  });
  inspector = getInspectorMarkup(renderFocusedSource("cooling-enable"));
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="valid"/);
  assert.match(inspector, /Geblokkeerd/);

  Object.assign(state.entities, {
    externalHeatDemandSource: { value: "API input", option: ["Disabled", "HA input", "API input"] },
    apiInputExternalHeatDemand: valueEntity(0, "kW"),
    apiInputExternalHeatDemandValid: binaryEntity(true),
  });
  inspector = getInspectorMarkup(renderFocusedSource("external-heat-demand"));
  assert.match(inspector, /data-source-kind="api"\s+data-source-state="valid"/);
  assert.match(inspector, /<strong>0 kW<\/strong>/);
});

test("Power House vertaalt de firmwarebron naar de werkelijk gebruikte externe route", () => {
  setSourceSelectionState(true);
  Object.assign(state.entities, {
    externalHeatDemandSource: { value: "API input", option: ["Disabled", "HA input", "API input"] },
    apiInputExternalHeatDemand: valueEntity(1.4, "kW"),
    apiInputExternalHeatDemandValid: binaryEntity(true),
    powerHouseDemandSource: valueEntity("external"),
  });

  let markup = renderFocusedSource("external-heat-demand");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: API-invoer"/);
  assert.match(getInspectorMarkup(markup), /data-source-kind="api"\s+data-source-state="valid"\s+data-source-effective="true"/);

  state.entities.powerHouseDemandSource = valueEntity("model");
  markup = renderFocusedSource("external-heat-demand");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: Huismodel"/);
  assert.doesNotMatch(getInspectorMarkup(markup), /data-source-kind="api"[^>]+data-source-effective="true"/);

  delete state.entities.powerHouseDemandSource;
  markup = renderFocusedSource("external-heat-demand");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: —"/);
});

test("aanvoertarget toont stooklijn als bron en schakelt zichtbaar naar extern", () => {
  setSourceSelectionState(true);

  let markup = renderFocusedSource("heating-supply-target");
  assert.match(markup, /aria-label="Ingesteld: Stooklijn\. Gebruikt: Stooklijn"/);
  assert.match(getInspectorMarkup(markup), /<strong>33 °C<\/strong>/);

  Object.assign(state.entities, {
    heatingSupplyTargetSource: { value: "API input", option: ["Heating curve", "OT thermostat", "HA input", "API input", "MQTT"] },
    apiInputHeatingSupplyTarget: valueEntity(42.0, "°C"),
    apiInputHeatingSupplyTargetValid: binaryEntity(true),
    heatingSupplyTargetSelected: valueEntity(42.0, "°C"),
    heatingSupplyTargetActiveSource: valueEntity("external"),
  });

  markup = renderFocusedSource("heating-supply-target");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: API-invoer"/);
  assert.match(getInspectorMarkup(markup), /data-source-kind="api"\s+data-source-state="valid"\s+data-source-effective="true"/);
  assert.match(getInspectorMarkup(markup), /<strong>42 °C<\/strong>/);

  state.entities.heatingSupplyTargetActiveSource = valueEntity("curve");
  markup = renderFocusedSource("heating-supply-target");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: Stooklijn"/);
  assert.doesNotMatch(getInspectorMarkup(markup), /data-source-kind="api"[^>]+data-source-effective="true"/);

  delete state.entities.heatingSupplyTargetActiveSource;
  markup = renderFocusedSource("heating-supply-target");
  assert.match(markup, /aria-label="Ingesteld: API-invoer\. Gebruikt: —"/);
});

test("ongeldige Home Assistant-dauwpuntbron blijft zichtbaar als gekozen bronprobleem", () => {
  setSourceSelectionState(true);
  Object.assign(state.entities, {
    coolingDewPointSource: { value: "Home Assistant", option: ["Auto", "Home Assistant", "API input", "MQTT"] },
    coolingDewPointHa: valueEntity(15.2, "°C"),
    coolingDewPointHaValid: binaryEntity(false),
  });

  const markup = renderFocusedSource("cooling-dew-point");
  assert.match(getInspectorMarkup(markup), /Huidige bron niet beschikbaar: HA-bron ongeldig/);
  assert.match(getSelectMarkup(markup, "coolingDewPointSource"), /<option value="Home Assistant" selected disabled>Kies een beschikbare bron<\/option>/);
  assert.doesNotMatch(getSelectMarkup(markup, "coolingDewPointSource"), />Home Assistant<\/option>/);
  assert.match(getInspectorMarkup(markup), /data-source-kind="ha"\s+data-source-state="invalid"/);
});

test("uitgeschakeld OpenTherm verdwijnt uit keuzes en metingen", () => {
  setSourceSelectionState(true);
  state.entities.roomTempSource.value = "HA input";
  state.entities.otEnabled = binaryEntity(false);

  let markup = renderFocusedSource("room-temperature");
  let inspector = getInspectorMarkup(markup);
  assert.doesNotMatch(getSelectMarkup(markup, "roomTempSource"), /<option value="(?:CIC|OT thermostat)"/);
  assert.doesNotMatch(inspector, /data-source-kind="(?:cic|ot)"/);

  [
    ["OT thermostat", /OpenTherm staat uit/, />OT-thermostaat<\/option>/, /data-source-kind="ot"/],
  ].forEach(([source, warning, option, measurement]) => {
    state.entities.roomTempSource.value = source;
    markup = renderFocusedSource("room-temperature");
    inspector = getInspectorMarkup(markup);
    assert.match(inspector, warning);
    assert.match(getSelectMarkup(markup, "roomTempSource"), new RegExp(`<option value="${source}" selected disabled>Kies een beschikbare bron<\\/option>`));
    assert.doesNotMatch(getSelectMarkup(markup, "roomTempSource"), option);
    assert.doesNotMatch(inspector, measurement);
  });

});

test("dagelijks koelvenster blijft als lokale toestemmingsbron beschikbaar", () => {
  setSourceSelectionState(false);
  state.entities.otEnabled = binaryEntity(false);
  state.entities.coolingEnableSource.value = "Schedule";
  state.entities.coolingEnableEffectiveSource = valueEntity("Schedule + Manual");
  state.entities.coolingEnableValid = binaryEntity(true);

  const markup = renderFocusedSource("cooling-enable");
  const options = getSelectMarkup(markup, "coolingEnableSource");
  const inspector = getInspectorMarkup(markup);

  assert.match(options, /<option value="Schedule" selected>Dagelijks tijdvenster<\/option>/);
  assert.match(inspector, /Dagelijks tijdvenster \+ handmatig/);
});

test("secundaire bronselecties blijven alleen zichtbaar wanneer hun hoofdkeuze ze gebruikt", () => {
  setSourceSelectionState(true);
  state.entities.installationTopology = { value: "duo", state: "duo" };

  let markup = renderFocusedSource("water-supply");
  assert.match(getSelectMarkup(markup, "localWaterSupplyTempSource"), /<option value="PT1000" selected>/);
  state.entities.waterSupplySource.value = "HA input";
  markup = renderFocusedSource("water-supply");
  assert.doesNotMatch(getInspectorMarkup(markup), /data-oq-field="localWaterSupplyTempSource"/);

  state.entities.flowSource.value = "Outdoor unit";
  state.entities.qFlowSource.value = "Auto";
  markup = renderFocusedSource("flow-source");
  getSelectMarkup(markup, "qFlowSource");
  getSelectMarkup(markup, "outdoorUnitFlowMode");

  state.entities.qFlowSource.value = "Local";
  markup = renderFocusedSource("flow-source");
  getSelectMarkup(markup, "qFlowSource");
  assert.doesNotMatch(getInspectorMarkup(markup), /data-oq-field="outdoorUnitFlowMode"/);

});

test("Duo met lokale Huba en Auto toont alle vier de waarden en markeert alleen de gecombineerde flow", () => {
  setSourceSelectionState(true);
  for (const key of ["hpGeneration", "hp1Generation", "hp2Generation"]) {
    assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes(key));
    state.entities[key] = valueEntity("V1.5");
  }
  Object.assign(state.entities, {
    installationTopology: valueEntity("duo"),
    qFlowPath: { value: "Auto", option: ["Auto", "Local", "Outdoor unit", "Emergency pump curve"] },
    controllerFlow: valueEntity(809.9, "L/h"),
    flowSelected: valueEntity(800.6, "L/h"),
    flowLocal: valueEntity(800.6, "L/h"),
    hp1Flow: valueEntity(799.1, "L/h"),
    hp2Flow: valueEntity(802.2, "L/h"),
  });
  const markup = renderFocusedSource("flow-source");
  assert.match(getSignalMarkup(markup, "flow-source"), /Ingesteld: Auto\. Gebruikt: Gecombineerde flow HP1\/HP2/);
  const inspector = getInspectorMarkup(markup);
  assert.match(inspector, /<strong>Auto<\/strong>/);
  assertMarkupOrder(inspector.slice(inspector.indexOf("Controller-flowmeter")), [
    "Controller-flowmeter", "809,9 L/h", "Gecombineerd HP1/HP2", "800,6 L/h",
    "Flowmeter HP1", "799,1 L/h", "Flowmeter HP2", "802,2 L/h",
  ]);
  assert.equal(inspector.match(/data-source-effective="true"/g)?.length, 1);
  assert.match(inspector, /data-source-kind="outdoor"[^>]*data-source-effective="true"/);
});

test("Duo blijft de gekozen HP-meting tonen als de buitenunit als V1 wordt herkend", () => {
  setSourceSelectionState(true);
  state.entities.hpGeneration = valueEntity("V1");
  state.entities.hp1Generation = valueEntity("V1");
  state.entities.hp2Generation = valueEntity("V2");
  const render = () => getInspectorMarkup(renderFocusedSource("flow-source"));
  const markup = render();
  assert.match(markup, /<option value="Local aggregate HP1\/HP2" selected>Gecombineerd controller\/HP2/);
  assert.match(markup, /data-source-kind="outdoor"[^>]*data-source-effective="true"/);
  assert.doesNotMatch(markup, /data-source-kind="hp1"/);
  assert.match(markup, /data-source-kind="hp2"/);
  try {
    setLocale("en");
    assert.match(render(), /<span>Combined controller\/HP2<\/span>/);
    assert.match(render(), /data-source-kind="outdoor"[^>]*data-source-effective="true"/);
  } finally {
    setLocale("nl");
  }
  state.entities.outdoorUnitFlowMode.value = "Flowmeter HP2";
  assert.match(render(), /data-source-kind="hp2"[^>]*data-source-effective="true"/);
  state.entities.hp2Generation.value = "V1";
  assert.match(render(), /data-source-kind="hp2"[^>]*data-source-effective="true"/);
  state.entities.outdoorUnitFlowMode.value = "Flowmeter HP1";
  const switched = render();
  assert.match(switched, /data-source-kind="hp1"[^>]*data-source-effective="true"/);
  assert.doesNotMatch(switched, /data-source-kind="hp2"/);
  state.entities.hp2Generation.value = "Unknown";
  assert.match(render(), /data-source-kind="hp2"/);
});

test("lokale flowmeter toont Huba en Custom en volgt de beschikbare flowroute", () => {
  setSourceSelectionState(true);
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("controllerFlowMeter"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("customFlowMeterPulsesPerLiter"));
  let markup = renderFocusedSource("flow-source");
  assert.match(getSelectMarkup(markup, "controllerFlowMeter"), /<option value="Huba Control" selected>/);
  assert.match(getSelectMarkup(markup, "controllerFlowMeter"), /Huba Control \(door Quatt geïnstalleerd\)/);
  assert.match(getSelectMarkup(markup, "controllerFlowMeter"), /<option value="Custom"/);
  assert.doesNotMatch(getInspectorMarkup(markup), /data-oq-field="customFlowMeterPulsesPerLiter"/);

  state.entities.controllerFlowMeter.value = "Custom";
  markup = renderFocusedSource("flow-source");
  assert.match(getSelectMarkup(markup, "controllerFlowMeter"), /<option value="Custom" selected>/);
  assert.match(getInspectorMarkup(markup), /data-oq-field="customFlowMeterPulsesPerLiter"/);
  assert.match(getInspectorMarkup(markup), /min="1"[\s\S]*?max="10000"[\s\S]*?step="0\.1"/);

  state.entities.qFlowSource.value = "Local";
  markup = renderFocusedSource("flow-source");
  assert.match(getInspectorMarkup(markup), /data-oq-field="customFlowMeterPulsesPerLiter"/);

  state.entities.qFlowSource.value = "Outdoor unit";
  assert.doesNotMatch(getInspectorMarkup(renderFocusedSource("flow-source")), /data-oq-field="controllerFlowMeter"/);
  delete state.entities.controllerFlowMeter;
  assert.doesNotMatch(getInspectorMarkup(renderFocusedSource("flow-source")), /data-oq-field="controllerFlowMeter"/);
});

test("MQTT verdwijnt uit alle bronselecties en metingen wanneer de integratie uitstaat", () => {
  setSourceSelectionState(true);
  MQTT_SOURCE_SELECTS.forEach(([key, sourceKey]) => {
    const enabledMarkup = renderFocusedSource(sourceKey);
    assert.match(getSelectMarkup(enabledMarkup, key), /<option value="MQTT"/);
  });
  assert.match(renderFocusedSource("room-temperature"), /data-source-kind="mqtt"\s+data-source-state="valid"/);

  setSourceSelectionState(false);
  MQTT_SOURCE_SELECTS.forEach(([key, sourceKey]) => {
    const disabledMarkup = renderFocusedSource(sourceKey);
    assert.doesNotMatch(getSelectMarkup(disabledMarkup, key), /<option value="MQTT"/);
    assert.doesNotMatch(getInspectorMarkup(disabledMarkup), /data-source-kind="mqtt"/);
    state.entities[key].value = "MQTT";
    const disabledCurrentMarkup = renderFocusedSource(sourceKey);
    const selectMarkup = getSelectMarkup(disabledCurrentMarkup, key);
    assert.match(selectMarkup, /<option value="MQTT" selected disabled>Kies een beschikbare bron<\/option>/);
    assert.doesNotMatch(selectMarkup, />MQTT<\/option>/);
    assert.match(getInspectorMarkup(disabledCurrentMarkup), /Huidige bron niet beschikbaar: MQTT staat uit/);
    assert.doesNotMatch(getInspectorMarkup(disabledCurrentMarkup), /data-source-kind="mqtt"/);
  });
});

test("een uitgeschakeld MQTT-inputtopic verdwijnt alleen bij het bijbehorende signaal", () => {
  setSourceSelectionState(true);
  state.mqttStatus.input_enabled.room_temperature = false;

  let markup = renderFocusedSource("room-temperature");
  assert.doesNotMatch(getSelectMarkup(markup, "roomTempSource"), /<option value="MQTT"/);
  assert.doesNotMatch(getInspectorMarkup(markup), /data-source-kind="mqtt"/);
  assert.match(getSelectMarkup(renderFocusedSource("room-setpoint"), "roomSetpointSource"), /<option value="MQTT"/);

  state.entities.roomTempSource.value = "MQTT";
  markup = renderFocusedSource("room-temperature");
  assert.match(getSelectMarkup(markup, "roomTempSource"), /<option value="MQTT" selected disabled>Kies een beschikbare bron<\/option>/);
  assert.match(getInspectorMarkup(markup), /Huidige bron niet beschikbaar: MQTT-topic staat uit/);
  assert.doesNotMatch(getInspectorMarkup(markup), /data-source-kind="mqtt"/);
});

test("MQTT als buitentemperatuurbron waarschuwt voor ontbrekende opstartwaarde en CM98", () => {
  setSourceSelectionState(true);
  state.entities.outsideTempSource.value = "MQTT";

  const mqttMarkup = renderFocusedSource("outside-temperature");
  assert.match(mqttMarkup, /Na een \(her\)start is de MQTT-buitentemperatuur pas geldig na een nieuwe live publicatie\./);
  assert.match(mqttMarkup, /kan OpenQuatt naar CM98 \(antivriescirculatie\) gaan/);
  assert.match(mqttMarkup, /De wachttijd hangt af van het publicatie-interval\./);
  assert.match(mqttMarkup, /Overweeg daarom Auto; dan kan OpenQuatt tijdens het wachten een andere geldige buitentemperatuurbron gebruiken\./);

  state.entities.outsideTempSource.value = "Outdoor unit";
  const outdoorUnitMarkup = renderFocusedSource("outside-temperature");
  assert.doesNotMatch(outdoorUnitMarkup, /kan OpenQuatt naar CM98 \(antivriescirculatie\) gaan/);
});

test("bronstatusbadges openen hun uitleg op aanraken", () => {
  setSourceSelectionState(true);
  const markup = renderSettingsSensorSelectionSection();
  assert.match(markup, /data-info-id="mqttRoomTemperature-info"[^>]*aria-expanded="false"[^>]*>Geldig<\/button>/s);

  state.settingsInfoOpen = "mqttRoomTemperature-info";
  const openMarkup = renderSettingsSensorSelectionSection();
  assert.match(openMarkup, /data-info-id="mqttRoomTemperature-info"[^>]*aria-expanded="true"[^>]*>Geldig<\/button>/s);
  assert.match(openMarkup, /MQTT heeft een geldige, recente waarde ontvangen\./);
  state.settingsInfoOpen = "";
});

test("ongeldige PT1000 toont geen misleidende nulwaarde", () => {
  setSourceSelectionState(false);
  Object.assign(state.entities, {
    waterSupplySource: { value: "Local", option: ["Local"] },
    localWaterSupplyTempSource: { value: "PT1000", option: ["PT1000", "DS18B20"] },
    supplyTemp: { value: 31.4, state: "31.4", uom: "°C" },
    waterSupplyTempEffectiveSource: { value: "HP2 water out (fallback)", state: "HP2 water out (fallback)" },
    waterSupplyTempEsp: { value: null, state: "nan", uom: "°C" },
    waterSupplyTempPt1000: { value: null, state: "nan", uom: "°C" },
    waterSupplyTempDs18b20: { value: 0, state: "0.0", uom: "°C" },
    pt1000ReadProblem: { value: true, state: "ON" },
  });

  const markup = renderFocusedSource("water-supply");

  assert.match(markup, /<div class="oq-settings-source-row-label">PT1000<\/div>\s*<strong>—<\/strong>/);
  assert.doesNotMatch(markup, /<div class="oq-settings-source-row-label">PT1000<\/div>\s*<strong>0 °C<\/strong>/);
  assert.match(markup, /<div class="oq-settings-source-row-label">DS18B20<\/div>\s*<strong>0 °C<\/strong>/);
  assert.match(getInspectorMarkup(markup), /<span>Gebruikt<\/span>[\s\S]*?<span>HP2 uitgaand water \(fallback\)<\/span>/);
  assert.match(getInspectorMarkup(markup), /De ingestelde lokale PT1000-bron levert geen geldige waarde; OpenQuatt gebruikt een fallback\./);
  assert.match(markup, /aria-label="Bronprobleem: De ingestelde lokale PT1000-bron levert geen geldige waarde; OpenQuatt gebruikt een fallback\."/);
});

test("gewijzigde bronconfiguratie toont dat de aanvoerkalibratie opnieuw moet", () => {
  setSourceSelectionState(false);
  Object.assign(state.entities, {
    waterSupplySource: { value: "CIC", option: ["Local", "HA input"] },
    supplyTemp: { value: 31.2, uom: "°C" },
    waterSupplyTempEffectiveSource: { value: "CIC", state: "CIC" },
    waterSupplyCalibrationStatus: { value: "Recalibration required: CIC", state: "Recalibration required: CIC" },
    waterSupplyCalibrationRequired: { value: true, state: "ON" },
  });

  const markup = renderFocusedSource("water-supply");

  assert.match(markup, /class="oq-settings-info oq-settings-source-info oq-settings-source-info--error oq-settings-source-info--circle"/);
  assert.match(markup, /<button[^>]*data-oq-action="toggle-settings-info"[^>]*data-info-id="supplyTemp-info"[^>]*aria-expanded="false"[^>]*>i<\/button>/s);
  assert.match(markup, /Ruwe waarde; kalibreer via Service\./);
  assert.match(markup, /Ruwe metingen/);
  assert.doesNotMatch(markup, /<span>Kalibratie<\/span>/);
  assert.match(markup, /De aanvoerbron of bronconfiguratie is gewijzigd\./);
  assert.match(markup, /voer de temperatuurkalibratie opnieuw uit/);

  state.entities.waterSupplyCalibrationStatus = { value: "Calibrated: CIC", state: "Calibrated: CIC" };
  state.entities.waterSupplyCalibrationRequired = { value: false, state: "OFF" };
  state.entities.waterSupplyCalibrationOffset = { value: -0.6, uom: "°C" };
  const calibratedMarkup = renderFocusedSource("water-supply");

  assert.match(calibratedMarkup, /class="oq-settings-info oq-settings-source-info oq-settings-source-info--valid oq-settings-source-info--circle"/);
  assert.match(calibratedMarkup, /aria-label="Uitleg bij Gebruikte waarde"/);
  assert.match(calibratedMarkup, /Gekalibreerd; ruwe metingen hieronder\./);
  assert.doesNotMatch(calibratedMarkup, /<span>Kalibratie<\/span>|voer de temperatuurkalibratie opnieuw uit/);

  state.settingsInfoOpen = "supplyTemp-info";
  const openInfoMarkup = renderFocusedSource("water-supply");
  assert.match(openInfoMarkup, /data-info-id="supplyTemp-info"[^>]*aria-expanded="true"/s);
  assert.match(openInfoMarkup, /class="oq-settings-info-popover"\s*>/);
  state.settingsInfoOpen = "";
});
