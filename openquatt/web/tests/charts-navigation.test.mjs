import assert from "node:assert/strict";
import test, { beforeEach } from "node:test";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/", search: "", hash: "" },
  history: { replaceState() {}, pushState() {} },
  setTimeout, clearTimeout, localStorage: { getItem: () => null, setItem() {} },
};
globalThis.document = { activeElement: null };

const bundle = await build({
  bundle: true, write: false, format: "esm", platform: "node", define: { __OQ_PREVIEW__: "false" },
  stdin: {
    resolveDir: fileURLToPath(new URL(".", import.meta.url)),
    contents: `
      export { state } from "../js/src/core/state.js";
      export { getInitialPrimeKeys, getOverviewLikeHydrationKeys } from "../js/src/core/entity-sync.js";
      export { getEnergyHistoryTodayRecord } from "../js/src/views/energy.js";
      export { APP_NAV_ITEMS } from "../js/src/core/config.js";
      export { renderAppNav } from "../js/src/core/app-shared.js";
      export { setAppView } from "../js/src/core/navigation.js";
      export { renderChartsView } from "../js/src/views/shell.js";
      export { setLocale } from "../js/src/i18n/index.js";
    `,
  },
  plugins: [{ name: "test-assets", setup(plugin) {
    plugin.onResolve({ filter: /^virtual:embedded-assets$/ }, () => ({ path: "assets", namespace: "test-assets" }));
    plugin.onLoad({ filter: /.*/, namespace: "test-assets" }, () => ({
      contents: 'export const HP_GENERATION_IMAGE_V1 = "", HP_GENERATION_IMAGE_V2 = "", LOGO_MARKUP = "";',
    }));
  } }],
});
const { state, APP_NAV_ITEMS, getInitialPrimeKeys, getOverviewLikeHydrationKeys, getEnergyHistoryTodayRecord,
  renderAppNav, setAppView, renderChartsView, setLocale } =
  await import(`data:text/javascript;base64,${Buffer.from(bundle.outputFiles[0].text).toString("base64")}`);

const chartsTab = (markup) => markup.split("</button>").find((button) => button.includes("<span>Verbruik</span>"))
  ?.match(/data-view-id="([a-z]+)"/)?.[1];

beforeEach(() => {
  setLocale("nl");
  Object.assign(state, { appView: "overview", appViewGroupLast: {}, entities: {}, drafts: {} });
});

test("Results, Diagnose and Energy share one Verbruik tab in the top navigation", () => {
  assert.deepEqual(APP_NAV_ITEMS.map((item) => item.id), ["overview", "charts", "learning", "control", "chill", "settings"]);
  assert.deepEqual(APP_NAV_ITEMS.find((item) => item.id === "charts").views, ["results", "diagnosis", "energy"]);
  const markup = renderAppNav();
  assert.doesNotMatch(markup, /<span>Energie<\/span>|<span>Resultaten<\/span>|<span>Diagnose<\/span>/);
  assert.equal(chartsTab(markup), "results");
});

test("the Verbruik tab reopens the view used last", () => {
  setAppView("diagnosis");
  assert.equal(state.appViewGroupLast.charts, "diagnosis");
  assert.match(renderAppNav(), /class="oq-helper-app-tab is-active"[^>]*data-view-id="diagnosis"/);
  setAppView("overview");
  assert.equal(chartsTab(renderAppNav()), "diagnosis");

  // Without trend history Diagnose disappears, so the tab falls back to Results.
  state.entities.trendHistoryEnabled = { value: false, state: false };
  assert.equal(chartsTab(renderAppNav()), "results");
});

test("the side navigation lists Diagnose only while it is available or open", () => {
  state.appView = "results";
  let markup = renderChartsView();
  assert.match(markup, /data-view-id="results" aria-pressed="true"[\s\S]*data-view-id="diagnosis" aria-pressed="false"[\s\S]*data-view-id="energy" aria-pressed="false"/);

  state.entities.trendHistoryEnabled = { value: false, state: false };
  markup = renderChartsView();
  assert.doesNotMatch(markup, /data-view-id="diagnosis"/);

  state.appView = "diagnosis";
  assert.match(renderChartsView(), /data-view-id="diagnosis" aria-pressed="true"/);
});

test("Energy renders inside the Verbruik side navigation", () => {
  state.appView = "energy";
  const markup = renderChartsView();
  assert.match(markup, /aria-label="Onderdelen van Verbruik"/);
  assert.match(markup, /data-view-id="energy" aria-pressed="true"/);
  assert.match(markup, /class="oq-overview-energy/);
});

test("Results hydrates the daily fallback and navigation with a screen-specific read list", () => {
  const fallback = {
    electricalEnergyDaily: 11,
    heatingElectricalEnergyDaily: 8,
    coolingElectricalEnergyDaily: 3,
    heatpumpThermalEnergyDaily: 21,
    heatpumpCoolingEnergyDaily: 4,
    boilerThermalEnergyDaily: 6,
    systemThermalEnergyDaily: 27,
  };
  setAppView("results");
  const initialKeys = getInitialPrimeKeys();
  const liveKeys = getOverviewLikeHydrationKeys("results");
  assert.deepEqual(initialKeys, liveKeys);
  for (const key of [
    ...Object.keys(fallback), "lifetimeEnergyHistoryEnabled", "auxHeatSourcePresent", "boilerCvAssistEnabled",
    "trendHistoryEnabled", "controlModeOverride", "connectionText",
  ]) {
    assert.ok(liveKeys.includes(key), key);
  }
  for (const key of [
    "controlModeLabel", "hp1Freq", "hp2Defrost", "heatpumpCopCumulative", "resetCumulativeEnergyCounters",
    "lifetimeEnergyHourRetention", "lifetimeEnergyHistoryCapture", "lifetimeEnergyHistoryClear",
  ]) {
    assert.ok(!liveKeys.includes(key), key);
  }
  for (const key of initialKeys) {
    if (key in fallback) state.entities[key] = { value: fallback[key] };
  }
  const record = getEnergyHistoryTodayRecord();
  assert.equal(record.electricalInputWh, 11000);
  assert.equal(record.heatingInputWh, 8000);
  assert.equal(record.coolingInputWh, 3000);
  assert.equal(record.heatpumpHeatOutputWh, 21000);
  assert.equal(record.heatpumpCoolingOutputWh, 4000);
  assert.equal(record.boilerHeatOutputWh, 6000);
  assert.equal(record.systemHeatOutputWh, 27000);
});
