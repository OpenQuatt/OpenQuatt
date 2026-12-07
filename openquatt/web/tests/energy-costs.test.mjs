import assert from "node:assert/strict";
import { test } from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
const { parseEnergyCostRecords, renderEnergyCosts, sumEnergyCosts } = await import("../js/src/views/energy-costs.js");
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
