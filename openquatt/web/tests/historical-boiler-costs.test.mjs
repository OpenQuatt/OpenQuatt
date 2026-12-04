import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { location: { pathname: "/" }, setTimeout, clearTimeout };

const { parseBoilerCostPeriod, planHistoricalBoilerCosts } = await import("../js/src/features/historical-boiler-costs.js");
const { formatBoilerQuantity, getBoilerCostRecords } = await import("../js/src/core/boiler-cost-history.js");
const { renderBoilerCostStats } = await import("../js/src/views/energy-costs.js");
const { parseHistoricalPricesDraft, parseTariffBackfillDraft, planHistoricalPrices,
  refreshHistoricalPriceAvailability, renderHistoricalPrices, selectTariffBackfillTargets } =
  await import("../js/src/features/energy-history-backfill.js");
const { parseEnergyHistoryImportPayload } = await import("../js/src/features/storage-history.js");
const { state } = await import("../js/src/core/state.js");
const { renderResultsView } = await import("../js/src/views/energy.js");

const today = 20261204;
const draft = { from: "2026-11-25", to: "2026-11-30", rate: "1.517" };
const fixture = mode => [
  "@csrf|test.0",
  `@boiler_archive|1|2047|1|20261130|20261130|8790|1000|${mode}`,
  "1|20261125|0|600|600|0|2000|0|8790|3600|130|-2147483648|0",
  "2|20261126|0|540|540|0|1750|0|0|1750",
  "3|20261127|1|540|540|0|1750|0|2100|1750",
  "4|20261129|0|540|540|0|1750|0|-1|1750",
  "5|20261130|0|540|540|0|1750|0|2620|1750",
  "@boiler_day|20261130|2620|1517",
].join("\n");

test("preview derives gas from positive closed-day boiler heat and explains exactly which dates are skipped", () => {
  const period = parseBoilerCostPeriod(draft, today);
  const plan = planHistoricalBoilerCosts(fixture(1), period, 1);
  assert.deepEqual(plan.targets, [{ dateKey: 20261125, sequence: 1, reason: "", quantity: 1, costMilli: 1517 }]);
  assert.deepEqual(plan.days.map(day => day.reason), ["", "missing", "missing", "missing", "missing", "already"]);
  assert.throws(() => planHistoricalBoilerCosts(fixture(1), period, 2));
  assert.throws(() => planHistoricalBoilerCosts(fixture(0), period, 0));
  assert.throws(() => parseBoilerCostPeriod({ ...draft, to: "2026-12-04" }, today));
  assert.throws(() => parseBoilerCostPeriod({ ...draft, from: "2026-02-29" }, today));
  assert.throws(() => parseBoilerCostPeriod({ ...draft, rate: "32,767" }, today));
  assert.throws(() => parseBoilerCostPeriod({ ...draft, rate: "" }, today));
  assert.equal(parseBoilerCostPeriod({ ...draft, rate: "0" }, today).rate, 0);
});

test("electric boiler uses a source-specific estimate and electricity backfill still selects independently", () => {
  const period = parseBoilerCostPeriod({ ...draft, rate: "0.255" }, today);
  const plan = planHistoricalBoilerCosts(fixture(2), period, 2);
  assert.equal(plan.rateCode, 2 ** 31 + 255);
  assert.equal(plan.days.at(-1).reason, "sourceConflictDay");
  assert.ok(!plan.targets.some(day => day.dateKey === 20261130));
  assert.equal(plan.targets[0].quantity, 8.79);
  assert.equal(plan.targets[0].costMilli, 2241);
  const range = parseTariffBackfillDraft({ ...draft, electricity: "0.255" }, today);
  assert.deepEqual(selectTariffBackfillTargets(fixture(2), range).map(day => day.sequence), [2, 3, 4, 5]);
  const rendered = renderBoilerCostStats([{ heatWh: 8790, electric: true, rate: 255 }], plan.archive);
  assert.match(rendered, /e-cv|electric boiler/i);
  assert.match(rendered, /2[,.]24/);
  assert.match(rendered, /8[,.]79 kWh/);
});

