import test from "node:test";
import assert from "node:assert/strict";

globalThis.__OQ_PREVIEW__ = false;
globalThis.localStorage = { getItem: () => null };
const { unpricedPeriods } = await import("../js/src/views/energy-costs.js");
const { refreshUnpricedHistory, getUnpricedHistory } = await import("../js/src/features/unpriced-history.js");
const { renderTariffHistory, renderUnpricedHistory, handleTariffCorrectionAction, renderTariffCorrections, tariffHistorySummary } = await import("../js/src/features/tariff-corrections.js");
const { handleContractPlannerAction, renderContractPlanner, updateContractDraft } = await import("../js/src/settings/tariff-contract-planner.js");
const { setLocale } = await import("../js/src/i18n/index.js");
setLocale("nl", { persist: false, notify: false });
const plan = { revision: 3, today: 20261216, available: true, timelines: { electricity: [], gas: [] } };
const head = "@schema|3\n@csrf|boot.0\n@day_retention|1|512|16|2\n@bounds|16|20250101|20261215\n@range|0|0|0\n";
const day = (seq, date, wh, flags = 0) => [seq, date, flags, wh, wh, 0, 0, 0, 0, 0].join("|");

test("een heel jaar met gemeten nulverbruik blijft één periode, geen koppeling over ontbrekende dagen", () => {
  const days = Array.from({ length: 365 }, (_, i) =>
    day(i, new Date(Date.UTC(2025, 0, i + 1)).toISOString().slice(0, 10).replaceAll("-", ""), i && i <= 124 ? 0 : 1250));
  const rows = unpricedPeriods([...days, day(365, 20260101, 200), day(366, 20260103, 600)].reverse().join("\n"), plan, new Map());
  assert.deepEqual(rows.map(r => [r.start, r.through, r.count, r.units]), [
    [20260103, 20260103, 1, 600000], [20260101, 20260101, 1, 200000], [20250101, 20251231, 241, 301250000],
  ]);
  assert.doesNotMatch(renderUnpricedHistory({ periods: rows, revision: 1 }), /verbruiksdagen/);
});

test("alleen bekende volumes, geen valse gaten bij nulprijs, ontbrekende kostenregel, onvolledige dag of actief tarief", () => {
  const lines = [
    day(0, 20261201, 1000, 2), "@cost|0|20261201|0|0|0|0|0|0|1",
    day(1, 20261202, 2000, 2), "@cost|1|20261202|-100|0|250000|100000|0|100000|33",
    day(2, 20261203, 1000, 2), "@cost|2|20261203|0|0|500000|0|0|0|4",
    day(3, 20261204, 1000, 2), day(4, 20261205, 1000, 1), day(5, 20261206, -1),
    day(6, 20261207, 0), day(7, 20261208, 1000), day(8, 20261208, 10), day(9, plan.today, 900),
  ];
  const result = changes => unpricedPeriods(lines.join("\n"), plan, changes).map(r => [r.carrier, r.start, r.units]);
  assert.deepEqual(result(new Map()), [["electricity", 20261208, 10000], ["electricity", 20261202, 250000], ["gas", 20261202, 100000]]);
  assert.deepEqual(result(new Map([[20261208, { electricity: { sequence: 8 } }], [20261202, { gas: { sequence: 1 } }]])),
    [["electricity", 20261202, 250000]]);
});

test("tariefgrenzen, zomer- en wintertijd gebruiken aansluitende lokale datums", () => {
  const raw = [20260328, 20260329, 20260330, 20261024, 20261025, 20261026].map((date, i) => day(i, date, 100)).join("\n");
  const catalogue = { ...plan, timelines: { gas: [], electricity: [{ start: 20260329, through: 20261026, price_micros: 300000 }] } };
  const rows = unpricedPeriods(raw, catalogue, new Map());
  assert.deepEqual(rows.map(r => [r.start, r.through, !!r.contract]),
    [[20261024, 20261026, true], [20260329, 20260330, true], [20260328, 20260328, false]]);
});

