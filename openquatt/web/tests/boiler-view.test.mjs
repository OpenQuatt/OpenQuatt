import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };

const { state } = await import("../js/src/core/state.js");
const { getLocale, setLocale, translateFirmwareText } = await import("../js/src/i18n/index.js");
const {
  getBoilerPanelModel,
  getBoilerStatusModel,
  renderBoilerPanel,
} = await import("../js/src/views/heatpump.js");
const {
  BOILER_OPENTHERM_CAPABILITY,
  getBoilerOpenThermCapability,
  getSupportedBoilerConnectionOptions,
} = await import("../js/src/settings/boiler.js");
const { renderSettingsOpenThermCicSection } = await import("../js/src/settings/integrations.js");
const {
  ENTITY_DEFS,
  FAST_OVERVIEW_KEYS,
  INSTALLATION_MONITORING_STATE_KEYS,
  OVERVIEW_KEYS,
} = await import("../js/src/core/config.js");
const { INITIAL_SETTINGS_READY_KEY_MAP, SETTINGS_GROUP_KEY_MAP } = await import("../js/src/core/entity-sync.js");
const heatPumpCss = await readFile(new URL("../css/src/40-heatpump.css", import.meta.url), "utf8");
const boilerOpenThermYaml = await readFile(new URL("../../oq_boiler_opentherm.yaml", import.meta.url), "utf8");
const boilerOpenThermRuntime = await readFile(
  new URL("../../includes/boiler/oq_boiler_otb_runtime.h", import.meta.url),
  "utf8",
);
const otSlaveYaml = await readFile(new URL("../../oq_ot_slave.yaml", import.meta.url), "utf8");
const otSlaveCpp = await readFile(
  new URL("../../../components/openquatt_ot_slave/OpenQuattOTSlave.cpp", import.meta.url),
  "utf8",
);
const otSlaveHeader = await readFile(
  new URL("../../../components/openquatt_ot_slave/OpenQuattOTSlave.h", import.meta.url),
  "utf8",
);
const commonSubstitutionsYaml = await readFile(new URL("../../oq_substitutions_common.yaml", import.meta.url), "utf8");
const boilerTransportLogic = await readFile(new URL("../../includes/boiler/oq_boiler_transport_logic.h", import.meta.url), "utf8");
const quickStartSource = await readFile(new URL("../js/src/features/quickstart.js", import.meta.url), "utf8");
const quickStartActionsSource = await readFile(new URL("../js/src/features/quickstart-actions.js", import.meta.url), "utf8");
const installationSource = await readFile(new URL("../js/src/settings/installation.js", import.meta.url), "utf8");
const { default: nlCatalogue } = await import("../js/src/i18n/nl.js");
const nlInstallation = nlCatalogue.settingsInstallation;

function status(overrides = {}) {
  return getBoilerStatusModel({
    opentherm: true,
    linkAvailable: true,
    fault: false,
    dhwActive: false,
    flameOn: false,
    chActive: false,
    commandActive: false,
    commandValid: true,
    requestedPower: 0,
    blockReason: "no boiler heat request",
    ...overrides,
  });
}

test("boiler panel occupies exactly one heat-pump grid column", () => {
  const rule = heatPumpCss.match(/\.oq-overview-boiler\s*\{([^}]*)\}/);
  assert.ok(rule, "expected the boiler panel layout rule");
  assert.match(rule[1], /grid-column:\s*span 1\s*;/);
  assert.doesNotMatch(rule[1], /grid-column:\s*1\s*\/\s*-1\s*;/);
});

test("boiler status follows fault, link, DHW, flame and command priority", () => {
  assert.equal(status({ fault: true, dhwActive: true, flameOn: true }).code, "fault");
  assert.equal(status({ linkAvailable: false }).code, "offline");
  assert.equal(status({ dhwActive: true, flameOn: true }).code, "dhw");
  assert.equal(status({ flameOn: true, chActive: true }).code, "heating");
  assert.equal(status({ chActive: true }).text, "CV actief");
  assert.equal(status({ commandActive: true }).code, "starting");
  assert.equal(status({ commandValid: false, requestedPower: 1400, blockReason: "boiler command stale" }).code, "blocked");
  assert.equal(status().code, "idle");
});

