import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
  localStorage: {
    getItem: () => null,
  },
};

const { state } = await import("../js/src/core/state.js");
const { getControlModeOverrideChoices } = await import("../js/src/core/control-mode-override.js");
const { ENTITY_DEFS, SETTINGS_BACKUP_KEYS } = await import("../js/src/core/config.js");
const { commitSelect, disableRange, getNumberRangeError, getNumberSettingValidationError } = await import("../js/src/core/entity-write-actions.js");
const { SETTINGS_GROUP_KEY_MAP, getSettingsGroupHydrationKeys, getSettingsRefreshKeys, refreshEntities } = await import("../js/src/core/entity-sync.js");
const { handleSystemAction } = await import("../js/src/features/system-actions.js");
const { renderControlModeOverrideBanner, renderSystemModal } = await import("../js/src/features/header-status.js");
const { migrateLegacySettingsBackupSettings } = await import("../js/src/core/settings-backup-domain.js");
const { getFrequencyExclusionSaveWarning } = await import("../js/src/features/frequency-exclusion.js");
const { setLocale, t } = await import("../js/src/i18n/index.js");
const { getCoolingScheduleStatus, renderSettingsCoolingSection } = await import("../js/src/settings/cooling.js");
const {
  renderHeatingCurveAdvancedFields,
  renderPowerHouseBaseFields,
  renderSettingsHeatPumpLimiterCard,
  renderSettingsFlowSection,
  renderSettingsHeatingSection,
} = await import("../js/src/settings/heating.js");
const { renderSettingsSilentSection, renderSilentSettingsGrid } = await import("../js/src/settings/silent.js");
const {
  renderSettingsControlModeOverridePanel,
  renderSettingsCounterServiceSection,
} = await import("../js/src/settings/service.js");
const { renderSettingsElectricalCurrentLimitSection } = await import("../js/src/settings/electrical-limit.js");
const { getOverviewControlCards, renderOverviewControlActions } = await import("../js/src/views/overview.js");
const settingsCoreSource = await readFile(new URL("../js/src/settings/core.js", import.meta.url), "utf8");
const entityActionsSource = await readFile(new URL("../js/src/core/entity-actions.js", import.meta.url), "utf8");
const mockDeviceSource = await readFile(new URL("../js/mock-device.js", import.meta.url), "utf8");

function numberEntity(value, uom = "", extra = {}) {
  return {
    value,
    state: String(value),
    min_value: 0,
    max_value: 10000,
    step: 0.1,
    uom,
    ...extra,
  };
}

function resetSettingsState(entities = {}) {
  state.entities = entities;
  state.drafts = {};
  state.inputDrafts = {};
  state.settingsAdvancedOpen = {};
  state.loadingEntities = false;
  state.busyAction = "";
  state.controlError = "";
  state.controlNotice = "";
  state.systemModal = "";
  state.pendingControlModeOverride = "";
  state.pendingControlModeOverrideChoice = "";
  state.unconfirmedControlModeOverride = "";
  state.controlModeOverrideBusy = false;
}

test("rechtstreeks openen van comfortinstellingen haalt het gekozen setpoint op", () => {
  assert.ok(getSettingsGroupHydrationKeys("heating").includes("roomSetpoint"));
  assert.ok(getSettingsRefreshKeys().includes("roomSetpoint"));
});

test("Power House toont de instelbare koude referentie met Quatt-standaard", () => {
  resetSettingsState({
    houseColdTemp: numberEntity(-10, "°C", { min_value: -25, max_value: 5, step: 0.5 }),
    housePower: numberEntity(4500, "W"),
  });

  const markup = renderPowerHouseBaseFields();

  assert.match(markup, /Koude referentietemperatuur/);
  assert.match(markup, /Bij Quatt is -10 °C de standaard/);
  assert.match(markup, /Nominaal woningvermogen/);
  assert.match(markup, /bij de koude referentietemperatuur hierboven/);
});

test("ontdooiherstel toont de echte firmwarestand in Power House en blijft optioneel", () => {
  const key = "phDefrostRecoveryEnabled";
  assert.deepEqual(ENTITY_DEFS[key], { domain: "switch", name: "Power House - Defrost recovery", optional: true });
  assert.ok(getSettingsGroupHydrationKeys("heating").includes(key));
  assert.ok(getSettingsRefreshKeys().includes(key));
  assert.ok(SETTINGS_BACKUP_KEYS.includes(key));

  const entities = (value, strategy = "Power House") => ({
    strategy: { value: strategy },
    [key]: { value, state: value ? "ON" : "OFF" },
  });
  resetSettingsState();
  assert.doesNotMatch(renderSettingsHeatingSection(), /data-control-key="phDefrostRecoveryEnabled"/);

  resetSettingsState(entities(false));
  assert.match(renderSettingsHeatingSection(), /Warmte inhalen na ontdooien/);
  assert.doesNotMatch(renderPowerHouseBaseFields(), /data-control-key="phDefrostRecoveryEnabled"/);
  assert.match(renderSettingsHeatingSection(),
    /data-control-key="phDefrostRecoveryEnabled"\s+data-control-state="on"[\s\S]*?aria-checked="false"/);

  resetSettingsState(entities(true));
  assert.match(renderSettingsHeatingSection(),
    /data-control-key="phDefrostRecoveryEnabled"\s+data-control-state="off"[\s\S]*?aria-checked="true"/);
  resetSettingsState(entities(true, "Water Temperature Control (heating curve)"));
  assert.doesNotMatch(renderSettingsHeatingSection(), /data-control-key="phDefrostRecoveryEnabled"/);
});

test("specialistische PID-instellingen staan standaard ingeklapt onder Geavanceerd", () => {
  resetSettingsState({
    heatingCurvePidKp: numberEntity(0.28),
    heatingCurvePidKi: numberEntity(0.0006),
    heatingCurvePidKd: numberEntity(0.2),
  });
  const curveMarkup = renderHeatingCurveAdvancedFields();
  assert.match(curveMarkup, /data-oq-settings-advanced="heating-curve"/);
  assert.doesNotMatch(curveMarkup, /data-oq-settings-advanced="heating-curve" open/);
  assert.match(curveMarkup, /Geavanceerde stooklijnafstelling/);

  state.settingsAdvancedOpen["heating-curve"] = true;
  assert.match(renderHeatingCurveAdvancedFields(), /data-oq-settings-advanced="heating-curve" open/);
  assert.match(renderHeatingCurveAdvancedFields(), /oq-settings-grid--pid/);

  resetSettingsState({
    coolingPidKp: numberEntity(3),
    coolingPidKi: numberEntity(0.12),
    coolingPidKd: numberEntity(0),
  });
  const coolingMarkup = renderSettingsCoolingSection();
  assert.match(coolingMarkup, /data-oq-settings-advanced="cooling"/);
  assert.match(coolingMarkup, /oq-settings-grid--pid/);

  resetSettingsState({
    flowKp: numberEntity(0.35),
    flowKi: numberEntity(0.05),
  });
  assert.match(renderSettingsFlowSection(), /data-oq-settings-advanced="flow"/);
});

test("start- en stopgrens kunnen elkaar niet passeren", () => {
  const entities = {
    boilerSupportStartThreshold: numberEntity(1000, "W"),
    boilerSupportStopThreshold: numberEntity(400, "W"),
  };

  assert.equal(getNumberSettingValidationError("boilerSupportStartThreshold", 400, entities), "De startgrens moet hoger zijn dan de stopgrens (400 W).");
  assert.equal(getNumberSettingValidationError("boilerSupportStopThreshold", 1000, entities), "De stopgrens moet lager zijn dan de startgrens (1000 W).");
  assert.equal(getNumberSettingValidationError("boilerSupportStartThreshold", 1001, entities), "");
  assert.equal(getNumberSettingValidationError("boilerSupportStopThreshold", 399, entities), "");
});

test("waarde buiten het firmwarebereik geeft een foutmelding met het bereik", () => {
  const margin = () => numberEntity(1, "°C", { min_value: 0.1, max_value: 2, step: 0.1 });
  resetSettingsState({ phRunExtensionStopMargin: margin() });
  assert.match(getNumberRangeError("phRunExtensionStopMargin", "2.2"), /kies een waarde van 0\.1 °C tot en met 2\.0 °C/);
  assert.match(getNumberRangeError("phRunExtensionStopMargin", "0,05"), /kies een waarde/);
  assert.equal(getNumberRangeError("phRunExtensionStopMargin", "1.3"), "");
  assert.equal(getNumberRangeError("phRunExtensionStopMargin", "2"), "");
  assert.equal(getNumberRangeError("phRunExtensionStopMargin", ""), "");

  assert.match(mockDeviceSource, /\["Power House run extension stop margin", 0\.5, 0\.1, 2, 0\.1, "°C"\]/);
});

test("uitgesloten frequentiebereiken kunnen niet worden omgekeerd", () => {
  const entities = {
    hp1ExcludeMinHz: numberEntity(55, "Hz"),
    hp1ExcludeMaxHz: numberEntity(61, "Hz"),
  };

  assert.equal(
    getNumberSettingValidationError("hp1ExcludeMinHz", 62, entities),
    "De ondergrens mag niet hoger zijn dan de bovengrens (61 Hz).",
  );
  assert.equal(
    getNumberSettingValidationError("hp1ExcludeMaxHz", 54, entities),
    "De bovengrens mag niet lager zijn dan de ondergrens (55 Hz).",
  );
  assert.equal(getNumberSettingValidationError("hp1ExcludeMinHz", 0, entities), "");
  assert.equal(getNumberSettingValidationError("hp1ExcludeMaxHz", 55, entities), "");
});