test("one historical price range previews only the requested sources and preserves existing costs", () => {
  const raw = "@fixed_backfill|1\n" + fixture(1);
  const range = { from: draft.from, to: draft.to };
  const options = { electricity: true, mode: 1 };
  for (const [rates, sources] of [
    [{ electricity: "0" }, ["electricityTariffs.electricity"]],
    [{ gas: "1.517" }, ["boilerHistory.gas"]],
    [{ electricity: "0.255", gas: "1.517" }, ["electricityTariffs.electricity", "boilerHistory.gas"]],
  ]) {
    const selected = planHistoricalPrices(raw, parseHistoricalPricesDraft({ ...range, ...rates }, today, options));
    assert.deepEqual(selected.map(item => item.label), sources);
    assert.deepEqual(selected.map(item => item.targets.map(row => row.dateKey)),
      sources.map(source => source === "boilerHistory.gas" ? [20261125] : [20261126, 20261127, 20261129, 20261130]));
  }
  const both = parseHistoricalPricesDraft({ ...range, electricity: "0.255", gas: "1.517" }, today, options);
  const switched = planHistoricalPrices("@fixed_backfill|1\n" + fixture(2), both);
  assert.ok(switched[0].targets.length);
  assert.ok(switched[1].error);
  assert.throws(() => parseHistoricalPricesDraft(range, today, options));
  assert.throws(() => parseHistoricalPricesDraft({ ...range, gas: "1.517" }, today, { ...options, mode: 2 }));
  const electric = parseHistoricalPricesDraft({ ...range, electricity: "0.255" }, today, { ...options, mode: 2 });
  const estimates = planHistoricalPrices("@fixed_backfill|1\n" + fixture(2), electric);
  assert.equal(estimates[1].label, "boilerHistory.electric");
  assert.equal(estimates[1].days.at(-1).reason, "sourceConflictDay");
  assert.equal(estimates[1].rateCode, 2 ** 31 + 255);
  const longRange = parseHistoricalPricesDraft({ ...range, from: "2025-11-24", electricity: "0.255" },
    today, { ...options, mode: 2 });
  const longEstimates = planHistoricalPrices(raw, longRange);
  assert.equal(longEstimates[0].targets.length, 4);
  assert.ok(longEstimates[1].error);
});

test("tariffs load archive capabilities asynchronously and leave Resultaten history untouched", async (t) => {
  const previous = { appView: state.appView, settingsGroup: state.settingsGroup,
    root: state.root, energyHistoryRaw: state.energyHistoryRaw };
  t.after(() => Object.assign(state, previous));
  state.appView = "settings";
  state.settingsGroup = "tariffs";
  state.energyHistoryRaw = fixture(1);
  const mount = { querySelector: () => null, innerHTML: "" };
  state.root = { querySelector: selector => selector === "[data-oq-history-prices-mount]" ? mount : null };
  const deferred = Promise.withResolvers();
  const request = t.mock.method(globalThis, "fetch", () => deferred.promise);
  assert.equal(renderHistoricalPrices(), "");
  const loading = refreshHistoricalPriceAvailability();
  await refreshHistoricalPriceAvailability();
  assert.equal(request.mock.callCount(), 1);
  assert.equal(request.mock.calls[0].arguments[0], "/energy/history?meta=1&costs=1");
  state.appView = "results";
  deferred.resolve(new Response("@fixed_backfill|1\n" + fixture(2)));
  await loading;
  assert.equal(mount.innerHTML, "");
  assert.doesNotMatch(renderResultsView(), /data-oq-history-prices/);

  state.appView = "settings";
  request.mock.mockImplementation(async () => new Response("@fixed_backfill|1\n" + fixture(1)));
  await refreshHistoricalPriceAvailability();
  assert.match(mount.innerHTML, /data-oq-history-price-field="electricity"/);
  assert.match(mount.innerHTML, /data-oq-history-price-field="gas"/);
  state.settingsGroup = "installation";
  await refreshHistoricalPriceAvailability();
  state.settingsGroup = "tariffs";
  request.mock.mockImplementation(async () => new Response("@fixed_backfill|1\n" + fixture(2)));
  await refreshHistoricalPriceAvailability();
  assert.match(mount.innerHTML, /data-oq-history-price-field="electricity"/);
  assert.doesNotMatch(mount.innerHTML, /data-oq-history-price-field="gas"/);
  assert.equal(state.energyHistoryRaw, fixture(1));
});

