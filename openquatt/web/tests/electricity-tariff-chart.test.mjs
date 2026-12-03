import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/" },
  localStorage: { getItem: () => null },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
};
globalThis.document = Object.assign(new EventTarget(), { hidden: false });

const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { invalidateTariffChart, normalizeTariffForecast, refreshTariffChart } =
  await import("../js/src/core/electricity-tariff-forecast.js");
const { setSettingsRenderControls } = await import("../js/src/core/settings-render-controls.js");
const { patchTariffChart, tariffStepPath } = await import("../js/src/settings/electricity-tariff-chart.js");

const frame = { start_epoch: 1796252400, contract_extras_eur_kwh: .15, source: "dynamic_contract", prices: [.392, null, -.092, 0] };

test("the forecast accepts aligned quarters, zero and negative rates and rejects invalid wire data", () => {
  assert.deepEqual(normalizeTariffForecast(frame), { start: 1796252400, extras: .15, source: "dynamic_contract", prices: [.392, null, -.092, 0] });
  assert.equal(normalizeTariffForecast({ start_epoch: 0, prices: [] }), null);
  const estimate = { ...frame, contract_extras_eur_kwh: 0, source: "dynamic_estimate" };
  assert.equal(normalizeTariffForecast(estimate).source, "dynamic_estimate");
  assert.throws(() => normalizeTariffForecast({ ...estimate, source: "dynamic_contract" }), /tariff-forecast-format/);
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
  state.settingsGroup = "tariffs";
  state.entities = {
    electricityTariffSource: { value: "Dynamic NL" },
    electricityTariffsEnabled: { value: true },
    electricityContractExtras: { value: .15 },
  };
  setSettingsRenderControls({ patch: patchTariffChart });
  const originalFetch = globalThis.fetch;
  let requests = 0;
  let release;
  const response = () => Response.json({ ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900 });
  globalThis.fetch = async (url) => {
    assert.equal(url, "/openquatt/electricity/forecast");
    if (++requests === 1) return new Promise(resolve => { release = resolve; });
    return response();
  };
  try {
    const pending = refreshTariffChart();
    invalidateTariffChart();
    state.entities.electricityTariffsEnabled.value = false;
    await refreshTariffChart();
    patchTariffChart();
    release(response());
    await pending;
    assert.equal(requests, 1);
    assert.match(chart.innerHTML, /Zet Tarieven gebruiken aan/);
    state.entities.electricityTariffsEnabled.value = true;
    await refreshTariffChart();
    await refreshTariffChart();
    assert.equal(requests, 2);
    assert.match(chart.innerHTML, /<svg/);
    assert.match(chart.innerHTML, /0,392 €/);
    assert.match(chart.innerHTML, /eigen extra stroomkosten/);
    state.entities.electricityContractExtras.value = 0;
    await refreshTariffChart();
    assert.doesNotMatch(chart.innerHTML, /<svg/);
    globalThis.fetch = async () => Response.json({ ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900,
      source: "dynamic_estimate", contract_extras_eur_kwh: 0 });
    invalidateTariffChart();
    await refreshTariffChart();
    assert.match(chart.innerHTML, /Geschatte all-in afnameprijs/);
    assert.match(chart.innerHTML, /<svg/);
  } finally {
    invalidateTariffChart();
    setSettingsRenderControls();
    globalThis.fetch = originalFetch;
  }
});

test("the chart holds the current contract forecast during a brief failed refresh or tab switch", async t => {
  let chart = { innerHTML: "", querySelector: () => null };
  state.root = { querySelector: () => chart };
  state.appView = "settings";
  state.settingsGroup = "tariffs";
  state.entities = {
    electricityTariffSource: { value: "Dynamic NL" },
    electricityTariffsEnabled: { value: true },
    electricityContractExtras: { value: .15 },
  };
  setLocale("nl");
  setSettingsRenderControls({ patch: patchTariffChart });
  let time = 0;
  t.mock.method(performance, "now", () => time);
  const present = { ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900 };
  let response = () => Response.json(present);
  const fetch = t.mock.method(globalThis, "fetch", async () => response());
  try {
    await refreshTariffChart();
    const graph = chart.innerHTML;
    assert.match(graph, /<svg/);

    document.hidden = true;
    document.dispatchEvent(new Event("visibilitychange"));
    await refreshTariffChart();
    document.hidden = false;
    patchTariffChart();
    assert.equal(fetch.mock.callCount(), 1);
    assert.equal(chart.innerHTML, graph);

    chart = { innerHTML: "", querySelector: () => null };
    patchTariffChart();
    assert.equal(chart.innerHTML, graph);
    assert.equal(fetch.mock.callCount(), 1);

    response = () => new Response(null, { status: 503 });
    time = 31_000;
    await refreshTariffChart();
    assert.equal(fetch.mock.callCount(), 2);
    assert.equal(chart.innerHTML, graph);
    time = 91_000;
    await refreshTariffChart();
    assert.match(chart.innerHTML, /Kwartierprijzen laden mislukt/);

    response = () => Response.json(present);
    time = 122_000;
    await refreshTariffChart();
    assert.equal(chart.innerHTML, graph);
    response = () => Response.json({ start_epoch: 0, prices: [] });
    time = 153_000;
    await refreshTariffChart();
    assert.match(chart.innerHTML, /Nog geen kwartierprijzen beschikbaar/);
  } finally {
    document.hidden = false;
    invalidateTariffChart();
    setSettingsRenderControls();
  }
});
