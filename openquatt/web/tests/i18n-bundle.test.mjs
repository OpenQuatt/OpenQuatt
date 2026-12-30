import assert from "node:assert/strict";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";
import en from "../js/src/i18n/en.js";
import nl from "../js/src/i18n/nl.js";
import {
  COMPACT_I18N_STATS,
  compactI18nBundleSource,
  compactI18nSourcePlugin,
} from "../i18n-bundle.mjs";

const testsDir = path.dirname(fileURLToPath(import.meta.url));
const sourceRoot = path.join(testsDir, "..", "js", "src");

function flattenCatalogue(value, prefix = "", result = new Map()) {
  Object.entries(value).forEach(([key, entry]) => {
    const fullKey = prefix ? `${prefix}.${key}` : key;
    if (typeof entry === "string") result.set(fullKey, entry);
    else flattenCatalogue(entry, fullKey, result);
  });
  return result;
}

async function buildCompactFixture() {
  const source = compactI18nBundleSource(`
    import { optionLabel, setLocale, t } from "./i18n/index.js";
    import { renderOduDefrostModal } from "./features/odu-defrost.js";
    import { state } from "./core/state.js";
    import { renderMeasurementArchive } from "./settings/measurement-archive.js";
    import { getSettingsServiceModel } from "./settings/service.js";
    export function readFlowFailure(locale, cause) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = {
        flowCalibrationStart: { value: false }, flowCalibrationAbort: { value: false },
        flowCalibrationStatus: { state: "FAILED: " + cause + " (iPWM 650)" },
      };
      return getSettingsServiceModel().tasks.find(task => task.key === "flow-calibration").renderCard();
    }
    import { renderSettingsPrivacySection } from "./settings/privacy.js";
    import { handleContractPlannerAction, renderContractPlanner, renderTariffWorkspace } from "./settings/tariff-contract-planner.js";
    import { updateTariffWorkspace } from "./core/tariff-contracts.js";
    export function readRateNotice(locale, notice) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      const plan = { timelines: { electricity: [], gas: [] }, using: {}, live: { electricity: {}, gas: {} } };
      updateTariffWorkspace(plan, notice);
      return renderTariffWorkspace(plan, { electricity: "", gas: "" }, "");
    }
    export function readPlanner(locale) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      updateTariffWorkspace({ available: true, today: 20261214, timelines: { electricity: [], gas: [] }, using: {} });
      handleContractPlannerAction("open-tariff-contracts");
      return renderContractPlanner();
    }
    import { renderBleSettings, renderBleModal, renderBleReadings } from "./settings/ble.js";
    export function readBle(locale, withSensors = false, storage_unknown = false) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = { roomTempSource: { option: ["BLE", "MQTT"], value: "MQTT" } };
      const sensors = withSensors ? [{ mac: "DA:11:22:33:44:01", name: "Test", temperature_c: 18 }] : [];
      const room_mac = sensors[0]?.mac || "";
      const discovered = withSensors ? [{ mac: "DA:11:22:33:44:02", name: "Found" }] : [];
      const status = { sensors, room_mac, discovered, enabled: withSensors, ready: withSensors, storage_unknown };
      const assigned = { ...status, sensors: sensors.map(sensor => ({ ...sensor, use_dew_point: true })),
        dew_required: true, required_count: 1, valid_count: 0 };
      return renderBleSettings() + renderBleModal() + renderBleReadings(status, false, false)
        + (withSensors ? renderBleReadings(assigned, false, false, true, false, true) : "");
    }
    import { renderLearningExplanation } from "./views/learning-explanation.js";
    export function readMeasurementArchive(locale, code) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = {
        measurementArchiveEnabled: { value: code === "recording" },
        measurementArchiveStatus: { value: code + "|1794873600|1794960000|42" },
      };
      return renderMeasurementArchive();
    }
    export function readChillPrivacy(locale, confirmed, value, connected, synchronized = null) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = {
        chillPeerId1: { value: "a0b1c2d3e441" }, chillLabel1: { value: "Bedroom" },
        chillLinkState1: { value: connected ? "connected" : "waiting" },
        chillUsageStatistics1: { value }, chillUsageConfirmed1: { value: confirmed },
        usageTelemetryEnabled: { value: false },
      };
      if (synchronized !== null) state.entities.chillInstallationIdSynchronized1 = { value: synchronized };
      state.loadingEntities = false;
      state.busyAction = "";
      return renderSettingsPrivacySection();
    }
    export function readLearningExplanation(locale) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      return renderLearningExplanation();
    }
    export function readDefrostInfo(locale, variant) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.systemModal = "odu-defrost-info-1";
      state.oduDefrostStatuses = { 1: { variant } };
      return renderOduDefrostModal();
    }
    export function readTranslations(locale, category) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      return {
        on: t("common.on"),
        automatic: optionLabel("Auto"),
        category: t(\`incidents.category.\${category}\`),
      };
    }
    export function readEveryTranslation(locale) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      return ${JSON.stringify([...flattenCatalogue(nl).keys()].sort())}.map(key => t(key));
    }
    export function readDynamicTranslations(locale, keys) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      return keys.map((key) => t(key));
    }
  `, path.join(sourceRoot, "compact-i18n-fixture.js"));
  const result = await build({
    stdin: { contents: source, resolveDir: sourceRoot, sourcefile: "compact-i18n-fixture.js" },
    bundle: true,
    format: "esm",
    platform: "node",
    target: "es2020",
    define: { __OQ_PREVIEW__: "false" },
    write: false,
    plugins: [compactI18nSourcePlugin()],
  });
  const output = result.outputFiles[0].text;
  const module = await import(`data:text/javascript;base64,${Buffer.from(output).toString("base64")}`);
  return { module, output };
}

