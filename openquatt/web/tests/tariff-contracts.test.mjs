import assert from "node:assert/strict";
import test from "node:test";
import { setImmediate as flush } from "node:timers/promises";

import { collectTariffBackup, historicalContractRanges, contractDateInput, contractDateKey, normalizeContractPlan,
  parseContractPrice, restoreTariffBackup, saveContractChange, updateTariffWorkspace } from "../js/src/core/tariff-contracts.js";
globalThis.__OQ_PREVIEW__ = false;
const { handleContractPlannerAction: act, renderContractPlanner, renderTariffWorkspace,
  typedContractDate, updateContractDraft } = await import("../js/src/settings/tariff-contract-planner.js");
const { setLocale } = await import("../js/src/i18n/index.js");

const before = { start: 20261201, through: 0, price_micros: 300000 };
const after = { start: 20270101, through: 0, price_micros: 180000 };
const scheduled = { ...after, scheduled: true };
const gas = { ...after, price_micros: 1200000 };
const payload = (revision, rows, { gasRows = [], using = 0, today = 20261214 } = {}) => ({
  csrf_token: "test", today,
  carriers: [{ carrier: "electricity", available: true, managed: !!using, revision, rows, using },
    { carrier: "gas", available: true, managed: false, revision, rows: gasRows }],
});
const plan = normalizeContractPlan(payload(3, [before]), "electricity");

test("Tariefherstel deelt geen sessietoken en verifieert elke bevestigde schrijfactie", async () => {
  const capsule = { version: 1, catalog: "aa".repeat(468), corrections: "bb".repeat(536) };
  const live = { ...capsule, csrf_token: "device-only", catalog_revision: 3, correction_revision: 4 };
  const calls = [];
  let lostAcknowledgement = false;
  const run = async (path, { body }) => {
    calls.push(path);
    if (path === "?backup=1") return { status: 200, data: { ...live } };
    if (body) {
      assert.equal(body.get("csrf_token"), live.csrf_token);
      assert.equal(body.get("revision"), "3");
      assert.equal(body.get("restore_catalog"), capsule.catalog);
      live.catalog_revision++;
      return { status: 202, data: { ticket: 1 } };
    }
    return lostAcknowledgement ? { status: 410 } : { status: 200, data: { status: "saved" } };
  };
  assert.deepEqual(await collectTariffBackup(undefined, run), capsule);
  live.catalog = "00".repeat(468);
  await restoreTariffBackup(capsule, "catalog", { run });
  assert.deepEqual(calls.splice(0), ["?backup=1", "?backup=1", "", "?ticket=1", "?backup=1"]);
  live.catalog_revision = 3;
  lostAcknowledgement = true;
  await assert.rejects(restoreTariffBackup(capsule, "catalog", { run }), /unconfirmed/);
  assert.deepEqual(calls, ["?backup=1", "", "?ticket=1"]);
});
const accepted = { status: 202, data: { ticket: 8 } };
const status = (state) => ({ status: 200, data: { status: state } });
const fresh = data => ({ status: 200, data });
const edit = (carrier, index, row, remove = false) => act("open-tariff-contracts", {
  dataset: { carrier, index: String(index), start: String(row.start), remove: remove ? "1" : undefined },
});
const field = (key, value) => updateContractDraft({ dataset: { oqContractField: key }, value });
const html = data => renderTariffWorkspace(normalizeContractPlan(data, "electricity"), { electricity: "", gas: "" }, "");

function plannerFixture(t, initial, replyTo) {
  const prior = { window: globalThis.window, fetch: globalThis.fetch, __OQ_PREVIEW__: globalThis.__OQ_PREVIEW__ };
  globalThis.__OQ_PREVIEW__ = false;
  globalThis.window = Object.assign(Object.create(globalThis), { location: { pathname: "/openquatt.html" } });
  setLocale("nl");
  updateTariffWorkspace(normalizeContractPlan(initial, "electricity"));
  const writes = [];
  let data = initial;
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      writes.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 8 }, { status: 202 });
    }
    if (path.endsWith("?ticket=8")) {
      data = await replyTo(writes.at(-1), data);
      return Response.json({ status: "saved" });
    }
    return Response.json(data);
  };
  t.after(() => {
    act("close-tariff-contracts");
    updateTariffWorkspace(null);
    Object.assign(globalThis, prior);
  });
  return writes;
}

