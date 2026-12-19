import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };

const { state } = await import("../js/src/core/state.js");
const {
  createEnergyHistoryBucket,
  getEnergyHistoryBucketTooltip,
  getEnergyHistoryHeatingInputWh,
  getEnergyHistoryEfficiencyStat,
  getEnergyHistoryPeriodControlModel,
  getEnergyHistoryCalendarBuckets,
  getEnergyHistoryRecords,
  getEnergyHistoryPanelModel,
  renderEnergyHistoryPanel,
  getEnergyHistoryRenderSignature,
  getEnergyHistorySummary,
  getEnergyHistorySummaryRecords,
  mergeEnergyHistoryRecordIntoBucket,
  parseEnergyHistoryHourLine,
  renderOverviewEnergyColumn,
  renderOverviewEnergyRow,
  renderEnergyHistoryPeriodControl,
} = await import("../js/src/views/energy.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");
const { OVERVIEW_ENERGY_COLUMN_CONFIGS } = await import("../js/src/core/config.js");
const { getEnergyViewEntityKeys } = await import("../js/src/core/entity-sync.js");

test("next period is disabled at the latest period and enabled for earlier periods", () => {
  const previousSelection = state.energyHistoryPeriodSelection;
  const previousLocale = getLocale();
  const records = [{ dateKey: 20240101 }, { dateKey: 20261011 }];

  try {
    for (const locale of ["nl", "en"]) {
      setLocale(locale, { persist: false, notify: false });
      for (const view of ["day", "week", "month", "year"]) {
        state.energyHistoryPeriodSelection = {};
        const latest = getEnergyHistoryPeriodControlModel(records, view);
        const selections = [latest.maxValue, latest.minValue, latest.maxValue];
        for (const selectedValue of selections) {
          state.energyHistoryPeriodSelection = { [view]: selectedValue };
          const model = getEnergyHistoryPeriodControlModel(records, view);
          const markup = renderEnergyHistoryPeriodControl(model);
          const nextButton = markup.match(/<button\b[^>]*data-energy-history-direction="1"[^>]*>/)?.[0];
          assert.ok(nextButton, `${locale}/${view}: next button exists`);
          assert.equal(/\bdisabled\b/.test(nextButton), selectedValue === latest.maxValue,
            `${locale}/${view}/${selectedValue}: next button state`);
        }
      }
    }
  } finally {
    state.energyHistoryPeriodSelection = previousSelection;
    setLocale(previousLocale, { persist: false, notify: false });
  }
});

test("Cumulatief bevat de energieteller-reset en hydrateert de knop", () => {
  const previousEntities = state.entities;
  state.entities = {
    heatingElectricalEnergyCumulative: { value: 469.5, state: "469.5", uom: "kWh" },
    resetCumulativeEnergyCounters: { value: "", state: "" },
  };

  try {
    const cumulativeColumn = OVERVIEW_ENERGY_COLUMN_CONFIGS.find((column) => column.labelKey === "energy.colCumulative");
    const markup = renderOverviewEnergyColumn(cumulativeColumn);
    assert.match(markup, /data-oq-action="open-energy-counter-reset-confirm"/);
    assert.match(markup, /Tellers resetten/);
    assert.ok(getEnergyViewEntityKeys().includes("resetCumulativeEnergyCounters"));
  } finally {
    state.entities = previousEntities;
  }
});

test("live EER respects unavailable firmware measurements", () => {
  const previousEntities = state.entities;
  state.entities = {
    totalCoolingPower: { value: 2400, state: "2400 W" },
    totalPower: { value: 12, state: "12 W" },
    coolingPowerInput: { state: "NA" },
    totalEer: { state: "NA" },
  };
  const renderEer = () => renderOverviewEnergyRow(["energy.rowCopEer", "totalEer"]);
  try {
    assert.match(renderEer(), /<strong>NA<[/]strong>/);
    state.entities.coolingPowerInput = { value: 600, state: "600 W" };
    assert.match(renderEer(), /<strong>NA<[/]strong>/);
    delete state.entities.totalEer;
    assert.match(renderEer(), /<strong>4[,.]0<[/]strong>/);
    state.entities.coolingPowerInput = { state: "NA" };
    assert.equal(renderEer(), "");
    delete state.entities.coolingPowerInput;
    assert.equal(renderEer(), "");
  } finally {
    state.entities = previousEntities;
  }
});

