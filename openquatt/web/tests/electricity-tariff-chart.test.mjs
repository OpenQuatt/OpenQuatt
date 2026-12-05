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
const { getTariffChartState, invalidateTariffChart, normalizeMarketPreview, normalizeTariffForecast, refreshTariffChart } =
  await import("../js/src/core/electricity-tariff-forecast.js");
const { setSettingsRenderControls } = await import("../js/src/core/settings-render-controls.js");
const { patchTariffChart, renderTariffPrices, tariffCurrentSlot, tariffDays, tariffBars } = await import("../js/src/settings/electricity-tariff-chart.js");
const { renderSettingsTariffSection, tariffSettingsMatch } = await import("../js/src/settings/tariffs.js");

const { patchHeatSourceCostAdvice } = await import("../js/src/settings/heat-source-cost.js");
const { STRATEGY_OPTION_CURVE, STRATEGY_OPTION_POWER_HOUSE } = await import("../js/src/core/config.js");
const { getSettingsGroupHydrationKeys } = await import("../js/src/core/entity-sync.js");

const frame = { start_epoch: 1796252400, contract_extras_eur_kwh: .15, source: "dynamic_contract", prices: [.392, null, -.092, 0] };

test("the forecast accepts aligned quarters, zero and negative rates and rejects invalid wire data", () => {
  assert.deepEqual(normalizeTariffForecast(frame), { start: 1796252400, extras: .15, source: "dynamic_contract", prices: [.392, null, -.092, 0] });
  assert.equal(normalizeTariffForecast({ start_epoch: 0, prices: [] }), null);
  const estimate = { ...frame, contract_extras_eur_kwh: 0, source: "dynamic_estimate" };
  assert.equal(normalizeTariffForecast(estimate).source, "dynamic_estimate");
  assert.throws(() => normalizeTariffForecast({ ...estimate, source: "dynamic_contract" }), /tariff-forecast-format/);
  assert.throws(() => normalizeTariffForecast({ ...frame, start_epoch: frame.start_epoch + 1 }), /tariff-forecast-format/);
  for (const prices of [[], [null], ["0"], [Number.MAX_VALUE], Array(197).fill(0)]) {
    assert.throws(() => normalizeTariffForecast({ ...frame, prices }), /tariff-forecast-format/);
  }
});

test("calendar days include midnight, distinguish tomorrow publication and follow Amsterdam DST", () => {
  const start = Date.parse("2026-12-03T23:00:00Z") / 1000;
  const prices = [0, ...Array(95).fill(.25)];
  const now = start + 3600;
  const [today, tomorrow] = tariffDays({ start, prices }, now);
  assert.equal(today.start, start);
  assert.equal(today.prices.length, 96);
  assert.equal(today.prices[0], 0);
  assert.equal(tomorrow.start, start + 86400);
  assert.equal(tomorrow.published, false);
  assert.equal(tomorrow.prices[0], null);
  const published = tariffDays({ start, prices: [...prices, null, 0] }, now)[1];
  assert.equal(published.published, true);
  assert.deepEqual(published.prices.slice(0, 3), [null, 0, null]);

  for (const [iso, count] of [["2026-03-29T12:00Z", 92], ["2026-10-25T12:00Z", 100]]) {
    const epoch = Date.parse(iso) / 1000;
    const [day, next] = tariffDays({ start: epoch, prices: [.15] }, epoch);
    assert.equal(day.prices.length, count);
    assert.equal(next.start - day.start, count * 900);
  }
  const fallback = Date.parse("2026-10-24T22:00Z") / 1000;
  const [day, other] = tariffDays({ start: fallback, prices: Array(196).fill(.1) }, fallback);
  assert.equal(day.prices.length, 100);
  assert.equal(other.prices.length, 96);
  assert.equal(other.prices.at(-1), .1);
});