test("An unavailable catalogue can be rebuilt only after explicit confirmation", async (t) => {
  const unavailable = payload(0, []);
  unavailable.reset_catalog = true;
  unavailable.carriers.forEach(carrier => { carrier.available = false; });
  const writes = plannerFixture(t, unavailable, () => payload(1, []));
  act("rebuild-tariff-catalog");
  assert.match(renderContractPlanner(), /reguliere tariefinstellingen/);
  assert.match(renderContractPlanner(), /Geboekte kosten en bewaarde correcties blijven staan/);
  assert.deepEqual(writes, []);
  act("close-tariff-contracts");
  act("confirm-rebuild-tariff-catalog");
  assert.deepEqual(writes, []);
  act("rebuild-tariff-catalog");
  act("confirm-rebuild-tariff-catalog");
  await flush();
  assert.deepEqual(writes, [{ csrf_token: "test", reset_catalog: "1" }]);
  assert.equal(renderContractPlanner(), "");
});

function requestFixture(replies) {
  const posts = [];
  return { posts, wait: async () => {}, run: async (_path, request) => {
    if (request.method === "POST") posts.push(Object.fromEntries(request.body));
    const reply = replies.shift();
    if (reply instanceof Error) throw reply;
    return reply;
  } };
}

test("contract civil dates and exact prices accept open ends, negatives and zero", () => {
  assert.equal(contractDateKey("2027-01-01"), 20270101);
  assert.equal(contractDateInput(20270101), "2027-01-01");
  assert.equal(contractDateInput(0), "");
  assert.equal(contractDateKey("2028-02-29"), 20280229);
  assert.equal(contractDateKey("2027-02-29"), 0);
  assert.equal(parseContractPrice("0,180001"), 180001);
  assert.equal(parseContractPrice("-0.18"), -180000);
  assert.equal(parseContractPrice("-0"), 0);
  assert.equal(parseContractPrice("25"), 25000000);
  assert.equal(parseContractPrice("25,000001"), null);
  assert.equal(parseContractPrice("1e-2"), null);
});

test("reject malformed revisions, duplicate carriers, conflicting inclusive dates and unordered starts", () => {
  const conflict = { ...before, through: after.start };
  for (const invalid of [payload(-1, [before]), payload(0, [before]), payload(1, [conflict, after]),
    payload(1, [after, before]), payload(1, [{ ...before, start: "20261201" }])]) {
    assert.equal(normalizeContractPlan(invalid, "electricity"), null);
  }
  const duplicate = payload(2, [before]);
  duplicate.carriers[1].carrier = "electricity";
  assert.equal(normalizeContractPlan(duplicate, "electricity"), null);
});

test("contract dates accept Dutch keyboard input and reject invalid civil days", async () => {
  const { typedContractDate } = await import("../js/src/settings/tariff-contract-planner.js");
  for (const date of ["1-1-2026", "01/01/2026", "01012026", "2026-01-01", " 1.1.2026 "])
    assert.equal(typedContractDate(date), 20260101);
  assert.equal(typedContractDate("31122026"), 20261231);
  assert.equal(typedContractDate("29022028"), 20280229);
  for (const date of ["29-2-2026", "020120", "31-04-2026", "1/13/2026", "01-01-2026x"]) assert.equal(typedContractDate(date), 0);
});

