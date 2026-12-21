import assert from "node:assert/strict";
import test from "node:test";

import { correctionEuros, correctionRule, dateBefore, loadCorrections, runCorrection } from "../js/src/core/tariff-corrections.js";

const rule = correctionRule({ carrier: "gas", start: "2025-03-30", through: "2025-03-30", price: "1,20", method: 2 });
const plan = { csrf_token: "fixture", revision: 5, rules: [{ ...rule, needs_review: false, from_contract: false }] };
const response = { method: 2, status: "preview", can_confirm: true, days: 1, covered: 1, absent: 0, unreadable: 0,
  measured_units: 0, estimated_units: 1000000, priced_units: 1000000, unpriced_units: 1000000, original_days: 1, corrected_days: 1, original_pico: "270000000000", corrected_pico: "250000000000",
  difference_pico: "-20000000000" };
const accepted = { status: 202, data: { ticket: 19 } };

test("historic periods are closed by civil date, including spring DST and leap day", () => {
  assert.deepEqual(rule, { carrier: "gas", start: 20250330, until: 20250331, price_micros: 1_200_000, method: 2 });
  assert.equal(dateBefore(20250331), 20250330);
  const draft = { carrier: "electricity", start: "2024-02-29", through: "2024-02-29", price: "-0.001", method: 2 };
  assert.deepEqual(correctionRule(draft), { carrier: "electricity", start: 20240229, until: 20240301, price_micros: -1000, method: 2 });
  for (const changes of [{ through: "" }, { through: "2024-02-28" }, { through: "2026-03-01" }, { price: "1e-2" }])
    assert.equal(correctionRule({ ...draft, ...changes }), null);
});

test("preserves unknown amounts and rounds exact pico-euros symmetrically", () => {
  assert.equal(correctionEuros(null, "nl-NL"), null);
  assert.match(correctionEuros("270000000000", "nl-NL"), /0,27/);
  assert.match(correctionEuros("-5000000000", "nl-NL"), /-.*0,01/);
  assert.match(correctionEuros("5000000000", "en-GB"), /0\.01/);
});

test("list rejects wrong revisions and malformed rows", async () => {
  assert.deepEqual(await loadCorrections(async () => ({ status: 200, data: plan })), plan);
  for (const bad of [{ revision: -1 }, { rules: [{ ...rule, until: 0 }] }, { csrf_token: "" }])
    await assert.rejects(loadCorrections(async () => ({ status: 200, data: { ...plan, ...bad } })));
});

test("preview sends signed prices and exclusive civil dates; waits through transient lock contention", async () => {
  const calls = [];
  const replies = [accepted, { status: 503 }, { status: 200, data: { status: "pending" } }, { status: 200, data: response }];
  const run = async (path, options) => {
    calls.push(path);
    if (!path) assert.deepEqual(Object.fromEntries(options.body), {
      action: "preview", carrier: "gas", rule: "20250330,20250331,1200000", method: "2", revision: "5", csrf_token: "fixture",
    });
    return replies.shift();
  };
  assert.deepEqual(await runCorrection(plan, "preview", { rule }, { run, wait: async () => {} }), { ...response, ticket: 19 });
  assert.deepEqual(calls, ["", "?ticket=19", "?ticket=19", "?ticket=19"]);
});

test("confirm never repeats the POST or interprets a missing, pending or invalid result as saved", async () => {
  for (const replies of [[null], [accepted, { status: 410 }], [accepted, { status: 200, data: { status: "saved_result" } }]]) {
    let posts = 0;
    const run = async (_path, options) => {
      if (options.method === "POST") {
        assert.deepEqual(Object.fromEntries(options.body), { action: "confirm", preview: "19", csrf_token: "fixture" });
        posts++;
      }
      const result = replies.shift();
      if (!result) throw Error("offline");
      return result;
    };
    assert.deepEqual(await runCorrection(plan, "confirm", { preview: 19 }, { run }), { status: "unconfirmed" });
    assert.equal(posts, 1);
  }
  const bad = { ...response, corrected_pico: null };
  const run = async path => path ? { status: 200, data: bad } : accepted;
  assert.deepEqual(await runCorrection(plan, "preview", { rule }, { run }), { status: "unconfirmed" });
});