test("compact i18n build keeps both locales and dynamic incident keys", async () => {
  const { module, output } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    for (const [cause, key] of [["missing flow", "flowMissing"], ["pump unconfirmed", "flowPumpUnconfirmed"], ["unstable flow", "flowUnstable"]]) {
      const expected = catalogue.settingsService[key].replace("{ipwm}", "650");
      assert.ok(module.readFlowFailure(locale, cause).includes(expected), expected);
    }
  }
  assert.deepEqual(module.readTranslations("nl", "fault"), {
    on: nl.common.on,
    automatic: nl.options.Auto,
    category: nl.incidents.category.fault,
  });
  assert.deepEqual(module.readTranslations("en", "fault"), {
    on: en.common.on,
    automatic: en.options.Auto,
    category: en.incidents.category.fault,
  });
  assert.doesNotMatch(output, /common\.on/);
  assert.doesNotMatch(output, /options\.Auto/);

  const nlEntries = flattenCatalogue(nl);
  const enEntries = flattenCatalogue(en);
  const dynamicKeys = [...nlEntries.keys()].filter((key) => key.startsWith("incidents."));
  assert.deepEqual(
    module.readDynamicTranslations("nl", dynamicKeys),
    dynamicKeys.map((key) => nlEntries.get(key)),
  );
  assert.deepEqual(
    module.readDynamicTranslations("en", dynamicKeys),
    dynamicKeys.map((key) => enEntries.get(key)),
  );
});

test("compact production translations cover Chill sharing choices", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    for (const value of [true, false]) {
      const html = module.readChillPrivacy(locale, true, value, true);
      assert.ok(html.includes(value ? catalogue.settingsPrivacy.chillOn : catalogue.settingsPrivacy.chillOff));
      assert.match(html, /oq-usage-consent-icon/);
      assert.match(html, /role="switch"/);
      assert.match(html, new RegExp(`data-control-state="${value ? "off" : "on"}" aria-checked="${value}"`));
      assert.equal(html.includes("oq-usage-consent is-enabled"), value);
      assert.doesNotMatch(html.slice(html.indexOf('data-oq-chill-usage="1"')), /oq-usage-consent-details/);
      assert.doesNotMatch(html, /settingsPrivacy\.chill|common\.on|common\.off/);
      const unconfirmed = module.readChillPrivacy(locale, false, value, true);
      assert.ok(unconfirmed.includes(value ? catalogue.settingsPrivacy.chillConfirmOn : catalogue.settingsPrivacy.chillConfirmOff));
      assert.match(unconfirmed, new RegExp(`data-control-state="${value ? "on" : "off"}"`));
      assert.match(unconfirmed, new RegExp(`data-control-state="${value ? "off" : "on"}"`));
      assert.doesNotMatch(unconfirmed, /oq-usage-consent is-enabled/);
    }
    const pending = module.readChillPrivacy(locale, false, false, false);
    assert.ok(pending.includes(catalogue.settingsPrivacy.chillUnconfirmed));
    assert.ok(pending.includes(catalogue.settingsPrivacy.chillDisconnected));
    assert.ok(pending.includes(catalogue.settingsPrivacy.chillIdUnavailable));
    assert.match(pending, /role="switch"[^>]*disabled/);
    assert.ok(module.readChillPrivacy(locale, true, false, true, false).includes(catalogue.settingsPrivacy.chillIdClearPending));
    assert.ok(module.readChillPrivacy(locale, true, false, true, true).includes(catalogue.settingsPrivacy.chillIdSynchronized));
  }
});