test("periodekeuze leest alle dagen één keer en een vertraagd antwoord kan geen nieuwere lijst vervangen", async () => {
  let answer;
  const old = refreshUnpricedHistory(head.replace("0|0|0", "1|2|1"), () => new Promise(resolve => { answer = resolve; }),
    () => assert.fail(), async () => plan);
  const recent = head.replace("boot", "new");
  const raw = recent + day(1, 20261212, 1500);
  let reads = 0;
  const check = () => refreshUnpricedHistory(recent.replace("0|0|0", "1|2|1"), async path => {
    assert.equal(path, "/energy/history?hours=0");
    reads++;
    return raw;
  }, () => {}, async () => plan);
  await check();
  answer(head);
  await old;
  await check();
  assert.equal(reads, 1);
  assert.equal(getUnpricedHistory().periods[0].start, 20261212);
});

test("bevestigde tariefwijziging ververst dezelfde meetdagen en weert een oude catalogus", async t => {
  const { updateTariffWorkspace } = await import("../js/src/core/tariff-contracts.js");
  t.after(() => updateTariffWorkspace(null));
  const raw = head.replace("boot", "new-tariff") + day(1, 20261212, 1500);
  const old = { ...plan, revision: 1 };
  const current = { ...plan, revision: 2, timelines: { gas: [],
    electricity: [{ start: 20261212, through: 20261212, price_micros: 300000 }] } };
  const refresh = (catalog, render = () => {}) => refreshUnpricedHistory(raw, () => assert.fail(), render, catalog);
  updateTariffWorkspace(null);
  let release;
  const stale = refresh(() => new Promise(resolve => { release = resolve; }), () => assert.fail());
  updateTariffWorkspace(current);
  await refresh(async () => current);
  release(old);
  await stale;
  assert.equal(getUnpricedHistory().catalogRevision, 2);
  assert.equal(getUnpricedHistory().periods[0].contract.price_micros, 300000);
});

test("Verbruik geeft de gekozen dagen aan de editor door en weigert een live of te ruime periode", async t => {
  const previous = { fetch: globalThis.fetch, window: globalThis.window };
  globalThis.window = Object.create(globalThis);
  window.location = { pathname: "/" };
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (options.method === "POST") { posts.push(options.body); return Response.json({}, { status: 400 }); }
    if (path.endsWith("contracts")) return Response.json({ csrf_token: "mock", today: plan.today, carriers:
      ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false, rows: [] })) });
    return Response.json({ csrf_token: "mock", revision: 0, supplements: true, reprice: true, rules: [] });
  };
  t.after(() => {
    handleContractPlannerAction("close-tariff-contracts");
    Object.assign(globalThis, previous);
  });
  const raw = head + day(1, 20261212, 1000) + "\n" + day(2, 20261213, 340);
  await refreshUnpricedHistory(raw, () => assert.fail(), () => {}, async () => plan);
  const index = getUnpricedHistory();
  assert.match(renderUnpricedHistory(index), /Tarief toevoegen/);
  const click = revision => handleTariffCorrectionAction("link-tariff-corrections", { dataset: { index: "0", revision } });
  click(index.revision - 1);
  assert.equal(renderContractPlanner(), "");
  click(index.revision);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(renderTariffCorrections(), "");
  const editor = renderContractPlanner();
  assert.match(editor, /12-12-2026/);
  assert.match(editor, /13-12-2026/);
  assert.doesNotMatch(editor, /use-tariff-contract|oq-contract-choice-gas/);
  const type = (oqContractField, value) => updateContractDraft({ dataset: { oqContractField }, value });
  type("electricity", "0,25");
  for (const date of ["", "14-12-2026", "16-12-2026"]) {
    type("through", date);
    handleContractPlannerAction("save-tariff-contract");
  }
  assert.equal(posts.length, 0);
});

