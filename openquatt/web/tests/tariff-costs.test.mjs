import test from "node:test";
import assert from "node:assert/strict";
import { getTariffCosts, refreshTariffCosts, invalidateTariffCosts } from "../js/src/core/tariff-corrections.js";

const raw = "@csrf|boot.0\n@pricing|7|9\n";
const rule = { carrier: "electricity", method: 6, price_micros: 300000, start: 20261214, until: 20261215,
  from_contract: true, needs_review: false };
const list = { revision: 7, csrf_token: "boot", rules: [rule], supplements: true, reprice: true };
const day = { status: "saved_result", days: 1, method: 6, covered: 1, absent: 0, unreadable: 0, original_days: 1,
  corrected_days: 1, original_pico: "1440000000000", corrected_pico: "3000000000000", difference_pico: null,
  measured_units: 10000000, estimated_units: 0, priced_units: 6000000, unpriced_units: 4000000, can_confirm: false,
  archive_revision: 9, prices: [[20261214, 17, 300000, "3000000000000", false]] };

function source(data, plan = list) {
  return async (query, { body }) => {
    if (body) {
      assert.equal(body.get("action"), "days");
      assert.equal(body.get("revision"), "7");
      assert.equal(body.has("dual"), Boolean(plan.rules[0]?.basis));
      return { status: 202, data: { ticket: 2147483649 } };
    }
    if (query) assert.equal(query, "?ticket=2147483649");
    return { status: 200, data: query ? data : plan };
  };
}

test("Verbruik controleert de dagbedragen, bron en revisie en verwerpt vertraagde antwoorden na intrekken", async () => {
  await refreshTariffCosts(raw, { run: source(day) });
  assert.deepEqual(getTariffCosts().days.get(20261214), { electricity: {
    sequence: 17, rate: 300000, pico: "3000000000000", replace: true, estimated: false,
  } });
  const first = getTariffCosts();
  await refreshTariffCosts(raw, { run: () => assert.fail() });
  assert.equal(first, getTariffCosts());
  for (const invalid of [{ archive_revision: 8 }, { prices: [] }, { corrected_pico: "5" },
    { prices: [[20261214, 17, 200000, day.corrected_pico, false]] }, { unpriced_units: -1 }]) {
    invalidateTariffCosts();
    await refreshTariffCosts(raw, { run: source({ ...day, ...invalid }) });
    assert.equal(getTariffCosts().unavailable, true);
    assert.equal(getTariffCosts().days.size, 0);
  }
  const late = refreshTariffCosts(raw, { run: source(day) });
  assert.ok(getTariffCosts().pending);
  invalidateTariffCosts();
  await refreshTariffCosts(raw.replace("7|9", "8|9"), { run: source(day, { ...list, revision: 8, rules: [] }) });
  await late;
  assert.equal(getTariffCosts().days.size, 0);
  assert.equal(getTariffCosts().unavailable, false);
  assert.equal(getTariffCosts().pending, false);
});

test("Verbruik houdt gemeten en geschatte dagen binnen één normaal-dalcorrectie zichtbaar", async () => {
  const stored = { ...rule, method: 4, basis: 2, until: 20261216, off_micros: 200000, off_start: 23, off_end: 7 };
  const projection = { ...day, method: 4, days: 2, corrected_days: 2,
    corrected_pico: "5266668000000", prices: [
      [20261214, 17, 260000, "2600000000000", false],
      [20261215, 18, 266667, "2666668000000", true],
    ] };
  invalidateTariffCosts();
  await refreshTariffCosts(raw, { run: source(projection, { ...list, hourly_dual: true, rules: [stored] }) });
  assert.equal(getTariffCosts().unavailable, false);
  assert.equal(getTariffCosts().days.get(20261214).electricity.estimated, false);
  assert.equal(getTariffCosts().days.get(20261215).electricity.estimated, true);
});
