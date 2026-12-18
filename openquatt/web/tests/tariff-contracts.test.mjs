import assert from "node:assert/strict";
import test from "node:test";

import { historicalContractRanges, contractDateInput, contractDateKey, normalizeContractPlan, parseContractPrice, saveContractPlan } from "../js/src/core/tariff-contracts.js";

const before = { start: 20261201, through: 0, price_micros: 300000 };
const after = { start: 20270101, through: 0, price_micros: 180000 };
const payload = (revision, rows) => ({
  csrf_token: "test",
  carriers: [{ carrier: "electricity", available: true, revision, rows },
    { carrier: "gas", available: true, revision, rows: [] }],
});
const plan = normalizeContractPlan(payload(3, [before]), "electricity");
const accepted = { status: 202, data: { ticket: 8 } };
const status = (state) => ({ status: 200, data: { status: state } });
const fresh = (revision, rows) => ({ status: 200, data: payload(revision, rows) });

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

test("save sends one revision-checked POST, then waits for firmware and reloads exact committed rows", async () => {
  const calls = [];
  const replies = [accepted, status("pending"), status("saved"), fresh(4, [before, after])];
  const result = await saveContractPlan(plan, [before, after], {
    run: async (path, options) => {
      calls.push(path);
      if (calls.length === 1) {
        assert.equal(options.method, "POST");
        assert.deepEqual(Object.fromEntries(options.body), {
          csrf_token: "test", carrier: "electricity", revision: "3", rows: "20261201,0,300000;20270101,0,180000",
        });
      } else assert.equal(options.method, undefined);
      return replies.shift();
    },
    wait: async () => {},
  });
  assert.equal(result.status, "saved");
  assert.deepEqual(result.plan.rows, [before, after]);
  assert.deepEqual(calls, ["", "?ticket=8", "?ticket=8", ""]);
});

test("only explicit empty rows are sent; invalid inputs cannot become cancel-all", async () => {
  let queried = false;
  const run = async () => { queried = true; return { status: 429 }; };
  assert.deepEqual(await saveContractPlan(plan, undefined, { run }), { status: "invalid" });
  assert.equal(queried, false);
  assert.deepEqual(await saveContractPlan(plan, [], { run }), { status: "busy" });
  assert.equal(queried, true);
});

test("a lost response, expired ticket or different readback never claims success or retries a POST", async () => {
  for (const replies of [[null], [accepted, { status: 410 }], [accepted, status("saved"), fresh(4, [before])],
    [accepted, status("unchanged"), fresh(4, [before, after])]]) {
    let count = 0;
    const run = async (_path, options) => {
      if (options.method === "POST") count++;
      const reply = replies.shift();
      if (!reply) throw new Error("connection lost");
      return reply;
    };
    assert.deepEqual(await saveContractPlan(plan, [before, after], { run }), { status: "unconfirmed" });
    assert.equal(count, 1);
  }
});

test("readback rejects unsolicited changes to the schedule and the active tariff", async () => {
  const active = { ...before, through: 20261231 };
  const scheduled = { ...after, scheduled: true };
  const original = payload(3, [active, scheduled]);
  Object.assign(original, { manual: true, workspace: true, scheduled_tariffs: true, today: 20261213 });
  Object.assign(original.carriers[0], { using: active.start, managed: true });
  original.carriers[1].managed = false;
  const plan = normalizeContractPlan(original, "electricity");
  for (const change of [
    () => {},
    result => { result.carriers[0].rows[1].scheduled = false; },
    result => { result.carriers[0].using = 0; },
  ]) {
    const result = structuredClone(original);
    change(result);
    const replies = [accepted, status("unchanged"), { status: 200, data: result }];
    const checked = await saveContractPlan(plan, plan.rows, { run: async () => replies.shift() });
    assert.equal(checked.status, result.carriers[0].rows[1].scheduled && result.carriers[0].using
      ? "unchanged" : "unconfirmed");
    assert.equal(replies.length, 0);
  }
});

test("does not hide a stale revision or clock rejection; bounds pending polls", async () => {
  for (const expected of ["stale", "clock_unavailable", "unconfirmed"]) {
    let polls = 0;
    const run = async path => path ? (polls++, status(expected === "unconfirmed" ? "pending" : expected)) : accepted;
    assert.deepEqual(await saveContractPlan(plan, [before, after], { run, wait: async () => {} }), { status: expected });
    assert.equal(polls, expected === "unconfirmed" ? 8 : 1);
  }
});

