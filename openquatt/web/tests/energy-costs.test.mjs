import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null }, location: { pathname: "/" } };

const { parseEnergyHistoryLine, parseEnergyHistoryHourLine, getHistoricalRates, getFixedHistoryRate, applyArchivedFixedRate } =
  await import("../js/src/core/energy-history-domain.js");
const { addGasCostBuckets, getCostSummary, getGasCostHistory, getSingleHistoryRate, renderCostChart, renderCostStats, renderHistoricalRates } =
  await import("../js/src/views/energy-costs.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { parseTariffBackfillDraft, selectTariffBackfillTargets } = await import("../js/src/features/energy-history-backfill.js");

test("historic rows retain signed costs and legacy consumption counts as incomplete", () => {
  const legacy = parseEnergyHistoryLine("0|20261202|0|800|800|0|2000|0|0|2000");
  const day = parseEnergyHistoryLine("1|20261203|0|800|800|0|2000|0|1000|3000|-100|400|0");
  const hour = parseEnergyHistoryHourLine("@hour|8|20261203|2|800|800|0|2000|0|1000|3000|0|-100|400|3");
  assert.equal(legacy.electricityCostMilli, undefined);
  assert.equal(day.electricityCostMilli, -100);
  assert.equal(hour.electricityCostPartial, true);
  assert.equal(getCostSummary([day]).electricityCostMilli, -100);
  assert.equal(getCostSummary([day, legacy]).electricityCostPartial, true);
  assert.equal(getCostSummary([legacy]).electricityCostMilli, undefined);
});

test("the newest rate series keeps missing quarters and negative prices distinct", () => {
  setLocale("nl");
  const raw = "@rates|20261203|5|1796252400|1250|300|-32768|-90|32767\n@rates|20261203|2|1796252400|950|200";
  assert.deepEqual(getHistoricalRates(raw, 20261203), { sequence: 5, epoch: 1796252400, prices: [.3, null, -.09, null] });
  const markup = renderHistoricalRates(raw, 20261203);
  assert.match(markup, /Gebruikte tarieven/);
  assert.match(markup, /-0,09 €\/kWh/);
  assert.match(markup, />—<\/td>/);
});

test("the cost view has a signed currency axis and a partial-coverage summary", () => {
  setLocale("nl");
  const rows = [{ label: "2", electricityCostMilli: -100, gasCostMilli: 400, electricityCostPartial: true }];
  const chart = renderCostChart(rows, { width: 400, height: 190, top: 20, bottom: 20, left: 60, right: 12,
    plotHeight: 150, barSlot: 130, barWidth: 30 }, "day");
  assert.match(chart, /class="oq-energy-history-axis-unit">€/);
  assert.match(chart, /oq-energy-history-grid-line--zero/);
  assert.match(chart, /<text[^>]+>-0,1<\/text>/);
  assert.match(chart, /y="140\.0"[^>]+height="30\.0" class="oq-energy-history-bar oq-energy-history-bar--input"/);
  assert.match(chart, /y="20\.0"[^>]+height="120\.0" class="oq-energy-history-bar oq-energy-history-bar--boiler"/);
  assert.match(chart, /Stroom €\s-0,10[\s\S]*Gas \(geschat\) €\s0,40/);
  const cards = renderCostStats(getCostSummary(rows), 500);
  assert.match(cards, /Onvolledig/);
  assert.doesNotMatch(cards, /\/kWh/);
});

test("gas totals and buckets use saved daily gas only, preserve zero, and distinguish missing coverage", () => {
  const archive = { gasWh: 8790, electricWh: 1000, active: 1 };
  const gasDay = { dateKey: 20261125, heatWh: 8826, rate: 400, electric: false };
  const electricDay = { dateKey: 20261126, heatWh: 8790, rate: 255, electric: true };
  const noEstimate = { dateKey: 20261127, boilerHeatOutputWh: 700, electricityCostMilli: 0 };
  const zeroGasDay = { ...gasDay, dateKey: 20261128, rate: 0 };
  const days = [
    { dateKey: gasDay.dateKey, electricityCostMilli: -100, boilerHeatOutputWh: gasDay.heatWh },
    { dateKey: electricDay.dateKey, electricityCostMilli: 10, boilerHeatOutputWh: electricDay.heatWh },
    noEstimate,
    { dateKey: zeroGasDay.dateKey, electricityCostMilli: 0, boilerHeatOutputWh: zeroGasDay.heatWh },
  ];
  assert.equal(getGasCostHistory([electricDay], archive, [days[1]]), null);
  const gas = getGasCostHistory([gasDay, electricDay, zeroGasDay], archive, days);
  assert.equal(gas.costMilli, 402);
  assert.match(renderCostStats(getCostSummary(days), 500, gas, archive), /Gaskosten[\s\S]*?€\s0,40[\s\S]*?2,01 m³/);
  assert.match(renderCostStats(getCostSummary(days), 500, gas, archive), /Totale kosten[\s\S]*?€\s0,31/);
  const [quoted, electric, unknown, free] = addGasCostBuckets(days, gas);
  assert.equal(quoted.gasCostMilli, 402);
  assert.equal(electric.gasApplicable, false);
  assert.equal(unknown.gasCostMilli, undefined);
  assert.equal(unknown.gasCostPartial, true);
  assert.equal(free.gasCostMilli, 0);
  const monthly = addGasCostBuckets([{ dateKey: 20261101, source: "month" }], gas)[0];
  assert.equal(monthly.gasCostMilli, 402);
  assert.equal(monthly.gasCostPartial, true);
  const gasOnly = getGasCostHistory([gasDay], archive, []);
  assert.equal(gasOnly.missingElectricity, true);
  assert.match(renderCostStats({}, 0, gasOnly, archive), /Totale kosten[\s\S]*?—/);
});

test("the total card retains known electricity costs and the gas card distinguishes missing from zero", () => {
  setLocale("nl");
  const archive = { gasWh: 8790, electricWh: 1000, active: 1 };
  const day = { dateKey: 20261127, electricalInputWh: 1300, electricityCostMilli: 260, boilerHeatOutputWh: 8790 };
  const readCards = (electricity, gas) => {
    const markup = renderCostStats(getCostSummary([electricity]), electricity.electricalInputWh, gas, archive);
    return [...markup.matchAll(/<article\b[^>]*>[^]*?<\/article>/g)].map(([card]) => card);
  };
  const missingGas = getGasCostHistory([], archive, [day]);
  const [electricity, gas, total] = readCards({ ...day, electricityCostPartial: true }, missingGas);
  assert.match(electricity, /Stroomkosten[^]*?€\s0,26[^]*?Onvolledig/);
  assert.match(gas, /Gaskosten[^]*?>—<\/strong>/);
  assert.doesNotMatch(gas, /Geen schatting|€\s0,00/);
  assert.match(total, /Totale kosten[^]*?€\s0,26/);
  assert.doesNotMatch(total, /Onvolledig/);

  const freeGas = getGasCostHistory([{ dateKey: day.dateKey, heatWh: 8790, rate: 0, electric: false }], archive, [day]);
  const [, free, sameTotal] = readCards(day, freeGas);
  assert.match(free, /Gaskosten[^]*?€\s0,00[^]*?1,00 m³/);
  assert.match(sameTotal, /Totale kosten[^]*?€\s0,26/);
  assert.doesNotMatch(sameTotal, /Onvolledig/);

  const chartModel = { width: 400, height: 190, top: 20, left: 60, right: 12, plotHeight: 150, barSlot: 130, barWidth: 30 };
  assert.match(renderCostChart(addGasCostBuckets([day], missingGas), chartModel, "day"), /Gas \(geschat\) Geen schatting/);
  assert.match(renderCostChart(addGasCostBuckets([day], freeGas), chartModel, "day"), /Gas \(geschat\) €\s0,00/);
});

test("the yearly cost chart reserves room for complete localized positive and negative ticks", t => {
  const model = { width: 720, height: 190, top: 20, bottom: 20, left: 44, right: 12,
    plotHeight: 150, barSlot: 130, barWidth: 30 };
  const rows = [{ label: "1", electricityCostMilli: 12345670 }, { label: "2", electricityCostMilli: -9876540 }];
  t.after(() => setLocale("nl"));
  for (const [locale, positive, negative] of [["nl", "12.345,67", "-9.876,54"], ["en", "12,345.67", "-9,876.54"]]) {
    setLocale(locale);
    const chart = renderCostChart(rows, model, "year");
    assert.ok(chart.includes(`>${positive}</text>`));
    assert.ok(chart.includes(`>${negative}</text>`));
    const [, origin, width] = chart.match(/viewBox="(-\d+) 0 (\d+) 190"/).map(Number);
    assert.equal(origin + width, model.width);
    assert.ok(model.left - 10 - origin > positive.length * 9);
  }
  assert.match(renderCostChart([{ electricityCostMilli: 2000 }], { ...model, left: 60 }, "year"), /viewBox="0 0 720 190"/);
  setLocale("nl");
  const smallCredit = renderCostChart([{ electricityCostMilli: -100, gasCostMilli: 400 },
    { electricityCostMilli: 2950, gasCostMilli: 3034 }], model, "week");
  assert.match(smallCredit, />0<\/text>/);
  assert.doesNotMatch(smallCredit, />-0,1<\/text>/);
  assert.match(smallCredit, /Stroom €\s-0,10/);
});

test("the cost cards calculate a signed, consumption-weighted electricity price", () => {
  setLocale("nl");
  const summary = getCostSummary([{ electricityCostMilli: -100 }]);
  const cards = renderCostStats(summary, 500);
  assert.equal(cards.match(/<article\b/g)?.length, 2);
  assert.match(cards, /Gem\. stroomprijs[\s\S]*?€\s-0,200[\s\S]*?\/kWh/);
  assert.doesNotMatch(renderCostStats(summary, 0), /\/kWh/);
});

test("only a demonstrably single historical rate replaces the average card", () => {
  setLocale("nl");
  const recorded = { dateKey: 20261125, sequence: 4, electricalInputWh: 1300, electricityCostMilli: 260 };
  const quarters = rates => `@rates|20261125|8|1795561200|-32768|${rates}`;
  assert.equal(getSingleHistoryRate(quarters("200|200"), [recorded]), 200);
  assert.equal(getSingleHistoryRate(quarters("200|32767"), [recorded]), null);
  assert.equal(getSingleHistoryRate(quarters("200|-32768|200"), [recorded]), null);
  assert.equal(getSingleHistoryRate(quarters("200|200"), [{ ...recorded, electricityCostMilli: 250 }]), null);
  assert.equal(getSingleHistoryRate(quarters("-32768|-32768"), [{ ...recorded, electricityCostMilli: 0 }]), null);
  assert.equal(getSingleHistoryRate("", [recorded]), null);

  const estimated = { ...recorded, electricityCostEstimated: true };
  const lowUsage = { ...estimated, dateKey: 20261120, electricalInputWh: 10, electricityCostMilli: 2 };
  assert.equal(getSingleHistoryRate("@fixedrates|20261120|4|200|-32768", [lowUsage]), 200);
  assert.equal(getSingleHistoryRate("@fixedrates|20261120|3|200|-32768", [lowUsage]), null);
  assert.equal(getSingleHistoryRate("", [estimated, { ...estimated, electricalInputWh: 3000, electricityCostMilli: 600 }]), 200);
  assert.equal(getSingleHistoryRate("", [estimated, lowUsage]), null);
  assert.equal(getSingleHistoryRate("", [estimated, { ...estimated, electricalInputWh: 2000, electricityCostMilli: 800 }]), null);
  assert.equal(getSingleHistoryRate("", [estimated, { ...estimated, electricityCostMilli: null }]), null);

  const costs = renderCostStats({ ...getCostSummary([recorded]), electricitySingleRate: 200 }, 1300);
  assert.match(costs, /Stroomkosten[\s\S]*?€\s0,26[\s\S]*?€\s0,200\/kWh/);
  assert.doesNotMatch(costs, /Gem\. stroomprijs/);
  const dynamic = { ...recorded, electricalInputWh: 2000, electricityCostMilli: 500 };
  assert.equal(getSingleHistoryRate(quarters("200|400"), [dynamic]), null);
  assert.match(renderCostStats(getCostSummary([dynamic]), 2000), /Gem\. stroomprijs[\s\S]*?€\s0,250/);
  const incomplete = getCostSummary([dynamic, { ...dynamic, electricityCostMilli: null }]);
  assert.doesNotMatch(renderCostStats(incomplete, 4000), /\/kWh/);
});

test("backfill previews only old, latest unpriced records with usable energy", () => {
  const draft = { from: "2026-11-27", to: "2026-11-29", electricity: "0,28" };
  const range = parseTariffBackfillDraft(draft, 20261203);
  assert.deepEqual(range, { from: 20261127, to: 20261129, electricity: 280 });
  assert.throws(() => parseTariffBackfillDraft({ ...draft, to: "2026-12-03" }, 20261203));
  assert.throws(() => parseTariffBackfillDraft({ ...draft, electricity: "-0,28" }, 20261203));
  const raw = ["2|20261128|0|800|800|0|2000|0|0|2000", "3|20261128|0|800|800|0|2000|0|0|2000|280|0|0",
    "4|20261129|0|10000|10000|0|35000|0|8790|43790", "5|20261130|0|800|800|0|2000|0|0|2000"].join("\n");
  assert.deepEqual(selectTariffBackfillTargets(raw, range).map(row => row.sequence), [4]);
});

test("hour estimates use the tariffs that were stored for the selected daily revision", () => {
  const day = parseEnergyHistoryLine("4|20261129|0|10000|10000|0|35000|0|8790|43790|2800|1300|12");
  assert.equal(day.electricityCostEstimated, true);
  const rates = getFixedHistoryRate("@fixedrates|20261129|3|100|100\n@fixedrates|20261129|4|280|1300", day);
  const hour = applyArchivedFixedRate({ electricalInputWh: 1000 }, rates);
  assert.equal(hour.electricityCostMilli, 280);
  assert.equal(hour.electricityCostEstimated, true);
  assert.match(renderCostStats(getCostSummary([day]), 10000), /Geschat met vast tarief/);
});

test("tariff backups retain rates and timings without restoring automatic source selection", async () => {
  const { SETTINGS_BACKUP_KEY_SET } = await import("../js/src/core/config.js");
  assert.ok(SETTINGS_BACKUP_KEY_SET.has("heatSourceConfirmationTime"));
  assert.ok(SETTINGS_BACKUP_KEY_SET.has("heatSourceMinimumTime"));
  assert.ok(!SETTINGS_BACKUP_KEY_SET.has("heatSourceOptimizationEnabled"));
  const { migrateLegacySettingsBackupSettings } = await import("../js/src/core/settings-backup-domain.js");
  const powerHouse = { heatSourceElectricitySource: "Dynamic NL", heatSourceElectricityTariff: .245,
    heatSourceElectricityExtras: .132, heatSourceGasTariff: 1.238, heatSourceAdviceEnabled: true };
  const migrated = migrateLegacySettingsBackupSettings({ powerHouse, tariffs: { electricityFixedTariff: .315 } });
  assert.deepEqual(migrated.tariffs, {
    electricityTariffSource: "Dynamic NL", electricityFixedTariff: .315, electricityContractExtras: .132, gasFixedTariff: 1.238,
  });
});