test("historical ranges keep variable tariffs without a flat price and bound the preceding period", async () => {
  const old = { start: 20250101, through: 0, price_micros: 250000 };
  const dynamic = { start: 20260101, through: 20261231, mode: "dynamic", fee_micros: 18000 };
  const dual = { start: 20270101, through: 0, mode: "nl", normal_micros: 300000, off_micros: 190000, off_start: 23, off_end: 7 };
  const input = { ...payload(5, [old, dynamic, dual]), today: 20270201 };
  const candidate = normalizeContractPlan(input, "electricity");
  assert.deepEqual(historicalContractRanges(candidate), [
    { ...old, carrier: "electricity", through: 20251231 },
    { ...dynamic, carrier: "electricity", price_micros: null },
    { ...dual, carrier: "electricity", through: 20270131, price_micros: null },
  ]);
  assert.equal(normalizeContractPlan(payload(5, [{ ...dynamic, fee_micros: -1 }]), "electricity"), null);
  assert.equal(normalizeContractPlan(payload(5, [{ ...dual, off_end: 23 }]), "electricity"), null);
  assert.equal(normalizeContractPlan(payload(5, [{ ...dynamic, price_micros: 0 }]), "electricity"), null);
  const illegalGas = payload(5, []);
  illegalGas.carriers[1].rows = [dual];
  assert.equal(normalizeContractPlan(illegalGas, "gas"), null);
  const fixedDual = { ...dual, off_micros: dual.normal_micros };
  const flat = normalizeContractPlan({ ...payload(5, [fixedDual]), today: 20270201 }, "electricity");
  assert.equal(historicalContractRanges(flat)[0].price_micros, 300000);
  const saved = payload(6, [old, dynamic, { ...dual, off_start: 22 }]);
  const replies = [accepted, status("saved"), { status: 200, data: saved }];
});

test("a single planned row waits for durable readback of its own schedule and the unchanged carrier", async () => {
  const saved = payload(4, [before, scheduled]);
  for (const [response, expected] of [[saved, "saved"], [payload(5, [before, scheduled]), "unconfirmed"],
    [payload(4, [before, after]), "unconfirmed"], [payload(4, [scheduled]), "unconfirmed"],
    [payload(4, [before, scheduled], { gasRows: [gas] }), "unconfirmed"]]) {
    const transport = requestFixture([accepted, status("pending"), status("saved"), fresh(response)]);
    assert.equal((await saveContractChange(plan, after, { ...transport, use: "schedule" })).status, expected);
    assert.deepEqual(transport.posts, [{ csrf_token: "test", carrier: "electricity", revision: "3",
      row: "20270101,0,180000", use: "schedule" }]);
  }
});

test("stale, invalid, missing acknowledgement and an expired ticket never trigger a second write", async () => {
  for (const [replies, expected] of [
    [[accepted, status("stale")], "stale"], [[accepted, status("clock_unavailable")], "clock_unavailable"],
    [[new Error("lost acknowledgement")], "unconfirmed"], [[accepted, { status: 404 }], "unconfirmed"],
    [[accepted, ...Array(8).fill(status("pending"))], "unconfirmed"], [[{ status: 429 }], "busy"],
  ]) {
    const transport = requestFixture(replies);
    assert.equal((await saveContractChange(plan, after, transport)).status, expected);
    assert.equal(transport.posts.length, 1);
    assert.equal(replies.length, 0);
  }
  const transport = requestFixture([]);
  assert.equal((await saveContractChange(plan, null, transport)).status, "invalid");
  assert.equal(transport.posts.length, 0);
});

test("both rates use one request and require both dates, prices and plans on readback", async () => {
  for (const [gasRows, expected] of [[[ { ...gas, scheduled: true } ], "saved"], [[], "unconfirmed"], [[gas], "unconfirmed"]]) {
    const transport = requestFixture([accepted, status("saved"), fresh(payload(4, [before, scheduled], { gasRows }))]);
    const result = await saveContractChange({ ...plan, carrier: "both" }, after,
      { ...transport, gasRow: gas, use: "schedule" });
    assert.equal(result.status, expected);
    assert.deepEqual(transport.posts, [{ csrf_token: "test", carrier: "both", revision: "3",
      use: "schedule", row: "20270101,0,180000", gas_row: "20270101,0,1200000" }]);
  }
});

test("only the chosen period is deleted and stopping needs an explicit confirmation", async t => {
  const data = payload(3, [before, scheduled], { using: before.start });
  const writes = plannerFixture(t, data, () => payload(4, [scheduled]));
  assert.match(html(data), /In gebruik/);
  edit("electricity", 0, before);
  field("electricity", "0,195");
  act("cancel-tariff-contract");
  assert.match(renderContractPlanner(), /Verwijderen en stoppen/);
  assert.match(renderContractPlanner(), /0,30 €\/kWh/);
  act("close-tariff-contracts");
  assert.match(renderContractPlanner(), /0,195/);
  assert.equal(writes.length, 0);
  act("cancel-tariff-contract");
  act("confirm-remove-tariff-contract");
  await flush();
  assert.equal(renderContractPlanner(), "");
  assert.deepEqual(writes, [{ csrf_token: "test", carrier: "electricity", revision: "3",
    original_start: "20261201", use: "stop", remove: "1" }]);
});