test("the Dutch planner lists saved periods, preserves an open end and waits for the save ticket", async t => {
  const oldPreview = globalThis.__OQ_PREVIEW__;
  globalThis.__OQ_PREVIEW__ = false;
  t.after(() => { globalThis.__OQ_PREVIEW__ = oldPreview; });
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { state } = await import("../js/src/core/state.js");
  const { tariffWorkspace, updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const oldWindow = globalThis.window;
  const oldFetch = globalThis.fetch;
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const calls = [];
  updateTariffWorkspace(plan);
  const oldRequest = Promise.resolve(plan);
  tariffWorkspace.pending = oldRequest;
  let release;
  let committed = false;
  globalThis.fetch = async (path, options) => {
    calls.push([path, options.method]);
    if (options.method === "POST") {
      assert.equal(options.body.get("rows"), "20261201,0,300000;20270101,0,180000");
      return Response.json({ ticket: 8 }, { status: 202 });
    }
    if (path.endsWith("?ticket=8")) {
      return new Promise(resolve => {
        release = () => { committed = true; resolve(Response.json({ status: "saved" })); };
      });
    }
    return Response.json({ ...payload(committed ? 4 : 3, committed ? [before, after] : [before]), today: 20261213 });
  };
  t.after(() => {
    act("close-tariff-contracts");
    state.systemModal = "";
    updateTariffWorkspace(null);
    globalThis.window = oldWindow;
    globalThis.fetch = oldFetch;
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  act("open-tariff-contracts", { dataset: { carrier: "electricity" } });
  await flush();
  assert.match(renderContractPlanner(), /Vanaf 1 dec 2026, zonder einddatum/);
  assert.match(renderContractPlanner(), /Bewerk · Stroom · Vanaf 1 dec 2026/);
  act("edit-tariff-contract", { dataset: { carrier: "electricity", index: "0" } });
  assert.match(renderContractPlanner(), /Stroom bewerken/);
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en gebruiken|Opslaan en stoppen/);
  act("discard-tariff-contract");
  assert.match(renderContractPlanner(), /Nog geen contracten/);
  act("add-tariff-contract");
  updateContractDraft({ dataset: { oqContractField: "carrier" }, value: "both" });
  assert.match(renderContractPlanner(), /value="both" checked/);
  assert.match(renderContractPlanner(), /<legend>Stroom<\/legend>/);
  assert.match(renderContractPlanner(), /<legend>Gas<\/legend>/);
  assert.equal(renderContractPlanner().match(/placeholder="dd-mm-jjjj"/g).length, 2);
  assert.equal(renderContractPlanner().match(/value="dual"/g).length, 1);
  assert.equal(renderContractPlanner().match(/value="dynamic"/g).length, 2);
  assert.match(renderContractPlanner(), /Actueel/);
  updateContractDraft({ dataset: { oqContractField: "carrier" }, value: "electricity" });
  updateContractDraft({ dataset: { oqContractField: "start" }, value: "2027-01-01" });
  updateContractDraft({ dataset: { oqContractField: "electricity" }, value: "0,18" });
  assert.match(renderContractPlanner(), /value="0,18"/);
  act("save-tariff-contract");
  await flush();
  assert.equal(typeof release, "function");
  assert.doesNotMatch(renderContractPlanner(), /Contracten opgeslagen/);
  act("save-tariff-contract");
  release();
  await flush();
  assert.match(renderContractPlanner(), /Contracten opgeslagen/);
  assert.equal(tariffWorkspace.plan.revision, 4);
  assert.notEqual(tariffWorkspace.pending, oldRequest);
  assert.match(renderContractPlanner(), /Vanaf 1 jan 2027, zonder einddatum/);
  assert.match(renderContractPlanner(), /Gepland/);
  assert.match(renderContractPlanner(), /0,18 €\/kWh/);
  assert.match(renderContractPlanner(), /aria-label="Bewerk · Stroom · Vanaf 1 jan 2027/);
  act("edit-tariff-contract", { dataset: { carrier: "electricity", index: "1" } });
  assert.match(renderContractPlanner(), /Stroom bewerken/);
  assert.match(renderContractPlanner(), /In bewerking/);
  assert.match(renderContractPlanner(), /value="0,18"/);
  assert.doesNotMatch(renderContractPlanner(), /edit-tariff-contract|open-tariff-corrections|add-tariff-contract|name="oq-contract-carrier"/);
  updateContractDraft({ dataset: { oqContractField: "electricity" }, value: "0,195" });
  act("cancel-tariff-contract");
  assert.match(renderContractPlanner(), /Dit contract verwijderen/);
  assert.match(renderContractPlanner(), /Stroom · Vanaf 1 jan 2027/);
  assert.match(renderContractPlanner(), /De vorige periode loopt door/);
  assert.doesNotMatch(renderContractPlanner(), /data-oq-contract-field/);
  act("discard-tariff-contract");
  assert.match(renderContractPlanner(), /value="0,195"/);
  act("discard-tariff-contract");
  assert.match(renderContractPlanner(), /0,18 €\/kWh/);
  assert.equal(calls.filter(([, method]) => method === "POST").length, 1);
});

test("unknown controller date is read-only and carries no fake active or upcoming status", () => {
  const result = normalizeContractPlan(payload(3, [before]), "electricity");
  assert.equal(result.today, 0);
  assert.equal(normalizeContractPlan({ ...payload(3, [before]), today: 20260230 }, "electricity"), null);
});

test("both carriers are written together and acknowledged only after both are read back", async () => {
  const gas = { ...after, price_micros: 1_200_000 };
  const saved = payload(4, [before, after]);
  saved.carriers[1].rows = [gas];
  const replies = [accepted, status("saved"), { status: 200, data: saved }];
  const run = async (_path, options) => {
    if (options.method === "POST") {
      assert.equal(options.body.get("carrier"), "both");
      assert.equal(options.body.get("gas_rows"), "20270101,0,1200000");
    }
    return replies.shift();
  };
  assert.equal((await saveContractPlan({ ...plan, carrier: "both" }, [before, after], { gasRows: [gas], run })).status, "saved");
  const incomplete = payload(4, [before, after]);
  const stale = [accepted, status("saved"), { status: 200, data: incomplete }];
  assert.equal((await saveContractPlan({ ...plan, carrier: "both" }, [before, after],
    { gasRows: [gas], run: async () => stale.shift() })).status, "unconfirmed");
});

test("contract dates accept Dutch keyboard input and reject invalid civil days", async () => {
  const { typedContractDate } = await import("../js/src/settings/tariff-contract-planner.js");
  for (const date of ["1-1-2026", "01/01/2026", "01012026", "2026-01-01", " 1.1.2026 "])
    assert.equal(typedContractDate(date), 20260101);
  assert.equal(typedContractDate("31122026"), 20261231);
  assert.equal(typedContractDate("29022028"), 20280229);
  for (const date of ["29-2-2026", "020120", "31-04-2026", "1/13/2026", "01-01-2026x"]) assert.equal(typedContractDate(date), 0);
});

test("variable prices stay out of fixed corrections and bound the preceding open period", async () => {
  const old = { start: 20250101, through: 0, price_micros: 250000 };
  const dynamic = { start: 20260101, through: 20261231, mode: "dynamic", fee_micros: 18000 };
  const dual = { start: 20270101, through: 0, mode: "nl", normal_micros: 300000, off_micros: 190000, off_start: 23, off_end: 7 };
  const input = { ...payload(5, [old, dynamic, dual]), today: 20270201 };
  const candidate = normalizeContractPlan(input, "electricity");
  assert.deepEqual(historicalContractRanges(candidate), [{ ...old, carrier: "electricity", through: 20251231 }]);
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
  const result = await saveContractPlan(candidate, candidate.rows, { run: async (_path, options) => {
    if (options.method === "POST") assert.equal(options.body.get("rows"),
      "20250101,0,250000;20260101,20261231,18000,dynamic;20270101,0,300000,nl,190000,23,7");
    return replies.shift();
  } });
  assert.equal(result.status, "unconfirmed");
});

test("a current year saves both carriers with separate rates and inclusive dates", async t => {
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const previous = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  let committed = false;
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.endsWith("?ticket=1")) {
      committed = true;
      return Response.json({ status: "saved" });
    }
    const dates = { start: 20260101, through: 20261231 };
    const plan = payload(committed ? 1 : 0, committed ? [{ ...dates, mode: "daily", normal_micros: 300000,
      off_micros: 200000, off_start: 22, off_end: 7 }] : []);
    if (committed) plan.carriers[1].rows.push({ ...dates, mode: "dynamic", fee_micros: 0 });
    return Response.json({ ...plan, today: 20261214 });
  };
  t.after(() => {
    act("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const input = (oqContractField, value) => updateContractDraft({ dataset: { oqContractField }, value });
  act("open-tariff-contracts");
  await flush();
  act("add-tariff-contract");
  input("carrier", "both");
  input("start", "01012026");
  input("through", "31-12-2026");
  input("electricityType", "dual");
  input("normal", "0,30");
  input("off", "0,20");
  input("schedule", "daily");
  input("offStart", "7");
  input("gasType", "dynamic");
  input("gasFee", "0");
  act("save-tariff-contract");
  assert.match(renderContractPlanner(), /Kies twee verschillende tijden/);
  assert.equal(posts.length, 0);
  input("offStart", "22");
  act("save-tariff-contract");
  await flush();
  assert.equal(posts.length, 1);
  assert.equal(posts[0].rows, "20260101,20261231,300000,daily,200000,22,7");
  assert.equal(posts[0].gas_rows, "20260101,20261231,0,dynamic");
  assert.equal(renderContractPlanner().match(/>Actueel</g).length, 2);
  assert.match(renderContractPlanner(), /Contracten opgeslagen/);
  assert.doesNotMatch(renderContractPlanner(), /open-tariff-corrections|Vandaag geen contract/);
});

test("current activation requires explicit capability and matching readback for both carriers", async () => {
  const snapshot = (revision, gas) => {
    const data = { ...payload(revision, [before, after]), today: 20261214, manual: true };
    data.carriers[0].using = before.start;
    Object.assign(data.carriers[1], { rows: [before], using: gas });
    return data;
  };
  const initial = { ...normalizeContractPlan(snapshot(3, 0), "electricity"), carrier: "both" };
  assert.equal(normalizeContractPlan(snapshot(3, after.start), "gas"), null);
  const post = { gasRows: [before], activateStart: before.start };
  assert.equal((await saveContractPlan(plan, [before], post)).status, "invalid");
  assert.equal((await saveContractPlan(initial, [before, after], { ...post, activateStart: after.start })).status, "invalid");
  for (const using of [0, before.start]) {
    const replies = [accepted, status("saved"), { status: 200, data: snapshot(4, using) }];
    let posts = 0;
    const result = await saveContractPlan(initial, [before, after], { ...post, run: async (_path, options) => {
      if (options.method === "POST") {
        assert.equal(options.body.get("activate_start"), "20261201");
        assert.equal(options.body.has("edit_start"), false);
        ++posts;
      }
      return replies.shift();
    } });
    assert.equal(posts, 1);
    assert.equal(result.status, using ? "saved" : "unconfirmed");
  }
});

test("actuele periode verplaatsen, gebruiken en expliciet beëindigen", async t => {
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const previous = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.endsWith("?ticket=1")) return Response.json({ status: "saved" });
    const start = [before.start, 20260101, 20261204, 20261204][posts.length];
    const through = posts.length === 3 ? 20261213 : 0;
    const data = payload(3 + posts.length, [{ start, through, price_micros: posts.length ? 265000 : before.price_micros }, after]);
    data.carriers[0].using = posts.length && posts.length < 3 ? start : 0;
    return Response.json({ ...data, today: 20261214, manual: true, can_stop: true });
  };
  t.after(() => {
    act("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const select = index => act("edit-tariff-contract", { dataset: { carrier: "electricity", index } });
  const input = (oqContractField, value) => updateContractDraft({ dataset: { oqContractField }, value });
  act("open-tariff-contracts");
  await flush();
  select(1);
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en gebruiken/);
  act("discard-tariff-contract");
  select(0);
  assert.match(renderContractPlanner(), /Alleen opslaan/);
  assert.doesNotMatch(renderContractPlanner(), /Planning intrekken/);
  input("start", "01012026");
  input("through", "13122026");
  act("use-tariff-contract");
  assert.equal(posts.length, 0);
  input("through", "");
  input("electricity", "0,265");
  act("use-tariff-contract");
  await flush();
  assert.equal(posts[0].activate_start, "20260101");
  assert.equal(posts[0].edit_start, "20261201");
  assert.equal(posts[0].rows, "20260101,0,265000;20270101,0,180000");
  assert.match(renderContractPlanner(), /In gebruik/);
  assert.match(renderContractPlanner(), /open-tariff-corrections/);
  select(0);
  input("start", "04-12-2026");
  assert.doesNotMatch(renderContractPlanner(), /Alleen opslaan/);
  assert.match(renderContractPlanner(), /Opslaan en gebruiken/);
  act("save-tariff-contract");
  assert.equal(posts.length, 1);
  act("use-tariff-contract");
  await flush();
  assert.equal(posts[1].edit_start, "20260101");
  assert.equal(posts[1].activate_start, "20261204");
  assert.match(renderContractPlanner(), /In gebruik/);
  select(0);
  input("through", "13-12-2026");
  assert.match(renderContractPlanner(), /Opslaan en stoppen/);
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en gebruiken|Alleen opslaan/);
  act("save-tariff-contract");
  act("use-tariff-contract");
  assert.equal(posts.length, 2);
  act("stop-tariff-contract");
  await flush();
  assert.equal(posts[2].stop_use, "1");
  assert.equal(posts[2].edit_start, "20261204");
  assert.equal(posts[2].activate_start, undefined);
  assert.match(renderContractPlanner(), /Verlopen/);
  assert.doesNotMatch(renderContractPlanner(), /In gebruik/);
});

test("verlopen contract aanpassen wijzigt één regel zonder activatie of herberekening", async t => {
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const previous = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const posts = [];
  const original = { start: 20250101, through: 20251231, price_micros: 250000 };
  const changed = { start: 20250102, through: 20251230, mode: "dynamic", fee_micros: 18000 };
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.endsWith("?ticket=1")) return Response.json({ status: "saved" });
    const data = payload(3 + posts.length, [posts.length ? changed : original, before, after]);
    data.carriers[0].using = before.start;
    return Response.json({ ...data, today: 20261214, manual: true });
  };
  t.after(() => {
    act("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const input = (oqContractField, value) => updateContractDraft({ dataset: { oqContractField }, value });
  const edit = () => act("edit-tariff-contract", { dataset: { carrier: "electricity", index: "0" } });
  act("open-tariff-contracts");
  await flush();
  assert.match(renderContractPlanner(), /Bewerk · Stroom · 1 jan 2025/);
  assert.match(renderContractPlanner(), /Tarief toepassen · Stroom · 1 jan 2025/);
  edit();
  assert.match(renderContractPlanner(), /value="0,25"/);
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en gebruiken|Planning intrekken/);
  input("through", "31-12-2026");
  act("save-tariff-contract");
  assert.match(renderContractPlanner(), /overlap|Overlapping|bestaat al|valt samen/i);
  input("start", "02012025");
  input("through", "30122025");
  input("electricityType", "dynamic");
  input("electricityFee", "0,018");
  act("use-tariff-contract");
  assert.equal(posts.length, 0);
  act("save-tariff-contract");
  await flush();
  assert.deepEqual(posts, [{ csrf_token: "test", carrier: "electricity", revision: "3", past_start: "20250101",
    rows: "20250102,20251230,18000,dynamic;20261201,0,300000;20270101,0,180000" }]);
  assert.match(renderContractPlanner(), /Bewerk · Stroom · 2 jan 2025/);
  assert.doesNotMatch(renderContractPlanner(), /Tarief toepassen · Stroom · 2 jan 2025/);
  assert.match(renderContractPlanner(), /In gebruik/);
  edit();
  assert.match(renderContractPlanner(), /value="0,018"/);
});

test("een verlopen gascontract blijft verleden, ook als de opvolger de einddatum bepaalt", async () => {
  const data = { ...payload(7, []), today: 20261214, manual: true };
  const past = { start: 20250101, through: 0, price_micros: 1000000 };
  data.carriers[1].rows = [past, before];
  const initial = normalizeContractPlan(data, "gas");
  const changed = { ...past, price_micros: 1100000 };
  const options = { pastStart: past.start, run: () => assert.fail("geen verzoek verwacht") };
  for (const rows of [[changed], [changed, after], [changed, { ...before, price_micros: 0 }]]) {
    assert.equal((await saveContractPlan(initial, rows, options)).status, "invalid");
  }
  assert.equal((await saveContractPlan(initial, [changed, before], { ...options, activateStart: before.start })).status, "invalid");
  const saved = structuredClone(data);
  saved.carriers.forEach(item => item.revision++);
  saved.carriers[1].rows[0] = changed;
  const replies = [accepted, status("saved"), { status: 200, data: saved }];
  const result = await saveContractPlan(initial, [changed, before], { ...options, run: async (_path, request) => {
    if (request.method === "POST") assert.equal(request.body.get("past_start"), "20250101");
    return replies.shift();
  } });
  assert.equal(result.status, "saved");
  assert.equal(historicalContractRanges(result.plan)[0].through, 20261130);
});

test("verwijderen controleert de volledige tijdlijn, stopkeuze en bevestiging", async () => {
  const snapshot = (revision, rows, using) => {
    const data = { ...payload(revision, rows), today: 20261214, manual: true, can_stop: true, can_remove: true };
    data.carriers[0].using = using;
    return data;
  };
  const initial = normalizeContractPlan(snapshot(5, [before, after], before.start), "electricity");
  const invalid = { run: () => assert.fail("geen verzoek verwacht") };
  for (const [rows, removeStart, stopUse] of [[[], before.start, true], [[after], before.start, false],
    [[before], after.start, true], [[{ ...after, price_micros: 1 }], before.start, true], [[after], 20250101, false]]) {
    assert.equal((await saveContractPlan(initial, rows, { ...invalid, removeStart, stopUse })).status, "invalid");
  }
  for (const saved of [snapshot(6, [after], 0), snapshot(6, [before, after], before.start), snapshot(7, [after], 0)]) {
    const replies = [accepted, status("saved"), { status: 200, data: saved }];
    let posts = 0;
    const result = await saveContractPlan(initial, [after], { removeStart: before.start, stopUse: true, run: async (_path, request) => {
      if (request.method === "POST") {
        posts++;
        assert.deepEqual(Object.fromEntries(request.body), { carrier: "electricity", revision: "5", csrf_token: "test",
          remove_start: "20261201", stop_use: "1", rows: "20270101,0,180000" });
      }
      return replies.shift();
    } });
    assert.equal(posts, 1);
    assert.equal(result.status, saved.carriers[0].revision === 6 && !saved.carriers[0].using ? "saved" : "unconfirmed");
  }
});

test("bevestiging toont opgeslagen gegevens en Escape bewaart het concept, ook bij het laatste contract", async t => {
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const previous = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.endsWith("?ticket=1")) return Response.json({ status: "saved" });
    const data = payload(2 + posts.length, posts.length ? [] : [before]);
    data.carriers[0].using = posts.length ? 0 : before.start;
    return Response.json({ ...data, today: 20261214, manual: true, can_stop: true, can_remove: true });
  };
  t.after(() => {
    act("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  act("open-tariff-contracts");
  await flush();
  act("edit-tariff-contract", { dataset: { carrier: "electricity", index: "0" } });
  updateContractDraft({ dataset: { oqContractField: "electricity" }, value: "0,195" });
  act("cancel-tariff-contract");
  assert.match(renderContractPlanner(), /Verwijderen en stoppen/);
  assert.match(renderContractPlanner(), /0,30 €\/kWh/);
  assert.doesNotMatch(renderContractPlanner(), /0,195|vorige periode loopt door/);
  act("save-tariff-contract");
  act("close-tariff-contracts");
  assert.match(renderContractPlanner(), /value="0,195"/);
  assert.equal(posts.length, 0);
  act("cancel-tariff-contract");
  act("confirm-remove-tariff-contract");
  act("confirm-remove-tariff-contract");
  await flush();
  assert.equal(posts.length, 1);
  assert.equal(posts[0].rows, "");
  assert.equal(posts[0].remove_start, "20261201");
  assert.match(renderContractPlanner(), /Contract verwijderd/);
  assert.doesNotMatch(renderContractPlanner(), /In gebruik/);
});

test("Tarieven volgt de gekozen bron en activeert geen oude instelling na stoppen", async t => {
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { tariffSource } = await import("../js/src/core/tariff-source.js");
  const { state } = await import("../js/src/core/state.js");
  const entities = state.entities;
  t.after(() => { updateTariffWorkspace(null); state.entities = entities; });
  state.entities = { electricityTariffSource: { value: "Fixed" }, gasTariffSource: { value: "Fixed" } };
  const input = { ...payload(4, [{ start: 20260101, through: 0, mode: "dynamic", fee_micros: 22000 }, after]),
    today: 20261215, manual: true, workspace: true };
  Object.assign(input.carriers[0], { managed: true, using: 20260101 });
  Object.assign(input.carriers[1], { managed: false, using: 0 });
  const active = normalizeContractPlan(input, "electricity");
  updateTariffWorkspace(active);
  assert.equal(tariffSource("electricity"), "Dynamic");
  assert.equal(tariffSource("gas"), "Fixed");
  assert.equal(historicalContractRanges(active, true)[0].through, 20261214);
  assert.equal(historicalContractRanges(active, true)[0].price_micros, null);
  input.carriers[0].using = 0;
  updateTariffWorkspace(normalizeContractPlan(input, "electricity"));
  assert.equal(tariffSource("electricity"), "Off");
  assert.equal(tariffSource("gas"), "Fixed");
});

test("vaste stroom bij de jaarwisseling expliciet inplannen, teruglezen en weer intrekken", async t => {
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { handleContractPlannerAction: act, renderContractPlanner, renderTariffWorkspace, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const old = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  t.after(() => {
    act("close-tariff-contracts");
    updateTariffWorkspace(null);
    Object.assign(globalThis, old);
  });
  const rows = [{ ...before, through: 20261231, price_micros: 250000 }, { ...after, price_micros: 300000 }];
  const data = { ...payload(1, rows), today: 20261216, manual: true, workspace: true };
  const power = data.carriers[0];
  Object.assign(power, { using: before.start, managed: true, follow_start: 0 });
  data.carriers[1].managed = false;
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 8 }, { status: 202 });
    }
    if (path.endsWith("?ticket=8")) {
      for (const item of data.carriers) item.revision++;
      power.follow_start = Number(posts.at(-1).follow_start);
      return Response.json({ status: "saved" });
    }
    return Response.json(data);
  };
  const open = () => act("open-tariff-contracts", { dataset: { inline: "1", carrier: "electricity", index: "1", start: "20270101" } });
  const current = normalizeContractPlan(data, "electricity");
  updateTariffWorkspace(current);
  open();
  assert.match(renderContractPlanner(), /data-follow="1">Opslaan en inplannen<\/button>/);
  const type = value => updateContractDraft({ dataset: { oqContractField: "electricityType" }, value });
  type("dynamic");
  assert.doesNotMatch(renderContractPlanner(), /Opslaan en inplannen/);
  type("fixed");
  act("save-tariff-contract", { dataset: { follow: "1" } });
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(posts[0].follow_start, "20270101");
  assert.equal(posts[0].activate_start, undefined);
  const scheduled = normalizeContractPlan(data, "electricity");
  const workspace = plan => renderTariffWorkspace(plan, { electricity: "", gas: "" }, "");
  assert.match(workspace(scheduled), /Start automatisch/);
  assert.doesNotMatch(workspace(scheduled), /open-tariff-corrections/);
  const past = { ...before, start: 20261101, through: 20261130 };
  const history = workspace({ ...scheduled, timelines: { ...scheduled.timelines, electricity: [past, ...scheduled.timelines.electricity] } });
  assert.doesNotMatch(history, /open-tariff-corrections/);
  assert.match(history, /open-tariff-contracts[^>]+data-start="20261101"/);
  open();
  assert.match(renderContractPlanner(), /Opslaan zonder automatische start/);
  act("save-tariff-contract");
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(posts[1].follow_start, "0");
  const wrong = [accepted, status("saved"), { status: 200, data }];
  const result = await saveContractPlan(scheduled, rows, { followStart: after.start, run: async () => wrong.shift(), wait: async () => {} });
  assert.equal(result.status, "unconfirmed");
});

test("Tarieven verwijdert één periode op datum na bevestiging en controleert de resterende planning", async t => {
  const { tariffWorkspace, updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { handleContractPlannerAction: act, renderContractPlanner, renderTariffWorkspace } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const old = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  t.after(() => {
    act("close-tariff-contracts");
    updateTariffWorkspace(null);
    Object.assign(globalThis, old);
  });
  const active = { start: 20261214, through: 20261220, price_micros: 250000 };
  const future = { start: 20261225, through: 20270109, price_micros: 170000 };
  const data = { ...payload(1, [active, future]), today: 20261216, manual: true, workspace: true,
    can_stop: true, can_remove: true, remove_by_date: true };
  const power = data.carriers[0];
  Object.assign(power, { using: active.start, managed: true, follow_start: 0 });
  data.carriers[1].managed = false;
  const posts = [];
  let reject = true, reads = 0;
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      if (reject === 400) return new Response(null, { status: 400 });
      return Response.json({ ticket: 8 }, { status: 202 });
    }
    if (path.endsWith("?ticket=8")) {
      if (reject) return Response.json({ status: "invalid" });
      for (const item of data.carriers) item.revision++;
      power.using = 0;
      power.rows = [future];
      return Response.json({ status: "saved" });
    }
    reads++;
    return Response.json(data);
  };
  updateTariffWorkspace(normalizeContractPlan(data, "electricity"));
  const screen = () => renderTariffWorkspace(tariffWorkspace.plan, { electricity: "", gas: "" }, "");
  const open = (row, index) => act("open-tariff-contracts", { dataset: {
    inline: "1", carrier: "electricity", index: String(index), start: String(row.start), remove: "1" } });
  assert.match(screen(), /Na 20 dec 2026 is er geen actief tarief/);
  assert.match(screen(), /Start niet automatisch/);
  assert.match(screen(), /Verwijder · Stroom · 25 dec 2026/);
  open(future, 1);
  assert.doesNotMatch(renderContractPlanner(), /Verwijderen en stoppen/);
  act("discard-tariff-contract");
  assert.equal(renderContractPlanner(), "");
  assert.equal(posts.length, 0);
  open(active, 0);
  assert.match(renderContractPlanner(), /Verwijderen en stoppen/);
  act("confirm-remove-tariff-contract");
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(renderContractPlanner(), "");
  assert.match(screen(), /niet verwijderd/);
  assert.equal(tariffWorkspace.plan.using.electricity, active.start);
  assert.equal(posts.length, 1);
  assert.equal(reads, 1);
  reject = 400;
  open(active, 0);
  act("confirm-remove-tariff-contract");
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(renderContractPlanner(), "");
  assert.match(screen(), /HTTP 400/);
  assert.equal(reads, 2);
  assert.equal(posts.length, 2);
  reject = false;
  open(active, 0);
  act("confirm-remove-tariff-contract");
  act("confirm-remove-tariff-contract");
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(posts.length, 3);
  assert.deepEqual(posts[2], { carrier: "electricity", revision: "1", csrf_token: "test",
    remove_date: "20261214", stop_use: "1" });
  assert.match(screen(), /Contract verwijderd/);
  assert.deepEqual(tariffWorkspace.plan.timelines.electricity, [future]);
  assert.equal(tariffWorkspace.plan.using.electricity, 0);
});