test("een bereikt keteldoel is geen blokkade in de UI", () => {
  // De R1-doelregeling kan de ketel uit laten terwijl het commando nog om
  // warmte vraagt. Dat is een normale regelstop, geen blokkade of fout, dus de
  // boilerkaart mag daar geen " geblokkeerd" tonen.
  const satisfied = status({
    requestedPower: 1400,
    commandValid: true,
    blockReason: "requested boiler target temperature satisfied",
  });
  assert.notEqual(satisfied.code, "blocked");
  assert.equal(satisfied.tone, "neutral");
  // Binnen de band uit blijven is ook een normale regelstop, maar geen bereikt
  // doel: de reden is een eigen idle-reden en geen blokkade.
  const holdingOff = status({
    requestedPower: 1400,
    commandValid: true,
    blockReason: "boiler target control holding off inside target band",
  });
  assert.notEqual(holdingOff.code, "blocked");
  assert.equal(holdingOff.tone, "neutral");
  // Een echte beveiligingsblokkade blijft wel zichtbaar als blokkade.
  assert.equal(status({ requestedPower: 1400, commandValid: true, blockReason: "flow too low" }).code, "blocked");
  assert.equal(status({ requestedPower: 1400, commandValid: true, blockReason: "water temperature hard trip active" }).code, "blocked");
  // Ook zonder requested power blijft een bereikt doel inactief.
  assert.equal(status({ blockReason: "requested boiler target temperature satisfied" }).code, "idle");
});

test("Dutch translations cover the block reasons emitted by the boiler controller", async () => {
  const firmware = await readFile(new URL("../../includes/boiler/oq_boiler_logic.h", import.meta.url), "utf8");
  const blockReasons = firmware.split("inline const char* block_reason_text", 2)[1]
    .split("inline const char* commissioning_start_failure_reason", 1)[0];
  const wireReasons = [...blockReasons.matchAll(/return "([^"]+)";/g)].map(([, reason]) => reason);
  assert.ok(wireReasons.length > 0);
  const oldLocale = getLocale();
  try {
    setLocale("nl", { persist: false, notify: false });
    for (const reason of wireReasons) {
      assert.notEqual(translateFirmwareText(reason), reason, reason);
    }
  } finally {
    setLocale(oldLocale, { persist: false, notify: false });
  }
});

test("boiler cards translate blocked detail without changing the raw reason", () => {
  const previous = { entities: state.entities, hpVisualMode: state.hpVisualMode, locale: getLocale() };
  state.entities = {
    boilerCvAssistEnabled: { value: true },
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 0 },
    boilerCommandRequestedPower: { value: 1800 },
    boilerBlockReason: { value: "flow too low" },
    otbLinkAvailable: { value: true },
  };
  try {
    for (const [locale, detail] of [["nl", "Flow te laag"], ["en", "Flow too low"]]) {
      setLocale(locale, { persist: false, notify: false });
      for (const mode of ["schematic", "compact"]) {
        state.hpVisualMode = mode;
        const model = getBoilerPanelModel();
        assert.equal(model.statusCode, "blocked");
        assert.equal(model.blockReason, "flow too low");
        assert.equal(model.statusDetail, detail);
        const panel = renderBoilerPanel();
        const detailMarkup = `data-oq-boiler-status-detail>${detail}<`;
        assert.ok(panel.includes(detailMarkup));
        if (mode === "schematic") {
          const support = panel.match(/<div class="oq-boiler-summary-box oq-boiler-summary-box--support[^>]*>[\s\S]*?<\/div>/)?.[0];
          assert.ok(support?.includes(detailMarkup));
        }
      }
    }
    state.entities.boilerBlockReason = { value: "new firmware reason" };
    assert.equal(getBoilerPanelModel().statusDetail, "new firmware reason");
    state.entities.boilerBlockReason = { value: "no boiler heat request" };
    assert.equal(getBoilerPanelModel().statusDetail, "");
  } finally {
    state.entities = previous.entities;
    state.hpVisualMode = previous.hpVisualMode;
    setLocale(previous.locale, { persist: false, notify: false });
  }
});