test("toont deelbedragen en laat eerdere herberekeningen zonder broncontract apart intrekken", async t => {
  const preview = globalThis.__OQ_PREVIEW__;
  globalThis.__OQ_PREVIEW__ = false;
  t.after(() => { globalThis.__OQ_PREVIEW__ = preview; });
  const { handleTariffCorrectionAction: act, renderTariffCorrections: html, updateCorrectionDraft } =
    await import("../js/src/features/tariff-corrections.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  const saved = { ...rule, method: 6, needs_review: false, from_contract: true };
  const old = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  setLocale("nl");
  let contract = true, undo = false, needsReview = false, ticket = 0, pending;
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (path.endsWith("/contracts")) return Response.json({ csrf_token: "mock", today: 20261214,
      carriers: ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false,
        rows: contract && carrier === "gas" ? [{ start: 20250329, through: 20250331, price_micros: 1200000 }] : [] })) });
    if (options.method === "POST") {
      const command = Object.fromEntries(options.body);
      posts.push(command);
      undo = command.action === "undo";
      pending = undo ? { status: "saved" } : { ...response, days: 3, absent: 2, priced_units: 1000000, unpriced_units: 0, difference_pico: null, method: Number(command.method || 0),
        ...(command.action === "read" ? { status: "saved_result", can_confirm: false } : {}) };
      return Response.json({ ticket: ++ticket }, { status: 202 });
    }
    if (path.includes("?ticket=")) return Response.json(pending);
    return Response.json({ ...plan, rules: contract ? [] : [{ ...saved, needs_review: undo || needsReview }] });
  };
  const click = mode => act(mode + "-tariff-corrections", { dataset: { index: "0" } });
  const flush = () => new Promise(resolve => setImmediate(resolve));
  t.after(() => {
    click("close");
    Object.assign(globalThis, old);
  });
  click("open");
  await flush();
  assert.match(html(), /Beschikbare tarieven/);
  assert.doesNotMatch(html(), /Toegepaste tarieven|Handmatig tarief invoeren|Tarief vergelijken/);
  click("compare");
  click("add");
  assert.doesNotMatch(html(), /preview-tariff-corrections/);
  click("choose");
  assert.doesNotMatch(html(), /type="date"/);
  updateCorrectionDraft({ dataset: { oqContractField: "start" }, value: "29032025" });
  click("preview");
  await flush();
  assert.equal(posts[0].rule, "20250329,20250401,1200000");
  assert.match(html(), /≈ €\s*0,25 aan gaskosten aanvullen/);
  assert.match(html(), /De aanvulling geldt voor één dag/);
  assert.match(html(), /Voor 2 van de 3 dagen ontbreken betrouwbare gegevens/);
  assert.doesNotMatch(html(), /na aanvullen|Na aanvullen|oq-correction-totals/);
  assert.doesNotMatch(html(), /Verschil|Prijzen vervangen/);
  click("back");
  assert.match(html(), /value="29032025"/);
  click("close");
  contract = false;
  click("open");
  await flush();
  click("view");
  await flush();
  assert.match(html(), /gewijzigd of verwijderd/);
  assert.match(html(), /Kosten herberekend/);
  assert.match(html(), /Na herberekening · ≈ €\s*0,25/);
  assert.match(html(), /Voor 2 van de 3 dagen ontbreken betrouwbare gegevens/);
  assert.doesNotMatch(html(), /Oorspronkelijk geboekt|Verschil|edit-tariff-corrections|Je kunt deze berekening niet toepassen/);
  assert.match(html(), /Herberekening terugdraaien/);
  click("remove");
  assert.match(html(), /Deze aanpassing vervalt in Verbruik/);
  click("undo");
  await flush();
  assert.match(html(), /niet bevestigd/);
  assert.doesNotMatch(html(), /Kostenaanpassing teruggedraaid/);
  assert.equal(posts.filter(item => item.action === "undo").length, 1);
  click("close");
  needsReview = true;
  click("open");
  await flush();
  click("view");
  await flush();
  assert.match(html(), /Opnieuw beoordelen/);
  assert.doesNotMatch(html(), /Na herberekening|0,25/);
});

