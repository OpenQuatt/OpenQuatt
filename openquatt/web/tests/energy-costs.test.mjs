import assert from "node:assert/strict";
import { test } from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
const { dailyEnergyCosts, parseEnergyCostRecords, renderCostChart, renderEnergyCosts, sumEnergyCosts } = await import("../js/src/views/energy-costs.js");
const { formatEnergyHistoryImportHourDayLines, formatEnergyHistoryImportRecordLine, parseEnergyHistoryImportPayload } = await import("../js/src/features/storage-history.js");

test("zero, negative and missing costs are different; newest valid cost wins", () => {
  const records = parseEnergyCostRecords(`
@cost|1|20261205|900000000000|0|0|0|0|0|1
@cost|2|20261205|-250000000000|0|0|0|0|0|1
@cost|3|20261206|0|0|0|0|0|0|1
@cost|4|20261207|0|0|1000000|0|0|0|4
@cost|7|20261232|bad|0|0|0|0|0|1`);
  assert.equal(records.size, 3);
  assert.equal(records.get(20261205).electricity, -0.25);
  assert.equal(records.get(20261205).gas, null);
  assert.equal(records.get(20261206).electricity, 0);
  assert.equal(records.get(20261207).electricity, null);
  const sum = sumEnergyCosts([...records.values()]);
  assert.deepEqual(sum, { electricity: -0.25, gas: null, gasM3: null, gap: true });
  assert.match(renderEnergyCosts(sum), /−?[-€\s]*0[.,]25/);
});

test("incomplete price coverage changes the total label only", () => {
  const clean = { electricity: 3.91, gas: null, gasM3: null, gap: false };
  const flagged = { ...clean, gap: true };
  const model = { top: 10, left: 40, barSlot: 40, barWidth: 20, plotHeight: 100, width: 120, height: 150 };
  const full = renderEnergyCosts(clean);
  assert.match(full, /Totale kosten/);
  assert.equal(renderEnergyCosts(flagged), full.replace("Totale kosten", "Bekende kosten"));
  assert.equal(renderCostChart([flagged], model, "day"), renderCostChart([clean], model, "day"));
});

test("cost cards omit unit rates and keep the gas volume, daily bars can show the rate", () => {
  const state = {
    electricity: 1.44, gas: 2.48, gasM3: 2, gap: true,
    prices: { gas: { booked: false, filled: [1240000], replaced: [], estimated: true } },
  };
  const model = { top: 10, left: 40, barSlot: 40, barWidth: 20, plotHeight: 100, width: 120, height: 150 };
  const cards = renderEnergyCosts(state);
  assert.match(cards, /2,48/);
  assert.match(cards, /≈ 2 m³ gas/);
  assert.doesNotMatch(cards, /1,24|Schatting/);
  for (const view of ["week", "month"]) assert.match(renderCostChart([state], model, view), /1,24\/m³/);
  for (const view of ["year", "all"]) assert.doesNotMatch(renderCostChart([state], model, view), /1,24|Schatting/);
});

test("energy backup round-trips exact signed cost fields and rejects ambiguous lines", () => {
  const row = {
    date: "2026-12-05", energy_hp_electric: 15000, energy_hp_heat: 20000,
    cost_v1: ["-250000000000", "900000000000", 1000000, 0, 5000, 1000000, 51],
  };
  const raw = JSON.stringify({ days: [row] });
  const result = parseEnergyHistoryImportPayload("openquatt-energy.json", raw);
  assert.match(formatEnergyHistoryImportRecordLine(result.records[0]),
    /^daycost\|20261205\|.*\|-250000000000\|900000000000\|1000000\|0\|5000\|1000000\|51$/);
  const invalid = JSON.stringify({ days: [{ ...row, cost_v1: ["0|1", ...row.cost_v1.slice(1)] }] });
  assert.throws(() => parseEnergyHistoryImportPayload("openquatt-energy.json", invalid));
});

test("hourly backup keeps signed milli-euros, genuine zero and missing hours", () => {
  const row = { date: "2026-12-07", hour: 2, energy_hp_electric: 125, energy_hp_heat: 500 };
  const parse = item => parseEnergyHistoryImportPayload("backup.json", JSON.stringify({ hourly: [item] }));
  const [legacy] = formatEnergyHistoryImportHourDayLines(parse(row).hourRecords);
  assert.match(legacy, /^hourday\|20261207\|4\|/);
  const [priced] = formatEnergyHistoryImportHourDayLines(parse({ ...row, hour_cost_v1: [-125, 0, 3] }).hourRecords);
  assert.match(priced, /^hourdaycost\|20261207\|4\|/);
  assert.deepEqual(priced.split("|").slice(-72).slice(3, 9), ["0","0","0","-125","0","3"]);
  assert.throws(() => parse({ ...row, hour_cost_v1: [-125,0,2] }));
});