test("moving an active tariff to tomorrow schedules a successor and keeps today's rate", async t => {
  const active = { ...before, scheduled: true };
  const moved = { ...before, start: 20261215, price_micros: 195000, scheduled: true };
  const writes = plannerFixture(t, payload(3, [active, scheduled], { using: active.start }),
    () => payload(4, [active, moved, scheduled], { using: active.start }));
  edit("electricity", 0, active);
  field("start", "15-12-2026");
  field("electricity", "0,195");
  assert.match(renderContractPlanner(), /blijft in gebruik tot de wissel/);
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en stoppen/);
  act("save-tariff-contract");
  await flush();
  assert.equal(renderContractPlanner(), "");
  assert.deepEqual(writes, [{ csrf_token: "test", carrier: "electricity", revision: "3",
    use: "schedule", row: "20261215,0,195000" }]);
});

test("resaving an existing unscheduled future rate explicitly schedules that same row", async t => {
  const writes = plannerFixture(t, payload(3, [before, after], { using: before.start }),
    () => payload(4, [before, scheduled], { using: before.start }));
  assert.match(html(payload(3, [before, after], { using: before.start })), /Start niet automatisch/);
  edit("electricity", 1, after);
  assert.match(renderContractPlanner(), /00\.00 uur in/);
  act("save-tariff-contract");
  await flush();
  assert.equal(renderContractPlanner(), "");
  assert.deepEqual(writes, [{ csrf_token: "test", carrier: "electricity", revision: "3",
    original_start: "20270101", use: "schedule", row: "20270101,0,180000" }]);
});

test("a rate including today uses one save action and validates the inclusive end", async t => {
  const runningGas = { start: 20260101, through: 20261231, price_micros: 1240000 };
  const writes = plannerFixture(t, payload(0, []), () => {
    const data = payload(1, [], { gasRows: [runningGas] });
    Object.assign(data.carriers[1], { managed: true, using: runningGas.start });
    return data;
  });
  act("open-tariff-contracts");
  field("carrier", "gas");
  field("start", "01-01-2026");
  field("through", "31-12-2026");
  field("gas", "1,24");
  assert.doesNotMatch(renderContractPlanner(), /Alleen opslaan|Opslaan en gebruiken/);
  act("use-tariff-contract");
  await flush();
  assert.equal(renderContractPlanner(), "");
  assert.deepEqual(writes, [{ csrf_token: "test", carrier: "gas", revision: "0", use: "now",
    row: "20260101,20261231,1240000" }]);
});

test("Gas zonder periode gebruikt hetzelfde formulier en zet vast of dynamisch pas om na Opslaan", async t => {
  const { state } = await import("../js/src/core/state.js");
  const oldEntities = state.entities;
  t.after(() => { state.entities = oldEntities; });
  const active = { ...before, price_micros: 284321 };
  for (const [source, fieldName, value, rate, encoded] of [
    ["Fixed", "gas", "1,234567", { price_micros: 1234567 }, "1234567"],
    ["Dynamic", "gasFee", "0,088354", { mode: "dynamic", fee_micros: 88354 }, "88354,dynamic"],
  ]) await t.test(source, async t => {
    state.entities = { gasTariffSource: { value: source }, gasFixedTariff: { value: 1.234567 }, gasPurchaseFee: { value: .088354 } };
    const data = payload(3, [active], { using: active.start });
    const writes = plannerFixture(t, data, () => {
      const start = 20261214;
      const next = payload(4, [active], { using: active.start, gasRows: [{ start, through: 0, ...rate }] });
      Object.assign(next.carriers[1], { managed: true, using: start });
      return next;
    });
    const launcher = { dataset: { carrier: "gas" } };
    assert.match(html(data), /Periode toevoegen · Gas/);
    assert.doesNotMatch(html(data), /Periode toevoegen · Stroom/);
    act("open-tariff-contracts", launcher);
    const form = renderContractPlanner();
    assert.match(form, /Periode toevoegen · Gas/);
    assert.match(form, /value="14-12-2026"/);
    assert.match(form, new RegExp(`data-oq-contract-field="${fieldName}" value="${value}"`));
    assert.doesNotMatch(form, /id="oq-contract-choice-electricity"/);
    act("discard-tariff-contract");
    assert.deepEqual(writes, []);
    act("open-tariff-contracts", launcher);
    field("start", "31-02-2026");
    act("save-tariff-contract");
    assert.deepEqual(writes, []);
    field("start", "14-12-2026");
    act("use-tariff-contract");
    await flush();
    assert.equal(renderContractPlanner(), "");
    assert.deepEqual(writes, [{ csrf_token: "test", carrier: "gas", revision: "3", use: "now",
      row: `20261214,0,${encoded}` }]);
  });
});