test("dynamisch vereist een eigen gemiddelde en accepteert geen oude vervangingsberekening", async () => {
  const draft = { carrier: "electricity", start: "2026-12-14", through: "2026-12-14", method: 2,
    contract: { start: 20260101, through: 20261214, mode: "dynamic", fee_micros: 22000 } };
  assert.equal(correctionRule({ ...draft, price: "" }), null);
  const average = correctionRule({ ...draft, price: "0,30" });
  assert.equal(average.price_micros, 300000);
  const extended = plan;
  const submit = result => runCorrection(extended, "preview", { rule: average, contractRevision: 7 }, {
    run: async (path, options) => {
      if (path) return { status: 200, data: result };
      const form = Object.fromEntries(options.body);
      assert.equal(form.rule, "20261214,20261215,300000");
      assert.equal(form.method, "2");
      assert.equal(form.contract_revision, "7");
      return accepted;
    },
  });
  assert.equal((await submit({ ...response, method: 0 })).status, "unconfirmed");
  assert.equal((await submit({ ...response, method: 2 })).status, "preview");
});

test("normaal/dal behoudt zijn methode-ID en het vervallen methode-ID wordt geweigerd", async () => {
  const draft = { carrier: "electricity", start: "2026-10-25", through: "2026-10-25", price: "0,30" };
  const dual = correctionRule({ ...draft, method: 5, basis: 1, contract: {
    start: 20260101, through: 20261214, mode: "nl", off_micros: 200000, off_start: 23, off_end: 7 } });
  const extended = { ...plan, rules: [{ ...dual, needs_review: false }] };
  const saved = await loadCorrections(async () => ({ status: 200, data: extended }));
  const run = async (path, options) => {
    if (path) return { status: 200, data: { ...response, method: 5, status: "saved_result", can_confirm: false } };
    assert.equal(options.body.get("dual"), "nl,200000,23,7");
    return accepted;
  };
  assert.equal((await runCorrection(saved, "read", { rule: saved.rules[0] }, { run })).status, "saved_result");
  assert.equal(correctionRule({ ...draft, method: 3 }), null);
  const reserved = { ...rule, method: 3 };
  assert.equal((await runCorrection(saved, "preview", { rule: reserved }, { run: () => assert.fail() })).status, "invalid");
});

