import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null }, location: { pathname: "/" } };

const { previewHistoricalGasCosts, rememberHistoricalGasCosts, readHistoricalGasCosts } =
  await import("../js/src/features/historical-gas-costs.js");
const { parseTariffBackfillDraft, selectTariffBackfillTargets } = await import("../js/src/features/energy-history-backfill.js");

const today = 20261204;
const draft = { from: "2026-11-01", to: "2026-11-30", volume: "42,375", rate: "1.517" };

function mockStorage() {
  const values = new Map();
  return {
    get length() { return values.size; },
    key: index => [...values.keys()][index],
    setItem: (key, value) => values.set(key, value),
    getItem: key => values.get(key) ?? null,
  };
}

test("historical gas preview prices the full supplied period and distinguishes missing from measured zero", () => {
  assert.deepEqual(previewHistoricalGasCosts(draft, today), {
    from: 20261101, to: 20261130, volume: 42375, rate: 1517, cents: 6428,
  });
  assert.equal(previewHistoricalGasCosts({ ...draft, volume: "0" }, today).cents, 0);
  assert.throws(() => previewHistoricalGasCosts({ ...draft, volume: "" }, today));
  assert.throws(() => previewHistoricalGasCosts({ ...draft, rate: "" }, today));
  assert.throws(() => previewHistoricalGasCosts({ ...draft, volume: "-1" }, today));
  assert.throws(() => previewHistoricalGasCosts({ ...draft, rate: "25,001" }, today));
  assert.throws(() => previewHistoricalGasCosts({ ...draft, to: "2026-12-04" }, today));
  assert.throws(() => previewHistoricalGasCosts({ ...draft, from: "2026-02-29" }, today));
});

test("explicit saves are repeatable and kept separate from existing costs and other controllers", () => {
  const storage = mockStorage();
  storage.setItem("saved costs", "999");
  const estimate = previewHistoricalGasCosts(draft, today);
  const correction = previewHistoricalGasCosts({ ...draft, rate: "1,23" }, today);
  assert.deepEqual(readHistoricalGasCosts(storage, "/controller", today), []);
  assert.equal(rememberHistoricalGasCosts(storage, "/controller", estimate), true);
  assert.equal(rememberHistoricalGasCosts(storage, "/controller", estimate), false);
  assert.equal(rememberHistoricalGasCosts(storage, "/controller", correction), true);
  storage.setItem("oq-historical-gas-v1:%2Fcontroller:20261101|20261130|0|999999", "1");
  assert.deepEqual(readHistoricalGasCosts(storage, "/controller", today), [correction, estimate]);
  assert.deepEqual(readHistoricalGasCosts(storage, "/another-controller", today), []);
  assert.equal(storage.getItem("saved costs"), "999");
});

test("gas-only previews and electricity-only backfill use independent inputs and records", () => {
  assert.equal(previewHistoricalGasCosts({ ...draft, electricity: "" }, today).cents, 6428);
  assert.throws(() => parseTariffBackfillDraft(draft, today));
  const range = parseTariffBackfillDraft({ from: draft.from, to: draft.to, electricity: "0.255" }, today);
  assert.equal(range.electricity, 255);
  const archive = [
    "1|20261128|0|600|600|0|2000|0|1600|3600|130|-2147483648|0",
    "2|20261129|0|540|540|0|1750|0|-1|1750",
  ].join("\n");
  assert.deepEqual(selectTariffBackfillTargets(archive, range).map(day => day.sequence), [2]);
});