test("bestaand tarief koppelen begrenst de berekening tot de openstaande dagen en vraagt eerst om bevestiging", async t => {
  const prior = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  window.location = { pathname: "/" };
  const timeline = { ...plan, csrfToken: "new-session", timelines: { electricity: [{ start: 20250101, through: 0, price_micros: 300000 }], gas: [] } };
  const raw = head.replace("boot", "new-session") + day(1, 20261212, 10000, 2) + "\n@cost|1|20261212|1440000000000|0|4000000|0|0|0|1";
  await refreshUnpricedHistory(raw, () => assert.fail(), () => {}, async () => timeline);
  const index = getUnpricedHistory();
  const markup = renderUnpricedHistory(index);
  assert.match(markup, /Vast · 0,30 €\/kWh · Telt al mee in Verbruik/);
  const oldArchive = raw.replace("new-session", "old-session");
  await refreshUnpricedHistory(oldArchive, () => assert.fail(), () => {}, async () => timeline);
  assert.doesNotMatch(renderUnpricedHistory(getUnpricedHistory()), /Telt al mee in Verbruik/);
  await refreshUnpricedHistory(raw, () => assert.fail(), () => {}, async () => timeline);
  const revision = getUnpricedHistory().revision;
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (path.endsWith("contracts")) return Response.json({ csrf_token: "mock", today: plan.today, carriers:
      ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false, rows: timeline.timelines[carrier] })) });
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.includes("?ticket=")) return Response.json({ status: "preview", method: 1, can_confirm: true, days: 1,
      covered: 1, unreadable: 0, absent: 0, measured_units: 4000000, estimated_units: 0, original_days: 1, corrected_days: 1,
      original_pico: "1440000000000", corrected_pico: "1200000000000", difference_pico: null,
      priced_units: 6000000, unpriced_units: 4000000 });
    return Response.json({ csrf_token: "mock", revision: 0, supplements: true, reprice: true, rules: [] });
  };
  t.after(() => {
    handleTariffCorrectionAction("close-tariff-corrections");
    Object.assign(globalThis, prior);
  });
  const click = action => handleTariffCorrectionAction(action + "-tariff-corrections", { dataset: { index: "0", revision } });
  click("link");
  await new Promise(resolve => setImmediate(resolve));
  assert.match(renderTariffCorrections(), /4 kWh × 0,30 €\/kWh = €\s*1,20/);
  assert.match(renderTariffCorrections(), /€\s*1,20 aan stroomkosten aanvullen/);
  assert.match(renderTariffCorrections(), /€\s*2,64 na aanvullen/);
  assert.match(renderTariffCorrections(), /Annuleren[\s\S]*Aanvulling opslaan/);
  const { setLocale } = await import("../js/src/i18n/index.js");
  setLocale("en");
  assert.match(renderTariffCorrections(), /Add €\s*1\.20 in electricity costs/);
  assert.match(renderTariffCorrections(), /For 4 kWh without a recorded price, at €\s*0\.30 per kWh/);
  setLocale("nl");
  assert.equal(posts.length, 1);
  assert.equal(posts[0].action, "preview");
  assert.equal(posts[0].method, "1");
  assert.equal(posts[0].rule, "20261212,20261213,300000");
  click("back");
  assert.doesNotMatch(renderTariffCorrections(), /Alle prijzen vervangen/);
});