test("compact catalogue preserves every localized string", async () => {
  const { module } = await buildCompactFixture();
  const keys = [...flattenCatalogue(nl).keys()].sort();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const expected = flattenCatalogue(catalogue);
    const compiled = module.readEveryTranslation(locale);
    assert.equal(compiled.length, keys.length);
    for (const [i, key] of keys.entries()) assert.equal(compiled[i], expected.get(key), `${locale}: ${key}`);
  }
});

test("the compact production bundle translates the tariff contract planner in both locales", async () => {
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const { module } = await buildCompactFixture();
    const html = module.readPlanner(locale);
    assert.doesNotMatch(html, /contractPlan\./);
    assert.ok(html.includes(catalogue.contractPlan.rates));
    assert.ok(html.includes(catalogue.contractPlan.add));
    for (const notice of ["activated", "removed", "saved", "stopped", "unchanged"]) {
      const workspace = module.readRateNotice(locale, notice);
      assert.doesNotMatch(workspace, /contractPlan\./);
      assert.ok(workspace.includes(catalogue.contractPlan[notice]));
    }
  }
});

test("the compact production bundle localizes Bluetooth settings and scan controls", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const html = module.readBle(locale);
    for (const key of ["title", "integrationCopy", "scanHint", "supported", "enable", "sensors", "scan"]) assert.ok(html.includes(catalogue.ble[key]));
    assert.doesNotMatch(html, /Xiaomi|LYWSD03MMC|ATC1441|BTHome|PVVX/);
    assert.ok(!html.includes(catalogue.ble.sourceHint));
    const reset = module.readBle(locale, false, true);
    for (const key of ["unreadable", "reset", "resetWarning"]) assert.ok(reset.includes(catalogue.ble[key]));
    assert.ok(reset.includes(catalogue.common.confirm));
    assert.ok(html.includes(catalogue.settingsIntegrations.integrationAdjust));
    assert.ok(html.includes(catalogue.settingsIntegrations.integrationCurrentStatus));
    assert.doesNotMatch(html, /ble\.[a-z]/);
    const modal = module.readBle(locale, true);
    for (const key of ["sourceHint", "dewHint", "clearRoom", "currentRoom", "temperatureShort", "humidityShort", "dewPoint", "lastMeasurement", "dewAssigned"]) {
      assert.ok(modal.includes(catalogue.ble[key]), `${locale}: ${key}`);
    }
    assert.ok(modal.includes(catalogue.ble.changeRoomLabel.replace("{name}", "Test")));
    assert.ok(modal.includes(catalogue.ble.foundCount.replace("{count}", "1")));
    assert.ok(modal.includes(catalogue.ble.savedCount.replace("{count}", "1")));
    assert.doesNotMatch(modal, /ble\.[a-z]/);
  }
});

test("the compact production bundle resolves both learning guide translations", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const { intro, flowLabel, scenarioLabel, pauseCopy } = catalogue.learningExplanation;
    const html = module.readLearningExplanation(locale);
    assert.doesNotMatch(html, /learningExplanation\./);
    for (const label of [intro, flowLabel, scenarioLabel, pauseCopy]) assert.ok(html.includes(label));
  }
});

test("the compact production bundle localizes the measurement archive", async () => {
  const { module } = await buildCompactFixture();
  globalThis.window = { location: { pathname: "/" } };
  try {
    for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
      const { title, periodLabel, recording, off, downloadAll, fields, fieldsTemperature, fieldsHeat, fieldsOperation, fieldsWeather } = catalogue.measurementArchive;
      const activeHtml = module.readMeasurementArchive(locale, "recording");
      assert.doesNotMatch(activeHtml, /measurementArchive\.|name="date"/);
      for (const label of [title, periodLabel, recording, downloadAll, fields, fieldsTemperature, fieldsHeat, fieldsOperation, fieldsWeather]) assert.ok(activeHtml.includes(label));
      assert.ok(module.readMeasurementArchive(locale, "off").includes(off));
    }
  } finally {
    delete globalThis.window;
  }
});

test("compact i18n build uses a bounded runtime key index", () => {
  assert.equal(COMPACT_I18N_STATS.keys, flattenCatalogue(nl).size);
  assert.equal(COMPACT_I18N_STATS.dynamicKeys, 195);
  assert.ok(COMPACT_I18N_STATS.optionKeys > 50);
});

test("compiled defrost method help resolves NL/EN keys for supported variants", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    for (const variant of [1, 2, 3, 4]) {
      const html = module.readDefrostInfo(locale, variant);
      assert.doesNotMatch(html, /oduDefrost\.mode\dInfo/);
      for (const mode of [0, 1, 3, 4]) {
        const copy = catalogue.oduDefrost[`mode${mode}Info`];
        assert.equal(html.includes(copy), mode !== 4 || variant !== 1);
      }
    }
  }
});