test("energy history tooltip exposes the inputs used by COP and EER", () => {
  const tooltip = getEnergyHistoryBucketTooltip({
    label: "Zo",
    dateKey: 20260712,
    electricalInputWh: 4879,
    heatingInputWh: 0,
    coolingInputWh: 4252,
    heatpumpHeatOutputWh: 0,
    heatpumpCoolingOutputWh: 21025,
    boilerHeatOutputWh: 0,
  });

  assert.doesNotMatch(tooltip, /Elektrisch totaal|Elektrisch voor COP/);
  assert.match(tooltip, /Elektrisch verwarmen: 627 Wh/);
  assert.match(tooltip, /Elektrisch koelen: 4,3 kWh/);
  assert.match(tooltip, /EER koelen: 4,94/);
  assert.doesNotMatch(tooltip, /Output \/ elektrisch/);
});

test("stored heating COP includes pump and standby electricity in both locales", () => {
  const previousLocale = getLocale();
  const record = parseEnergyHistoryHourLine("@hour|1|20261019|6|310|275|0|2320|0|0|2320");
  const original = { ...record };
  try {
    for (const locale of ["nl", "en"]) {
      setLocale(locale, { persist: false, notify: false });
      const tooltip = getEnergyHistoryBucketTooltip(record);
      const summary = getEnergyHistorySummary([record]);
      assert.equal(getEnergyHistoryHeatingInputWh(record), 310);
      assert.equal(summary.heatingInputWh, 310);
      assert.equal(getEnergyHistoryEfficiencyStat(summary).value, locale === "nl" ? "7,48" : "7.48");
      assert.match(tooltip, locale === "nl"
        ? /Elektrisch verwarmen: 310 Wh/
        : /Electricity used for heating: 310 Wh/);
      assert.match(tooltip, locale === "nl" ? /COP verwarmen: 7,48/ : /COP heating: 7.48/);
    }
    assert.deepEqual(record, original);
  } finally {
    setLocale(previousLocale, { persist: false, notify: false });
  }
});

test("mixed periods exclude cooling input and weight COP by all remaining electricity", () => {
  const records = [
    { electricalInputWh: 310, heatingInputWh: 275, coolingInputWh: 0, heatpumpHeatOutputWh: 2320 },
    { electricalInputWh: 1035, heatingInputWh: 0, coolingInputWh: 1000, heatpumpHeatOutputWh: 0, heatpumpCoolingOutputWh: 4000 },
    { electricalInputWh: 35, heatingInputWh: 0, coolingInputWh: 0, heatpumpHeatOutputWh: 0 },
  ];
  const summary = getEnergyHistorySummary(records);
  assert.equal(summary.heatingInputWh, 380);
  assert.deepEqual(getEnergyHistoryEfficiencyStat(summary), { label: "COP / EER", value: "6,11 / 4,00" });
  const bucket = createEnergyHistoryBucket({ dateKey: 20261019 });
  records.forEach((record) => mergeEnergyHistoryRecordIntoBucket(bucket, record));
  assert.equal(getEnergyHistoryHeatingInputWh(bucket), 380);
  assert.match(getEnergyHistoryBucketTooltip(bucket), /COP verwarmen: 6,11/);
  assert.equal(getEnergyHistorySummary([bucket]).heatingInputWh, 380);
});

test("missing or inconsistent COP input remains unavailable after aggregation", () => {
  for (const record of [
    { electricalInputWh: 310 },
    { electricalInputWh: null, coolingInputWh: 0 },
    { electricalInputWh: 310, coolingInputWh: null },
    { electricalInputWh: 310, coolingInputWh: NaN },
    { electricalInputWh: Infinity, coolingInputWh: 0 },
    { electricalInputWh: -1, coolingInputWh: 0 },
    { electricalInputWh: 310, coolingInputWh: -1 },
    { electricalInputWh: 310, coolingInputWh: 311 },
  ]) {
    assert.ok(Number.isNaN(getEnergyHistoryHeatingInputWh(record)));
    const bucket = createEnergyHistoryBucket({ dateKey: 20261019 });
    mergeEnergyHistoryRecordIntoBucket(bucket, { ...record, heatpumpHeatOutputWh: 2320 });
    // A later valid record must not conceal a missing or negative denominator.
    mergeEnergyHistoryRecordIntoBucket(bucket, { electricalInputWh: 1000, coolingInputWh: 0 });
    assert.ok(Number.isNaN(getEnergyHistoryHeatingInputWh(bucket)));
    assert.equal(getEnergyHistoryEfficiencyStat(getEnergyHistorySummary([bucket])).value, "—");
  }
  const coolingOnly = { electricalInputWh: 1000, coolingInputWh: 1000, heatpumpHeatOutputWh: 0 };
  assert.equal(getEnergyHistoryHeatingInputWh(coolingOnly), 0);
  assert.equal(getEnergyHistoryEfficiencyStat(getEnergyHistorySummary([coolingOnly])).value, "—");
});