test("dynamisch zonder prijs aanvaardt een eigen tarief uitsluitend voor de open periode", async t => {
  const prior = { window: globalThis.window, fetch: globalThis.fetch };
  globalThis.window = Object.create(globalThis);
  window.location = { pathname: "/" };
  const timeline = { ...plan, csrfToken: "dynamic-session", timelines: { electricity: [{ start: 20250101, through: 0, mode: "dynamic", fee_micros: 20000 }], gas: [] } };
  const raw = head.replace("boot", "dynamic-session") + day(1, 20261212, 10000, 2) + "\n@cost|1|20261212|1440000000000|0|4000000|0|0|0|1";
  await refreshUnpricedHistory(raw, () => assert.fail(), () => {}, async () => timeline);
  const index = getUnpricedHistory();
  assert.match(renderUnpricedHistory(index), /Tarief zelf invoeren/);
  assert.doesNotMatch(renderUnpricedHistory(index), /Telt al mee in Verbruik/);
  const posts = [];
  globalThis.fetch = async (path, options) => {
    if (path.endsWith("contracts")) return Response.json({ csrf_token: "mock", today: plan.today, carriers:
      ["electricity", "gas"].map(carrier => ({ carrier, revision: 3, available: true, managed: false, rows: timeline.timelines[carrier] })) });
    if (options.method === "POST") {
      posts.push(Object.fromEntries(options.body));
      return Response.json({ ticket: 1 }, { status: 202 });
    }
    if (path.includes("?ticket=")) return Response.json({ status: "preview", method: 2, can_confirm: true, days: 1,
      covered: 1, unreadable: 0, absent: 0, measured_units: 0, estimated_units: 4000000, original_days: 1, corrected_days: 1,
      original_pico: "1440000000000", corrected_pico: "1200000000000", difference_pico: null,
      priced_units: 6000000, unpriced_units: 4000000 });
    return Response.json({ csrf_token: "mock", revision: 0, supplements: true, reprice: true, rules: [] });
  };
  t.after(() => {
    handleTariffCorrectionAction("close-tariff-corrections");
    Object.assign(globalThis, prior);
  });
  const click = action => handleTariffCorrectionAction(action + "-tariff-corrections", { dataset: { index: "0", revision: index.revision } });
  click("link");
  await new Promise(resolve => setImmediate(resolve));
  assert.match(renderTariffCorrections(), /Eigen all-in tarief/);
  assert.doesNotMatch(renderTariffCorrections(), /data-oq-contract-field="start"|Alle prijzen vervangen/);
  assert.equal(posts.length, 0);
  click("preview");
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(posts.length, 0);
  const { updateCorrectionDraft } = await import("../js/src/features/tariff-corrections.js");
  updateCorrectionDraft({ dataset: { oqCorrectionField: "price" }, value: "0,30" });
  click("preview");
  await new Promise(resolve => setImmediate(resolve));
  assert.match(renderTariffCorrections(), /4 kWh × 0,30 €\/kWh = €\s*1,20/);
  assert.match(renderTariffCorrections(), /≈ €\s*1,20 aan stroomkosten aanvullen/);
  assert.equal(posts.length, 1);
  assert.equal(posts[0].action, "preview");
  assert.equal(posts[0].method, "2");
  assert.equal(posts[0].rule, "20261212,20261213,300000");
  click("back");
  assert.match(renderTariffCorrections(), /value="0,30"/);
});