test("OpenTherm boiler model uses actual fresh boiler telemetry and actual flame state", () => {
  const previousEntities = state.entities;
  const previousVisualMode = state.hpVisualMode;
  state.hpVisualMode = "schematic";
  state.entities = {
    boilerCvAssistEnabled: { value: true },
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 1550 },
    boilerActive: { value: true },
    boilerCommandActive: { value: true },
    boilerCommandValid: { value: true },
    boilerCommandRequestedPower: { value: 1800 },
    boilerBlockReason: { value: "" },
    flowSelected: { value: 720 },
    hp1WaterOut: { value: 28.1 },
    supplyTemp: { value: 35.2 },
    otbLinkAvailable: { value: true },
    otbChActive: { value: true },
    otbFlameOn: { value: false },
    otbDhwActive: { value: false },
    otbReturnWaterTemp: { value: 31.4 },
    otbBoilerWaterTemp: { value: 42.8 },
    otbChPressure: { value: 1.6 },
    boilerCommandTargetTemperature: { value: 45 },
    otbRelativeModulation: { value: 37 },
  };

  try {
    const model = getBoilerPanelModel();
    assert.equal(model.transportText, "OpenTherm");
    assert.equal(model.returnTempText, "31,4 °C");
    assert.equal(model.supplyTempText, "42,8 °C");
    assert.equal(model.pressureText, "1,6 bar");
    assert.equal(model.modulationText, "37 %");
    assert.equal(model.active, true);
    assert.equal(model.flameOn, false);
    assert.equal(model.statusText, "CV actief");
    assert.doesNotMatch(model.boardClass, /has-flame/);

    const html = renderBoilerPanel();
    assert.match(html, /OpenTherm/);
    assert.match(html, /1,6 bar/);
    assert.doesNotMatch(html, /oq-boiler-card has-flame/);
  } finally {
    state.entities = previousEntities;
    state.hpVisualMode = previousVisualMode;
  }
});

test("OpenTherm boiler model suppresses stale telemetry when the boiler link is down", () => {
  const previousEntities = state.entities;
  state.entities = {
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 0 },
    boilerCommandValid: { value: true },
    boilerCommandRequestedPower: { value: 0 },
    flowSelected: { value: 700 },
    otbLinkAvailable: { value: false },
    otbReturnWaterTemp: { value: 31.4 },
    otbBoilerWaterTemp: { value: 42.8 },
    otbChPressure: { value: 1.6 },
    boilerCommandTargetTemperature: { value: 45 },
    otbRelativeModulation: { value: 37 },
  };

  try {
    const model = getBoilerPanelModel();
    assert.equal(model.statusCode, "offline");
    assert.equal(model.returnTempText, "—");
    assert.equal(model.supplyTempText, "—");
    assert.equal(model.pressureText, "—");
    assert.equal(model.targetText, "—");
    assert.equal(model.modulationText, "—");
  } finally {
    state.entities = previousEntities;
  }
});

test("OpenTherm boiler panel distinguishes DHW from CV heat delivery", () => {
  const previousEntities = state.entities;
  const previousVisualMode = state.hpVisualMode;
  state.hpVisualMode = "schematic";
  state.entities = {
    boilerCvAssistEnabled: { value: true },
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 0 },
    boilerCommandActive: { value: false },
    boilerCommandValid: { value: true },
    boilerCommandRequestedPower: { value: 0 },
    boilerBlockReason: { value: "no boiler heat request" },
    flowSelected: { value: 0 },
    otbLinkAvailable: { value: true },
    otbChActive: { value: false },
    otbDhwActive: { value: true },
    otbFlameOn: { value: true },
    otbDhwTemp: { value: 52.3 },
  };

  try {
    const model = getBoilerPanelModel();
    assert.equal(model.statusCode, "dhw");
    assert.equal(model.statusText, "Tapwater");
    assert.equal(model.active, false);
    assert.equal(model.dhwActive, true);
    assert.equal(model.flameOn, true);
    assert.equal(model.heatText, "0 W");
    assert.equal(model.dhwTempText, "52,3 °C");

    const html = renderBoilerPanel();
    assert.match(html, /Ketel verwarmt tapwater/);
    assert.match(html, /Tapwater/);
    assert.match(html, /52,3 °C/);
  } finally {
    state.entities = previousEntities;
    state.hpVisualMode = previousVisualMode;
  }
});

test("OpenTherm boiler panel prioritizes fault flags and keeps diagnostics separate", () => {
  const previousEntities = state.entities;
  state.entities = {
    boilerCvAssistEnabled: { value: true },
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 900 },
    boilerCommandValid: { value: true },
    boilerCommandRequestedPower: { value: 1200 },
    flowSelected: { value: 600 },
    otbLinkAvailable: { value: true },
    otbChActive: { value: true },
    otbFlameOn: { value: true },
    otbLowWaterPressure: { value: true },
    otbDiagnosticIndication: { value: true },
  };

  try {
    const faultModel = getBoilerPanelModel();
    assert.equal(faultModel.statusCode, "fault");
    assert.equal(faultModel.statusText, "Storing");
    assert.equal(faultModel.fault, true);
    assert.equal(faultModel.diagnostic, true);
    assert.equal(faultModel.statusDetail, "");
    assert.match(faultModel.boardClass, /is-fault/);

    state.entities.otbLowWaterPressure.value = false;
    const diagnosticModel = getBoilerPanelModel();
    assert.equal(diagnosticModel.statusCode, "heating");
    assert.equal(diagnosticModel.fault, false);
    assert.equal(diagnosticModel.statusDetail, "Diagnostische melding beschikbaar");
  } finally {
    state.entities = previousEntities;
  }
});