test("day summary uses the authoritative day record instead of partial hour buckets", () => {
  const dayRecord = { dateKey: 20260712, electricalInputWh: 4879, heatpumpCoolingOutputWh: 21025 };
  const hourBuckets = [{ dateKey: 20260712, electricalInputWh: 4400, heatpumpCoolingOutputWh: 19000 }];

  assert.deepEqual(getEnergyHistorySummaryRecords([dayRecord], hourBuckets, "day", "20260712"), [dayRecord]);
  assert.deepEqual(getEnergyHistorySummaryRecords([dayRecord], hourBuckets, "week", "20260706"), hourBuckets);
});

test("unknown cooling electricity cannot inflate the EER of a mixed history period", () => {
  const records = [
    { electricalInputWh: 1000, coolingInputWh: null, heatpumpCoolingOutputWh: 4000 },
    { electricalInputWh: 1000, coolingInputWh: 1000, heatpumpCoolingOutputWh: 4000 },
  ];
  const bucket = createEnergyHistoryBucket({ dateKey: 20261019 });
  records.forEach((record) => mergeEnergyHistoryRecordIntoBucket(bucket, record));
  assert.ok(Number.isNaN(bucket.coolingInputWh));
  assert.equal(getEnergyHistoryEfficiencyStat(getEnergyHistorySummary(records)).value, "—");
  assert.equal(getEnergyHistoryEfficiencyStat(getEnergyHistorySummary([bucket])).value, "—");
  assert.match(getEnergyHistoryBucketTooltip(bucket), /Elektrisch koelen: —/);
});

test("only the marked hour tooltip identifies recovered energy", () => {
  const previousLocale = getLocale();
  const previousRaw = state.energyHistoryRaw;
  state.energyHistoryRaw = [
    "@hour|3|20261114|18|18600|18600|0|50300|0|0|50300|1",
    "@hour|4|20261114|19|1200|1200|0|3100|0|0|3100|0",
    "@hour|5|20261114|20|1100|1100|0|3000|0|0|3000",
  ].join("\n");

  try {
    setLocale("nl", { persist: false });
    const { buckets } = getEnergyHistoryCalendarBuckets([], "day", { selectedValue: "20261114" });
    assert.match(getEnergyHistoryBucketTooltip(buckets[18]), /Bevat herstelde energie zonder uurdetail/);
    assert.match(getEnergyHistoryBucketTooltip(buckets[18]), /Elektrisch verwarmen: 18,6 kWh/);
    assert.doesNotMatch(getEnergyHistoryBucketTooltip(buckets[19]), /herstelde energie/);
    assert.doesNotMatch(getEnergyHistoryBucketTooltip(buckets[20]), /herstelde energie/);

    setLocale("en", { persist: false });
    assert.match(getEnergyHistoryBucketTooltip(buckets[18]), /Includes recovered energy without hourly detail/);
  } finally {
    setLocale(previousLocale, { persist: false });
    state.energyHistoryRaw = previousRaw;
  }
});

test("current history record stays authoritative while live energy entities load", () => {
  const previousEntities = state.entities;
  const previousRaw = state.energyHistoryRaw;
  state.entities = {
    electricalEnergyDaily: { value: "" },
    coolingElectricalEnergyDaily: { value: 5.052 },
    heatpumpCoolingEnergyDaily: { value: 25.314 },
  };
  state.energyHistoryRaw = "@current|20260714|5131|0|5048|0|25289|0|0";

  try {
    const record = getEnergyHistoryRecords().find((item) => item.dateKey === 20260714);
    assert.equal(record?.electricalInputWh, 5131);
    assert.equal(record?.coolingInputWh, 5048);
    assert.equal(record?.heatpumpCoolingOutputWh, 25289);
  } finally {
    state.entities = previousEntities;
    state.energyHistoryRaw = previousRaw;
  }
});