test("nieuwe installatie- en service-entiteiten worden bij het juiste scherm geladen", () => {
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("electricalCurrentLimit"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("boilerSupportStartThreshold"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("boilerSupportStopThreshold"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("hp1ExcludeMinHz"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.installation.includes("hp2ExcludeMaxHz"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.service.includes("controlModeOverride"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.service.includes("hp1RuntimeHours"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.service.includes("resetRuntimeCountersHp1Hp2"));
  assert.ok(!SETTINGS_GROUP_KEY_MAP.service.includes("resetCumulativeEnergyCounters"));
});

test("elektrische ingangsgrens respecteert Single en Duo maxima", () => {
  const limit = numberEntity(20, "A", { min_value: 10, max_value: 20, step: 0.5 });
  resetSettingsState({
    installationTopology: { value: "single", state: "single" },
    hpGeneration: { value: "V2", state: "V2" },
    electricalCurrentLimit: limit,
  });

  let markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /Elektrische ingangsgrens/);
  assert.match(markup, /Maximale gezamenlijke netstroom/);
  assert.match(markup, /max="16"/);
  assert.match(markup, /Standaard voor deze installatie/);
  assert.match(markup, /16 A · Single/);
  assert.match(markup, /Indicatief vermogen/);
  assert.match(markup, /oq-settings-electrical-estimate/);
  assert.match(markup, /circa 3,7 kW/);
  assert.match(markup, /gezamenlijke elektrische belasting van de buitenunits/);
  assert.match(markup, /Stooklijnbedrijf en koelen gebruiken alleen de gemeten feedback/);
  assert.match(markup, /softwarematige regelgrens en geen elektrische beveiliging/);
  assert.match(markup, /Korte stroompieken boven de ingestelde waarde zijn niet volledig uit te sluiten/);

  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V2", state: "V2" },
    hp1Generation: { value: "V2", state: "V2" },
    hp2Generation: { value: "V2", state: "V2" },
    electricalCurrentLimit: limit,
  });
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /max="26"/);
  assert.match(markup, /20 A · Duo V2/);
  assert.match(markup, /circa 4,6 kW/);
  assert.match(markup, /type="range"/);
  assert.match(markup, /oq-settings-electrical-slider-track/);
  assert.match(markup, /--oq-electrical-standard-pct:62\.5%/);

  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1", state: "V1" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: limit,
  });
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /max="20"/);
  assert.match(markup, /16 A · Duo V1\/V1\.5/);
  assert.match(markup, /--oq-electrical-standard-pct:60\.0%/);

  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V2", state: "V2" },
    electricalCurrentLimit: { ...limit, value: 5, state: "5" },
  });
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /value="10"/);
});

test("elektrische ingangsgrens waarschuwt boven en relativeert onder de standaard", async () => {
  const { getElectricalLimitTopologyInfo } = await import("../js/src/settings/electrical-limit.js");
  const limit = numberEntity(16, "A", { min_value: 10, max_value: 20, step: 0.5 });

  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1", state: "V1" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: limit,
  });
  let info = getElectricalLimitTopologyInfo();
  assert.equal(info.standardA, 16);
  assert.equal(info.absoluteMaxA, 20);

  // Direct onder de standaard: alleen neutrale melding, geen waarschuwing.
  state.inputDrafts.electricalCurrentLimit = "15.5";
  state.drafts.electricalCurrentLimit = 15.5;
  let markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /Een lagere waarde kan het maximale verwarmings- en koelvermogen beperken/);
  assert.doesNotMatch(markup, /Hogere waarde dan de standaard elektrische aansluiting/);
  assert.match(markup, /Standaardwaarde herstellen/);

  // Op de standaard: geen waarschuwing en geen vermogensmelding.
  state.inputDrafts.electricalCurrentLimit = "16";
  state.drafts.electricalCurrentLimit = 16;
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.doesNotMatch(markup, /Hogere waarde dan de standaard elektrische aansluiting/);
  assert.doesNotMatch(markup, /Een lagere waarde kan het maximale verwarmings-/);

  // Direct boven de standaard: inline waarschuwing met zwaardere-groep-eis.
  state.inputDrafts.electricalCurrentLimit = "16.5";
  state.drafts.electricalCurrentLimit = 16.5;
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /Hogere waarde dan de standaard elektrische aansluiting/);
  assert.match(markup, /Alleen de installatieautomaat vervangen door een zwaarder exemplaar is niet voldoende/);

  // Duo V2 waarschuwt pas boven 20 A.
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V2", state: "V2" },
    hp1Generation: { value: "V2", state: "V2" },
    hp2Generation: { value: "V2", state: "V2" },
    electricalCurrentLimit: limit,
  });
  info = getElectricalLimitTopologyInfo();
  assert.equal(info.standardA, 20);
  assert.equal(info.absoluteMaxA, 26);
  state.inputDrafts.electricalCurrentLimit = "20";
  state.drafts.electricalCurrentLimit = 20;
  assert.doesNotMatch(renderSettingsElectricalCurrentLimitSection(), /Hogere waarde dan de standaard/);

  // Duo V2 tot 26 A: boven 20 A volgt dezelfde waarschuwing en bevestiging.
  state.inputDrafts.electricalCurrentLimit = "26";
  state.drafts.electricalCurrentLimit = 26;
  markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /max="26"/);
  assert.match(markup, /Hogere waarde dan de standaard elektrische aansluiting/);
  assert.match(markup, /boven de standaard 20 A voor een Duo V2/);

  // Boven het absolute maximum wordt afgekapt op 26 A.
  state.inputDrafts.electricalCurrentLimit = "30";
  state.drafts.electricalCurrentLimit = 30;
  assert.match(renderSettingsElectricalCurrentLimitSection(), /value="26"/);
});

test("elektrische ingangsgrens geeft geen verhoging vrij zonder bevestigde ODU-detectie", async () => {
  const { getElectricalLimitTopologyInfo } = await import("../js/src/settings/electrical-limit.js");
  const limit = numberEntity(16, "A", { min_value: 10, max_value: 26, step: 0.5 });

  // Duo met geconfigureerde V1.5 maar mislukte detectie: geen 20 A.
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1.5", state: "V1.5" },
    hp1Generation: { value: "Unknown", state: "Unknown" },
    hp2Generation: { value: "Unknown", state: "Unknown" },
    electricalCurrentLimit: limit,
  });
  let info = getElectricalLimitTopologyInfo();
  assert.equal(info.standardA, 16);
  assert.equal(info.absoluteMaxA, 16);
  assert.match(renderSettingsElectricalCurrentLimitSection(), /max="16"/);

  // Eén onbekende buitenunit blokkeert de verhoging eveneens.
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V2", state: "V2" },
    hp1Generation: { value: "V2", state: "V2" },
    hp2Generation: { value: "Unknown", state: "Unknown" },
    electricalCurrentLimit: limit,
  });
  info = getElectricalLimitTopologyInfo();
  assert.equal(info.standardA, 20);
  assert.equal(info.absoluteMaxA, 20);

  // Familiemismatch (geconfigureerd V2, gedetecteerd V1) blijft op de standaard.
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V2", state: "V2" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: limit,
  });
  info = getElectricalLimitTopologyInfo();
  assert.equal(info.absoluteMaxA, 20);
});

test("elektrische ingangsgrens geeft geen verhoging vrij bij onbekende generatie", async () => {
  const { getElectricalLimitTopologyInfo } = await import("../js/src/settings/electrical-limit.js");
  const limit = numberEntity(16, "A", { min_value: 10, max_value: 20, step: 0.5 });
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "", state: "" },
    electricalCurrentLimit: limit,
  });
  const info = getElectricalLimitTopologyInfo();
  assert.equal(info.standardA, 16);
  assert.equal(info.absoluteMaxA, 16);
  const markup = renderSettingsElectricalCurrentLimitSection();
  assert.match(markup, /max="16"/);
  assert.match(markup, /Standaard voor deze installatie/);

  resetSettingsState({
    installationTopology: { value: "single", state: "single" },
    hpGeneration: { value: "V1", state: "V1" },
    electricalCurrentLimit: limit,
  });
  const singleInfo = getElectricalLimitTopologyInfo();
  assert.equal(singleInfo.standardA, 16);
  assert.equal(singleInfo.absoluteMaxA, 16);
});

test("elektrische ingangsgrens leest de bevestigde waarde los van open drafts", async () => {
  const { getCommittedElectricalLimitRaw, getElectricalLimitChangePlan } = await import("../js/src/settings/electrical-limit.js");
  const limit = numberEntity(16, "A", { min_value: 10, max_value: 20, step: 0.5 });
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1", state: "V1" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: limit,
  });

  // Simuleer typen: de draft staat al op 17 terwijl 16 bevestigd is.
  state.inputDrafts.electricalCurrentLimit = "17";
  state.drafts.electricalCurrentLimit = 17;
  assert.equal(getCommittedElectricalLimitRaw(), 16);
  const plan = getElectricalLimitChangePlan("17", getCommittedElectricalLimitRaw(), 10);
  assert.equal(plan.requiresConfirmation, true);
  assert.equal(plan.fromA, 16);
  assert.equal(plan.toA, 17);
});

test("elektrische stroomaanduiding toont hele ampères zonder decimalen", async () => {
  const { formatDutchAmps } = await import("../js/src/settings/electrical-limit.js");
  assert.equal(formatDutchAmps(16), "16 A");
  assert.equal(formatDutchAmps(20), "20 A");
  assert.equal(formatDutchAmps(16.5), "16,5 A");
  assert.equal(formatDutchAmps(Number.NaN), "—");
});