test("in Verbruik alleen de ontbrekende 4 kWh aanvullen en weer intrekken", async t => {
  const prior = { window: globalThis.window, fetch: globalThis.fetch, __OQ_PREVIEW__: globalThis.__OQ_PREVIEW__ };
  globalThis.__OQ_PREVIEW__ = false;
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  const { handleTariffCorrectionAction: act, renderTariffCorrections: html, updateCorrectionDraft } =
    await import("../js/src/features/tariff-corrections.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  setLocale("nl");
  const saved = { carrier: "electricity", start: 20261214, until: 20261215, price_micros: 300000,
    method: 2, from_contract: true, needs_review: false, off_start: 0, off_end: 0, off_micros: 0 };
  const commands = [];
  let revision = 0, pending;
  globalThis.fetch = async (path, options) => {
    if (path.endsWith("/contracts")) return Response.json({ csrf_token: "mock", today: 20261215,
      carriers: ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false,
        rows: carrier === "electricity" ? [{ start: 20260101, through: 20261231, mode: "dynamic", fee_micros: 22000 }] : [] })) });
    if (options.method === "POST") {
      const command = Object.fromEntries(options.body);
      commands.push(command);
      if (["confirm", "undo"].includes(command.action)) {
        revision++;
        pending = { status: "saved" };
      } else {
        const preview = command.action === "preview";
        pending = { ...response, method: 2, status: preview ? "preview" : "saved_result", can_confirm: preview,
          original_pico: "1440000000000", corrected_pico: "1200000000000", difference_pico: null, estimated_units: 4000000,
          priced_units: 6000000, unpriced_units: 4000000 };
      }
      return Response.json({ ticket: commands.length }, { status: 202 });
    }
    if (path.includes("?ticket=")) return Response.json(pending);
    return Response.json({ csrf_token: "mock", revision, rules: revision === 1 ? [saved] : [] });
  };
  const click = async (id, dataset = {}) => {
    act(id + "-tariff-corrections", { dataset });
    await new Promise(resolve => setImmediate(resolve));
  };
  t.after(() => {
    act("close-tariff-corrections");
    Object.assign(globalThis, prior);
  });
  await click("open");
  await click("choose", { index: "0" });
  assert.match(html(), /Gemiddeld tarief/);
  assert.doesNotMatch(html(), /0[,.]022/);
  await click("preview");
  assert.equal(commands.length, 0);
  updateCorrectionDraft({ dataset: { oqCorrectionField: "price" }, value: "0,30" });
  updateCorrectionDraft({ dataset: { oqContractField: "start" }, value: "14122026" });
  await click("preview");
  assert.equal(commands[0].method, "2");
  assert.equal(commands[0].rule, "20261214,20261215,300000");
  assert.match(html(), /≈ €\s*1,20 aan stroomkosten aanvullen/);
  assert.match(html(), /Voor 4 kWh zonder geboekte prijs, geschat met je gemiddelde van €\s*0,30 per kWh/);
  assert.match(html(), /<details><summary>Bekijk berekening<\/summary>/);
  assert.match(html(), /Al geboekt €\s*1,44 \+ aanvulling €\s*1,20 = ≈ €\s*2,64/);
  assert.match(html(), /Aanvulling opslaan/);
  assert.match(html(), /4 kWh × 0,30 €\/kWh = €\s*1,20/);
  assert.doesNotMatch(html(), /Verschil/);
  await click("apply");
  assert.match(html(), /Kostenaanpassing opgeslagen/);
  await click("close");
  await click("open");
  await click("view", { index: "0" });
  assert.match(html(), /≈ €\s*1,20 aan stroomkosten aangevuld/);
  assert.match(html(), /2,64/);
  assert.match(html(), /Aanvulling terugdraaien/);
  assert.doesNotMatch(html(), /apply-tariff-corrections|Je kunt deze berekening niet toepassen/);
  await click("remove");
  assert.doesNotMatch(html(), /2,64/);
  assert.equal(commands.length, 3);
  await click("undo");
  assert.match(html(), /Kostenaanpassing teruggedraaid/);
  assert.deepEqual(commands.map(item => item.action), ["preview", "confirm", "read", "undo"]);
});

async function applyRate(t, row, preview, { rules = [], afterEdit = false } = {}) {
  const prior = { window: globalThis.window, fetch: globalThis.fetch, __OQ_PREVIEW__: globalThis.__OQ_PREVIEW__ };
  globalThis.__OQ_PREVIEW__ = false;
  globalThis.window = Object.create(globalThis);
  globalThis.window.location = { pathname: "/openquatt.html" };
  const { handleTariffCorrectionAction: act, renderTariffCorrections: html,
    openHistoricalReview, updateCorrectionDraft } =
    await import("../js/src/features/tariff-corrections.js");
  const { setLocale } = await import("../js/src/i18n/index.js");
  setLocale("nl");
  const posts = [];
  let pending;
  globalThis.fetch = async (path, options) => {
    if (path.endsWith("/contracts")) return Response.json({ csrf_token: "mock", today: 20261216,
      carriers: ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false, rows: carrier === "electricity"
        ? [{ start: 20261214, through: 20261215, ...row }] : [] })) });
    if (options.method === "POST") {
      const command = Object.fromEntries(options.body);
      posts.push(command);
      if (command.action === "confirm") {
        rules = [{ carrier: "electricity", method: Number(posts[0].method), from_contract: true, needs_review: false,
          price_micros: row.price_micros, start: 20261214, until: 20261216 }];
        pending = { status: "saved" };
      } else {
        pending = { ...response, days: 2, original_days: 2, corrected_days: 2, covered: 2,
          method: Number(command.method), ...preview,
          ...(command.action === "read" ? { status: "saved_result", can_confirm: false } : {}) };
      }
      return Response.json({ ticket: posts.length }, { status: 202 });
    }
    if (path.includes("?ticket=")) return Response.json(pending);
    return Response.json({ csrf_token: "mock", revision: rules.length, rules });
  };
  const click = async id => {
    act(id + "-tariff-corrections", { dataset: { index: "0" } });
    await new Promise(resolve => setImmediate(resolve));
  };
  const change = (field, value) => updateCorrectionDraft({ dataset: { oqCorrectionField: field }, value, checked: true });
  t.after(() => {
    act("close-tariff-corrections");
    Object.assign(globalThis, prior);
  });
  if (afterEdit) openHistoricalReview("electricity", 20261214, 3);
  else act("open-tariff-corrections");
  await new Promise(resolve => setImmediate(resolve));
  if (!afterEdit) {
    assert.match(html(), /data-oq-action="choose-tariff-corrections"/);
    await click("choose");
  }
  return { html, click, change, posts };
}