test("energy history render signature tracks day summary changes", () => {
  const model = {
    activeView: "day",
    periodControl: { view: "day", selectedValue: "20260714", minValue: "20260714", maxValue: "20260714" },
    records: [{ dateKey: 20260714 }],
    buckets: [{ dateKey: 20260714, electricalInputWh: 5131 }],
    summary: { electricalInputWh: 0, coolingOutputWh: 25289 },
  };
  const before = getEnergyHistoryRenderSignature(model);
  const after = getEnergyHistoryRenderSignature({
    ...model,
    summary: { ...model.summary, electricalInputWh: 5131 },
  });

  assert.notEqual(before, after);
});


test("calendar buckets sum real daily costs before rendering the restored euro view", () => {
  const previous = { raw: state.energyHistoryRaw, view: state.energyHistoryView, mode: state.energyHistoryCostMode,
    selection: state.energyHistoryPeriodSelection };
  try {
    state.energyHistoryRaw = [20260101, 20260107, 20260108].map((date, index) => {
      const sequence = index + 1;
      return `${sequence}|${date}|0|1000|1000|0|2000|0|0|2000\n@cost|${sequence}|${date}|${sequence * 1e12}|0|0|0|0|0|1`;
    }).concat("@bounds|3|20260101|20260108").join("\n");
    state.energyHistoryPeriodSelection = { year: "2026", day: "20260107" };
    state.energyHistoryCostMode = true;
    for (const view of ["year", "all"]) {
      state.energyHistoryView = view;
      const model = getEnergyHistoryPanelModel();
      assert.equal(model.costSummary.electricity, 6);
      assert.equal(model.costBuckets[0].electricity, 6);
      const html = renderEnergyHistoryPanel(model);
      assert.match(html, /data-energy-unit="eur" aria-pressed="true"/);
      assert.match(html, /data-oq-energy-history-cost/);
      assert.match(html, /€[^0-9]*6[,.]00/);
    }
    state.energyHistoryCostMode = false;
    const kwh = renderEnergyHistoryPanel();
    assert.match(kwh, /data-energy-unit="kwh" aria-pressed="true"/);
    assert.doesNotMatch(kwh, /data-oq-energy-history-cost/);
    state.energyHistoryCostMode = true;
    state.energyHistoryView = "day";
    const day = getEnergyHistoryPanelModel();
    assert.equal(day.costSummary.electricity, 2);
    assert.ok(day.costBuckets.every(row => row.electricity === null && row.gas === null));
    assert.doesNotMatch(renderEnergyHistoryPanel(day), /data-oq-energy-history-cost/);
    state.energyHistoryRaw += "\n@hour|5|20260107|2|10|10|0|20|0|0|20|0|-325|0|3";
    const detailed = getEnergyHistoryPanelModel();
    assert.equal(detailed.costBuckets.length, 24);
    assert.equal(detailed.costBuckets[2].electricity, -0.325);
    assert.equal(detailed.costBuckets[2].gas, 0);
    assert.equal(detailed.costBuckets[3].gas, null);
    assert.equal(detailed.costSummary.electricity, 2);
    assert.match(renderEnergyHistoryPanel(detailed), /data-oq-energy-history-cost/);

  } finally {
    state.energyHistoryRaw = previous.raw;
    state.energyHistoryView = previous.view;
    state.energyHistoryCostMode = previous.mode;
    state.energyHistoryPeriodSelection = previous.selection;
  }
});

