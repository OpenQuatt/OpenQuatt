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
const { getTariffChartState, normalizeMarketPreview, refreshTariffChart } =
  await import("../js/src/core/electricity-tariff-forecast.js");
const { setSettingsRenderControls } = await import("../js/src/core/settings-render-controls.js");
const { patchTariffChart, tariffDays, tariffBars } = await import("../js/src/settings/electricity-tariff-chart.js");
const { renderSettingsTariffSection } = await import("../js/src/settings/tariffs.js");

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

test("tariffs show fixed inputs and preview, without historical write controls", () => {
  setLocale("nl");
  state.entities = { electricityFixedTariff: { value: .27 }, gasFixedTariff: { value: 1.275 } };
  const markup = renderSettingsTariffSection();
  assert.match(markup, /Vaste stroomprijs[^]*Vaste gasprijs[^]*Nederlandse kwartierprijzen/);
  assert.doesNotMatch(markup, /Historische prijzen toepassen|Extra stroomkosten/);
  assert.match(markup, /data-oq-settings-advanced="market-preview">/);
});

test("market preview loads on demand and drops late, expired or malformed data", async t => {
  const start = Math.floor(Date.now() / 900_000) * 900;
  const market = { start_epoch: start, source: "market_preview", valid_seconds: 30, prices: [0, null, -.125] };
  assert.deepEqual(normalizeMarketPreview(market), { start, source: "market_preview", validity: 30, prices: [0, null, -.125] });
  for (const patch of [{ source: "dynamic_contract" }, { start_epoch: start + 1 }, { valid_seconds: 3601 }, { prices: ["0"] }]) {
    assert.throws(() => normalizeMarketPreview({ ...market, ...patch }));
  }
  let elapsed = 10;
  t.mock.method(performance, "now", () => elapsed);
  let release;
  let hold = true;
  const fetch = t.mock.method(globalThis, "fetch", async (_url, options) => {
    if (options.method !== "POST") return Response.json(market);
    if (hold) return new Promise(resolve => { release = resolve; });
    return new Response(null, { status: 202 });
  });
  const chart = { innerHTML: "", querySelector: () => null, querySelectorAll: () => [] };
  state.root = { querySelector: () => chart };
  state.appView = "settings";
  state.settingsGroup = "tariffs";
  state.settingsAdvancedOpen = {};
  setSettingsRenderControls({ patch: patchTariffChart });
  t.after(() => setSettingsRenderControls());
  await refreshTariffChart();
  assert.equal(fetch.mock.callCount(), 0);
  state.settingsAdvancedOpen["market-preview"] = true;
  const pending = refreshTariffChart();
  const [url, options] = fetch.mock.calls[0].arguments;
  assert.equal(url, "/openquatt/electricity/market-preview");
  assert.equal(options.method, "POST");
  assert.equal(options.headers["X-OpenQuatt-Market-Preview"], "1");
  state.settingsAdvancedOpen["market-preview"] = false;
  await refreshTariffChart();
  assert.equal(options.signal.aborted, true);
  release(new Response(null, { status: 202 }));
  await pending;
  assert.equal(fetch.mock.callCount(), 1);
  assert.equal(getTariffChartState().forecast, undefined);

  hold = false;
  state.settingsAdvancedOpen["market-preview"] = true;
  await refreshTariffChart();
  assert.equal(fetch.mock.callCount(), 3);
  assert.match(chart.innerHTML, /data-oq-tariff-plot/);
  elapsed += 31000;
  await refreshTariffChart();
  assert.equal(fetch.mock.callCount(), 3);
  assert.equal(getTariffChartState().forecast, undefined);
  patchTariffChart();
  assert.match(chart.innerHTML, /Beursprijzen zijn tijdelijk niet beschikbaar/);
});
