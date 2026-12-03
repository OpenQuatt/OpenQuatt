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
    import { patchHeatSourceAdvice, renderSettingsTariffSection } from "./settings/tariffs.js";
    import { patchTariffChart, renderTariffChartContainer } from "./settings/electricity-tariff-chart.js";
    import { invalidateTariffChart, refreshTariffChart } from "./core/electricity-tariff-forecast.js";
    export function readTariffSection(locale) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = { heatSourceAdviceEnabled: { value: true } };
      return renderSettingsTariffSection();
    }
    export async function readTariffChart(locale, enabled, extras, httpStatus) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.appView = "settings";
      state.settingsGroup = "tariffs";
      state.entities = {
        heatSourceAdviceEnabled: { value: enabled },
        heatSourceElectricitySource: { value: "Dynamic NL" },
        heatSourceElectricityExtras: { value: extras },
      };
      const target = { innerHTML: "", querySelector: () => null };
      state.root = { querySelector: () => target };
      const initial = renderTariffChartContainer();
      const originalFetch = globalThis.fetch;
      globalThis.fetch = () => Promise.resolve(new Response(null, { status: httpStatus }));
      try {
        if (httpStatus) await refreshTariffChart();
        patchTariffChart();
        return { initial, updated: target.innerHTML };
      } finally {
        invalidateTariffChart();
        globalThis.fetch = originalFetch;
      }
    }

    import { renderMeasurementArchive } from "./settings/measurement-archive.js";
    import { renderLearningExplanation } from "./views/learning-explanation.js";
    export function readHeatSourceAdvice(locale, code) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = { heatSourceAdvice: { value: code } };
      const status = { textContent: "" };
      patchHeatSourceAdvice({ querySelector: (selector) => selector === "[data-oq-heat-source-advice]" ? status : null });
      return status.textContent;
    }
    export function readMeasurementArchive(locale, code) {
      setLocale(locale, { persist: false, applyDocument: false, notify: false });
      state.entities = {
        measurementArchiveEnabled: { value: code === "recording" },
        measurementArchiveStatus: { value: code + "|1794873600|1794960000|42" },
      };
      return renderMeasurementArchive();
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

test("the compact production bundle resolves both learning guide translations", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const { intro, flowLabel, scenarioLabel, pauseCopy } = catalogue.learningExplanation;
    const html = module.readLearningExplanation(locale);
    assert.doesNotMatch(html, /learningExplanation\./);
    for (const label of [intro, flowLabel, scenarioLabel, pauseCopy]) assert.ok(html.includes(label));
  }
});

test("the compact production bundle localizes each heating cost advice status", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    for (const [code, label] of Object.entries(catalogue.heatSourceAdvice.states)) {
      assert.equal(module.readHeatSourceAdvice(locale, code), label);
    }
    assert.equal(module.readHeatSourceAdvice(locale, "toString"), catalogue.common.unknown);
  }
});

test("the compact production bundle localizes every empty quarter-price state", async () => {
  const { module } = await buildCompactFixture();
  globalThis.window = { location: { pathname: "/" }, setTimeout, clearTimeout };
  try {
    for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
      const waiting = locale === "nl" ? "Nog geen kwartierprijzen beschikbaar." : "No quarter-hour prices yet.";
      const needsExtras = locale === "nl"
        ? "Vul Extra stroomkosten in om de kwartierprijzen te zien."
        : "Enter Extra electricity costs to see quarter-hour prices.";
      const cases = [
        [true, 0.15, undefined, waiting],
        [true, "0.000", undefined, needsExtras],
        [true, undefined, undefined, needsExtras],
        [false, 0.15, undefined, catalogue.heatSourceAdvice.chartDisabled],
        [true, 0.15, 404, catalogue.heatSourceAdvice.chartUnsupported],
        [true, 0.15, 503, catalogue.heatSourceAdvice.chartFailed],
      ];
      for (const [enabled, extras, status, expected] of cases) {
        const { initial, updated } = await module.readTariffChart(locale, enabled, extras, status);
        assert.doesNotMatch(initial + updated, /heatSourceAdvice\.chart/);
        assert.ok(updated.includes(expected), `${locale}: ${expected}`);
        if (!status) assert.ok(initial.includes(expected), `${locale}: initial ${expected}`);
      }
    }
  } finally {
    delete globalThis.window;
  }
});

test("the compact production bundle localizes the separate tariffs section", async () => {
  const { module } = await buildCompactFixture();
  for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
    const markup = module.readTariffSection(locale);
    for (const label of [catalogue.settingsGroups.tariffs, catalogue.heatSourceAdvice.states.power_house_required,
      catalogue.heatSourceAdvice.enable]) assert.ok(markup.includes(label));
  }
});

test("the compact production bundle localizes the measurement archive", async () => {
  const { module } = await buildCompactFixture();
  globalThis.window = { location: { pathname: "/" } };
  try {
    for (const [locale, catalogue] of [["nl", nl], ["en", en]]) {
      const { title, periodLabel, recording, off, date, download, downloadAll, fields, fieldsTemperature, fieldsHeat, fieldsOperation, fieldsWeather } = catalogue.measurementArchive;
      const activeHtml = module.readMeasurementArchive(locale, "recording");
      assert.doesNotMatch(activeHtml, /measurementArchive\./);
      for (const label of [title, periodLabel, recording, date, download, downloadAll, fields, fieldsTemperature, fieldsHeat, fieldsOperation, fieldsWeather]) assert.ok(activeHtml.includes(label));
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
