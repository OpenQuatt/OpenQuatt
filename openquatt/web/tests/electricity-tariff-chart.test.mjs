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
const { patchTariffChart, renderTariffPrices, tariffCurrentSlot, tariffPriceBands, tariffBars } = await import("../js/src/settings/electricity-tariff-chart.js");
const { renderSettingsTariffSection, tariffSettingsMatch } = await import("../js/src/settings/tariffs.js");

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

test("price bands are relative to each Amsterdam day and preserve gaps and flat series", () => {
  // 23:00 on 3 December in the Netherlands, before the next UTC day.
  const start = Date.parse("2026-12-03T22:00Z") / 1000;
  assert.deepEqual(tariffPriceBands({ start, prices: [-.2, null, 0, .2, .5, .6, .7] }), [0, null, 1, 2, 0, 1, 2]);
  assert.deepEqual(tariffPriceBands({ start, prices: [.2, null, .2, .2001] }), [1, null, 1, 1]);
});

test("quarter bars separate positive, negative, zero and missing prices at the zero line", () => {
  const bars = tariffBars([3, null, -2, 0, -.00001], [2, null, 0, 1, 0], n => n * 10, value => 10 - value);
  const coords = [...bars.matchAll(/oq-tariff-band-(\d)" x="([^"]*)" y="([^"]*)" width="([^"]*)" height="([^"]*)"/g)]
    .map(match => match.slice(1).map(Number));
  assert.deepEqual(coords, [
    [2, 1, 7, 8, 3],
    [0, 21, 10, 8, 2],
    [1, 31, 9, 8, 2],
    [0, 41, 10, 8, .75],
  ]);
});

test("current tiles keep the real signed quarter price, source and unset gas state", t => {
  setLocale("nl");
  const data = normalizeTariffForecast(frame);
  t.mock.method(Date, "now", () => (data.start + 1800) * 1000);
  assert.equal(tariffCurrentSlot(data, data.start - 1), -1);
  assert.equal(tariffCurrentSlot(data, data.start + 899), 0);
  assert.equal(tariffCurrentSlot(data, data.start + 900), 1);
  assert.equal(tariffCurrentSlot(data, data.start + 3600), -1);
  state.entities = { electricityTariffSource: { value: "Dynamic NL" }, gasFixedTariff: { value: 0 } };
  assert.match(renderTariffPrices(data).electricity, /-0,092 €\/kWh[\s\S]*Eigen tarief/);
  assert.match(renderTariffPrices(data).gas, /Gas[\s\S]*Niet ingesteld/);
  assert.match(renderTariffPrices({ ...data, source: "dynamic_estimate" }).electricity, /Met standaardopslag/);
  assert.match(renderTariffPrices({ ...data, start: data.start + 900 }).electricity, /Prijs niet beschikbaar/);
  state.entities.electricityTariffSource.value = "Manual";
  state.entities.electricityFixedTariff = { value: .27 };
  state.entities.gasFixedTariff.value = 1.275;
  assert.match(renderTariffPrices().electricity, /0,27 €\/kWh[\s\S]*Vast ingesteld/);
  assert.match(renderTariffPrices().gas, /1,275 €\/m³[\s\S]*Vast ingesteld/);
});

test("tariff sections group editable prices and reserve the last disclosure for history", () => {
  setLocale("nl");
  state.entities = {
    electricityTariffsEnabled: { value: true },
    electricityTariffSource: { value: "Manual", option: ["Manual", "Dynamic NL"] },
    electricityFixedTariff: { value: .27, uom: "EUR/kWh" },
    electricityContractExtras: { value: 0, uom: "EUR/kWh" },
    gasFixedTariff: { value: 1.275, uom: "EUR/m³" },
  };
  const path = window.location.pathname;
  try {
    window.location.pathname = "/controller/";
    const fixed = renderSettingsTariffSection();
    const [electricity, gas] = fixed.match(/<fieldset class="oq-tariff-product">[\s\S]*?<\/fieldset>/g);
    assert.match(electricity, /<legend>Stroom<\/legend>[\s\S]*Soort stroomtarief[\s\S]*data-oq-field="electricityFixedTariff"/);
    assert.match(gas, /<legend>Gas<\/legend>[\s\S]*Soort gastarief[\s\S]*>Vast<[\s\S]*data-oq-field="gasFixedTariff"/);
    assert.equal((fixed.match(/data-oq-field="gasFixedTariff"/g) || []).length, 1);
    assert.doesNotMatch(gas, /<select|<details/);
    assert.doesNotMatch(fixed, /Eigen contractkosten|data-oq-tariff-chart/);
    assert.match(fixed, /<summary>Vaste stroomprijs toevoegen aan oude historie<\/summary>/);
    assert.match(fixed, /inclusief energiebelasting, leveranciersopslag en btw/);
    const signature = { querySelector: () => ({ dataset: { oqTariffs: fixed.match(/data-oq-tariffs="([^"]+)"/)[1] } }) };
    assert.equal(tariffSettingsMatch(signature), true);
    const source = state.entities.electricityTariffSource;
    delete state.entities.electricityTariffSource;
    assert.equal(tariffSettingsMatch(signature), false);
    state.entities.electricityTariffSource = source;
    assert.match(fixed, /data-oq-tariff-backfill[\s\S]*href="\/controller\/\?view=results">Bekijk verbruik en kosten/);
    state.entities.electricityTariffSource.value = "Dynamic NL";
    const dynamic = renderSettingsTariffSection();
    assert.match(dynamic, /Eigen contractkosten[\s\S]*electricityContractExtras[\s\S]*data-oq-tariff-chart[\s\S]*data-oq-tariff-backfill/);
    assert.doesNotMatch(dynamic, /data-oq-field="electricityFixedTariff"/);
    delete state.entities.electricityContractExtras;
    assert.doesNotMatch(renderSettingsTariffSection(), /Eigen contractkosten/);
  } finally {
    window.location.pathname = path;
  }
});

test("the chart refreshes locally, ignores superseded responses and stops fetching when disabled", async () => {
  setLocale("nl");
  const chart = { innerHTML: "", querySelector: () => null };
  const priceNodes = ["electricity", "gas"].map(oqTariffPrice => ({ innerHTML: "", dataset: { oqTariffPrice } }));
  state.root = {
    querySelector: selector => selector === "[data-oq-tariff-chart]" ? chart : null,
    querySelectorAll: selector => selector === "[data-oq-tariff-price]" ? priceNodes : [],
  };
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
    assert.match(priceNodes[0].innerHTML, /0,392 €\/kWh[\s\S]*Eigen tarief/);
    assert.match(priceNodes[1].innerHTML, /Niet ingesteld/);
    assert.match(chart.innerHTML, /eigen extra stroomkosten/);
    assert.match(chart.innerHTML, /Prijs binnen de getoonde dag/);
    assert.match(chart.innerHTML, /Nu · .*Hoog/);
    state.entities.electricityContractExtras.value = 0;
    await refreshTariffChart();
    assert.doesNotMatch(chart.innerHTML, /<svg/);
    globalThis.fetch = async () => Response.json({ ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900,
      source: "dynamic_estimate", contract_extras_eur_kwh: 0 });
    invalidateTariffChart();
    await refreshTariffChart();
    assert.match(chart.innerHTML, /Je leverancier kan een andere opslag rekenen/);
    assert.match(chart.innerHTML, /<svg/);
    const quotes = Array(192).fill(.1234567);
    quotes[4] = null;
    globalThis.fetch = async () => Response.json({
      ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900,
      source: "dynamic_estimate", contract_extras_eur_kwh: 0, prices: quotes,
    });
    invalidateTariffChart();
    await refreshTariffChart();
    assert.match(chart.innerHTML, /class="oq-tariff-zero"[^>]+ y1="144.00"/);
    assert.equal((chart.innerHTML.match(/<rect class="oq-tariff-bar oq-tariff-band-1"/g) || []).length, 191);
    assert.match(chart.innerHTML, /<input type="range" min="0" max="191"/);
    assert.match(chart.innerHTML, /aria-valuetext="[^"]*0,1234567 €\/kWh · Gemiddeld/);
  } finally {
    invalidateTariffChart();
    setSettingsRenderControls();
    globalThis.fetch = originalFetch;
  }
});

test("the chart holds the current contract forecast during a brief failed refresh or tab switch", async t => {
  let chart = { innerHTML: "", querySelector: () => null };
  state.root = { querySelector: selector => selector === "[data-oq-tariff-chart]" ? chart : null, querySelectorAll: () => [] };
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
