import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/" },
  localStorage: { getItem: () => null },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
};

const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { invalidateTariffChart, normalizeTariffForecast, refreshTariffChart } =
  await import("../js/src/core/electricity-tariff-forecast.js");
const { setSettingsRenderControls } = await import("../js/src/core/settings-render-controls.js");
const { patchTariffChart, tariffStepPath } = await import("../js/src/settings/electricity-tariff-chart.js");

const frame = { start_epoch: 1796252400, extras_eur_kwh: .15, prices: [.392, null, -.092, 0] };

test("the forecast accepts aligned quarters, zero and negative rates and rejects invalid wire data", () => {
  assert.deepEqual(normalizeTariffForecast(frame), { start: 1796252400, extras: .15, prices: [.392, null, -.092, 0] });
  assert.equal(normalizeTariffForecast({ start_epoch: 0, prices: [] }), null);
  assert.throws(() => normalizeTariffForecast({ ...frame, start_epoch: frame.start_epoch + 1 }), /tariff-forecast-format/);
  for (const prices of [[], [null], ["0"], [Number.MAX_VALUE], Array(193).fill(0)]) {
    assert.throws(() => normalizeTariffForecast({ ...frame, prices }), /tariff-forecast-format/);
  }
});

test("each quarter is flat and missing prices break the line", () => {
  assert.equal(tariffStepPath([3, null, -2, 0], n => n * 10, value => 10 - value), "M0 7H10M20 12H30V10H40");
});

test("the chart refreshes locally, ignores superseded responses and stops fetching when disabled", async () => {
  setLocale("nl");
  const chart = { innerHTML: "", querySelector: () => null };
  state.root = { querySelector: () => chart };
  state.appView = "settings";
  state.settingsGroup = "heating";
  state.entities = {
    heatSourceElectricitySource: { value: "Dynamic NL" },
    heatSourceAdviceEnabled: { value: true },
    heatSourceElectricityExtras: { value: .15 },
  };
  setSettingsRenderControls({ patch: patchTariffChart });
  const originalFetch = globalThis.fetch;
  let requests = 0;
  let release;
  const response = () => new Response(JSON.stringify(frame));
  globalThis.fetch = async (url) => {
    assert.equal(url, "/openquatt/electricity/forecast");
    if (++requests === 1) return new Promise(resolve => { release = resolve; });
    return response();
  };
  try {
    const pending = refreshTariffChart();
    invalidateTariffChart();
    state.entities.heatSourceAdviceEnabled.value = false;
    await refreshTariffChart();
    patchTariffChart();
    release(response());
    await pending;
    assert.equal(requests, 1);
    assert.match(chart.innerHTML, /Zet het kostenadvies aan/);
    state.entities.heatSourceAdviceEnabled.value = true;
    await refreshTariffChart();
    await refreshTariffChart();
    assert.equal(requests, 2);
    assert.match(chart.innerHTML, /<svg/);
    assert.match(chart.innerHTML, /0,392 €/);
  } finally {
    invalidateTariffChart();
    setSettingsRenderControls();
    globalThis.fetch = originalFetch;
  }
});