test("elektrische ingangsgrens vereist bevestiging boven de standaard en annuleren herstelt", async () => {
  const { getElectricalLimitChangePlan } = await import("../js/src/settings/electrical-limit.js");
  const { renderSystemModal } = await import("../js/src/features/header-status.js");
  const { handleSystemAction } = await import("../js/src/features/system-actions.js");
  const limit = numberEntity(16, "A", { min_value: 10, max_value: 20, step: 0.5 });
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1", state: "V1" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: limit,
  });

  // Puur plan: boven de standaard is bevestiging vereist met oude en nieuwe waarde.
  let plan = getElectricalLimitChangePlan("20", 16, 6);
  assert.equal(plan.valid, true);
  assert.equal(plan.requiresConfirmation, true);
  assert.equal(plan.fromA, 16);
  assert.equal(plan.toA, 20);
  plan = getElectricalLimitChangePlan("16", 16, 6);
  assert.equal(plan.requiresConfirmation, false);
  plan = getElectricalLimitChangePlan("15.5", 16, 6);
  assert.equal(plan.requiresConfirmation, false);
  plan = getElectricalLimitChangePlan("4", 16, 6);
  assert.equal(plan.toA, 6);

  const originalFetch = globalThis.fetch;
  const posts = [];
  globalThis.fetch = async (url, options = {}) => {
    posts.push(String(url));
    return { ok: true, json: async () => ({ value: 20, state: "20" }) };
  };
  try {
    // Simuleer de bevestigingsstroom zoals requestElectricalLimitChange die opbouwt.
    state.inputDrafts.electricalCurrentLimit = "20";
    state.drafts.electricalCurrentLimit = 20;
    state.pendingElectricalLimit = { fromA: 16, toA: 20, standardA: 16 };
    state.systemModal = "electrical-limit-confirm";
    let modal = renderSystemModal();
    assert.match(modal, /Hogere elektrische ingangsgrens instellen\?/);
    assert.match(modal, /van <strong>16 A<\/strong> naar <strong>20 A<\/strong>/);
    assert.match(modal, /20 A instellen/);
    assert.match(modal, /OpenQuatt vervangt nooit de elektrische beveiliging/);

    // Annuleren sluit de dialoog en zet het veld terug op de bevestigde waarde.
    handleSystemAction("close-system-modal", {});
    assert.equal(state.systemModal, "");
    assert.equal(state.pendingElectricalLimit, null);
    assert.equal(state.inputDrafts.electricalCurrentLimit, undefined);
    const markup = renderSettingsElectricalCurrentLimitSection();
    assert.doesNotMatch(markup, /Hogere waarde dan de standaard elektrische aansluiting/);

    // Bevestigen schrijft de nieuwe waarde weg.
    state.pendingElectricalLimit = { fromA: 16, toA: 20, standardA: 16 };
    state.systemModal = "electrical-limit-confirm";
    await handleSystemAction("confirm-electrical-limit", {});
    assert.equal(state.systemModal, "");
    assert.ok(posts.some((url) => url.includes("value=20")));
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("elektrische reset schrijft de actuele standaardwaarde zonder firmware-knop", async () => {
  const { handleSystemAction } = await import("../js/src/features/system-actions.js");
  const limit = numberEntity(20, "A", { min_value: 6, max_value: 26, step: 0.5 });

  const originalFetch = globalThis.fetch;
  const posts = [];
  globalThis.fetch = async (url, options = {}) => {
    posts.push({ url: String(url), method: options.method || "GET" });
    return { ok: true, json: async () => ({ value: 16, state: "16" }) };
  };
  const waitForPosts = async () => {
    for (let i = 0; i < 100 && posts.length === 0; i++) {
      await new Promise((resolve) => setTimeout(resolve, 10));
    }
  };
  try {
    // Herstel blijft volledig in de web-app en schrijft de huidige standaardwaarde.
    resetSettingsState({
      installationTopology: { value: "duo", state: "duo" },
      hpGeneration: { value: "V1", state: "V1" },
      hp1Generation: { value: "V1", state: "V1" },
      hp2Generation: { value: "V1.5", state: "V1.5" },
      electricalCurrentLimit: limit,
    });
    await handleSystemAction("reset-electrical-limit-to-default", {});
    await waitForPosts();
    assert.ok(posts.some((post) => post.method === "POST" && post.url.includes("value=16")));
    assert.ok(!posts.some((post) => post.url.includes("Reset%20electrical%20current%20limit")));
    assert.match(String(state.controlNotice || ""), /standaardwaarde/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("elektrische backup-waarschuwing verschijnt alleen boven de standaard", async () => {
  const { getElectricalLimitBackupRestoreWarning } = await import("../js/src/settings/electrical-limit.js");
  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    hpGeneration: { value: "V1", state: "V1" },
    hp1Generation: { value: "V1", state: "V1" },
    hp2Generation: { value: "V1.5", state: "V1.5" },
    electricalCurrentLimit: numberEntity(16, "A", { min_value: 10, max_value: 26, step: 0.5 }),
  });

  const warning = getElectricalLimitBackupRestoreWarning({ installation: { electricalCurrentLimit: 20 } });
  assert.match(warning, /backup zet de elektrische ingangsgrens op 20 A/);
  assert.match(warning, /boven de standaard 16 A/);
  assert.equal(getElectricalLimitBackupRestoreWarning({ installation: { electricalCurrentLimit: 16 } }), "");
  assert.equal(getElectricalLimitBackupRestoreWarning({ installation: {} }), "");
  assert.equal(getElectricalLimitBackupRestoreWarning(null), "");
});

test("elektrische ingangsgrens staat voor ODU runtime", () => {  const installationStart = settingsCoreSource.indexOf('activeGroup === "installation"');
  const installationEnd = settingsCoreSource.indexOf(': activeGroup === "service"', installationStart);
  const installationOrder = settingsCoreSource.slice(installationStart, installationEnd);
  const electricalLimitIndex = installationOrder.indexOf("renderSettingsElectricalCurrentLimitSection()");
  const oduRuntimeIndex = installationOrder.indexOf("renderSettingsOduRuntimeFrequencySection()");

  assert.ok(electricalLimitIndex >= 0);
  assert.ok(oduRuntimeIndex > electricalLimitIndex);
});

test("koelsterkte licht de lagere limiet tijdens stille modus toe", () => {
  const baseEntities = {
    coolingDemandMax: numberEntity(8, "", { min_value: 1, max_value: 10, step: 1 }),
    silentMaxHz: numberEntity(67, "Hz", { min_value: 0, max_value: 120, step: 1 }),
    silentModeOverride: { value: "Schedule", state: "Schedule" },
    silentActive: { value: false, state: "OFF" },
  };

  resetSettingsState(baseEntities);
  let markup = renderSettingsCoolingSection();
  assert.match(markup, /Tijdens zuinige modus wordt koelen begrensd op een compressorfrequentie van 67 Hz/);

  resetSettingsState({
    ...baseEntities,
    silentActive: { value: true, state: "ON" },
  });
  markup = renderSettingsCoolingSection();
  assert.match(markup, /Zuinige modus is nu actief\. Koelen wordt begrensd op een compressorfrequentie van 67 Hz/);

  resetSettingsState({
    ...baseEntities,
    silentModeOverride: { value: "Off", state: "Off" },
  });
  assert.doesNotMatch(renderSettingsCoolingSection(), /oq-settings-cooling-limit-warning/);

  resetSettingsState({
    ...baseEntities,
    silentMaxHz: numberEntity(120, "Hz", { min_value: 0, max_value: 120, step: 1 }),
  });
  assert.doesNotMatch(renderSettingsCoolingSection(), /oq-settings-cooling-limit-warning/);

  resetSettingsState({
    coolingDemandMax: baseEntities.coolingDemandMax,
    silentModeOverride: baseEntities.silentModeOverride,
  });
  assert.doesNotMatch(renderSettingsCoolingSection(), /oq-settings-cooling-limit-warning/);
});

test("dagelijks koelvenster toont configuratie en fail-closed status", () => {
  const baseEntities = {
    coolingScheduleStartTime: { value: "09:00:00", state: "09:00:00" },
    coolingScheduleEndTime: { value: "17:00:00", state: "17:00:00" },
    coolingEnableSource: { value: "Schedule", state: "Schedule" },
    coolingEnableValid: { value: true, state: "ON" },
    coolingEnableEffectiveSource: { value: "Schedule", state: "Schedule" },
  };

  resetSettingsState(baseEntities);
  let markup = renderSettingsCoolingSection();
  assert.match(markup, /Dagelijks koelvenster/);
  assert.match(markup, /oq-settings-cooling-schedule is-enabled/);
  assert.match(markup, /Start koelvenster/);
  assert.match(markup, /Einde koelvenster/);
  assert.match(markup, /role="switch"/);
  assert.match(markup, /data-control-option="Disabled"/);
  assert.match(markup, /aria-checked="true"/);
  assert.match(markup, /Kamerinstelling en koelbeveiligingen blijven altijd gelden/);
  assert.match(markup, /Open van 09:00 tot 17:00/);
  assert.equal(getCoolingScheduleStatus(), "Open");

  handleSystemAction("open-cooling-schedule-modal", {});
  assert.equal(state.systemModal, "cooling-schedule");
  const modal = renderSystemModal();
  assert.match(modal, /Koelvenster instellen/);
  assert.match(modal, /oq-settings-grid oq-settings-grid--modal/);
  assert.match(modal, /Dagelijks koelvenster/);

  resetSettingsState({
    ...baseEntities,
    coolingEnableEffectiveSource: { value: "None", state: "None" },
  });
  assert.equal(getCoolingScheduleStatus(), "Gesloten");

  resetSettingsState({
    ...baseEntities,
    coolingEnableValid: { value: false, state: "OFF" },
    coolingEnableEffectiveSource: { value: "None", state: "None" },
  });
  assert.equal(getCoolingScheduleStatus(), "Tijd ongeldig");

  resetSettingsState({
    ...baseEntities,
    coolingScheduleEndTime: { value: "09:00:00", state: "09:00:00" },
    coolingEnableEffectiveSource: { value: "None", state: "None" },
  });
  assert.equal(getCoolingScheduleStatus(), "Uitgeschakeld");
  assert.match(renderSettingsCoolingSection(), /Start en einde zijn gelijk/);

  resetSettingsState({
    ...baseEntities,
    coolingEnableSource: { value: "Disabled", state: "Disabled" },
    coolingEnableEffectiveSource: { value: "None", state: "None" },
  });
  assert.equal(getCoolingScheduleStatus(), "Niet geselecteerd");
  markup = renderSettingsCoolingSection();
  assert.match(markup, /data-control-option="Schedule"/);
  assert.match(markup, /aria-checked="false"/);
  assert.doesNotMatch(markup, /Start koelvenster/);
  assert.doesNotMatch(markup, /Einde koelvenster/);
  assert.doesNotMatch(markup, /oq-settings-cooling-schedule-status/);

  resetSettingsState({
    ...baseEntities,
    coolingEnableEffectiveSource: { value: "unknown", state: "unknown" },
  });
  assert.equal(getCoolingScheduleStatus(), "Niet beschikbaar");

  resetSettingsState({
    ...baseEntities,
    coolingScheduleStartTime: { value: "25:00", state: "25:00" },
  });
  assert.equal(getCoolingScheduleStatus(), "Niet beschikbaar");
});

function coolingWeekEntities(daysA, daysB, extra = {}) {
  return {
    coolingScheduleStartTime: { value: "12:00:00", state: "12:00:00" },
    coolingScheduleEndTime: { value: "18:00:00", state: "18:00:00" },
    coolingScheduleStartTimeB: { value: "09:00:00", state: "09:00:00" },
    coolingScheduleEndTimeB: { value: "21:00:00", state: "21:00:00" },
    coolingScheduleDaysA: numberEntity(daysA, "", { max_value: 127, step: 1 }),
    coolingScheduleDaysB: numberEntity(daysB, "", { max_value: 127, step: 1 }),
    coolingEnableSource: { value: "Schedule", state: "Schedule" },
    coolingEnableValid: { value: true, state: "ON" },
    coolingEnableEffectiveSource: { value: "None", state: "None" },
    ...extra,
  };
}

test("weekschema koelen gebruikt dezelfde dagenrij als zuinige uren", (t) => {
  // Monday 2026-11-23 10:00 local time: before Monday's 12:00 window.
  t.mock.timers.enable({ apis: ["Date"], now: new Date(2026, 10, 23, 10, 0) });
  resetSettingsState(coolingWeekEntities(31, 0));
  let markup = renderSettingsCoolingSection();
  assert.match(markup, /<h4>Weekschema koelen<\/h4>/);
  assert.match(markup, /aria-label="Weekschema koelen: Aan"/);
  assert.doesNotMatch(markup, /Dagelijks koelvenster/);
  const days = markup.match(/<button class="oq-week-day"[^>]*>/g);
  assert.equal(days.length, 7);
  assert.ok(days.every((button) => /data-oq-week="cooling"/.test(button)));
  assert.equal(markup.match(/data-oq-week-schedule="a" data-oq-week-day="[0-4]" aria-pressed="true"/g).length, 5);
  assert.match(markup, /<strong>Ma t\/m vr<\/strong> van 12:00 tot 18:00\./);
  assert.match(markup, /Zonder koeltoestemming: za en zo\./);
  assert.match(markup, /data-oq-action="add-week-schedule" data-oq-week="cooling"[^>]*>Tweede schema</);
  assert.match(markup, /Start koelvenster/);
  assert.doesNotMatch(markup, /data-oq-field="coolingScheduleStartTimeB"/);
  assert.equal(getCoolingScheduleStatus(), "Gesloten");
  assert.match(markup, /Volgend venster vandaag van 12:00 tot 18:00; koeltoestemming is nu niet actief\./);
  // The efficient-hours section is not affected by the cooling schedule.
  assert.doesNotMatch(markup, /data-oq-week="silent"/);

  // Friday evening: next window is Monday.
  t.mock.timers.setTime(new Date(2026, 10, 27, 19, 0).getTime());
  assert.match(renderSettingsCoolingSection(), /Volgend venster op maandag van 12:00 tot 18:00/);

  resetSettingsState(coolingWeekEntities(31, 96, { coolingEnableEffectiveSource: { value: "Schedule", state: "Schedule" } }));
  t.mock.timers.setTime(new Date(2026, 10, 28, 10, 0).getTime());
  markup = renderSettingsCoolingSection();
  assert.equal(getCoolingScheduleStatus(), "Open");
  assert.match(markup, /Open tot 21:00; koeltoestemming is nu actief\./);
  assert.match(markup, /data-oq-field="coolingScheduleStartTimeB"/);
  assert.match(markup, /<p>Schema 2<\/p><button[^>]*data-oq-action="remove-week-schedule" data-oq-week="cooling"[^>]*>Verwijderen</);
  assert.match(markup, /<strong>Za en zo<\/strong> van 09:00 tot 21:00\./);
  assert.doesNotMatch(markup, /add-week-schedule|Zonder koeltoestemming/);

  // No day with a usable window counts as disabled.
  resetSettingsState(coolingWeekEntities(0, 0));
  assert.equal(getCoolingScheduleStatus(), "Uitgeschakeld");
  assert.match(renderSettingsCoolingSection(), /Geen enkele dag heeft een venster/);

  // Switched off: the weekly fields are hidden, as before.
  resetSettingsState(coolingWeekEntities(31, 0, { coolingEnableSource: { value: "Disabled", state: "Disabled" } }));
  markup = renderSettingsCoolingSection();
  assert.match(markup, /Weekschema koelen/);
  assert.doesNotMatch(markup, /oq-week-day|Start koelvenster/);

  try {
    setLocale("en");
    resetSettingsState(coolingWeekEntities(31, 0));
    t.mock.timers.setTime(new Date(2026, 10, 24, 19, 0).getTime());
    markup = renderSettingsCoolingSection();
    assert.match(markup, /<h4>Weekly cooling schedule<\/h4>/);
    assert.match(markup, /<strong>Mon–Fri<\/strong> from 12:00 to 18:00\./);
    assert.match(markup, /No cooling permission: Sat and Sun\./);
    assert.match(markup, /Next window tomorrow from 12:00 to 18:00/);
  } finally {
    setLocale("nl");
  }
});

test("mock bewaart bronindexen en evalueert het koelvenster grensvast", () => {
  assert.match(
    mockDeviceSource,
    /option: \["CIC", "HA input", "API input", "MQTT", "CIC or HA input", "Disabled", "OT thermostat", "Schedule"\]/,
  );
  assert.match(mockDeviceSource, /\.filter\(\(window\) => window && window\[0\] !== window\[1\]\)/);
  assert.match(mockDeviceSource, /current >= today\[0\] && current < today\[1\]/);
  assert.match(mockDeviceSource, /yesterday\[0\] > yesterday\[1\] && current < yesterday\[1\]/);
  assert.match(mockDeviceSource, /return \{ active: false, valid: false \}/);
  assert.match(mockDeviceSource, /\["Cooling schedule 1 days", 31, 0, 127, 1, ""\]/);
  assert.match(mockDeviceSource, /\["Cooling schedule 2 days", 0, 0, 127, 1, ""\]/);
  assert.match(mockDeviceSource, /coolingEnableSource === "API input"[\s\S]*?API Input Cooling Enable Valid/);
  assert.match(mockDeviceSource, /coolingEnableSource === "API input"[\s\S]*?api_input_cooling_enable/);
});

test("overzicht labelt lokaal koelvenster en handmatige override", () => {
  const baseEntities = {
    manualCoolingEnable: { value: false, state: "OFF" },
    coolingEnableSelected: { value: false, state: "OFF" },
    coolingEnableSource: { value: "Schedule", state: "Schedule" },
    coolingScheduleStartTime: { value: "09:00:00", state: "09:00:00" },
    coolingScheduleEndTime: { value: "17:00:00", state: "17:00:00" },
    coolingEnableEffectiveSource: { value: "None", state: "None" },
    coolingEnableValid: { value: true, state: "ON" },
    coolingPermitted: { value: false, state: "OFF" },
    coolingRequestActive: { value: false, state: "OFF" },
    coolingBlockReason: { value: "Cooling disabled", state: "Cooling disabled" },
  };

  resetSettingsState(baseEntities);
  let card = getOverviewControlCards().find(({ key }) => key === "manualCoolingEnable");
  assert.match(card.copy, /weekschema geeft geen toestemming/);
  assert.equal(card.buttonLabel, "Handmatig aan");
  assert.equal(card.settingsAction, "open-cooling-schedule-modal");
  assert.match(renderOverviewControlActions(card), /Koelvenster instellen/);
  assert.match(renderOverviewControlActions(card), /open-cooling-schedule-modal/);

  const entitiesWithoutScheduleSource = {
    ...baseEntities,
    manualCoolingEnable: { value: false, state: "OFF" },
    coolingScheduleStartTime: { value: "09:00:00", state: "09:00:00" },
    coolingScheduleEndTime: { value: "17:00:00", state: "17:00:00" },
  };
  delete entitiesWithoutScheduleSource.coolingEnableSource;
  resetSettingsState(entitiesWithoutScheduleSource);
  card = getOverviewControlCards().find(({ key }) => key === "manualCoolingEnable");
  assert.equal(card.settingsAction, "");

  resetSettingsState({
    ...baseEntities,
    manualCoolingEnable: { value: true, state: "ON" },
    coolingEnableSelected: { value: true, state: "ON" },
    coolingEnableEffectiveSource: { value: "Schedule + Manual", state: "Schedule + Manual" },
    coolingBlockReason: { value: "Waiting for room request", state: "Waiting for room request" },
  });
  card = getOverviewControlCards().find(({ key }) => key === "manualCoolingEnable");
  assert.match(card.copy, /weekschema \+ handmatig/);
  assert.equal(card.buttonLabel, "Handmatig uit");
});

test("installatie-instellingen laden en tonen de stille modus in beide talen", () => {
  assert.ok(getSettingsGroupHydrationKeys("installation").includes("silentModeOverride"));

  resetSettingsState({});
  assert.doesNotMatch(renderSettingsSilentSection(), /data-oq-field="silentModeOverride"/);

  resetSettingsState({
    silentModeOverride: { value: "Schedule", state: "Schedule", option: ["Schedule", "On", "Off"] },
  });
  const dutch = renderSettingsSilentSection();
  assert.match(dutch, /<select[^>]*data-oq-field="silentModeOverride"[^>]*aria-label="Zuinige modus"/);
  assert.match(dutch, /<option value="Schedule" selected>Schema<\/option>/);
  assert.match(dutch, /<option value="On"\s*>Aan<\/option>/);
  assert.match(dutch, /<option value="Off"\s*>Uit<\/option>/);

  try {
    setLocale("en");
    const english = renderSettingsSilentSection();
    assert.match(english, /aria-label="Efficient mode"/);
    assert.match(english, /<option value="Schedule" selected>Schedule<\/option>/);
    assert.match(english, /<option value="On"\s*>On<\/option>/);
    assert.match(english, /<option value="Off"\s*>Off<\/option>/);
  } finally {
    setLocale("nl");
  }
});

test("frequentielimieten gelden voor beide modi", () => {
  resetSettingsState({
    silentStartTime: { value: "22:00", state: "22:00" },
    silentEndTime: { value: "07:00", state: "07:00" },
    silentMaxHz: numberEntity(60, "Hz", { max_value: 120, step: 1 }),
    dayMaxHz: numberEntity(90, "Hz", { max_value: 120, step: 1 }),
  });

  const markup = renderSilentSettingsGrid();
  assert.match(markup, /OpenQuatt-limiet tijdens zuinige uren/);
  assert.match(markup, /Maximale compressorfrequentie buiten zuinige uren/);
  assert.doesNotMatch(markup, /Maximaal niveau tijdens stille uren/);
  assert.doesNotMatch(markup, /oq-week-day/);
});

function silentScheduleEntities(daysA, daysB, mode = "Schedule") {
  return {
    silentModeOverride: { value: mode, state: mode, option: ["Schedule", "On", "Off"] },
    silentStartTime: { value: "19:00:00", state: "19:00:00" },
    silentEndTime: { value: "07:00:00", state: "07:00:00" },
    silentStartTimeB: { value: "23:00:00", state: "23:00:00" },
    silentEndTimeB: { value: "09:00:00", state: "09:00:00" },
    silentDaysA: numberEntity(daysA, "", { max_value: 127, step: 1 }),
    silentDaysB: numberEntity(daysB, "", { max_value: 127, step: 1 }),
    silentMaxHz: numberEntity(60, "Hz", { max_value: 120, step: 1 }),
    dayMaxHz: numberEntity(90, "Hz", { max_value: 120, step: 1 }),
  };
}

test("zuinige uren tonen een dagenrij per schema", () => {
  resetSettingsState(silentScheduleEntities(127, 0));
  let markup = renderSettingsSilentSection();
  assert.match(markup, /<h3>Zuinige uren<\/h3>/);
  assert.match(markup, /De compressor draait dan op een lagere frequentie en is daardoor ook stiller\./);
  const days = markup.match(/<button class="oq-week-day"[^>]*>/g);
  assert.equal(days.length, 7);
  assert.ok(days.every((button) => /aria-pressed="true"/.test(button) && /data-oq-week-schedule="a"/.test(button)));
  assert.match(markup, /<strong>Elke dag<\/strong> van 19:00 tot 07:00 de volgende ochtend\./);
  assert.doesNotMatch(markup, /data-oq-field="silentStartTimeB"/);
  assert.doesNotMatch(markup, /Schema 1|Schema 2/);
  assert.match(markup, /data-oq-action="add-week-schedule"[^>]*>Tweede schema</);
  assert.match(markup, /OpenQuatt-limiet tijdens zuinige uren/);
  assert.match(markup, /Maximale compressorfrequentie buiten zuinige uren/);
  assert.doesNotMatch(markup, /Het schema blijft bewaard/);

  resetSettingsState(silentScheduleEntities(31, 0));
  markup = renderSettingsSilentSection();
  assert.match(markup, /<strong>Ma t\/m vr<\/strong> van 19:00 tot 07:00 de volgende ochtend\./);
  assert.match(markup, /Zonder zuinige uren: za en zo\./);

  resetSettingsState(silentScheduleEntities(31, 96));
  markup = renderSettingsSilentSection();
  assert.equal(markup.match(/<button class="oq-week-day"[^>]*>/g).length, 14);
  assert.equal(markup.match(/data-oq-week-schedule="b" data-oq-week-day="[56]" aria-pressed="true"/g).length, 2);
  assert.match(markup, /data-oq-field="silentStartTimeB"/);
  assert.match(markup, /<p>Schema 1<\/p>/);
  assert.match(markup, /<p>Schema 2<\/p><button[^>]*data-oq-action="remove-week-schedule"[^>]*>Verwijderen</);
  assert.match(markup, /<strong>Za en zo<\/strong> van 23:00 tot 09:00 de volgende ochtend\./);
  assert.doesNotMatch(markup, /add-week-schedule|Zonder zuinige uren/);

  // A day can be in both schedules: both rows show it as selected.
  resetSettingsState(silentScheduleEntities(127, 96));
  markup = renderSettingsSilentSection();
  assert.equal(markup.match(/<button class="oq-week-day"[^>]*>/g).length, 14);
  assert.equal(markup.match(/data-oq-week-schedule="a" data-oq-week-day="[56]" aria-pressed="true"/g).length, 2);
  assert.equal(markup.match(/data-oq-week-schedule="b" data-oq-week-day="[56]" aria-pressed="true"/g).length, 2);
  assert.match(markup, /<p>Schema 2<\/p>/);

  resetSettingsState(silentScheduleEntities(0, 0, "On"));
  markup = renderSettingsSilentSection();
  assert.match(markup, /oq-silent-grid--paused/);
  assert.match(markup, /Zuinige uren gelden nu de hele tijd\. Het schema blijft bewaard\./);
  assert.match(markup, /Nog geen dagen gekozen voor dit schema\./);

  try {
    setLocale("en");
    resetSettingsState(silentScheduleEntities(31, 96));
    markup = renderSettingsSilentSection();
    assert.match(markup, /<h3>Efficient hours<\/h3>/);
    assert.match(markup, /<strong>Mon–Fri<\/strong> from 19:00 to 07:00 the next morning\./);
    assert.match(markup, /aria-label="Saturday"[^>]*>Sa</);
  } finally {
    setLocale("nl");
  }
});

test("compressorinstellingen tonen één tweepuntsbereik", () => {
  resetSettingsState({
    hp1ExcludeMinHz: numberEntity(55, "Hz", { max_value: 120, step: 1 }),
    hp1ExcludeMaxHz: numberEntity(61, "Hz", { max_value: 120, step: 1 }),
  });
  const markup = renderSettingsHeatPumpLimiterCard("Warmtepomp 1", "hp1");
  assert.match(markup, /Uitgesloten frequentiebereik/);
  assert.match(markup, /55–61 Hz/);
  assert.match(markup, /data-oq-range-role="min"/);
  assert.match(markup, /data-oq-range-role="max"/);
  assert.match(markup, /data-oq-action="disable-range"/);
  assert.match(markup, />20Hz</);
});

test("uitsluiting voor stille uren toont de effectieve status en waarschuwt voor het laatste niveau", () => {
  resetSettingsState({
    hp1ExcludeMinHz: numberEntity(26, "Hz", { max_value: 120, step: 1 }),
    hp1ExcludeMaxHz: numberEntity(30, "Hz", { max_value: 120, step: 1 }),
    hp1ExcludeScope: { value: "Quiet hours", option: ["Always", "Quiet hours", "Off"] },
    hp1AutomaticFrequencies: { value: "26,31,36|25,30,34" },
    dayMaxHz: numberEntity(90),
    silentMaxHz: numberEntity(31),
    silentStatus: { value: "in_window" },
    silentActive: { value: true },
    silentEndTime: { value: "07:00:00" },
  });
  const renderCard = () => renderSettingsHeatPumpLimiterCard("Warmtepomp 1", "hp1");
  assert.match(renderCard(), /Alleen tijdens zuinige uren/);
  assert.match(renderCard(), /Actief tot 07:00/);
  assert.match(renderCard(), /Verwarmen<\/strong>\s*<span>OpenQuatt slaat 26 Hz over\.<\/span>/);
  assert.match(renderCard(), /Koelen<\/strong>\s*<span>OpenQuatt slaat 30 Hz over\.<\/span>/);
  assert.match(renderCard(), /Beschikbare standen · Tijdens zuinige uren 1/);
  assert.doesNotMatch(renderCard(), /Buiten zuinige uren [0-9]|F[12] \(|data-oq-action="disable-range"/);

  state.entities.hp1ExcludeScope.value = "Always";
  assert.match(renderCard(), /Beschikbare standen · Buiten zuinige uren 2 · Tijdens zuinige uren 1/);
  state.entities.hp1ExcludeScope.value = "Quiet hours";

  state.entities.silentStatus.value = "time_invalid";
  assert.match(renderCard(), /Wacht op tijdsynchronisatie/);
  state.entities.silentStatus.value = "forced_on";
  assert.match(renderCard(), /zuinige modus handmatig aan/);

  assert.match(getFrequencyExclusionSaveWarning("hp1", { MaxHz: 31 }), /verwarmen \(zuinige uren\)/);
  assert.equal(getFrequencyExclusionSaveWarning("hp1", { Scope: "Off", MaxHz: 31 }), "");
  state.entities.hp1ExcludeScope.value = "Off";
  assert.match(renderCard(), /Uitsluiting uit/);
  assert.match(renderCard(), /26–30 Hz/);
  assert.doesNotMatch(renderCard(), /OpenQuatt slaat 26 Hz over/);
  state.entities.hp1ExcludeMaxHz.value = 31;
  assert.match(getFrequencyExclusionSaveWarning("hp1", { Scope: "Always" }), /verwarmen \(zuinige uren\)/);
});

test("backup zonder uitsluitingsschema herstelt het eerdere altijd-actieve bereik", () => {
  const compressor = { hp1ExcludeMinHz: 30, hp1ExcludeMaxHz: 35, hp2ExcludeMinHz: 44 };
  assert.deepEqual(migrateLegacySettingsBackupSettings({ compressor }).compressor, { ...compressor, hp1ExcludeScope: "Always" });
  const explicit = { ...compressor, hp1ExcludeScope: "Off" };
  assert.deepEqual(migrateLegacySettingsBackupSettings({ compressor: explicit }).compressor, explicit);
});

test("frequentiebereik toont een opgeslagen grens als de andere op Uit staat", () => {
  assert.match(entityActionsSource, /inputValue > 0 && inputValue < 20/);
  assert.match(entityActionsSource, /inputValue === 0[\s\S]*minInput\.value = maxInput\.value = "0";/);
  assert.match(entityActionsSource, /dataset\.oqRangeRole && Number\(event\.target\.value\) === 0/);
  assert.match(entityActionsSource, /minValue > 0 && maxValue > 0 && minValue > maxValue/);
  assert.match(entityActionsSource, /minValue > 0 && maxValue > 0 && maxValue < minValue/);
  assert.match(settingsCoreSource, /String\(getInputDraftValue\(fieldKey\) \?\? ""\)/);

  resetSettingsState({
    hp1ExcludeMinHz: numberEntity(0, "Hz", { max_value: 120, step: 1 }),
    hp1ExcludeMaxHz: numberEntity(61, "Hz", { max_value: 120, step: 1 }),
  });
  const markup = renderSettingsHeatPumpLimiterCard("Warmtepomp 1", "hp1");
  assert.match(markup, /Tot 61 Hz/);
  assert.match(markup, /data-oq-range-role="min"[\s\S]*?value="0"/);
  assert.match(markup, /data-oq-range-role="max"[\s\S]*?value="61"/);
  state.entities.hp1ExcludeMinHz.value = 44;
  state.entities.hp1ExcludeMaxHz.value = 0;
  assert.match(renderSettingsHeatPumpLimiterCard("Warmtepomp 1", "hp1"), /Vanaf 44 Hz/);
  state.entities.hp1ExcludeMinHz.value = 0;
  state.entities.hp1ExcludeMaxHz.value = 120;
  assert.match(renderSettingsHeatPumpLimiterCard("Warmtepomp 1", "hp1"), /Tot 120 Hz/);
});

test("uitschakelen vereist bevestigde nulwaarden voor beide grenzen", async () => {
  resetSettingsState({
    hp1ExcludeMinHz: numberEntity(55, "Hz", { max_value: 120, step: 1 }),
    hp1ExcludeMaxHz: numberEntity(61, "Hz", { max_value: 120, step: 1 }),
  });
  state.appView = "overview";
  const originalFetch = globalThis.fetch;
  const posts = [];
  globalThis.fetch = async (url, options = {}) => {
    const decodedUrl = decodeURIComponent(String(url));
    if (options.method === "POST" && decodedUrl.includes("/set?")) {
      posts.push(decodedUrl);
      return { ok: !decodedUrl.includes("Excluded frequency minimum"), status: 500 };
    }
    const value = decodedUrl.includes("Excluded frequency maximum") ? 0 : 55;
    return { ok: true, json: async () => ({ value, state: String(value) }) };
  };

  try {
    assert.equal(await disableRange("hp1ExcludeMinHz", "hp1ExcludeMaxHz"), false);
    assert.equal(posts.length, 2);
    assert.match(state.controlError, /HP1 - Excluded frequency minimum kon niet worden bijgewerkt/);
    assert.equal(state.controlNotice, "");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("koelscherm licht de stille frequentiegrens toe", () => {
  resetSettingsState({
    coolingDemandMax: numberEntity(10, "", { min_value: 1, max_value: 10, step: 1 }),
    silentMaxHz: numberEntity(46, "Hz", { max_value: 120, step: 1 }),
    silentModeOverride: { value: "Schedule", state: "Schedule" },
    silentActive: { value: true, state: "ON" },
  });
  assert.match(renderSettingsCoolingSection(), /Koelen wordt begrensd op een compressorfrequentie van 46 Hz/);
});

test("koelscherm laadt de stille-moduslimiet en actuele status", () => {
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("silentModeOverride"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("silentActive"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("silentMaxHz"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingRestartMode"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingMinimumOffTime"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingScheduleStartTime"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingScheduleEndTime"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingEnableSource"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingEnableValid"));
  assert.ok(SETTINGS_GROUP_KEY_MAP.cooling.includes("coolingEnableEffectiveSource"));
});

test("koelherstart toont alleen de instelling van de gekozen modus", () => {
  const restartMode = {
    value: "Water temperature",
    state: "Water temperature",
    option: ["Water temperature", "Minimum off time"],
  };
  const baseEntities = {
    coolingRestartMode: restartMode,
    coolingRestartDelta: numberEntity(1, "°C", { min_value: 0, max_value: 5, step: 0.1 }),
    coolingMinimumOffTime: numberEntity(600, "s", { min_value: 240, max_value: 3600, step: 30 }),
  };

  resetSettingsState(baseEntities);
  let markup = renderSettingsCoolingSection();
  assert.match(markup, /Herstartvoorwaarde/);
  assert.match(markup, /helpt zo pendelgedrag te verminderen/);
  assert.match(markup, /vaste minimale uit-tijd van iedere compressor \(4 minuten\) blijft in beide modi altijd gelden/);
  assert.match(markup, /Herstartmarge watertemperatuur/);
  assert.doesNotMatch(markup, /Minimale uit-tijd koelen/);

  resetSettingsState({
    ...baseEntities,
    coolingRestartMode: {
      ...restartMode,
      value: "Minimum off time",
      state: "Minimum off time",
    },
  });
  markup = renderSettingsCoolingSection();
  assert.match(markup, /Minimale uit-tijd koelen/);
  assert.match(markup, /Bij Duo geldt dit voor beide warmtepompen/);
  assert.match(markup, /vaste minimale compressor-uit-tijd \(4 minuten\) voorbij is/);
  assert.doesNotMatch(markup, /Herstartmarge watertemperatuur/);
});

test("Service toont runtime, draaiurenreset en de bevestigde tijdelijke override", () => {
  resetSettingsState({
    controlModeOverride: {
      value: "Force CM1",
      state: "Force CM1",
      option: ["Auto", "Force CM0", "Force CM1", "Force CM98"],
    },
    hp1RuntimeHours: numberEntity(2854, "h"),
    hp2RuntimeHours: numberEntity(2761, "h"),
    runtimeLeadHp: { value: "HP2", state: "HP2" },
    resetRuntimeCountersHp1Hp2: { value: "", state: "" },
    resetCumulativeEnergyCounters: { value: "", state: "" },
  });

  const overrideMarkup = renderSettingsControlModeOverridePanel();
  assert.match(overrideMarkup, /Testmodus actief/);
  assert.match(overrideMarkup, /CM1 · alleen circulatie/);
  assert.match(overrideMarkup, /30 minuten/);
  assert.match(overrideMarkup, /Terug naar automatisch/);

  const counterMarkup = renderSettingsCounterServiceSection();
  assert.match(counterMarkup, /oq-settings-runtime-balance/);
  assert.match(counterMarkup, /<span>HP1<\/span>/);
  assert.match(counterMarkup, /<span>HP2<\/span>/);
  assert.match(counterMarkup, /93 h verschil/);
  assert.match(counterMarkup, /HP2 leidend/);
  assert.match(counterMarkup, /Balans resetten/);
  assert.match(counterMarkup, /oq-settings-runtime-reset/);
  assert.doesNotMatch(counterMarkup, /Energietellers resetten/);
  assert.doesNotMatch(counterMarkup, /open-energy-counter-reset-confirm/);
});

test("Single toont één compacte draaitijd zonder Duo-balans", () => {
  resetSettingsState({
    hp1RuntimeHours: numberEntity(2854, "h"),
    resetRuntimeCountersHp1: { value: "", state: "" },
  });

  const markup = renderSettingsCounterServiceSection();
  assert.match(markup, /oq-settings-runtime-balance is-single/);
  assert.match(markup, /<span>HP1<\/span>/);
  assert.doesNotMatch(markup, /<span>HP2<\/span>/);
  assert.doesNotMatch(markup, /h verschil/);
  assert.match(markup, /data-oq-action="open-runtime-reset-confirm"/);
});

for (const topology of ["single", "duo"]) test(`runtime-reset volgt ${topology} bij achtergebleven knoppen van de andere topologie`, async () => {
  resetSettingsState({
    installationTopology: { value: topology, state: topology },
    hp1RuntimeHours: numberEntity(2854, "h"),
    hp2RuntimeHours: numberEntity(2761, "h"),
    resetRuntimeCountersHp1: { value: "", state: "" },
    resetRuntimeCountersHp1Hp2: { value: "", state: "" },
  });
  state.systemModal = "runtime-reset-confirm";
  const requests = [];
  const originalFetch = globalThis.fetch;
  const originalLocation = globalThis.window.location;
  globalThis.window.location = { pathname: "/" };
  let finishRequest;
  globalThis.fetch = async (url) => {
    requests.push(String(url));
    return new Promise((resolve) => { finishRequest = resolve; });
  };

  try {
    for (const locale of ["nl", "en"]) {
      setLocale(locale);
      const markup = renderSystemModal();
      assert.ok(markup.includes(t(topology === "duo" ? "system.runtimeTitleBoth" : "system.runtimeTitleSingle")));
      assert.equal(markup.includes(t("system.runtimeDuoSuffix")), topology === "duo");
    }
    assert.equal(handleSystemAction("confirm-runtime-reset", {}), true);
    assert.equal(state.busyAction, topology === "duo" ? "resetRuntimeCountersHp1Hp2" : "resetRuntimeCountersHp1");
    assert.match(renderSystemModal(), /data-oq-action="confirm-runtime-reset" disabled/);
    assert.match(renderSettingsCounterServiceSection(), /data-oq-action="open-runtime-reset-confirm"[^>]* disabled/);
    assert.equal(handleSystemAction("confirm-runtime-reset", {}), true);
    assert.equal(requests.length, 1);
    assert.match(requests[0], topology === "duo"
      ? /Reset%20Runtime%20Counters%20\(HP1%2BHP2\)\/press$/
      : /Reset%20Runtime%20Counters%20\(HP1\)\/press$/);
    finishRequest({ ok: true });
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.equal(state.controlError, "");
    assert.equal(state.busyAction, "");
    assert.equal(state.systemModal, "");
  } finally {
    finishRequest?.({ ok: true });
    globalThis.fetch = originalFetch;
    globalThis.window.location = originalLocation;
    setLocale("nl");
  }
});

test("runtime-reset handles missing Single controls and an HP1-only Duo fallback consistently", () => {
  resetSettingsState({
    installationTopology: { value: "single", state: "single" },
    resetRuntimeCountersHp1Hp2: { value: "", state: "" },
  });
  state.systemModal = "runtime-reset-confirm";
  assert.doesNotMatch(renderSettingsCounterServiceSection(), /data-oq-action="open-runtime-reset-confirm"/);
  assert.match(renderSystemModal(), /data-oq-action="confirm-runtime-reset" disabled/);
  assert.ok(!renderSystemModal().includes(t("system.runtimeBusy")));

  resetSettingsState({
    installationTopology: { value: "duo", state: "duo" },
    resetRuntimeCountersHp1: { value: "", state: "" },
  });
  state.systemModal = "runtime-reset-confirm";
  assert.ok(renderSystemModal().includes(t("system.runtimeTitleSingle")));
  assert.ok(!renderSystemModal().includes(t("system.runtimeDuoSuffix")));
  state.busyAction = "resetRuntimeCountersHp1";
  assert.match(renderSystemModal(), /data-oq-action="confirm-runtime-reset" disabled/);
});

test("failed Single runtime-reset keeps the modal open and re-enables confirmation", async () => {
  resetSettingsState({
    installationTopology: { value: "single", state: "single" },
    resetRuntimeCountersHp1: { value: "", state: "" },
    resetRuntimeCountersHp1Hp2: { value: "", state: "" },
  });
  state.systemModal = "runtime-reset-confirm";
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async () => ({ ok: false, status: 500 });
  try {
    handleSystemAction("confirm-runtime-reset", {});
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.equal(state.busyAction, "");
    assert.equal(state.systemModal, "runtime-reset-confirm");
    assert.match(renderSystemModal(), /role="alert"[^>]*>[^<]*HTTP 500/);
    assert.doesNotMatch(renderSystemModal(), /data-oq-action="confirm-runtime-reset" disabled/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("Force CM firmware, web UI and mock agree on the option values and firmware order", async () => {
  const yaml = await readFile(new URL("../../oq_supervisory_controlmode.yaml", import.meta.url), "utf8");
  const optionBlock = yaml.split('name: "CM Override"')[1].split("initial_option: Auto")[0];
  const options = [...optionBlock.matchAll(/^      - (.+)$/gm)].map(([, value]) => value);
  const modes = ["Force CM0", "Force CM1", "Force CM98"];
  const expected = ["Auto", ...["", " (10 min)", " (2 h)", " (until Auto)"].flatMap(suffix => modes.map(mode => mode + suffix))];
  assert.deepEqual(options, expected);
  const mockOptionBlock = mockDeviceSource.split('setEntity("select", "CM Override", {')[1].split("});")[0];
  const mockOptions = [...mockOptionBlock.split("option: [")[1].matchAll(/"([^"]+)"/g)].map(([, value]) => value);
  assert.deepEqual(mockOptions, expected);
  assert.deepEqual(
    modes.flatMap(mode => getControlModeOverrideChoices(mode, { option: options }).map(({ value }) => value)).sort(),
    expected.slice(1).sort(),
  );
});

test("Force CM shows the advertised durations and updates the active choice with one write", async () => {
  const entity = {
    value: "Auto",
    option: ["Auto", "Force CM0", "Force CM0 (10 min)", "Force CM0 (2 h)", "Force CM0 (until Auto)"],
  };
  resetSettingsState({ controlModeOverride: entity });
  const requests = [];
  const originalFetch = globalThis.fetch;
  const button = { dataset: { controlModeOption: "Force CM0" } };
  const manual = "Force CM0 (until Auto)";
  let readCount = 0;
  globalThis.fetch = async (url, options = {}) => {
    if (String(url).includes("CM%20Override")) requests.push([String(url), options.method || "GET"]);
    if (options.method === "POST") return { ok: true };
    const value = readCount++ === 0 ? "Auto" : manual;
    return { ok: true, json: async () => ({ value, state: value }) };
  };
  try {
    handleSystemAction("open-control-mode-override-confirm", button);
    for (const locale of ["nl", "en"]) {
      setLocale(locale);
      const markup = renderSystemModal();
      assert.match(markup, /value="Force CM0" selected/);
      assert.ok(markup.includes(t("header.backToAuto")));
      for (const duration of [10, 30, 120, "Manual"]) {
        assert.ok(markup.includes(t(`settingsService.overrideDuration${duration}`)));
      }
    }

    state.pendingControlModeOverrideChoice = manual;
    assert.match(renderSystemModal(), /value="Force CM0 \(until Auto\)" selected/);
    handleSystemAction("confirm-control-mode-override", {});
    handleSystemAction("confirm-control-mode-override", {});
    assert.equal(state.entities.controlModeOverride.value, "Auto");
    assert.equal(requests.filter(([, method]) => method === "POST").length, 1);
    assert.equal(new URL(requests[0][0], "http://localhost").searchParams.get("option"), manual);
    for (let attempt = 0; state.controlModeOverrideBusy && attempt < 100; attempt++) {
      await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(state.entities.controlModeOverride.value, manual);
    assert.match(renderControlModeOverrideBanner(), /No time limit/);
    assert.match(renderSettingsControlModeOverridePanel(), /Change duration/);
    handleSystemAction("open-control-mode-override-confirm", button);
    assert.match(renderSystemModal(), /value="Force CM0 \(until Auto\)" selected/);
    assert.match(renderSystemModal(), /data-oq-action="confirm-control-mode-override" disabled/);
    setLocale("nl");
    assert.match(renderControlModeOverrideBanner(), /Zonder eindtijd/);
  } finally {
    handleSystemAction("close-system-modal", {});
    globalThis.fetch = originalFetch;
    setLocale("nl");
  }
});

test("Force CM keeps the fixed timer on old firmware and rejects unavailable durations", () => {
  resetSettingsState({ controlModeOverride: { value: "Auto", option: ["Auto", "Force CM0"] } });
  handleSystemAction("open-control-mode-override-confirm", { dataset: { controlModeOption: "Force CM0" } });
  assert.doesNotMatch(renderSystemModal(), /data-oq-control-mode-duration/);
  assert.match(renderSystemModal(), /30 minuten/);
  state.pendingControlModeOverrideChoice = "Force CM0 (until Auto)";
  handleSystemAction("confirm-control-mode-override", {});
  assert.equal(state.systemModal, "control-mode-override-confirm");
  assert.equal(state.busyAction, "");
  assert.match(renderSystemModal(), /data-oq-action="confirm-control-mode-override" disabled/);
  handleSystemAction("close-system-modal", {});
});

test("CM-override wordt pas actief na bevestiging door de controller", async () => {
  resetSettingsState({
    controlModeOverride: {
      value: "Auto",
      state: "Auto",
      option: ["Auto", "Force CM0", "Force CM1", "Force CM98"],
    },
  });
  const requests = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    requests.push({ url: String(url), method: options.method || "GET" });
    if (options.method === "POST") {
      return {
        ok: true,
        json: async () => ({ value: "Force CM1", state: "Force CM1" }),
      };
    }
    return {
      ok: true,
      json: async () => ({ value: "Force CM1", state: "Force CM1" }),
    };
  };

  try {
    await commitSelect("controlModeOverride", "Force CM1");
    assert.equal(state.entities.controlModeOverride.value, "Force CM1");
    assert.doesNotMatch(state.controlError, /CM Override kon niet worden bijgewerkt/);
    assert.ok(requests.length >= 2);
    assert.equal(requests[0].method, "POST");
    assert.equal(requests[1].method, "GET");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

for (const postAcknowledged of [true, false]) {
  test(`CM-override houdt Auto bereikbaar na verloren readback (${postAcknowledged ? "met" : "zonder"} POST-antwoord)`, async () => {
    const option = "Force CM0 (until Auto)";
    resetSettingsState({ controlModeOverride: { value: "Auto", option: ["Auto", "Force CM0", option] } });
    const originalFetch = globalThis.fetch;
    const writes = [];
    let controller = "Auto";
    let readsAvailable = false;
    globalThis.fetch = async (url, options = {}) => {
      if (options.method === "POST") {
        controller = new URL(url, "http://localhost").searchParams.get("option");
        writes.push(controller);
        if (!postAcknowledged && writes.length === 1) throw new TypeError("response lost");
        return { ok: true };
      }
      return readsAvailable ? { ok: true, json: async () => ({ value: controller }) } : { ok: false, status: 503 };
    };
    try {
      assert.equal(await commitSelect("controlModeOverride", option), false);
      assert.equal(state.entities.controlModeOverride.value, "Auto");
      assert.equal(state.unconfirmedControlModeOverride, option);
      assert.deepEqual(writes, [option]);
      assert.match(renderControlModeOverrideBanner(), /Testmodus nog niet bevestigd/);
      assert.doesNotMatch(renderControlModeOverrideBanner(), /Testmodus actief/);
      assert.match(renderSettingsControlModeOverridePanel(), /data-oq-action="clear-control-mode-override"/);

      readsAvailable = true;
      assert.equal(await commitSelect("controlModeOverride", "Auto"), true);
      assert.deepEqual(writes, [option, "Auto"]);
      assert.equal(renderControlModeOverrideBanner(), "");
    } finally {
      globalThis.fetch = originalFetch;
    }
  });
}

test("Terug naar Auto blijft beschikbaar tijdens een andere schrijfactie", async () => {
  const option = "Force CM0 (until Auto)";
  resetSettingsState({ controlModeOverride: { value: option, option: ["Auto", "Force CM0", option] } });
  state.busyAction = "save-anotherSetting";
  const originalFetch = globalThis.fetch;
  const writes = [];
  globalThis.fetch = async (url, options = {}) => {
    if (options.method === "POST") {
      writes.push(new URL(url, "http://localhost").searchParams.get("option"));
      return { ok: true };
    }
    return { ok: true, json: async () => ({ value: "Auto" }) };
  };
  try {
    assert.doesNotMatch(renderControlModeOverrideBanner(), /<button[^>]+disabled/);
    assert.doesNotMatch(renderSettingsControlModeOverridePanel(), /data-oq-action="clear-control-mode-override"[^>]+disabled/);
    assert.equal(handleSystemAction("clear-control-mode-override", {}), true);
    assert.equal(state.controlModeOverrideBusy, true);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(writes, ["Auto"]);
    assert.equal(state.entities.controlModeOverride.value, "Auto");
    assert.equal(state.controlModeOverrideBusy, false);
    assert.equal(state.busyAction, "save-anotherSetting");
  } finally {
    state.busyAction = "";
    globalThis.fetch = originalFetch;
  }
});

test("CM-override herleest na antwoordverlies en negeert de oude achtergrondrespons", async () => {
  const option = "Force CM0 (until Auto)";
  resetSettingsState({ controlModeOverride: { value: "Auto", option: ["Auto", "Force CM0", option] } });
  const originalFetch = globalThis.fetch;
  let releaseBulk;
  let bulkStarted;
  const requested = new Promise(resolve => { bulkStarted = resolve; });
  const olderBulk = new Promise(resolve => { releaseBulk = resolve; });
  let posts = 0;
  globalThis.fetch = async (url, options = {}) => {
    if (String(url).includes("/select/CM%20Override")) {
      if (options.method === "POST") {
        posts += 1;
        throw new TypeError("response lost");
      }
      return { ok: true, json: async () => ({ value: option }) };
    }
    bulkStarted();
    return olderBulk;
  };
  const poll = refreshEntities(["controlModeOverride"]);
  const respond = value => ({ ok: true, json: async () => ({ entities: { controlModeOverride: { value, state: value } }, missing: [] }) });
  try {
    await requested;
    assert.equal(await commitSelect("controlModeOverride", option), true);
    releaseBulk(respond("Auto"));
    await poll;
    assert.equal(state.entities.controlModeOverride.value, option);
    assert.equal(state.unconfirmedControlModeOverride, "");
    assert.match(renderControlModeOverrideBanner(), /Testmodus actief/);
    assert.equal(posts, 1);
    state.unconfirmedControlModeOverride = "Auto";
    globalThis.fetch = async () => respond("Auto");
    await refreshEntities(["controlModeOverride"]);
    assert.equal(state.unconfirmedControlModeOverride, "");
    assert.equal(renderControlModeOverrideBanner(), "");
  } finally {
    releaseBulk(respond("Auto"));
    await poll;
    globalThis.fetch = originalFetch;
  }
});

test("Een oudere CM-poll kan een latere bevestiging na antwoordverlies niet overschrijven", async () => {
  const option = "Force CM0 (until Auto)";
  resetSettingsState({ controlModeOverride: { value: "Auto", option: ["Auto", "Force CM0", option] } });
  state.unconfirmedControlModeOverride = option;
  const originalFetch = globalThis.fetch;
  const pending = [];
  globalThis.fetch = () => new Promise(resolve => pending.push(resolve));
  const resolveValue = (index, value) => pending[index]({
    ok: true, json: async () => ({ entities: { controlModeOverride: { state: value } }, missing: [] }),
  });
  const older = refreshEntities(["controlModeOverride"]);
  const newer = refreshEntities(["controlModeOverride"]);
  try {
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(pending.length, 2);
    resolveValue(1, option);
    await newer;
    resolveValue(0, "Auto");
    await older;
    assert.equal(state.entities.controlModeOverride.value, option);
    assert.equal(state.unconfirmedControlModeOverride, "");
    assert.match(renderControlModeOverrideBanner(), /data-oq-action="clear-control-mode-override"/);
  } finally {
    for (const resolve of pending) resolve({ ok: false, status: 503 });
    await Promise.all([older, newer]);
    globalThis.fetch = originalFetch;
  }
});

test("Een verse CM-status heft onzekerheid op, ook bij een andere stand", async () => {
  const requested = "Force CM1 (10 min)";
  const choices = ["Auto", "Force CM1", "Force CM98", requested];
  const originalFetch = globalThis.fetch;
  try {
    for (const [previous, actual] of [["Auto", "Auto"], [requested, "Auto"], ["Auto", "Force CM98"]]) {
      resetSettingsState({ controlModeOverride: { value: previous, option: choices } });
      state.unconfirmedControlModeOverride = requested;
      let received = "";
      globalThis.fetch = async () => ({
        ok: true, json: async () => ({ entities: { controlModeOverride: { state: received } }, missing: [] }),
      });

      await refreshEntities(["controlModeOverride"]);
      assert.equal(state.unconfirmedControlModeOverride, requested);

      received = actual;
      await refreshEntities(["controlModeOverride"]);
      assert.equal(state.entities.controlModeOverride.value, actual);
      assert.equal(state.unconfirmedControlModeOverride, "");
      if (actual === "Auto") assert.equal(renderControlModeOverrideBanner(), "");
      else assert.match(renderControlModeOverrideBanner(), /Testmodus actief/);

      handleSystemAction("open-control-mode-override-confirm", { dataset: { controlModeOption: "Force CM1" } });
      assert.equal(state.systemModal, "control-mode-override-confirm");
      handleSystemAction("close-system-modal", {});
    }
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("Een expliciet geweigerde CM-override laat de bevestigde toestand staan", async () => {
  const option = "Force CM0 (until Auto)";
  resetSettingsState({ controlModeOverride: { value: "Auto", option: ["Auto", "Force CM0", option] } });
  const originalFetch = globalThis.fetch;
  const requests = [];
  globalThis.fetch = async (_url, { method = "GET" } = {}) => {
    requests.push(method);
    return { ok: false, status: 403 };
  };
  try {
    assert.equal(await commitSelect("controlModeOverride", option), false);
    assert.deepEqual(requests, ["POST"]);
    assert.equal(state.entities.controlModeOverride.value, "Auto");
    assert.equal(state.unconfirmedControlModeOverride, "");
    assert.equal(renderControlModeOverrideBanner(), "");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("onbevestigde terugkeer naar Auto houdt de vorige override zichtbaar", async () => {
  resetSettingsState({
    controlModeOverride: {
      value: "Force CM1",
      state: "Force CM1",
      option: ["Auto", "Force CM0", "Force CM1", "Force CM98"],
    },
  });
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (_url, options = {}) => options.method === "POST"
    ? { ok: true }
    : { ok: false, status: 503 };

  try {
    await commitSelect("controlModeOverride", "Auto");
    assert.equal(state.entities.controlModeOverride.value, "Force CM1");
    assert.match(state.controlError, /controllerstatus kon niet worden bevestigd/);
    assert.equal(state.controlNotice, "");
    assert.match(renderControlModeOverrideBanner(), /role="alert"/);
    assert.match(renderControlModeOverrideBanner(), /controllerstatus kon niet worden bevestigd/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("resetfout blijft zichtbaar in de energieteller-popup", () => {
  resetSettingsState({
    resetCumulativeEnergyCounters: { value: "", state: "" },
  });
  state.systemModal = "energy-counter-reset-confirm";
  state.controlError = "Energietellers resetten mislukt. HTTP 500";

  const markup = renderSystemModal();
  assert.match(markup, /role="alert"/);
  assert.match(markup, /Energietellers resetten mislukt\. HTTP 500/);
});

test("factory-reset vraagt destructieve bevestiging en drukt op de juiste knop", async () => {
  resetSettingsState({
    factoryResetButton: { value: "", state: "" },
  });
  state.systemModal = "factory-reset-confirm";

  const markup = renderSystemModal();
  assert.match(markup, /fabrieksinstellingen/);
  assert.match(markup, /data-oq-action="confirm-factory-reset"/);
  assert.match(markup, /Annuleren/);

  const requests = [];
  const originalFetch = globalThis.fetch;
  const originalLocation = globalThis.window.location;
  globalThis.window.location = { pathname: "/" };
  globalThis.fetch = async (url) => {
    requests.push(String(url));
    return { ok: true };
  };

  try {
    assert.equal(handleSystemAction("open-factory-reset-confirm", {}), true);
    assert.equal(state.systemModal, "factory-reset-confirm");
    assert.equal(handleSystemAction("confirm-factory-reset", {}), true);
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.equal(state.controlError, "");
    assert.equal(state.systemModal, "");
    assert.equal(requests.length, 1);
    assert.match(requests[0], /Factory%20reset\/press$/);
  } finally {
    globalThis.fetch = originalFetch;
    globalThis.window.location = originalLocation;
  }
});
