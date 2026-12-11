import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.document = { hidden: false };
globalThis.window = {
  location: { pathname: "/" },
  requestAnimationFrame: (callback) => callback(),
  setTimeout, clearTimeout,
  localStorage: { getItem: () => null },
};

const { state } = await import("../js/src/core/state.js");
const { getInitialPrimeKeys, getOverviewLikeHydrationKeys, isInitialOverviewReady, OVERVIEW_BULK_FOLLOWUP_DELAY_MS, syncEntities } = await import("../js/src/core/entity-sync.js");
const { getInstallationMonitoringModel } = await import("../js/src/core/installation-monitoring.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { handleViewAction } = await import("../js/src/features/view-actions.js");
await import("../js/src/features/storage-history.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const {
  getOverviewTrendCardsModel,
  getOverviewTrendChartModel,
  getOverviewTrendSeriesCurrentValue,
  getOverviewTrendSeriesValue,
  getVisibleOverviewTrendSeries,
  patchOverviewTrendCurrentValues,
  parseOverviewTrendRow,
  renderOverviewTrendCard,
  renderOverviewTrendLatestPill,
} = await import("../js/src/views/overview.js");

function entity(value) {
  return { value, state: String(value) };
}

function resetTrendFetch() {
  Object.assign(state, {
    entities: { trendHistoryEnabled: entity(true) },
    trendWindowHours: 24,
    trendHistoryFetchPromise: null,
    trendHistoryRequestHours: null,
    trendHistoryLastFetchAt: 0,
    trendHistoryRaw: "",
    trendHistoryError: "",
    trendHistorySignature: "",
    trendHistoryNowMs: Number.NaN,
  });
}

test("Diagnosis primes its own live fields without waiting for Overview readiness", () => {
  resetTrendFetch();
  const previousView = state.appView;
  state.appView = "diagnosis";
  try {
    assert.ok(isInitialOverviewReady());
    const initial = getInitialPrimeKeys();
    assert.deepEqual(initial, getOverviewLikeHydrationKeys("diagnosis", { includeBulk: true }));
    for (const key of [
      "strategyActiveCode", "strategySupplyTarget", "strategyRequestedPower", "phouseReq",
      "trendHistoryEnabled", "trendHistoryFlashEnabled", "installationTopology",
      "hp1Defrost", "hp2FourWay", "hp2WaterOut", "otbConnectionState",
    ]) {
      assert.ok(initial.includes(key), key);
    }
    for (const key of ["warmupStatus", "curveSupplyTarget", "hp1EvaporatorPressure", "lifetimeEnergyHistoryEnabled"]) {
      assert.ok(!initial.includes(key), key);
    }
  } finally {
    state.appView = previousView;
  }
});

test("new trend fields parse on the same timestamp and missing values stay missing", () => {
  const row = parseOverviewTrendRow("1000|8.1|32.4|19.5|20.0|500|700|2100|35.2|2800");
  assert.equal(row.t, 1000);
  assert.equal(row.supplyTarget, 35.2);
  assert.equal(row.phouseRequest, 2800);

  const unavailable = parseOverviewTrendRow("2000|8.1|32.4|19.5|20.0|500|700|2100|nan|nan");
  assert.ok(Number.isNaN(getOverviewTrendSeriesValue({ sampleKey: "supplyTarget" }, unavailable)));
  assert.ok(Number.isNaN(getOverviewTrendSeriesValue({ sampleKey: "phouseRequest" }, unavailable)));
  assert.ok(Number.isNaN(getOverviewTrendSeriesValue({ sampleKey: "supplyTarget" }, parseOverviewTrendRow("3000|8|32|19|20|500|700|2100"))));
});

test("new values remain available in every supported trend window", () => {
  const now = 1_800_000_000_000;
  state.trendHistoryNowMs = now;
  state.trendHistoryRaw = `${now - 60_000}|8.1|32.4|19.5|20.0|500|700|2100|35.2|2800`;
  for (const hours of [3, 12, 24, 72, 168, 336, 720]) {
    state.trendWindowHours = hours;
    const cards = getOverviewTrendCardsModel();
    assert.equal(cards.find((card) => card.id === "temperatures").samples[0].supplyTarget, 35.2);
    assert.equal(cards.find((card) => card.id === "power").samples[0].phouseRequest, 2800);
  }
  state.trendHistoryRaw = "";
  state.trendHistoryNowMs = Number.NaN;
});

test("current strategy values do not show a stale value from another strategy", () => {
  state.entities = {
    strategyActiveCode: entity(2),
    strategySupplyTarget: entity(35.2),
    phouseReq: entity(2800),
    strategyRequestedPower: entity(2800),
  };
  const temperatureCard = getOverviewTrendCardsModel().find((card) => card.id === "temperatures");
  const powerCard = getOverviewTrendCardsModel().find((card) => card.id === "power");
  const target = temperatureCard.series.find((series) => series.id === "supplyTarget");
  const request = powerCard.series.find((series) => series.id === "phouseRequest");

  assert.equal(getOverviewTrendSeriesCurrentValue(target, { supplyTarget: 34 }), 35.2);
  assert.ok(Number.isNaN(getOverviewTrendSeriesCurrentValue(request, { phouseRequest: 2800 })));
  state.entities.strategyActiveCode = entity(3);
  assert.equal(getOverviewTrendSeriesCurrentValue(request, { phouseRequest: 2800 }), 2800);
  assert.ok(Number.isNaN(getOverviewTrendSeriesCurrentValue(target, { supplyTarget: 34 })));
  delete state.entities.strategyRequestedPower;
  assert.ok(Number.isNaN(getOverviewTrendSeriesCurrentValue(request, { phouseRequest: 2800 })));
});

test("legend buttons hide a series from the chart while keeping it selectable", () => {
  const card = {
    id: "temperatures",
    tone: "orange",
    title: "Temperaturen",
    copy: "",
    windowHours: 24,
    samples: [],
    series: [
      { id: "outside", sampleKey: "outside", label: "Buiten", tone: "orange", decimals: 1, unit: " °C" },
      { id: "supplyTarget", sampleKey: "supplyTarget", label: "Stooklijndoel", pillLabel: "Stooklijndoel", tone: "violet", decimals: 1, unit: " °C" },
    ],
  };
  state.trendHiddenSeries["temperatures:supplyTarget"] = true;
  assert.deepEqual(getVisibleOverviewTrendSeries(card).map((series) => series.id), ["outside"]);
  const markup = renderOverviewTrendCard(card);
  assert.match(markup, /data-trend-series="supplyTarget"[^>]*aria-pressed="false"/);
  assert.match(markup, /aria-label="Stooklijndoel: —"[^>]*>\s*<span>Stooklijndoel<\/span>/);
  assert.doesNotMatch(markup, /data-oq-trend-hover-dot="supplyTarget"/);
  state.trendHiddenSeries = {};
});

test("heating curve target distinguishes inactive and missing values in both languages without hiding history", () => {
  const previousEntities = state.entities;
  try {
    for (const [locale, label, inactive] of [["nl", "Stooklijndoel", "n.v.t."], ["en", "Heating curve target", "N/A"]]) {
      setLocale(locale);
      const card = getOverviewTrendCardsModel().find((item) => item.id === "temperatures");
      const target = card.series.find((series) => series.id === "supplyTarget");
      const sample = { t: 1000, supplyTarget: 34 };
      assert.equal(target.pillLabel, label);
      assert.match(card.copy, /Power House/);
      for (const strategy of [0, 1, 3, 4]) {
        state.entities = { strategyActiveCode: entity(strategy), strategySupplyTarget: entity(35.2) };
        assert.ok(renderOverviewTrendLatestPill(target, sample).includes(`aria-label="${label}: ${inactive}"`));
        assert.ok(getVisibleOverviewTrendSeries(card).includes(target));
        assert.equal(getOverviewTrendSeriesValue(target, sample), 34);
      }
      for (const strategy of [undefined, "", "nan", 2]) {
        state.entities = strategy === undefined ? {} : { strategyActiveCode: entity(strategy) };
        assert.ok(renderOverviewTrendLatestPill(target, sample).includes(`aria-label="${label}: —"`));
      }
      state.entities = { strategyActiveCode: entity(2), strategySupplyTarget: entity(35.2) };
      assert.match(renderOverviewTrendLatestPill(target, sample), /35\.2\s+°C/);
    }
  } finally {
    state.entities = previousEntities;
    setLocale("nl");
  }
});

test("live strategy switches patch the target value and accessible label", () => {
  const previousEntities = state.entities;
  const valueElement = { textContent: "" };
  const attributes = new Map();
  const pill = {
    querySelector: () => valueElement,
    getAttribute: (name) => attributes.get(name),
    setAttribute: (name, value) => attributes.set(name, value),
  };
  const root = {
    querySelector: (selector) => selector === '[data-oq-trend-card="temperatures"]'
      ? { querySelector: (child) => child === '[data-oq-trend-current="supplyTarget"]' ? pill : null }
      : null,
  };
  try {
    for (const [strategy, target, expected] of [[2, 35.2, "35.2  °C"], [3, 35.2, "n.v.t."], [2, "nan", "—"], [2, 36, "36.0  °C"], ["", 36, "—"]]) {
      state.entities = { strategyActiveCode: entity(strategy), strategySupplyTarget: entity(target) };
      patchOverviewTrendCurrentValues(root);
      assert.equal(valueElement.textContent, expected);
      assert.equal(attributes.get("aria-label"), `Stooklijndoel: ${expected}`);
    }
  } finally {
    state.entities = previousEntities;
  }
});

test("legend toggle restores keyboard focus to the replacement button", () => {
  const previousDocument = globalThis.document;
  const previousRoot = state.root;
  const previousHiddenSeries = state.trendHiddenSeries;
  const button = { dataset: { trendCard: "temperatures", trendSeries: "supplyTarget" } };
  const focusCalls = [];
  const replacement = {
    dataset: button.dataset,
    focus: (options) => {
      focusCalls.push(options);
      globalThis.document.activeElement = replacement;
    },
  };
  try {
    globalThis.document = { activeElement: button };
    state.root = { querySelectorAll: () => [] };
    state.trendHiddenSeries = {};
    setRenderCallback(() => {
      state.root = { querySelectorAll: () => [replacement] };
      globalThis.document.activeElement = null;
    });

    assert.equal(handleViewAction("toggle-trend-series", button), true);
    assert.equal(state.trendHiddenSeries["temperatures:supplyTarget"], true);
    assert.equal(globalThis.document.activeElement, replacement);
    assert.deepEqual(focusCalls, [{ preventScroll: true }]);
  } finally {
    setRenderCallback(null);
    state.root = previousRoot;
    state.trendHiddenSeries = previousHiddenSeries;
    globalThis.document = previousDocument;
  }
});

test("live trend values also update the accessible button label", () => {
  state.entities = {
    strategyActiveCode: entity(3),
    strategyRequestedPower: entity(2800),
    phouseReq: entity(2800),
  };
  const request = getOverviewTrendCardsModel().find((card) => card.id === "power").series.find((series) => series.id === "phouseRequest");
  const valueElement = { textContent: "—" };
  const attributes = new Map([["aria-label", `${request.label}: —`]]);
  const pill = {
    querySelector: (selector) => selector === "strong" ? valueElement : null,
    getAttribute: (name) => attributes.get(name),
    setAttribute: (name, value) => attributes.set(name, value),
  };
  const root = {
    querySelector: (selector) => selector === '[data-oq-trend-card="power"]'
      ? { querySelector: (childSelector) => childSelector === '[data-oq-trend-current="phouseRequest"]' ? pill : null }
      : null,
  };

  patchOverviewTrendCurrentValues(root);
  assert.equal(attributes.get("aria-label"), `${request.label}: ${valueElement.textContent}`);
  const firstValue = valueElement.textContent;
  state.entities.phouseReq = entity(3100);
  patchOverviewTrendCurrentValues(root);
  assert.equal(attributes.get("aria-label"), `${request.label}: ${valueElement.textContent}`);
  assert.notEqual(valueElement.textContent, firstValue);
});

test("trend axis labels stay inside the drawn range and never overlap", () => {
  const series = [{ id: "flow", sampleKey: "flow", label: "Flow", tone: "sky", decimals: 0, unit: " L/h" }];
  const samples = [960, 820, 560, 520, 700, 940].map((flow, index) => ({ t: index * 3600000, flow }));
  const model = getOverviewTrendChartModel(samples, series, { windowHours: 24, mockData: true });
  const labels = model.yAxisLabels.map((label) => ({ value: Number(label.text), y: label.y }));
  assert.ok(labels.length >= 2);
  // A label clamped onto the plot edge breaks the linear value-to-position mapping.
  const pixelsPerUnit = (labels[0].y - labels[1].y) / (labels[1].value - labels[0].value);
  for (const label of labels.slice(2)) {
    assert.ok(Math.abs((labels[0].y - label.y) / (label.value - labels[0].value) - pixelsPerUnit) < 0.001, `label ${label.value} is not on the axis scale`);
  }
});

test("Diagnosis polls live chart values and header warnings without marking Overview's bulk poll complete", async t => {
  resetTrendFetch();
  const now = 1_800_000_000_000;
  t.mock.method(Date, "now", () => now);
  Object.assign(state, {
    appView: "diagnosis", nativeOpen: false, loadingEntities: false, systemModal: "",
    lastBulkEntitySyncAt: 0, lastStaticEntitySyncAt: now, lastEntitySyncSuccessAt: now,
    overviewMetadataHydrated: false, entitySyncFailureCount: 0,
  });
  const readings = {
    setupComplete: true, trendHistoryEnabled: true, installationTopology: "duo",
    controlModeLabel: "CM2", strategyActiveCode: 2, strategySupplyTarget: 36,
    totalCop: 4.5, hp1Mode: "Heating", hp1Freq: 34, hp1Defrost: false, hp1FourWay: false,
    hp2Mode: "Standby", hp2Freq: 0, hp2Defrost: false, hp2FourWay: false,
    lowflowFaultActive: true,
  };
  const routes = new Set();
  t.mock.method(globalThis, "fetch", async (url, options) => {
    routes.add(url);
    if (url === "/trends/history?hours=24") return new Response(`@now|${now}\n${now - 1000}|8|32|19|20|500|700|2100`);
    assert.equal(url, "/openquatt/entities");
    const keys = new URLSearchParams(options.body).get("entities").split("\n").map(row => row.split("\t")[0]);
    return Response.json({ ok: true, entities: Object.fromEntries(keys.map(key => [key, entity(readings[key] ?? 0)])) });
  });

  await syncEntities({ forceBulk: true });

  assert.deepEqual([...routes], ["/openquatt/entities", "/trends/history?hours=24"]);
  assert.equal(state.overviewMetadataHydrated, false);
  assert.equal(state.lastBulkEntitySyncAt, 0);
  assert.equal(state.entitySyncFailureCount, 0);
  const cards = getOverviewTrendCardsModel();
  const cop = cards.find(card => card.id === "rendement");
  const temperatures = cards.find(card => card.id === "temperatures");
  assert.equal(getOverviewTrendSeriesCurrentValue(cop.series[0], cop.samples[0]), 4.5);
  assert.equal(getOverviewTrendSeriesCurrentValue(temperatures.series.find(series => series.id === "supplyTarget")), 36);
  assert.ok(getInstallationMonitoringModel().problems.some(problem => problem.key === "lowflowFaultActive"));

  const delays = [];
  t.mock.method(window, "setTimeout", (_, delay) => delays.push(delay));
  await syncEntities({ forceFast: true });
  assert.ok(delays.includes(0), "the fast navigation path still schedules history");
  assert.ok(!delays.includes(OVERVIEW_BULK_FOLLOWUP_DELAY_MS), "no second entity poll is scheduled");
});