test("OpenTherm boiler panel suppresses only an unavailable individual field", () => {
  const previousEntities = state.entities;
  state.entities = {
    boilerConnection: { value: "OpenTherm" },
    boilerHeatPower: { value: 0 },
    boilerCommandValid: { value: true },
    boilerCommandRequestedPower: { value: 0 },
    flowSelected: { value: 700 },
    otbLinkAvailable: { value: true },
    otbReturnWaterTemp: { value: 31.4 },
    otbBoilerWaterTemp: { value: null, state: "NA" },
    otbChPressure: { value: 1.6 },
    boilerCommandTargetTemperature: { value: 45 },
    otbRelativeModulation: { value: 37 },
  };

  try {
    const model = getBoilerPanelModel();
    assert.equal(model.statusCode, "idle");
    assert.equal(model.returnTempText, "31,4 °C");
    assert.equal(model.supplyTempText, "—");
    assert.equal(model.pressureText, "1,6 bar");
    assert.equal(model.targetText, "45,0 °C");
    assert.equal(model.modulationText, "37 %");
  } finally {
    state.entities = previousEntities;
  }
});

test("overview hydration includes requested boiler power", () => {
  assert.ok(OVERVIEW_KEYS.includes("boilerCommandRequestedPower"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("boilerCommandRequestedPower"));
});

test("R1 boiler view keeps OpenTherm-only telemetry out of the panel", () => {
  const previousEntities = state.entities;
  const previousVisualMode = state.hpVisualMode;
  state.hpVisualMode = "schematic";
  state.entities = {
    boilerCvAssistEnabled: { value: true },
    boilerConnection: { value: "R1" },
    boilerHeatPower: { value: 1200 },
    boilerActive: { value: true },
    flowSelected: { value: 680 },
    hp1WaterOut: { value: 29.3 },
    supplyTemp: { value: 34.7 },
  };

  try {
    const model = getBoilerPanelModel();
    assert.equal(model.transportText, "Aan/uit R1");
    assert.equal(model.statusText, "CV actief");
    assert.equal(model.flameOn, false);
    assert.doesNotMatch(renderBoilerPanel(), /OpenTherm ketelwaarden/);
  } finally {
    state.entities = previousEntities;
    state.hpVisualMode = previousVisualMode;
  }
});

test("R1 diagnostics shows selection state without stale OpenTherm details", () => {
  const previousEntities = state.entities;
  state.entities = {
    boilerConnection: { value: "R1" },
    boilerCommandValid: { value: true },
    otbLinkAvailable: { value: false },
    otbFlameOn: { value: true },
    otbChPressure: { value: 1.6, uom: "bar" },
    otbLastResponseAge: { value: 4.2, uom: "s" },
  };

  try {
    const html = renderSettingsOpenThermCicSection();
    assert.match(html, /OpenTherm ketel \(OTB\)/);
    assert.match(html, /Niet geselecteerd/);
    assert.doesNotMatch(html, /Waterdruk/);
    assert.doesNotMatch(html, /Laatste response/);
    assert.doesNotMatch(html, />Vlam</);
  } finally {
    state.entities = previousEntities;
  }
});

test("integration diagnostics separates thermostat, boiler control, OTB and CiC", () => {
  const previousEntities = state.entities;
  state.entities = {
    otEnabled: { value: true },
    otLinkProblem: { value: false },
    otThermostatStatusValid: { value: true },
    otThermostatDhwEnable: { value: false },
    otRoomTemp: { value: 20.8, uom: "°C" },
    boilerConnection: { value: "OpenTherm" },
    boilerCommandValid: { value: true },
    boilerCommandSource: { value: "Power House" },
    otbLinkAvailable: { value: true },
    otbConnectionState: { value: "ot_verified" },
    otbFlameOn: { value: true },
    otbChPressure: { value: 1.6, uom: "bar" },
    cicPollingEnabled: { value: true },
    cicCompatibilityMode: { value: true }, // Old firmware may still report this switch.
    cicJsonFeedOk: { value: true },
  };

  try {
    const html = renderSettingsOpenThermCicSection();
    assert.match(html, /OpenTherm thermostaat \(OTT\)/);
    assert.match(html, /Statusbericht \(ID 0\) actueel/);
    assert.match(html, /Thermostaat tapwater/);
    assert.match(html, /Geblokkeerd/);
    assert.match(html, /Ketelregeling/);
    assert.match(html, /OpenTherm ketel \(OTB\)/);
    assert.match(html, />Geverifieerd</);
    assert.match(html, /CiC-feed/);
    assert.match(html, /Waterdruk/);
    assert.match(html, /De aansluiting van de cv-ketel/);
    assert.match(html, /Instellingen → Installatie/);
    assert.match(html, /CiC JSON-feed inlezen/);
    assert.doesNotMatch(html, /Quatt-app via CiC|cicCompatibilityMode/);
    assert.doesNotMatch(html, /thermostaatbus, ketelaansturing/);
  } finally {
    state.entities = previousEntities;
  }
});

test("settings hydration loads boiler setup and diagnostics before rendering", () => {
  assert.ok(FAST_OVERVIEW_KEYS.includes("auxHeatSourcePresent"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("boilerCvAssistEnabled"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("boilerRatedHeatPower"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("boilerConnection"));
  assert.ok(FAST_OVERVIEW_KEYS.includes("boilerFaultFallbackEnabled"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("boilerConnection"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("auxHeatSourcePresent"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("boilerRatedHeatPower"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("boilerFaultFallbackEnabled"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("otbLinkAvailable"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("otbConnectionAutoSelected"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("otbConnectionMismatch"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.installation.includes("otbConnectionState"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("boilerConnection"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("otbLinkAvailable"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("otbConnectionAutoSelected"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("otbConnectionMismatch"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("otbConnectionState"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("boilerCommandValid"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("otbChPressure"));
  assert.ok(INITIAL_SETTINGS_READY_KEY_MAP.service.includes("boilerFaultFallbackEnabled"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.service.includes("boilerFaultFallbackEnabled"));
  assert.equal(
    ENTITY_DEFS.acknowledgeHpIncidents?.name,
    "Acknowledge recovered HP incidents",
  );
  assert.ok(INSTALLATION_MONITORING_STATE_KEYS.includes("acknowledgeHpIncidents"));
  assert.match(
    quickStartActionsSource,
    /if \(stepId === "boiler"\)[\s\S]*?"boilerFaultFallbackEnabled"/,
  );
  assert.match(
    quickStartActionsSource,
    /if \(stepId === "boiler"\)[\s\S]*?"otbConnectionState"[\s\S]*?"otbConnectionMismatch"/,
  );
  assert.match(
    quickStartActionsSource,
    /if \(stepId === "confirm"\)[\s\S]*?"boilerFaultFallbackEnabled"/,
  );
});

test("auxiliary heat source setting remains editable on legacy firmware", () => {
  assert.match(
    installationSource,
    /const sourcePresenceKey = separateSourcePolicyAvailable[\s\S]*?"auxHeatSourcePresent"[\s\S]*?: "boilerCvAssistEnabled"/,
  );
  assert.match(
    installationSource,
    /renderSettingsCompactSwitchControl\(sourcePresenceKey, t\("settingsInstallation\.sourceTitle"\)/,
  );
  assert.match(
    installationSource,
    /sourcePresent && separateSourcePolicyAvailable && assistSettingAvailable/,
  );
});

test("fallback heating setting explains its guarded scope", () => {
  assert.match(installationSource, /t\("settingsInstallation\.backupTitle"\)/);
  assert.equal(nlInstallation.backupTitle, "Overnemen wanneer de warmtepomp niet beschikbaar is");
  assert.match(installationSource, /t\("settingsInstallation\.backupCopy"\)/);
  assert.match(nlInstallation.backupCopy, /wanneer geen warmtepomp veilig beschikbaar is/);
  assert.match(nlInstallation.backupCopy, /koude opstart onder 5 °C/);
  assert.match(nlInstallation.assistCopy, /koude opstart van 5 tot 12 °C/);
  assert.match(commonSubstitutionsYaml, /oq_hp_cold_start_min_c: "5\.0"/);
  assert.match(commonSubstitutionsYaml, /oq_hp_cold_start_assist_release_c: "12\.0"/);
  assert.match(nlInstallation.backupCopy, /na een veilige stop/);
  assert.match(nlInstallation.backupCopy, /Een korte communicatiedip telt niet als uitval/);
});

test("auxiliary heat source copy names common examples and explains hybrid heating", () => {
  assert.match(nlInstallation.sourceCopy, /cv-ketel, elektrische cv-ketel \(e-cv\) of doorstroomverwarmer/);
  assert.equal(nlInstallation.assistTitle, "Hybride verwarmen bij vermogenstekort");
  assert.match(nlInstallation.assistCopy, /het beschikbare warmtepompvermogen niet genoeg is/);
  assert.match(installationSource, /t\("settingsInstallation\.assistTitle"\)/);
});

test("fault fallback is editable in Installation and the shared Quick Start boiler fields", () => {
  const fallbackSwitchMatches = installationSource.match(
    /renderSettingsCompactSwitchControl\(\s*"boilerFaultFallbackEnabled"/g,
  ) || [];
  const servicePanelSource = installationSource.match(
    /function renderInstallationMonitoringSystemPanel[\s\S]+?\n  export function getInstallationMonitoringCount/,
  )?.[0] || "";

  assert.match(
    installationSource,
    /renderBoilerCvFields\("oq-settings-grid oq-settings-boiler-simple-grid", true\)/,
  );
  assert.match(
    quickStartSource,
    /renderBoilerCvFields\("oq-settings-grid oq-settings-grid--quickstart oq-settings-boiler-simple-grid", true\)/,
  );
  assert.match(
    quickStartSource,
    /\[\s*t\("quickStart\.reviewFaultFallback"\),\s*isEntityActive\("boilerFaultFallbackEnabled"\)\s*\?\s*t\("common\.on"\)\s*:\s*t\("common\.off"\)\s*\]/,
  );
  assert.match(servicePanelSource, /renderInstallationMonitoringStatusRow/);
  assert.doesNotMatch(servicePanelSource, /boilerFaultFallbackEnabled/);
  assert.doesNotMatch(servicePanelSource, /renderSettingsCompactSwitchControl/);
  assert.equal(fallbackSwitchMatches.length, 1);
});

test("Quick Start blocks R1 after a boiler answers the safe OpenTherm probe", () => {
  assert.match(installationSource, /t\("settingsInstallation\.otFoundTitle"\)/);
  assert.equal(nlInstallation.otFoundTitle, "OpenTherm-ketel gevonden");
  assert.match(installationSource, /t\("settingsInstallation\.otFoundCopy"\)/);
  assert.match(quickStartSource, /nextDisabled:\s*boilerConnectionMismatch \|\| openthermNotVerified/);
});

test("Quick Start gates OpenTherm verification only for a connected heat source", () => {
  assert.match(
    quickStartSource,
    /sourcePresent && boilerConnection === "OpenTherm"[\s\S]*?otbConnectionState !== "ot_verified"/,
  );
});

test("installation explains the OpenTherm wiring error in user-friendly terms", () => {
  assert.match(installationSource, /t\("settingsInstallation\.otNoResponseTitle"\)/);
  assert.equal(nlInstallation.otNoResponseTitle, "Geen OpenTherm-ketel gevonden");
  assert.match(installationSource, /t\("settingsInstallation\.otNoResponseCopy"\)/);
  assert.match(nlInstallation.otNoResponseCopy, /Controleer of OTB is aangesloten op de OpenTherm-aansluiting van je ketel/);
  assert.match(nlInstallation.otNoResponseCopy, /gewone aan\/uit-thermostaataansluiting\? Gebruik dan R1/);
  assert.doesNotMatch(installationSource, /24V\/RT/);
  assert.match(installationSource, /t\("settingsInstallation\.otLostTitle"\)/);
  assert.equal(nlInstallation.otLostTitle, "OpenTherm-verbinding verloren");
  assert.doesNotMatch(installationSource, /RT24|\bTA\b/);
});

test("onboarding auto-selects a detected OpenTherm boiler and explains the choice", () => {
  assert.match(
    boilerOpenThermYaml,
    /should_auto_select_opentherm\(\s*result,\s*id\(oq_setup_complete\)\)/,
  );
  assert.match(boilerOpenThermYaml, /call\.set_option\("OpenTherm"\)/);
  assert.match(installationSource, /boilerConnection === "OpenTherm"/);
  assert.match(installationSource, /isEntityActive\("otbConnectionAutoSelected"\)/);
  assert.match(installationSource, /t\("settingsInstallation\.otVerifiedTitle"\)/);
  assert.equal(nlInstallation.otVerifiedTitle, "OpenTherm-ketel gedetecteerd");
  assert.match(installationSource, /t\("settingsInstallation\.otVerifiedAuto"\)/);
  assert.match(nlInstallation.otVerifiedAuto, /automatisch als ketelaansluiting geselecteerd/);
  assert.match(
    installationSource,
    /sourcePresent \|\| boilerConnectionMismatch \|\| boilerConnectionAutoSelected/,
  );
});

test("firmware publishes boiler connection mismatch transitions immediately", () => {
  assert.match(
    boilerOpenThermYaml,
    /oq_boiler_connection_mismatch_state\) = true;\s+id\(oq_boiler_connection_mismatch\)\.publish_state\(true\);/,
  );
  assert.match(
    boilerOpenThermYaml,
    /oq_boiler_connection_mismatch_state\) = false;\s+id\(oq_boiler_connection_mismatch\)\.publish_state\(false\);/,
  );
  assert.match(
    boilerOpenThermRuntime,
    /oq_boiler_connection_mismatch_state\) = false;\s+id\(oq_boiler_connection_mismatch\)\.publish_state\(false\);/,
  );
});

test("Quick Start keeps the mismatch remedy visible when the source is disconnected", () => {
  assert.match(
    installationSource,
    /\(sourcePresent \|\| boilerConnectionMismatch \|\| boilerConnectionAutoSelected\) && boilerConnectionAvailable \? renderSettingsFieldCard/,
  );
  assert.match(installationSource, /t\("settingsInstallation\.otFoundTitle"\)/);
});

test("R1 setup explains its bounded OpenTherm startup check", () => {
  assert.match(installationSource, /t\("settingsInstallation\.otCheckActive"\)/);
  assert.equal(nlInstallation.otCheckActive, "OT-controle bij opstart actief.");
});

test("installation keeps OpenTherm selectable when the supported boiler link is offline", () => {
  const capability = getBoilerOpenThermCapability({ linkEntityPresent: true });
  assert.equal(capability, BOILER_OPENTHERM_CAPABILITY.SUPPORTED);
  assert.deepEqual(
    getSupportedBoilerConnectionOptions(["R1", "OpenTherm"], capability),
    ["R1", "OpenTherm"],
  );
});

test("installation does not silently present R1 while OpenTherm capability is unresolved", () => {
  const capability = getBoilerOpenThermCapability();
  assert.equal(capability, BOILER_OPENTHERM_CAPABILITY.UNKNOWN);
  assert.match(installationSource, /t\("settingsInstallation\.boilerCheckingTitle"\)/);
  assert.equal(nlInstallation.boilerCheckingTitle, "Beschikbaarheid controleren…");
  assert.match(installationSource, /t\("settingsInstallation\.boilerCheckingCopy"\)/);
  assert.match(nlInstallation.boilerCheckingCopy, /aansluitingskeuze is tijdelijk geblokkeerd/);
});

test("installation offers only R1 after OpenTherm capability is confirmed absent", () => {
  const capability = getBoilerOpenThermCapability({ linkEntityConfirmedMissing: true });
  assert.equal(capability, BOILER_OPENTHERM_CAPABILITY.UNSUPPORTED);
  assert.deepEqual(
    getSupportedBoilerConnectionOptions(["R1", "OpenTherm"], capability),
    ["R1"],
  );
});

test("DHW permission follows a current OT thermostat status and fails open", () => {
  assert.match(boilerOpenThermYaml, /^    dhw_enable: true$/m);
  assert.match(boilerOpenThermYaml, /dhw_enable:\r?\n\s+id: oq_otb_dhw_enable/);
  assert.match(boilerOpenThermYaml, /restore_mode: ALWAYS_ON/);
  assert.match(boilerOpenThermRuntime, /inline void apply_dhw_permission\(bool opentherm_selected\)/);
  assert.match(boilerOpenThermRuntime, /compute_otb_dhw_permission/);
  assert.match(boilerOpenThermRuntime, /id\(oq_otb_dhw_enable\)\.turn_off\(\);/);
  assert.match(otSlaveYaml, /master_dhw_enable:\r?\n\s+id: ot_thermostat_dhw_enable/);
  assert.match(otSlaveCpp, /void OpenQuattOTSlave::stop_opentherm_\(\)[\s\S]*?m_lastMasterStatusMs = 0;/);
  assert.match(otSlaveCpp, /if \(this->master_status_valid_binary_sensor != nullptr\)/);
  assert.match(otSlaveCpp, /void OpenQuattOTSlave::stop_opentherm_\(\)[\s\S]*?master_status_valid_binary_sensor->publish_state\(false\);/);
  assert.match(boilerTransportLogic, /static_assert\(!compute_otb_dhw_permission\(true, true, false\)/);
  assert.match(boilerTransportLogic, /static_assert\(compute_otb_dhw_permission\(true, false, false\)/);
  assert.match(boilerTransportLogic, /static_assert\(compute_otb_dhw_permission\(false, true, false\)/);
  assert.doesNotMatch(quickStartSource, /tapwater levert/i);
  assert.ok(Object.hasOwn(ENTITY_DEFS, "otThermostatDhwEnable"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.integrations.includes("otThermostatDhwEnable"));
});

test("thermostat slave shows HP heating for both boiler transports and preserves real DHW flame", () => {
  assert.match(
    otSlaveYaml,
    /oq_ot_display::flame_on\(hp_display, otb_selected, boiler_flame_on, boiler_on\)/,
  );
  assert.match(otSlaveYaml, /set_slave_flame_on\(slave_flame_on\);/);
  assert.doesNotMatch(otSlaveYaml, /otb_selected \? boiler_flame_on : ch_active/);
});

test("issue 668: R1 thermostat path keeps unknown pressure and DHW invalid", () => {
  assert.match(otSlaveYaml, /set_slave_ch_pressure\(NAN\)/);
  assert.match(otSlaveYaml, /set_slave_t_dhw\(NAN\)/);
  assert.doesNotMatch(otSlaveYaml, /set_slave_ch_pressure\(1\.5f\)/);
  assert.doesNotMatch(otSlaveYaml, /set_slave_t_dhw\(40\.0f\)/);
  assert.doesNotMatch(otSlaveYaml, /oq_demand_filtered\) \* 5\.0f/);
  assert.doesNotMatch(otSlaveYaml, /: 20\.0f;/);
  assert.match(
    otSlaveYaml,
    /id\(water_supply_temp_selected\)\.state\s*\n?\s*: NAN/,
  );
  assert.match(
    otSlaveYaml,
    /id\(hp1_water_in_temp\)\.has_state\(\)[\s\S]*?: NAN/,
  );
});

test("thermostat capacity and modulation consistently describe the HPs, independent of OTB telemetry", () => {
  assert.match(otSlaveYaml, /oq_ot_display::current_display\(/);
  assert.match(otSlaveYaml, /set_slave_max_capacity\(hp_display\.max_capacity_kw\)/);
  assert.match(otSlaveYaml, /set_slave_min_modulation\(hp_display\.min_modulation_percent\)/);
  assert.match(otSlaveYaml, /set_slave_rel_mod_level\(hp_display\.modulation_percent\)/);
  assert.doesNotMatch(otSlaveYaml, /id\(otb_(max_capacity|min_modulation|relative_modulation)\)/);
  assert.match(otSlaveYaml, /set_slave_max_t_set\(NAN\)/);
  assert.match(otSlaveYaml, /set_slave_t_outside\(NAN\)/);
  assert.doesNotMatch(otSlaveCpp, /responseData = 0x1400;/);
  assert.match(otSlaveCpp, /m_slave_state\.max_capacity_valid/);
  assert.match(otSlaveCpp, /m_slave_state\.min_modulation_valid/);
});

test("issue 668: missing thermostat telemetry answers DATA_INVALID with real bounds", () => {
  for (const flag of [
    "t_boiler_valid",
    "t_ret_valid",
    "rel_mod_level_valid",
    "ch_pressure_valid",
    "t_dhw_valid",
    "t_dhw_set_valid",
    "max_t_set_valid",
  ]) {
    assert.match(otSlaveCpp, new RegExp(`!m_slave_state\\.${flag}`));
  }
  assert.match(otSlaveCpp, /case OpenThermMessageID::TdhwSetUBTdhwSetLB:[\s\S]*?DATA_INVALID/);
  assert.match(otSlaveCpp, /case OpenThermMessageID::TdhwSet:[\s\S]*?DATA_INVALID/);
  assert.match(otSlaveCpp, /case OpenThermMessageID::MaxCapacityMinModLevel:[\s\S]*?DATA_INVALID/);
  assert.match(otSlaveCpp, /case OpenThermMessageID::MaxTSet:[\s\S]*?DATA_INVALID/);
  assert.doesNotMatch(otSlaveCpp, /responseData = 0x3C0A;/);
  assert.doesNotMatch(otSlaveCpp, /responseData = 0x500A;/);
  assert.match(otSlaveCpp, /responseData = 0x4B19;/);
  assert.match(otSlaveHeader, /float max_t_set = NAN;/);
  assert.match(otSlaveHeader, /float t_dhw_set = NAN;/);
  assert.match(otSlaveHeader, /bool max_t_set_valid = false;/);
  assert.match(otSlaveHeader, /bool t_dhw_set_valid = false;/);
});

test("issue 668: OTB link recovery re-polls init-only capacity fields", () => {
  assert.match(
    boilerOpenThermRuntime,
    /inline void link_watch[\s\S]*?if \(available\)[\s\S]*?id\(oq_otb_hub\)\.resume_polling\(\);/,
  );
});