const fixedProjection = { measured_units: 10000000, estimated_units: 0, priced_units: 10000000, unpriced_units: 0,
  original_pico: "2700000000000", corrected_pico: "2500000000000", difference_pico: "-200000000000" };

test("vervangen vereist een expliciete keuze, een voorvertoning en een afzonderlijke bevestiging", async t => {
  const { getTariffCosts } = await import("../js/src/core/tariff-corrections.js");
  const revision = getTariffCosts().revision;
  const { html, click, change, posts } = await applyRate(t, { price_micros: 250000 }, fixedProjection);
  assert.match(html(), /value="fill" checked/);
  assert.doesNotMatch(html(), /value="replace" checked/);
  await click("apply");
  assert.equal(posts.length, 0);
  change("action", "replace");
  await click("preview");
  assert.equal(posts.length, 1);
  assert.equal(posts[0].method, "6");
  assert.equal(posts[0].from_contract, "1");
  assert.equal(posts[0].dual, undefined);
  assert.match(html(), /Voor 10 kWh, tegen €\s*0,25 per kWh/);
  assert.match(html(), /Na herberekening · €\s*2,50/);
  assert.match(html(), /<details><summary>Bekijk berekening<\/summary>/);
  assert.match(html(), /Geboekt · gemiddeld 0,27 €\/kWh/);
  assert.match(html(), /10 kWh × 0,25 €\/kWh = €\s*2,50/);
  assert.match(html(), /Verschil[\s\S]*0,20/);
  assert.match(html(), /Kosten herberekenen/);
  assert.doesNotMatch(html(), /Aanvulling|Normaal|Na aanvullen/);
  change("action", "fill");
  await click("apply");
  assert.equal(posts[1].preview, "1");
  assert.equal(posts[1].action, "confirm");
  assert.match(html(), /Kostenaanpassing opgeslagen/);
  await click("view");
  assert.match(html(), /Kosten herberekend/);
  assert.match(html(), /Na herberekening · €\s*2,50/);
  assert.match(html(), /Oorspronkelijk geboekt · €\s*2,70/);
  assert.match(html(), /Herberekening terugdraaien/);
  assert.equal(getTariffCosts().revision, revision + 1);
});

test("dynamisch vervangen gebruikt alleen de eigen invoer en toont geen verschil bij ongelijke dekking", async t => {
  const { html, click, change, posts } = await applyRate(t, { mode: "dynamic", fee_micros: 22000 },
    { ...fixedProjection, priced_units: 6000000, unpriced_units: 4000000, measured_units: 0, estimated_units: 10000000 });
  change("action", "replace");
  await click("preview");
  assert.equal(posts.length, 0);
  assert.match(html(), /Vul voor een schatting/);
  change("price", "0,25");
  await click("preview");
  assert.equal(posts[0].method, "7");
  assert.equal(posts[0].rule, "20261214,20261216,250000");
  assert.equal(posts[0].dual, undefined);
  assert.match(html(), /Schatting/);
  assert.match(html(), /Voor 10 kWh, geschat met je gemiddelde van €\s*0,25 per kWh/);
  assert.match(html(), /Na herberekening · ≈ €\s*2,50/);
  assert.match(html(), /De bedragen zijn onvolledig of gaan over verschillende hoeveelheden verbruik/);
  assert.doesNotMatch(html(), /Verschil|0,022|Aanvulling/);
  await click("back");
  assert.match(html(), /value="replace" checked/);
  change("action", "fill");
  assert.match(html(), /value="fill" checked/);
});