test("geplande stroom en gas worden samen bevestigd op hun opgeslagen ingangsdatum", async () => {
  const overnight = { start: 20270101, through: 0, mode: "daily", normal_micros: 310000, off_micros: 190000,
    off_start: 23, off_end: 7, scheduled: true };
  const dynamic = { start: 20270101, through: 0, mode: "dynamic", fee_micros: 90000, scheduled: true };
  const current = payload(2, [{ ...before, through: 20271231 }]);
  Object.assign(current, { today: 20261216, manual: true, workspace: true, scheduled_tariffs: true });
  for (const carrier of current.carriers) carrier.managed = false;
  const power = [...current.carriers[0].rows, overnight];
  const next = structuredClone(current);
  next.carriers[0].rows = power;
  next.carriers[1].rows = [dynamic];
  for (const carrier of next.carriers) carrier.revision++;
  const plan = { ...normalizeContractPlan(current, "electricity"), carrier: "both" };
  const submit = async (rows, saved) => saveContractPlan(plan, power, {
    gasRows: rows, followStart: 20270101, wait: async () => {},
    run: async (path, options) => {
      if (options?.method === "POST") {
        assert.equal(options.body.get("follow_start"), "20270101");
        assert.equal(options.body.get("carrier"), "both");
        assert.equal(options.body.has("activate_start"), false);
        return accepted;
      }
      return path.includes("ticket=") ? status("saved") : { status: 200, data: saved };
    },
  });
  assert.equal((await submit([dynamic], next)).status, "saved");
  const missing = structuredClone(next);
  missing.carriers[1].rows[0].scheduled = false;
  assert.equal((await submit([dynamic], missing)).status, "unconfirmed");
});

