import assert from "node:assert/strict";
import { test } from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
const { getTariffChartState, normalizeTariffForecast, refreshTariffChart } = await import("../js/src/core/electricity-tariff-forecast.js");
const { chartModel, renderTariffPrices, tariffBars, tariffCurrentSlot, tariffDays, tariffTooltip } = await import("../js/src/settings/electricity-tariff-chart.js");
const { patchTariffSourceFields, renderSettingsTariffsSection } = await import("../js/src/settings/tariffs.js");
const { syncUrlAppView } = await import("../js/src/core/navigation.js");
const { tariffSource } = await import("../js/src/core/tariff-source.js");
const { tariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
const { state } = await import("../js/src/core/state.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");
const epoch = iso => Date.parse(iso) / 1000;

function payload(rows = [], gas = []) {
  return { dynamicElectricity: true, dynamicGas: true, electricity: rows, gas };
}

test("tariff forecast refreshes for visible tariff settings in preview and controller mode", async (t) => {
  const { appView, settingsGroup, entities } = state;
  const { __OQ_PREVIEW__, document, window } = globalThis;
  const previousPlan = tariffWorkspace.plan;
  t.after(async () => {
    state.appView = "results";
    await refreshTariffChart();
    Object.assign(state, { appView, settingsGroup, entities });
    Object.assign(globalThis, { __OQ_PREVIEW__, document, window });
    tariffWorkspace.plan = previousPlan;
  });
  const start = epoch("2026-01-01T04:30:00Z");
  const fetchForecast = t.mock.method(globalThis, "fetch", async () =>
    Response.json(payload([[start, start + 900, 220_000]])));
  globalThis.window = { location: { pathname: "/oq/dev.html" }, setTimeout, clearTimeout };
  globalThis.document = { hidden: false };
  state.entities = { electricityTariffSource: { value: "Dynamic" }, electricityPurchaseFee: { value: 0.02 } };
  for (const preview of [true, false]) {
    globalThis.__OQ_PREVIEW__ = preview;
    state.appView = "settings";
    state.settingsGroup = "system";
    const calls = fetchForecast.mock.callCount();
    await refreshTariffChart();
    assert.equal(fetchForecast.mock.callCount(), calls);
    state.settingsGroup = "tariffs";
    tariffWorkspace.plan = preview ? null : {
      available: true, today: 20260101, revision: 1,
      live: { electricity: { managed: true, row: { mode: "dynamic", fee_micros: 30_000 } }, gas: { managed: false } },
    };
    await refreshTariffChart();
    assert.equal(fetchForecast.mock.callCount(), calls + 1);
    assert.equal(fetchForecast.mock.calls.at(-1).arguments[0], "/oq/energy/tariffs");
    assert.equal(getTariffChartState().forecast.fee, preview ? 0.02 : 0.03);
    if (tariffWorkspace.plan) {
      tariffWorkspace.plan.revision++;
      assert.equal(getTariffChartState(), null);
      await refreshTariffChart();
      assert.equal(fetchForecast.mock.callCount(), calls + 2);
    }
    globalThis.document.hidden = true;
    const visibleCalls = fetchForecast.mock.callCount();
    await refreshTariffChart();
    assert.equal(getTariffChartState(), null);
    assert.equal(fetchForecast.mock.callCount(), visibleCalls);
    globalThis.document.hidden = false;
  }
});

test("new endpoint preserves missing quarters, signed prices and exact gas boundaries", () => {
  const start = epoch("2026-01-01T04:30:00Z"), gasStart = epoch("2025-12-31T23:00:00Z");
  const data = normalizeTariffForecast(payload([[start, start + 900, -20_000], [start + 1800, start + 2700, 0]],
    [[gasStart, start + 1800, 1_130_000], [start + 1800, start + 88200, 1_230_000]]));
  assert.deepEqual(data.forecast.prices, [-0.02, null, 0]);
  assert.equal(data.gas[0][1], start + 1800);
  assert.equal(data.gas[1][2], 1.23);
  assert.equal(tariffCurrentSlot(data.forecast, start + 1799), 1);
  assert.equal(tariffCurrentSlot(data.forecast, start + 1800), 2);
  assert.throws(() => normalizeTariffForecast(payload([[start, start + 900, 0], [start, start + 900, 1]])));
  assert.throws(() => normalizeTariffForecast(payload([[start, start + 900, 25_000_001]])));
  assert.throws(() => normalizeTariffForecast(payload([[start + 1, start + 901, 0]])));
});

test("approved chart fills civil days with 92 or 100 slots, not a 24-hour guess", () => {
  for (const [noon, startIso, count] of [
    ["2026-03-29T12:00:00Z", "2026-03-28T23:00:00Z", 92],
    ["2026-10-25T12:00:00Z", "2026-10-24T22:00:00Z", 100],
  ]) {
    const start = epoch(startIso);
    const rows = Array.from({ length: count }, (_, i) => [start + i * 900, start + (i + 1) * 900, i * 1000]);
    const [day, tomorrow] = tariffDays(normalizeTariffForecast(payload(rows)).forecast, epoch(noon));
    assert.equal(day.prices.length, count);
    assert.equal(day.prices.at(-1), (count - 1) / 1000);
    assert.equal(tomorrow.start, start + count * 900);
    assert.equal(tomorrow.published, false);
  }
});

test("de tijdas volgt lokale uren op korte, gewone en lange dagen", () => {
  for (const count of [92, 96, 100]) {
    const model = chartModel(count, -.05, .37);
    assert.equal(model.hour(0), 0);
    assert.equal(model.hour(24), 100);
    for (const hour of [3, 6, 9, 12, 15, 18, 21]) {
      const index = hour * 4 + count - 96;
      const position = Number(model.x(index)) / Number(model.x(count)) * 100;
      assert.ok(Math.abs(model.hour(hour) - position) < .002);
    }
    assert.ok(Number(model.y(.37)) < Number(model.y(0)));
    assert.ok(Number(model.y(-.05)) > Number(model.y(0)));
    assert.ok(model.ticks.includes(0));
  }
});

test("beide najaarskwartieren om twee uur hebben een eigen tijdzone en prijs", () => {
  const start = epoch("2026-10-24T22:00:00Z");
  const prices = Array(100).fill(null);
  prices[8] = .20;
  prices[12] = .40;
  const first = tariffTooltip({ start, prices }, 8);
  const second = tariffTooltip({ start, prices }, 12);
  assert.match(first.when, /02:00/);
  assert.match(second.when, /02:00/);
  assert.notEqual(first.when, second.when);
  assert.notEqual(first.total, second.total);
  assert.equal(tariffTooltip({ start, prices }, 9).known, false);
});

test("negative and zero tariffs render, missing tariffs get no bars", () => {
  const bars = tariffBars([null, -0.02, 0, 0.4], { x: i => i * 12, y: v => 40 - v * 50 }, -.02, .4);
  assert.doesNotMatch(bars, /data-oq-quarter="0"/);
  assert.match(bars, /data-oq-quarter="1"/);
  assert.match(bars, /data-oq-quarter="2"/);
  assert.match(bars, /data-oq-quarter="3"/);
});

test("quarter tooltip shows interval, actual configured fee and EnergyZero basis in euros", () => {
  const priorLocale = getLocale(), start = epoch("2026-01-01T07:45:00Z");
  const source = payload([[start, start + 900, 962600], [start + 1800, start + 2700, -7500]]);
  try {
    setLocale("nl", { persist: false });
    const data = normalizeTariffForecast(source, .0226).forecast;
    const day = { ...data, prices: [...data.prices, ...Array(93).fill(null)] };
    assert.deepEqual(tariffTooltip(day, 0), {
      when: "08:45–09:00", known: true, split: true, total: "0,96", base: "0,94", fee: "0,02",
    });
    assert.equal(tariffTooltip(day, 1).known, false);
    assert.equal(tariffTooltip(day, 1).split, false);
    assert.equal(tariffTooltip(day, 2).total, "-0,01");
    assert.equal(tariffTooltip(normalizeTariffForecast(source).forecast, 0).split, false);
    assert.equal(tariffTooltip(normalizeTariffForecast(source, 0).forecast, 0).split, true);
  } finally { setLocale(priorLocale, { persist: false }); }
});

test("tariff results navigation stays within the current OpenQuatt base path", () => {
  const priorEntities = state.entities;
  const priorView = state.appView;
  const priorWindow = globalThis.window;
  const page = "https://example.test/heat-pump/dev.html?view=settings&section=tariffs";
  const urls = [];
  globalThis.window = {
    location: { href: page },
    history: { pushState: (_state, _title, url) => urls.push(url) },
  };
  try {
    for (const dynamic of [false, true]) {
      state.entities = { electricityFixedTariff: { value: 0.30 } };
      if (dynamic) state.entities.dynamicElectricityEnabled = { value: false };
      const html = renderSettingsTariffsSection();
      const buttons = [...html.matchAll(/<button[^>]*data-oq-action="select-view" data-view-id="([^"]+)"/g)];
      assert.equal(buttons.length, 1);
      state.appView = buttons[0][1];
      syncUrlAppView("push");
    }
    const expected = "https://example.test/heat-pump/dev.html?view=results";
    assert.deepEqual(urls, [expected, expected]);
  } finally {
    state.entities = priorEntities;
    state.appView = priorView;
    globalThis.window = priorWindow;
  }
});

test("dynamic carrier prices describe configured fees in Dutch and English", () => {
  const priorEntities = state.entities;
  const priorLocale = getLocale();
  const start = epoch("2026-01-01T04:30:00Z");
  const forecast = normalizeTariffForecast(payload([[start, start + 900, 345_000]], [[start, start + 900, 1_234_000]]));
  state.entities = {
    dynamicElectricityEnabled: { value: true },
    dynamicGasEnabled: { value: true },
    electricityPurchaseFee: { value: 0.12 },
    gasPurchaseFee: { value: 0.34 },
  };
  try {
    for (const [locale, label] of [
      ["nl", "Met ingestelde inkoopvergoeding"],
      ["en", "With configured purchase fee"],
    ]) {
      setLocale(locale, { persist: false });
      const { electricity, gas } = renderTariffPrices(forecast, start + 30);
      assert.ok(electricity.includes(label));
      assert.ok(gas.includes(label));
    }
  } finally {
    state.entities = priorEntities;
    setLocale(priorLocale, { persist: false });
  }
});

test("the approved tariff layout offers one exclusive dropdown per carrier and keeps mixed modes", () => {
  const priorEntities = state.entities;
  const priorLocale = getLocale();
  const options = ["Off", "Fixed", "Dynamic"];
  const modes = { electricity: { value: "Dynamic", options }, gas: { value: "Fixed", options } };
  const sections = [
    { dataset: { oqTariffCarrier: "electricity", oqTariffMode: "Dynamic" }, hidden: true },
    { dataset: { oqTariffCarrier: "gas", oqTariffMode: "Fixed" }, hidden: true },
    { dataset: { oqTariffCarrier: "gas", oqTariffMode: "Dynamic" }, hidden: false },
  ];
  try {
    setLocale("nl", { persist: false });
    state.entities = {
      electricityTariffSource: modes.electricity, gasTariffSource: modes.gas,
      electricityFixedTariff: { value: .30 }, gasFixedTariff: { value: 1.30 },
      electricityPurchaseFee: { value: .03 }, gasPurchaseFee: { value: .08 },
      fixedElectricityEnabled: { value: true }, dynamicGasEnabled: { value: true },
    };
    const html = renderSettingsTariffsSection();
    assert.match(html, /<legend>Stroom<\/legend>[\s\S]*aria-label="Tariefbron stroom"/);
    assert.match(html, /<legend>Gas<\/legend>[\s\S]*aria-label="Tariefbron gas"/);
    assert.equal((html.match(/<select /g) || []).length, 2);
    assert.doesNotMatch(html, /data-oq-field="(?:fixed|dynamic)\w+Enabled"/);
    assert.match(html, /data-oq-tariff-carrier="electricity" data-oq-tariff-mode="Fixed" hidden/);
    assert.match(html, /data-oq-tariff-carrier="gas" data-oq-tariff-mode="Dynamic" hidden/);
    assert.match(html, /data-oq-tariff-mode="Dynamic">\s*<section class="oq-tariff-chart"/);
    assert.doesNotMatch(renderTariffPrices(null).electricity, /0,3\s*€/);
    const root = { querySelectorAll: selector => selector === "[data-oq-tariff-mode]" ? sections : [] };
    patchTariffSourceFields(root);
    assert.deepEqual(sections.map(field => field.hidden), [false, false, true]);
    modes.electricity.value = "Fixed";
    modes.gas.value = "Dynamic";
    patchTariffSourceFields(root);
    assert.deepEqual(sections.map(field => field.hidden), [true, true, false]);
    modes.gas.value = "Off";
    assert.equal(tariffSource("gas"), "Off");
    assert.equal(state.entities.gasFixedTariff.value, 1.30);
  } finally {
    state.entities = priorEntities;
    setLocale(priorLocale, { persist: false });
  }
});

test("fixed electricity reveals dual-rate fields without altering the selected source or gas", () => {
  const priorEntities = state.entities;
  const priorLocale = getLocale();
  const plan = { value: "Single rate", options: ["Single rate", "Dual rate daily", "Dual rate NL"] };
  const dualFields = { hidden: false };
  const title = { textContent: "" };
  const root = {
    querySelectorAll: selector => selector === "[data-oq-dual-tariff]" ? [dualFields] : [],
    querySelector: selector => selector.includes(" h3") ? title : null,
  };
  try {
    setLocale("nl", { persist: false });
    state.entities = {
      electricityTariffSource: { value: "Fixed" },
      electricityFixedTariff: { value: .30 },
      electricityFixedPlan: plan,
      electricityOffPeakTariff: { value: .20 },
      electricityOffPeakStart: { value: 23 },
      electricityOffPeakEnd: { value: 7 },
      gasTariffSource: { value: "Fixed" },
      gasFixedTariff: { value: 1.30 },
    };
    assert.match(renderSettingsTariffsSection(), /data-oq-dual-tariff hidden/);
    patchTariffSourceFields(root);
    assert.deepEqual([dualFields.hidden, title.textContent], [true, "Stroomtarief"]);
    plan.value = "Dual rate NL";
    const html = renderSettingsTariffsSection();
    assert.match(html, /data-oq-dual-tariff>/);
    assert.match(html, /Normaaltarief/);
    assert.match(html, /Daltarief/);
    assert.match(html, /weekenden en gebruikelijke feestdagen de hele dag dal/);
    assert.match(html, /value="23" selected>23:00/);
    assert.match(html, /value="7" selected>07:00/);
    assert.match(html, /Dubbeltarief \(Nederland\)/);
    assert.equal((html.match(/data-oq-field="electricityFixedTariff"/g) || []).length, 1);
    patchTariffSourceFields(root);
    assert.deepEqual([dualFields.hidden, title.textContent], [false, "Normaaltarief"]);
    assert.equal(tariffSource("electricity"), "Fixed");
    assert.equal(state.entities.gasFixedTariff.value, 1.30);
    setLocale("en", { persist: false });
    assert.match(renderSettingsTariffsSection(), /Off-peak rate/);
  } finally {
    state.entities = priorEntities;
    setLocale(priorLocale, { persist: false });
  }
});

test("Verleden preserves each disclosure across replacement of the tariff workspace", async t => {
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const workspace = () => {
    let panels = [];
    const node = {
      querySelector: () => null,
      querySelectorAll: selector => selector === "[data-rate-panel]" ? panels : [],
      set innerHTML(markup) {
        panels = Array.from(markup.matchAll(/data-rate-panel="(past-\w+)"/g), ([, name]) => ({
          dataset: { ratePanel: name }, open: false, isConnected: true,
          addEventListener(_type, listener) { this.emitToggle = listener; },
        }));
      },
    };
    const root = { querySelector: () => node, querySelectorAll: () => [] };
    patchTariffSourceFields(root);
    return panels;
  };
  const past = { start: 20250101, through: 20251231, price_micros: 300000 };
  updateTariffWorkspace({
    available: true, today: 20261221, live: { electricity: {}, gas: {} }, using: { electricity: 0, gas: 0 },
    timelines: { electricity: [past], gas: [past] },
  });
  t.after(() => updateTariffWorkspace(null));
  const [electricity, gas] = workspace();
  electricity.open = true;
  electricity.emitToggle();
  const redrawn = workspace();
  assert.deepEqual(redrawn.map(panel => panel.open), [true, false]);
  redrawn[0].open = false;
  redrawn[0].emitToggle();
  redrawn[1].open = true;
  redrawn[1].emitToggle();
  const reopened = workspace();
  assert.deepEqual(reopened.map(panel => panel.open), [false, true]);
  gas.isConnected = false;
  gas.emitToggle();
  assert.deepEqual(workspace().map(panel => panel.open), [false, true]);
  reopened[1].open = false;
  reopened[1].emitToggle();
});