test("Een oud dynamisch tarief bewerken biedt herberekenen van geboekt verbruik aan", async t => {
  const { html, click, change, posts } = await applyRate(t, { mode: "dynamic", fee_micros: 22000 },
    { ...fixedProjection, measured_units: 0, estimated_units: 10000000 }, { afterEdit: true });
  assert.match(html(), /value="replace"/);
  change("action", "replace");
  change("price", "0,25");
  await click("preview");
  assert.equal(posts[0].method, "7");
});

test("normaal/dal vult aan met uurverbruik en alleen op verzoek met een schatting", async t => {
  const { html, click, change, posts } = await applyRate(t,
    { mode: "nl", normal_micros: 300000, off_micros: 210000, off_start: 23, off_end: 7 },
    { ...fixedProjection, priced_units: 0, unpriced_units: 10000000, hourly_pico: "1250000000000", hourly_days: 1,
      estimated_pico: "1250000000000", estimated_days: 1 });
  assert.match(html(), /value="fill" checked/);
  change("estimate", "1");
  await click("preview");
  assert.equal(posts[0].method, "5");
  assert.equal(posts[0].basis, "2");
  assert.equal(posts[0].dual, "nl,210000,23,7");
  assert.match(html(), /Normaal 0,30 €\/kWh · Dal 0,21 €\/kWh/);
  assert.match(html(), /Met gemeten uurverbruik/);
  assert.match(html(), /Geschatte aanvulling/);
  assert.doesNotMatch(html(), / × |Verschil/);
});

test("een oud normaal/daltarief kan geboekte bedragen herberekenen met gemeten uurverbruik", async t => {
  const { html, click, change, posts } = await applyRate(t,
    { mode: "nl", normal_micros: 300000, off_micros: 210000, off_start: 23, off_end: 7 },
    { ...fixedProjection, priced_units: 10000000, unpriced_units: 0, hourly_pico: "2600000000000", hourly_days: 2,
      estimated_pico: null, estimated_days: 0 }, { afterEdit: true });
  assert.match(html(), /value="fill" checked/);
  change("action", "replace");
  await click("preview");
  assert.equal(posts[0].method, "9");
  assert.equal(posts[0].basis, "1");
  assert.equal(posts[0].dual, "nl,210000,23,7");
  assert.match(html(), /Met gemeten uurverbruik/);
  assert.doesNotMatch(html(), /Geschatte aanvulling/);
});

test("een bestaande correctie blokkeert ook expliciet vervangen totdat de gebruiker die terugdraait", async t => {
  const { html, click, change, posts } = await applyRate(t, { price_micros: 250000 }, fixedProjection,
    { rules: [{ ...rule, method: 1, carrier: "electricity", start: 20261215, until: 20261216, from_contract: true, needs_review: false }] });
  change("action", "replace");
  await click("preview");
  assert.equal(posts.length, 0);
  assert.match(html(), /draai de eerdere berekening eerst terug/);
});

test("aanvullen zonder ontbrekende prijzen kan niet worden bevestigd", async t => {
  const { html, click, posts } = await applyRate(t, { price_micros: 250000 },
    { ...fixedProjection, can_confirm: false, corrected_pico: null, corrected_days: 0, measured_units: 0 });
  await click("preview");
  assert.equal(posts[0].method, "1");
  assert.match(html(), /geen ontbrekende prijzen/);
  assert.doesNotMatch(html(), /apply-tariff-corrections|Prijzen vervangen/);
});