test("quarter bars distinguish gaps, zero and negative prices and share a scale", () => {
  const model = { x: n => n * 10, y: value => 10 - value };
  const bars = tariffBars([3, null, -2, 0, -.00001], model, -2, 3);
  const coords = [...bars.matchAll(/data-oq-quarter="(\d+)"[^>]* x="([^"]*)" y="([^"]*)" width="([^"]*)" height="([^"]*)"/g)]
    .map(match => match.slice(1).map(Number));
  assert.deepEqual(coords, [
    [0, 1.2, 7, 7.6, 3],
    [2, 21.2, 10, 7.6, 2],
    [3, 31.2, 9, 7.6, 2],
    [4, 41.2, 10, 7.6, .75],
  ]);
  assert.match(bars, /#10b981/);
  assert.match(bars, /#ef4444/);
  assert.match(tariffBars([.2], model, .2, .2), /var\(--oq-tariff-neutral\)/);
  assert.equal(tariffBars([.2], model, 0, .8).match(/fill="([^"]+)"/)[1],
    tariffBars([null, .2], model, 0, .8).match(/fill="([^"]+)"/)[1]);
});

test("current tiles keep the real signed quarter price, source and unset gas state", t => {
  setLocale("nl");
  const data = normalizeTariffForecast(frame);
  t.mock.method(Date, "now", () => (data.start + 1800) * 1000);
  assert.equal(tariffCurrentSlot(data, data.start - 1), -1);
  assert.equal(tariffCurrentSlot(data, data.start + 899), 0);
  assert.equal(tariffCurrentSlot(data, data.start + 900), 1);
  assert.equal(tariffCurrentSlot(data, data.start + 3600), -1);
  state.entities = { electricityTariffsEnabled: { value: true }, electricityTariffSource: { value: "Dynamic NL" }, gasFixedTariff: { value: 0 } };
  assert.match(renderTariffPrices(data).electricity, /-0,092 €\/kWh[\s\S]*Eigen tarief/);
  assert.match(renderTariffPrices(data).gas, /Gas[\s\S]*Niet ingesteld/);
  assert.match(renderTariffPrices({ ...data, source: "dynamic_estimate" }).electricity, /Met standaardopslag/);
  assert.match(renderTariffPrices({ ...data, start: data.start + 900 }).electricity, /Prijs niet beschikbaar/);
  state.entities.electricityTariffSource.value = "Manual";
  state.entities.electricityFixedTariff = { value: .27 };
  state.entities.gasFixedTariff.value = 1.275;
  assert.match(renderTariffPrices().electricity, /0,27 €\/kWh[\s\S]*Vast ingesteld/);
  assert.match(renderTariffPrices().gas, /1,275 €\/m³[\s\S]*Vast ingesteld/);
  state.entities.electricityTariffsEnabled.value = false;
  assert.match(renderTariffPrices().electricity, /Tarieven staan uit/);
  assert.match(renderTariffPrices().gas, /Tarieven staan uit/);
  assert.doesNotMatch(renderTariffPrices().gas, /€\/m³/);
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
    assert.doesNotMatch(gas, /<select|<details|oq-settings-static-value/);
    assert.equal((fixed.match(/data-control-key="electricityTariffsEnabled"/g) || []).length, 1);
    assert.match(fixed, /Tarieven gebruiken[\s\S]*data-control-key="electricityTariffsEnabled"[\s\S]*<legend>Stroom/);
    assert.match(fixed, /aria-describedby="oq-tariff-enable-copy"/);
    assert.equal((fixed.match(/Bekijk verbruik en kosten/g) || []).length, 1);
    assert.doesNotMatch(fixed, /data-oq-power-house-tariff-status|heatSourceOptimizationEnabled/);
    assert.doesNotMatch(fixed, /Eigen contractkosten|data-oq-tariff-chart/);
    assert.doesNotMatch(fixed, /data-oq-tariff-backfill|data-oq-boiler-history/);
    assert.match(fixed, /inclusief energiebelasting, leveranciersopslag en btw/);
    const signature = { querySelector: () => ({ dataset: { oqTariffs: fixed.match(/data-oq-tariffs="([^"]+)"/)[1], oqHeatSourceCost: "hidden" } }) };
    assert.equal(tariffSettingsMatch(signature), true);
    const source = state.entities.electricityTariffSource;
    delete state.entities.electricityTariffSource;
    assert.equal(tariffSettingsMatch(signature), false);
    state.entities.electricityTariffSource = source;
    assert.match(fixed, /data-oq-history-prices-mount[\s\S]*href="\/controller\/\?view=results">Bekijk verbruik en kosten/);
    state.entities.electricityTariffSource.value = "Dynamic NL";
    const dynamic = renderSettingsTariffSection();
    assert.match(dynamic, /Eigen contractkosten[\s\S]*electricityContractExtras[\s\S]*data-oq-tariff-chart[\s\S]*Bekijk verbruik en kosten/);
    assert.doesNotMatch(dynamic, /data-oq-field="electricityFixedTariff"/);
    assert.match(dynamic, /data-oq-tariff-chart[\s\S]*Kostenadvies[\s\S]*Hoe werkt de vergelijking met COP[\s\S]*Historie/);
    state.entities.electricityTariffsEnabled.value = false;
    assert.match(renderSettingsTariffSection(), /data-oq-field="gasFixedTariff"/);
    delete state.entities.electricityContractExtras;
    assert.doesNotMatch(renderSettingsTariffSection(), /Eigen contractkosten/);
  } finally {
    window.location.pathname = path;
  }
});

test("Power House tariff controls follow connection and strategy and show the price basis", () => {
  const keys = getSettingsGroupHydrationKeys("tariffs");
  for (const key of ["strategy", "auxHeatSourcePresent", "boilerConnection", "boilerHistoryFuel", "heatSourceOptimizationEnabled", "heatSourceAdvice",
    "gasFixedTariff", "heatSourceConfirmationTime", "heatSourceMinimumTime"]) {
    assert.ok(keys.includes(key), key);
  }
  setLocale("nl");
  state.entities = {
    electricityTariffSource: { value: "Dynamic NL" },
    electricityTariffsEnabled: { value: true },
    auxHeatSourcePresent: { value: true },
    boilerConnection: { value: "OpenTherm" },
    boilerHistoryFuel: { value: "Gas" },
    strategy: { value: STRATEGY_OPTION_POWER_HOUSE },
    heatSourceAdvice: { value: "estimated_equal" },
  };
  const section = { dataset: { oqTariffs: "dynamic|true|false|legacy|false|false", oqHeatSourceCost: "hidden" } };
  assert.equal(tariffSettingsMatch({ querySelector: () => section }), true);
  assert.doesNotMatch(renderSettingsTariffSection(), /data-control-key="heatSourceOptimizationEnabled"/);

  state.entities.heatSourceOptimizationEnabled = { value: false };
  assert.equal(tariffSettingsMatch({ querySelector: () => section }), false);
  const markup = renderSettingsTariffSection();
  assert.match(markup, /Kostenadvies[\s\S]*Hoe werkt de vergelijking met COP[\s\S]*Automatisch omschakelen op tarieven[\s\S]*Historie/);
  assert.match(markup, /data-control-key="heatSourceOptimizationEnabled"/);
  assert.match(markup, /Geschatte prijsband: onvoldoende prijsvoordeel om te wisselen/);

  section.dataset.oqHeatSourceCost = "automatic";
  assert.equal(tariffSettingsMatch({ querySelector: () => section }), true);
  state.entities.boilerConnection.value = "R1";
  assert.equal(tariffSettingsMatch({ querySelector: () => section }), false);
  const relayMarkup = renderSettingsTariffSection();
  assert.match(relayMarkup, /Bij R1 blijft dit kostenadvies/);
  assert.doesNotMatch(relayMarkup, /data-control-key="heatSourceOptimizationEnabled"/);

  const status = { textContent: "" };
  state.entities.heatSourceAdvice.value = "advice_boiler";
  patchHeatSourceCostAdvice({ querySelector: () => status });
  assert.match(status.textContent, /Alleen advies/);
  state.entities.heatSourceAdvice.value = "boiler";
  patchHeatSourceCostAdvice({ querySelector: () => status });
  assert.match(status.textContent, /Eigen tarieven/);
  state.entities.electricityTariffsEnabled.value = false;
  patchHeatSourceCostAdvice({ querySelector: () => status });
  assert.equal(status.textContent, "Zet Tarieven gebruiken aan");
  state.entities.electricityTariffsEnabled.value = true;

  state.entities.boilerConnection.value = "OpenTherm";
  state.entities.boilerHistoryFuel.value = "Electric boiler";
  assert.doesNotMatch(renderSettingsTariffSection(), /data-control-key="heatSourceOptimizationEnabled"/);
  state.entities.boilerHistoryFuel.value = "Gas";
  state.entities.strategy.value = STRATEGY_OPTION_CURVE;
  assert.doesNotMatch(renderSettingsTariffSection(), /data-control-key="heatSourceOptimizationEnabled"/);
  state.entities.strategy.value = STRATEGY_OPTION_POWER_HOUSE;
  state.entities.auxHeatSourcePresent.value = false;
  assert.doesNotMatch(renderSettingsTariffSection(), /data-control-key="heatSourceOptimizationEnabled"/);
});

test("the chart refreshes locally, ignores superseded responses and stops fetching when disabled", async () => {
  setLocale("nl");
  const chart = { innerHTML: "", querySelector: () => null, querySelectorAll: () => [] };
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
    state.settingsGroup = "system";
    await refreshTariffChart();
    patchTariffChart();
    release(response());
    await pending;
    assert.equal(requests, 1);
    assert.match(chart.innerHTML, /Beursprijzen ophalen/);
    state.settingsGroup = "tariffs";
    state.entities.electricityTariffsEnabled.value = true;
    await refreshTariffChart();
    await refreshTariffChart();
    assert.equal(requests, 2);
    assert.match(chart.innerHTML, /<svg/);
    assert.match(chart.innerHTML, /0,392 €/);
    assert.match(priceNodes[0].innerHTML, /0,392 €\/kWh[\s\S]*Eigen tarief/);
    assert.match(priceNodes[1].innerHTML, /Niet ingesteld/);
    assert.match(chart.innerHTML, /eigen extra stroomkosten/);
    assert.match(chart.innerHTML, /Laagste[\s\S]*Hoogste/);
    assert.match(chart.innerHTML, /role="slider" tabindex="0"/);
    assert.doesNotMatch(chart.innerHTML, /<input type="range"/);
    state.entities.electricityContractExtras.value = 0;
    await refreshTariffChart();
    assert.doesNotMatch(chart.innerHTML, /<svg/);
    globalThis.fetch = async () => Response.json({ ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900,
      source: "dynamic_estimate", contract_extras_eur_kwh: 0 });
    invalidateTariffChart();
    await refreshTariffChart();
    assert.match(chart.innerHTML, /Je leverancier kan een andere opslag rekenen/);
    assert.match(chart.innerHTML, /<svg/);
    const quotes = Array(196).fill(.1234567);
    quotes[4] = null;
    globalThis.fetch = async () => Response.json({
      ...frame, start_epoch: Math.floor(Date.now() / 900_000) * 900,
      source: "dynamic_estimate", contract_extras_eur_kwh: 0, prices: quotes,
    });
    invalidateTariffChart();
    await refreshTariffChart();
    assert.match(chart.innerHTML, /class="oq-tariff-zero"[^>]+ y1="156.00"/);
    assert.match(chart.innerHTML, /fill="var\(--oq-tariff-neutral\)"/);
    assert.doesNotMatch(chart.innerHTML, /Prijzen voor morgen zijn nog niet beschikbaar/);
    assert.match(chart.innerHTML, /aria-valuetext="[^"]*0,1234567 €\/kWh/);
  } finally {
    invalidateTariffChart();
    setSettingsRenderControls();
    globalThis.fetch = originalFetch;
  }
});

test("the chart holds the current contract forecast during a brief failed refresh or tab switch", async t => {
  let chart = { innerHTML: "", querySelector: () => null, querySelectorAll: () => [] };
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

    chart = { innerHTML: "", querySelector: () => null, querySelectorAll: () => [] };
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

test("the market preview uses a separate same-origin request and never refreshes autonomously", async t => {
  const ms = Date.now();
  const start = Math.floor(ms / 900_000) * 900;
  const market = { start_epoch: start, source: "market_preview", valid_seconds: 30, prices: [0, null, -.125] };
  assert.deepEqual(normalizeMarketPreview(market), { start, source: "market_preview", validity: 30, prices: [0, null, -.125] });
  assert.throws(() => normalizeTariffForecast(market));
  assert.throws(() => normalizeMarketPreview({ ...market, source: "dynamic_contract" }));
  assert.throws(() => normalizeMarketPreview({ ...market, valid_seconds: 3601 }));

  let elapsed = 10;
  t.mock.method(performance, "now", () => elapsed);
  const responses = [];
  let release;
  let hold = true;
  const fetch = t.mock.method(globalThis, "fetch", async (url, options) => {
    responses.push({ url, options });
    if (url.endsWith("/forecast")) return Response.json({ ...frame, start_epoch: start });
    if (options.method === "POST") {
      if (hold) return new Promise(resolve => { release = resolve; });
      return new Response(null, { status: 202 });
    }
    return Response.json(market);
  });
  const chart = { innerHTML: "", querySelector: () => null, querySelectorAll: () => [] };
  state.root = { querySelector: selector => selector === "[data-oq-tariff-chart]" ? chart : null, querySelectorAll: () => [] };
  state.entities = {
    electricityTariffSource: { value: "Dynamic NL" },
    electricityTariffsEnabled: { value: false },
    electricityContractExtras: { value: .15 },
  };
  state.appView = "settings";
  state.settingsGroup = "system";
  setLocale("nl");
  invalidateTariffChart();
  setSettingsRenderControls({ patch: patchTariffChart });
  try {
    await refreshTariffChart();
    assert.equal(fetch.mock.callCount(), 0);

    state.settingsGroup = "tariffs";
    const pending = refreshTariffChart();
    assert.equal(responses[0].url, "/openquatt/electricity/market-preview");
    assert.equal(responses[0].options.method, "POST");
    assert.equal(responses[0].options.headers["X-OpenQuatt-Market-Preview"], "1");
    state.settingsGroup = "system";
    await refreshTariffChart();
    assert.equal(responses[0].options.signal.aborted, true);
    release(new Response(null, { status: 202 }));
    await pending;
    assert.equal(fetch.mock.callCount(), 1);
    assert.equal(getTariffChartState(), null);

    hold = false;
    state.settingsGroup = "tariffs";
    await refreshTariffChart();
    assert.equal(fetch.mock.callCount(), 3);
    assert.equal(responses[2].url, responses[1].url);
    assert.equal(responses[2].options.method, undefined);
    assert.match(chart.innerHTML, /Beursprijs · niet gebruikt voor kosten of advies/);
    assert.match(renderTariffPrices(getTariffChartState().forecast).electricity, /Tarieven staan uit/);
    assert.doesNotMatch(renderTariffPrices(getTariffChartState().forecast).electricity, /€\/kWh/);
    elapsed += 31000;
    await refreshTariffChart();
    assert.equal(fetch.mock.callCount(), 3);
    assert.equal(getTariffChartState().forecast, undefined);

    state.entities.electricityTariffsEnabled.value = true;
    await refreshTariffChart();
    assert.equal(responses.at(-1).url, "/openquatt/electricity/forecast");
    assert.equal(responses.at(-1).options.method, undefined);
    assert.equal(getTariffChartState().forecast.source, "dynamic_contract");
    assert.match(chart.innerHTML, /eigen extra stroomkosten/);
  } finally {
    invalidateTariffChart();
    setSettingsRenderControls();
  }
});