test("Opslaan op een actuele periode activeert gas met één actie", async t => {
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const previous = { window: globalThis.window, fetch: globalThis.fetch };
  const posts = [];
  const today = 20261215;
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.endsWith("?ticket=1")) return Response.json({ status: "saved" });
    const data = payload(posts.length, []);
    data.carriers[0].managed = false;
    Object.assign(data.carriers[1], { managed: posts.length > 0, using: posts.length ? today : 0,
      rows: posts.length ? [{ start: today, through: 0, mode: "dynamic", fee_micros: 90000 }] : [] });
    return Response.json({ ...data, today, manual: true, workspace: true, scheduled_tariffs: true });
  };
  t.after(() => {
    act("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const input = (oqContractField, value) => updateContractDraft({ dataset: { oqContractField }, value });
  act("open-tariff-contracts");
  await flush();
  act("add-tariff-contract");
  input("carrier", "gas");
  input("start", "15-12-2026");
  input("gasType", "dynamic");
  input("gasFee", "0,09");
  const form = renderContractPlanner();
  assert.match(form, /data-oq-action="use-tariff-contract"[^>]*>Opslaan<\/button>/);
  assert.doesNotMatch(form, /Alleen opslaan|Opslaan en gebruiken/);
  assert.match(form, /De nieuwe prijs geldt zodra je opslaat/);
  act("use-tariff-contract");
  await flush();
  assert.equal(posts.length, 1);
  assert.equal(posts[0].carrier, "gas");
  assert.equal(posts[0].activate_start, String(today));
  assert.equal(posts[0].follow_start, undefined);
});

test("een bevestigde historische wijziging biedt gevolgen aan zonder automatisch kosten te wijzigen", async t => {
  const prior = { window: globalThis.window, fetch: globalThis.fetch, __OQ_PREVIEW__: globalThis.__OQ_PREVIEW__ };
  globalThis.__OQ_PREVIEW__ = false;
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  const { handleContractPlannerAction: act, renderContractPlanner, updateContractDraft } =
    await import("../js/src/settings/tariff-contract-planner.js");
  const { handleTariffCorrectionAction: costs, renderTariffCorrections } = await import("../js/src/features/tariff-corrections.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  globalThis.window = Object.create(globalThis);
  window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  const existing = { start: 20261214, through: 20261214, price_micros: 250000 };
  const catalog = { ...payload(1, [existing]), today: 20261216, manual: true, workspace: true };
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
  const flush = () => new Promise(resolve => setImmediate(resolve));
  act("open-tariff-contracts", { dataset: { inline: "1", carrier: "electricity", index: "0", start: "20261214" } });
  updateContractDraft({ dataset: { oqContractField: "electricity" }, value: "0,30" });
  act("save-tariff-contract");
  await flush();
  assert.match(renderContractPlanner(), /Bekijk gevolgen/);
  assert.equal(writes.length, 1);
  costs("review-tariff-corrections");
  await flush();
  assert.match(renderTariffCorrections(), /Aanvulling[\s\S]*1,20[\s\S]*2,64/);
  assert.equal(writes[1].method, "1");
  assert.equal(writes[1].contract_revision, "2");
  costs("toggle-review-tariff-corrections");
  await flush();
  assert.match(renderTariffCorrections(), /Kosten na herberekenen[\s\S]*3,00/);
  assert.equal(writes[2].method, "6");
  assert.deepEqual(writes.slice(1).map(item => item.action), ["preview", "preview"]);
});