test("Een uitgeschakelde nulprijs of afwezige prijs wordt niet ingevuld", async t => {
  const { state } = await import("../js/src/core/state.js");
  const oldEntities = state.entities;
  t.after(() => { state.entities = oldEntities; });
  const writes = plannerFixture(t, payload(0, []), () => assert.fail("no write expected"));
  for (const [source, value, expected] of [["Off", 0, ""], ["Fixed", undefined, ""], ["Fixed", 0, "0,00"]]) {
    state.entities = { gasTariffSource: { value: source }, gasFixedTariff: { value } };
    act("open-tariff-contracts", { dataset: { carrier: "gas" } });
    assert.ok(renderContractPlanner().includes(`data-oq-contract-field="gas" value="${expected}"`));
    act("discard-tariff-contract");
    assert.deepEqual(writes, []);
  }
});

test("today missing keeps the editor closed and invalid dates cannot mean open end", async t => {
  const data = payload(3, [before], { today: 0 });
  const writes = plannerFixture(t, data, () => assert.fail("no write expected"));
  assert.equal(normalizeContractPlan(data, "electricity").today, 0);
  assert.equal(normalizeContractPlan({ ...data, today: 20260230 }, "electricity"), null);
  act("open-tariff-contracts");
  assert.equal(renderContractPlanner(), "");
  updateTariffWorkspace(normalizeContractPlan({ ...data, today: 20261214 }, "electricity"));
  act("open-tariff-contracts");
  field("through", "30-02-2027");
  field("electricity", "0,25");
  act("save-tariff-contract");
  await flush();
  assert.deepEqual(writes, []);
});

test("stored scopes retain the correct historical prices and variable rates", () => {
  const past = { start: 20250101, through: 20251231, price_micros: 250000 };
  const dynamic = { start: 20260101, through: 0, mode: "dynamic", fee_micros: 18000 };
  const data = payload(4, [past, dynamic, before, scheduled]);
  const history = historicalContractRanges(normalizeContractPlan(data, "electricity"));
  assert.deepEqual(history.map(row => [row.start, row.through, row.price_micros]),
    [[20250101, 20251231, 250000], [20260101, 20261130, null], [20261201, 20261213, 300000]]);
  assert.match(html(data), /Start automatisch/);
  assert.match(html(data), /Verleden|Eerdere periodes/);
  assert.doesNotMatch(html(data), /open-tariff-corrections/);
});

test("Tarieven volgt de gekozen bron en activeert geen oude instelling na stoppen", async t => {
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { tariffSource } = await import("../js/src/core/tariff-source.js");
  const { state } = await import("../js/src/core/state.js");
  const entities = state.entities;
  t.after(() => { updateTariffWorkspace(null); state.entities = entities; });
  state.entities = { electricityTariffSource: { value: "Fixed" }, gasTariffSource: { value: "Fixed" } };
  const input = { ...payload(4, [{ start: 20260101, through: 0, mode: "dynamic", fee_micros: 22000 }, after]),
    today: 20261215 };
  Object.assign(input.carriers[0], { managed: true, using: 20260101 });
  Object.assign(input.carriers[1], { managed: false, using: 0 });
  const active = normalizeContractPlan(input, "electricity");
  updateTariffWorkspace(active);
  assert.equal(tariffSource("electricity"), "Dynamic");
  assert.equal(tariffSource("gas"), "Fixed");
  assert.equal(historicalContractRanges(active)[0].through, 20261214);
  assert.equal(historicalContractRanges(active)[0].price_micros, null);
  input.carriers[0].using = 0;
  updateTariffWorkspace(normalizeContractPlan(input, "electricity"));
  assert.equal(tariffSource("electricity"), "Off");
  assert.equal(tariffSource("gas"), "Fixed");
  const noClock = normalizeContractPlan({ ...input, today: 0 }, "electricity");
  updateTariffWorkspace(noClock);
  assert.equal(tariffSource("electricity"), "Off");
  assert.equal(tariffSource("gas"), "Fixed");
});