test("tariefbeheer toont alle open periodes en bewaarde correcties op dezelfde pagina", () => {
  setLocale("nl");
  const index = { revision: 5, periods: [10, 11, 12, 13].map(day => ({
    carrier: "electricity", start: 20261200 + day, through: 20261200 + day, units: 4_000_000, count: 1,
  })) };
  const plan = { revision: 3, rules: [
    { carrier: "electricity", start: 20261101, until: 20261103, method: 1, price_micros: 250_000 },
    { carrier: "gas", start: 20261101, until: 20261102, method: 2, price_micros: 1_240_000, needs_review: true },
  ] };
  const prices = { revision: 3, days: new Map([
    [20261101, { electricity: { pico: "1060000000000" }, gas: { pico: "9990000000000" } }],
    [20261102, { electricity: { pico: "1070000000000" } }],
  ]) };
  const markup = renderTariffHistory({ index, plan, prices });
  assert.match(markup, /class="oq-tariff-history-back" href="[^"]+" data-oq-action="select-tariff-history"/);
  assert.match(markup, /Ontbrekende prijzen en correcties/);
  assert.match(markup, /alle afgesloten meetdagen/);
  assert.match(markup, /Verbruik met ontbrekende kosten/);
  assert.match(markup, /Bewaarde kostenaanpassingen/);
  assert.equal(markup.match(/<section class="oq-tariff-product">/g).length, 2);
  assert.match(markup, /Bekijk correctie · 1 nov 2026 t\/m 2 nov 2026 · Stroom/);
  assert.doesNotMatch(markup, /Telt al mee in Verbruik/);
  assert.match(markup, /Aanvulling · €\s*2,13/);
  assert.doesNotMatch(markup, /€\s*9,99/);
  assert.doesNotMatch(renderTariffHistory({ index, plan, prices: { ...prices, revision: 2 } }), /€\s*2,13/);
  assert.equal(tariffHistorySummary(index), "4 periodes zonder prijs");
  assert.equal(tariffHistorySummary({ periods: [index.periods[0]] }), "1 periode zonder prijs");
  assert.equal(tariffHistorySummary({ periods: [] }), "0 periodes zonder prijs");
  assert.equal(tariffHistorySummary({ failed: true }), "Kosten aanvullen en bewaarde aanpassingen bekijken");
  assert.match(markup, /data-oq-action="open-saved-tariff-corrections"/);
  assert.equal(markup.match(/data-oq-action="link-tariff-corrections"/g).length, 4);
  assert.match(renderTariffHistory({ index: { periods: [] }, plan: { rules: [] } }), /Geen gemeten verbruik zonder prijs/);
});

test("tariefbeheer opent en sluit via interne navigatie, ook bij browser-terug en -vooruit", async (t) => {
  const { getTariffHistoryHref, isTariffHistoryOpen } = await import("../js/src/core/navigation.js");
  const { handlePopState } = await import("../js/src/core/runtime.js");
  const { state } = await import("../js/src/core/state.js");
  const { handleViewAction } = await import("../js/src/features/view-actions.js");

  const overview = new URL("http://openquatt.local/?view=settings&section=tariffs");
  const entries = [];
  const previousWindow = globalThis.window;
  const previousState = {
    appView: state.appView,
    settingsGroup: state.settingsGroup,
    tariffHistoryOpen: state.tariffHistoryOpen,
    loadingEntities: state.loadingEntities,
  };
  t.after(() => {
    globalThis.window = previousWindow;
    Object.assign(state, previousState);
  });
  const window = globalThis.window = {
    location: overview,
    history: { pushState(_state, _title, url) {
      entries.push(window.location);
      window.location = new URL(url);
    } },
    localStorage: { setItem() {} },
  };
  Object.assign(state, { appView: "settings", settingsGroup: "tariffs", tariffHistoryOpen: false, loadingEntities: true });

  const open = { dataset: { tariffHistory: "open" } };
  const back = { dataset: {} };
  let prevented = 0;
  const event = { preventDefault() { prevented++; } };
  const directUrl = new URL(getTariffHistoryHref(true), overview);
  handleViewAction("select-tariff-history", open, { ...event, ctrlKey: true });
  assert.equal(prevented, 0);
  assert.equal(window.location.href, overview.href);
  handleViewAction("select-tariff-history", open, event);
  assert.equal(window.location.href, directUrl.href);
  assert.equal(isTariffHistoryOpen(), true);
  handleViewAction("select-tariff-history", back, event);
  assert.equal(window.location.href, overview.href);
  assert.equal(isTariffHistoryOpen(), false);
  assert.equal(prevented, 2);

  window.location = entries[1];
  handlePopState();
  assert.equal(isTariffHistoryOpen(), true);
  window.location = overview;
  handlePopState();
  assert.equal(isTariffHistoryOpen(), false);
  assert.equal(entries.length, 2);
});