test("archive import understands separate versioned boiler snapshots and old electricity history", () => {
  const gas = { date_key: 20261125, boiler_heat_wh: 8790, rate_code: 1517 };
  const electric = { date_key: 20261130, boiler_heat_wh: 6000, rate_code: 2 ** 31 + 219 };
  const old = { days: [{ date: "2026-11-25", electrical_input_wh: 1200, heatpump_heat_output_wh: 3600, boiler_heat_output_wh: 8790 }] };
  const combined = parseEnergyHistoryImportPayload("backup.json", JSON.stringify({
    ...old, boiler_cost_model: 1, boiler_cost_days: [gas, electric, gas],
  }));
  assert.equal(combined.records.length, 1);
  assert.equal(combined.boilerRecords[0].heatWh, 8790);
  assert.equal(combined.boilerRecords[1].electric, true);
  assert.equal(combined.duplicates, 1);
  const mixedDay = { ...gas, rate_code: electric.rate_code };
  for (const ambiguous of [[gas, mixedDay], [mixedDay, gas]]) {
    const recovered = parseEnergyHistoryImportPayload("overlap.json", JSON.stringify({
      ...old, boiler_cost_model: 1, boiler_cost_days: [...ambiguous, electric],
    }));
    assert.equal(recovered.boilerSourceConflicts, 1);
    assert.deepEqual(recovered.boilerRecords.map(row => row.dateKey), [electric.date_key]);
    assert.equal(recovered.records.length, 1);
  }
  const onlyConflict = parseEnergyHistoryImportPayload("overlap.json", JSON.stringify({
    boiler_cost_model: 1, boiler_cost_days: [gas, mixedDay],
  }));
  assert.equal(onlyConflict.boilerSourceConflicts, 1);
  assert.deepEqual(onlyConflict.boilerRecords, []);
  assert.equal(parseEnergyHistoryImportPayload("old.json", JSON.stringify(old)).boilerRecords.length, 0);
  assert.throws(() => parseEnergyHistoryImportPayload("unsupported.json", JSON.stringify({
    boiler_cost_model: 2, boiler_cost_days: [gas],
  })));
  assert.throws(() => parseEnergyHistoryImportPayload("conflict.json", JSON.stringify({
    boiler_cost_model: 1, boiler_cost_days: [gas, { ...gas, rate_code: 0 }],
  })));
});

test("gas shows rounded volume and cost together, while a boiler change shows dated periods", () => {
  const raw = [
    "@boiler_day|20261125|8790|1517",
    "@boiler_day|20261125|8790|2147483903",
    "@boiler_day|20261206|8790|1500",
    "@boiler_day|20261202|6000|2147483903",
  ].join("\n");
  const rows = [...getBoilerCostRecords(raw).values()];
  assert.equal(rows[0].electric, false);
  assert.equal(formatBoilerQuantity(1, false).replace(",", "."), "1.00 m³");
  const archive = { gasWh: 8790, electricWh: 1000 };
  const gas = renderBoilerCostStats(rows.slice(0, 1), archive);
  assert.match(gas, /1[,.]00 m³/);
  assert.match(gas, /1[,.]52/);
  const [visibleCard, info] = gas.split('<details class="oq-boiler-estimate-info"');
  assert.doesNotMatch(visibleCard, /8[,.]79/);
  assert.match(info, /8[,.]79/);
  assert.doesNotMatch(info, /^.*data-oq-boiler-estimate-info open/);
  assert.doesNotMatch(gas, /oq-energy-history-rate-list/);
  const rounded = renderBoilerCostStats([{ ...rows[0], heatWh: 8750 }], archive);
  assert.match(rounded, /1[,.]00 m³/);
  assert.match(rounded, /1[,.]51/);
  const timeline = renderBoilerCostStats(rows, archive, { timelineOpen: true });
  assert.match(timeline, /data-oq-boiler-timeline open/);
  assert.doesNotMatch(timeline, /oq-stat-value/);
  assert.equal((timeline.match(/<tr>/g) ?? []).length, 3);
  assert.match(timeline, /25[^<]*2026[^<]*Gas[^]*2[^<]*2026[^<]*(?:e-cv|Electric boiler)[^]*6[^<]*2026[^<]*Gas/i);
  assert.match(timeline, /1[,.]00 m³/);
  assert.match(timeline, /6 kWh/);
  assert.match(timeline, /1[,.]53/);
});

test("boiler-only restored days remain selectable when the electricity archive has no records", async () => {
  const { getEnergyHistoryPeriodBounds } = await import("../js/src/views/energy.js");
  const old = state.energyHistoryRaw;
  try {
    state.energyHistoryRaw = [
      "@bounds|0|0|0|0|0|0",
      "@boiler_archive|1|2046|2|20261125|20261202|8790|1000|2",
    ].join("\n");
    const { min, max } = getEnergyHistoryPeriodBounds([], "month");
    assert.equal(min, "202611");
    assert.equal(max, "202612");
  } finally {
    state.energyHistoryRaw = old;
  }
});