test("een bevestigde historische wijziging biedt gevolgen aan zonder automatisch kosten te wijzigen", async t => {
  const prior = { window: globalThis.window, fetch: globalThis.fetch, __OQ_PREVIEW__: globalThis.__OQ_PREVIEW__ };
  globalThis.__OQ_PREVIEW__ = false;
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { handleTariffCorrectionAction: costs, openHistoricalReview, renderTariffCorrections } = await import("../js/src/features/tariff-corrections.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  globalThis.window = Object.create(globalThis);
  window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const existing = { start: 20261214, through: 20261214, price_micros: 250000 };
  const catalog = { ...payload(1, [existing]), today: 20261216 };
  for (const carrier of catalog.carriers) carrier.managed = false;
  updateTariffWorkspace(normalizeContractPlan(catalog, "electricity"));
  const writes = [];
  let lastMethod = 0;
  let revision = 1;
  globalThis.fetch = async (path, options) => {
    if (path.includes("/contracts")) {
      if (options.method === "POST") {
        writes.push(Object.fromEntries(options.body));
        return Response.json({ ticket: 1 }, { status: 202 });
      }
      if (path.endsWith("?ticket=1")) {
        revision++;
        return Response.json({ status: "saved" });
      }
      return Response.json({ ...catalog, carriers: catalog.carriers.map(carrier => ({ ...carrier, revision,
        rows: revision === 1 || carrier.carrier === "gas" ? carrier.rows : [{ ...existing, price_micros: 300000 }] })) });
    }
    if (options.method === "POST") {
      const command = Object.fromEntries(options.body);
      writes.push(command);
      lastMethod = Number(command.method);
      return Response.json({ ticket: 2 }, { status: 202 });
    }
    if (path.endsWith("?ticket=2")) return Response.json({ status: "preview", can_confirm: true, method: lastMethod, days: 1,
      covered: 1, unreadable: 0, absent: 0, original_days: 1, corrected_days: 1, priced_units: 6000000,
      unpriced_units: 4000000, measured_units: lastMethod === 6 ? 10000000 : 4000000, estimated_units: 0,
      original_pico: "1440000000000", corrected_pico: lastMethod === 6 ? "3000000000000" : "1200000000000", difference_pico: null });
    return Response.json({ csrf_token: "mock", revision: 0, supplements: true, reprice: true, rules: [] });
  };
  t.after(() => {
    costs("close-tariff-corrections");
    act("close-tariff-contracts");
    updateTariffWorkspace(null);
    Object.assign(globalThis, prior);
  });
  act("open-tariff-contracts", { dataset: { inline: "1", carrier: "electricity", index: "0", start: "20261214" } });
  updateContractDraft({ dataset: { oqContractField: "electricity" }, value: "0,30" });
  act("save-tariff-contract", null, openHistoricalReview);
  await flush();
  assert.equal(renderContractPlanner(), "");
  assert.deepEqual(writes.slice(1).map(item => item.action), ["preview"]);
  assert.match(renderTariffCorrections(), /€\s*1,20 aan stroomkosten aanvullen[\s\S]*€\s*2,64 na aanvullen/);
  assert.equal(writes[1].method, "1");
  assert.equal(writes[1].contract_revision, "2");
  costs("toggle-review-tariff-corrections");
  await flush();
  assert.match(renderTariffCorrections(), /Kosten na herberekenen[\s\S]*3,00/);
  assert.equal(writes[2].method, "6");
  assert.deepEqual(writes.slice(1).map(item => item.action), ["preview", "preview"]);
});