test("1.6 kWh of booked boiler heat shows a €0.27 day total and the gas bar at 06:00", () => {
  const keys = ["energyHistoryRaw", "energyHistoryView", "energyHistoryCostMode", "energyHistoryPeriodSelection"];
  const previous = Object.fromEntries(keys.map(key => [key, state[key]]));
  const previousLocale = getLocale();
  try {
    setLocale("nl", { persist: false, notify: false });
    Object.assign(state, {
      energyHistoryRaw: [
        "@current|20261114|0|0|0|0|0|1600|1600",
        "@hour|1|20261114|6|0|0|0|0|0|1600|1600|0|0|273|43",
        "@cost|1|20261114|0|273037500000|0|0|0|182025|43",
      ].join("\n"),
      energyHistoryView: "day",
      energyHistoryCostMode: true,
      energyHistoryPeriodSelection: { day: "20261114" },
    });
    const panel = getEnergyHistoryPanelModel();
    assert.equal(panel.costSummary.gas, 0.2730375);
    assert.equal(panel.costBuckets[6].gas, 0.273);
    assert.ok(panel.costBuckets.every((row, i) => i === 6 || row.gas === null));
    const rendered = renderEnergyHistoryPanel(panel);
    assert.match(rendered, /Gaskosten<\/p>\s*<strong class="oq-stat-value">€\s*0,27<\/strong>/);
    assert.match(rendered, /06:00 - 07:00[^"]*Gaskosten €\s*0,273/);
    assert.match(rendered, /class="oq-energy-history-bar oq-energy-history-bar--boiler"/);
  } finally {
    Object.assign(state, previous);
    setLocale(previousLocale, { persist: false, notify: false });
  }
});

test("Prijsopbouw telt dezelfde dag één keer, houdt uurkosten origineel en sluit verouderde gegevens uit", t => {
  const keys = ["energyHistoryRaw", "energyHistoryView", "energyHistoryCostMode", "energyHistoryPeriodSelection"];
  const previous = Object.fromEntries(keys.map(key => [key, state[key]]));
  const previousLocale = getLocale();
  t.after(() => {
    Object.assign(state, previous);
    setLocale(previousLocale, { persist: false, notify: false });
  });
  setLocale("nl", { persist: false, notify: false });
  const day = "8|20261214|0|10000|10000|0|20000|0|0|20000";
  Object.assign(state, {
    energyHistoryRaw: [day, "@cost|8|20261214|1500000000000|0|4000000|0|0|0|1",
      "@hour|8|20261214|6|6000|6000|0|12000|0|0|12000|0|1500|0|1", "@bounds|1|20261214|20261214"].join("\n"),
    energyHistoryView: "day", energyHistoryCostMode: true,
    energyHistoryPeriodSelection: { day: "20261214", month: "202612", year: "2026" },
  });
  const electricity = { sequence: 8, rate: 300000, pico: "1200000000000", estimated: false, replace: false };
  const costs = { revision: 1, days: new Map([[20261214, { electricity }]]), pending: false, unavailable: false };
  const model = getEnergyHistoryPanelModel(costs);
  assert.equal(model.costSummary.electricity, 2.7);
  assert.equal(model.costBuckets[6].electricity, 1.5);
  assert.equal(model.costSummary.prices.electricity.average, 0.25);
  const html = renderEnergyHistoryPanel(model);
  assert.match(html, /€\s*2,70/);
  assert.doesNotMatch(html, /gemiddeld €\s*0,25\/kWh|Aangevuld met €\s*0,30\/kWh/);
  assert.match(html, /oorspronkelijke uurkosten/);
  assert.doesNotMatch(html, /geen betrouwbaar uur/);
  const signature = getEnergyHistoryRenderSignature(model);
  assert.notEqual(getEnergyHistoryRenderSignature(getEnergyHistoryPanelModel({ ...costs, revision: 2 })), signature);
  for (const flags of [{ pending: true }, { unavailable: true }]) {
    const fallback = getEnergyHistoryPanelModel({ ...costs, ...flags });
    assert.equal(fallback.costSummary.electricity, 1.5);
    assert.doesNotMatch(renderEnergyHistoryPanel(fallback), /Aangevuld met/);
    assert.notEqual(getEnergyHistoryRenderSignature(fallback), signature);
  }
  electricity.sequence = 9;
  assert.equal(getEnergyHistoryPanelModel(costs).costSummary.electricity, 1.5);
  electricity.sequence = 8;
  electricity.replace = true;
  electricity.pico = "3000000000000";
  electricity.estimated = true;
  for (const view of ["month", "year", "all"]) {
    state.energyHistoryView = view;
    const updated = getEnergyHistoryPanelModel(costs);
    assert.equal(updated.costSummary.electricity, 3);
    assert.equal(updated.costBuckets.find(row => row.electricity !== null).electricity, 3);
    const chart = renderEnergyHistoryPanel(updated);
    if (view === "month") {
      assert.match(chart, /data-oq-energy-history-tip="[^"]*Herberekend met €\s*0,30\/kWh[^"]*Schatting/);
    } else {
      assert.doesNotMatch(chart, /Herberekend met|Schatting/);
    }
    assert.doesNotMatch(chart, /gemiddeld €\s*0,25/);
  }
  state.energyHistoryRaw = day + "\n@bounds|1|20261214|20261214";
  const legacy = getEnergyHistoryPanelModel(costs);
  assert.equal(legacy.costSummary.electricity, 3);
  assert.equal(legacy.costMode, true);
  assert.equal(getEnergyHistoryPanelModel({ ...costs, days: new Map() }).costAvailable, false);
});
