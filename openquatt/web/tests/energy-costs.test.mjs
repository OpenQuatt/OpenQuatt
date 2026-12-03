import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null }, location: { pathname: "/" } };

const { parseEnergyHistoryLine, parseEnergyHistoryHourLine, getHistoricalRates } =
  await import("../js/src/core/energy-history-domain.js");
const { getCostSummary, renderCostChart, renderCostSummary, renderHistoricalRates } =
  await import("../js/src/views/energy-costs.js");
const { setLocale } = await import("../js/src/i18n/index.js");

test("historic rows retain signed costs and legacy consumption counts as incomplete", () => {
  const legacy = parseEnergyHistoryLine("0|20261202|0|800|800|0|2000|0|0|2000");
  const day = parseEnergyHistoryLine("1|20261203|0|800|800|0|2000|0|1000|3000|-100|400|0");
  const hour = parseEnergyHistoryHourLine("@hour|8|20261203|2|800|800|0|2000|0|1000|3000|0|-100|400|2");
  assert.equal(legacy.electricityCostMilli, undefined);
  assert.equal(day.electricityCostMilli, -100);
  assert.equal(hour.gasCostPartial, true);
  assert.equal(getCostSummary([day]).total, 300);
  assert.equal(getCostSummary([day, legacy]).partial, true);
  assert.equal(getCostSummary([legacy]).total, null);
});

test("the newest rate series keeps missing quarters and negative prices distinct", () => {
  setLocale("nl");
  const raw = "@rates|20261203|5|1796252400|1250|300|-32768|-90|32767\n@rates|20261203|2|1796252400|950|200";
  assert.deepEqual(getHistoricalRates(raw, 20261203), { sequence: 5, epoch: 1796252400, gas: 1.25, prices: [.3, null, -.09, null] });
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
  assert.match(chart, /<text[^>]+>-0,1<\/text>/);
  assert.match(renderCostSummary(getCostSummary(rows)), /Onvolledig/);
});