test("Gewogen prijs gebruikt alleen geprijsd verbruik en onderscheidt gas, ontbrekende volumes en nul", () => {
  const day = { source: "flash", sequence: 8, electricalInputWh: 10000 };
  const stored = parseEnergyCostRecords("@cost|8|20261214|1500000000000|1000000000000|4000000|1000000|0|2000000|35").get(20261214);
  const changes = {
    gas: { sequence: 8, replace: false, rate: 1250000, pico: "1250000000000", estimated: true },
    electricity: { sequence: 8, replace: true, rate: 0, pico: "0", estimated: false },
  };
  const raw = dailyEnergyCosts(day, stored);
  const next = dailyEnergyCosts(day, { ...stored, electricity: 3.3, unpricedElectricity: 0, aux: 1000000, flags: 51 });
  const idle = dailyEnergyCosts({ ...day, electricalInputWh: 0 }, { ...stored, electricity: 0, unpricedElectricity: 0 });
  const weighted = sumEnergyCosts([raw, next, idle]);
  assert.equal(weighted.prices.electricity.average, (1.5 + 3.3) / (6 + 11));
  assert.equal(weighted.prices.electricity.estimated, true);
  const adjusted = sumEnergyCosts([dailyEnergyCosts(day, stored, changes)]);
  assert.equal(adjusted.gap, false);
  assert.equal(dailyEnergyCosts(day, stored, { electricity: changes.electricity }).gap, true);
  assert.equal(dailyEnergyCosts(day, stored).gap, true);
  assert.equal(adjusted.gas, 2.25);
  assert.equal(adjusted.prices.gas.average, 1);
  assert.equal(adjusted.electricity, 0);
  assert.equal(stored.electricity, 1.5);
  assert.equal(dailyEnergyCosts(day, stored, { electricity: { ...changes.electricity, pico: null } }).electricity, 1.5);
  const signed = { electricity: { ...changes.electricity, rate: -200000, pico: "-2000000000000" } };
  assert.equal(dailyEnergyCosts(day, stored, signed).electricity, -2);
  assert.equal(dailyEnergyCosts({ ...day, partial: true }, stored, changes).electricity, 1.5);
  assert.equal(dailyEnergyCosts({ ...day, source: "current" }, stored, changes).gas, 1);
  assert.equal(dailyEnergyCosts(day, { ...stored, sequence: 7 }, changes), undefined);
  assert.equal(sumEnergyCosts([dailyEnergyCosts(day, { ...stored, flags: 39 })]).prices.electricity.average, null);
  assert.equal(sumEnergyCosts([dailyEnergyCosts(day, { ...stored, gasM3: null })]).prices.gas.average, null);
});

test("Verbruik vult bekende vaste kosten alleen aan voor bruikbaar historisch volume", () => {
  const day = { source: "flash", sequence: 8, dateKey: 20261214, electricalInputWh: 10000, boilerHeatOutputWh: 12000 };
  const costs = parseEnergyCostRecords("@cost|8|20261214|1440000000000|0|4000000|2000000|0|2000000|33").get(day.dateKey);
  const ranges = ["electricity", "gas"].map(carrier => ({
    carrier, start: 20261214, through: 20261214, price_micros: carrier === "gas" ? 1240000 : 300000,
  }));
  const withoutCompanion = dailyEnergyCosts(day, undefined, undefined, ranges);
  assert.equal(withoutCompanion.electricity, 3);
  assert.equal(withoutCompanion.gas, null);
  assert.equal(withoutCompanion.gap, true);
  assert.match(renderEnergyCosts(sumEnergyCosts([withoutCompanion])), /Bekende kosten/);
  assert.equal(dailyEnergyCosts({ ...day, expectsCost: true }, undefined, undefined, ranges).electricity, null);
  const uncovered = dailyEnergyCosts({ ...day, dateKey: 20261215 }, undefined, undefined, ranges);
  assert.equal(sumEnergyCosts([withoutCompanion, uncovered]).gap, true);
  const withCompanion = dailyEnergyCosts(day, costs, undefined, ranges);
  assert.equal(withCompanion.electricity, 2.64);
  assert.equal(withCompanion.gas, 2.48);
  assert.equal(withCompanion.gap, false);
  assert.equal(withCompanion.prices.gas.estimated, true);
  assert.equal(withCompanion.prices.electricity.estimated, true);
  const scheduled = ranges.map(range => ({ ...range, scheduled: true }));
  assert.equal(dailyEnergyCosts(day, costs, undefined, scheduled).prices.electricity.estimated, false);
  assert.equal(withCompanion.prices.electricity.units, 6);
  assert.deepEqual(sumEnergyCosts([withCompanion]).prices.gas.automatic, [1240000]);
  assert.equal(costs.gas, null);
  assert.equal(costs.electricity, 1.44);
  assert.equal(costs.unpricedElectricity, 4000000);
  assert.equal(dailyEnergyCosts({ ...day, partial: true }, costs, undefined, ranges).gas, null);
  assert.equal(dailyEnergyCosts({ ...day, source: "current" }, costs, undefined, ranges).gas, null);
  assert.equal(dailyEnergyCosts({ ...day, dateKey: 20261215 }, costs, undefined, ranges).gas, null);
  const saved = { gas: { sequence: 8, rate: 1000000, pico: "2000000000000", estimated: true } };
  assert.equal(dailyEnergyCosts(day, costs, saved, ranges).gas, 2);
});
