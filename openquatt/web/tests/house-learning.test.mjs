import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import { runInNewContext } from "node:vm";

globalThis.__OQ_PREVIEW__ = false;
const { renderPendingConfirmation, resolveConfirmation } = await import("../js/src/core/confirmation.js");
globalThis.document = { hidden: false };
globalThis.window = {
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
  localStorage: { getItem: () => null },
};

const { invalidateHouseLearningShadow, state } = await import("../js/src/core/state.js");
const { readHouseLearningChartPreferences } = await import("../js/src/core/house-learning-chart-preferences.js");
const {
  HOUSE_LEARNING_STATUS_INTERVAL_MS,
  changeHouseCapacitySupply,
  downloadHouseLearningExport,
  isHouseLearningResetConfirmed,
  loadHouseLearningChart,
  handleHouseLearningAction,
  normalizeHouseLearningStatus,
  refreshHouseLearningStatus,
  resetHouseLearningData,
  shouldRefreshHouseLearningStatusSurface,
} = await import("../js/src/features/house-learning.js");
const { patchHouseLearningSettingsStatus, renderHouseLearningSettings, renderHouseLearningShadow, renderHouseLearningStatusMarkup } = await import("../js/src/settings/house-learning.js");
const { getInitialPrimeKeys, refreshEntities, SETTINGS_GROUP_KEY_MAP } = await import("../js/src/core/entity-sync.js");
const { commitSwitch } = await import("../js/src/core/entity-write-actions.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { renderLearningView } = await import("../js/src/views/learning.js");
const { setAppView } = await import("../js/src/core/navigation.js");
const { setLocale } = await import("../js/src/i18n/index.js");

function switchEntity(value = false) {
  return { value, state: value };
}

test.afterEach(() => {
  state.learningPanel = "measurements";
  invalidateHouseLearningShadow();
  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  document.hidden = false;
  state.busyAction = "";
  state.controlError = "";
  state.controlNotice = "";
  state.houseLearningStatus = null;
  state.houseLearningRetest = null;
  state.houseLearningLineNotice = "";
  state.houseLearningEndpointAvailable = false;
  state.houseLearningEndpointChecked = false;
  state.houseLearningEndpointChecking = false;
  state.houseLearningStatusError = "";
  state.houseLearningLastFetchAt = 0;
  state.houseLearningFetchPromise = null;
  state.houseLearningRequestId = 0;
  state.houseLearningChart = null;
  state.houseLearningChartLoading = false;
  state.houseLearningChartError = "";
  state.houseLearningChartFetchedAt = 0;
  state.houseLearningChartRequestId = 0;
  state.houseLearningReset = "";
  state.houseLearningResetError = "";
  state.root = null;
  state.focusedField = null;
  setRenderCallback(null);
});

test("woninglijngrafiek herstelt rekenaanvoer en zichtbaarheid bij een nieuwe paginastatus", t => {
  const original = window.localStorage;
  const values = new Map();
  window.localStorage = { getItem: key => values.get(key) ?? null, setItem: (key, value) => values.set(key, value) };
  t.after(() => {
    window.localStorage = original;
    state.houseLearningCapacitySupplyC = 35;
    state.houseLearningHiddenSeries = [];
  });

  const toggle = series => handleHouseLearningAction("toggle-house-learning-series", { dataset: { oqHouseLearningSeries: series } });
  const check = (supply, hidden) => {
    const restored = readHouseLearningChartPreferences();
    assert.equal(restored.houseLearningCapacitySupplyC, supply);
    assert.deepEqual(restored.houseLearningHiddenSeries, hidden);
  };

  check(35, []);
  changeHouseCapacitySupply({ value: "45" });
  toggle("records");
  toggle("capacity");
  check(45, ["records", "capacity"]);
  toggle("records");
  toggle("unknown");
  changeHouseCapacitySupply({ value: "55" });
  check(45, ["capacity"]);
  changeHouseCapacitySupply({ value: "35" });
  toggle("capacity");
  check(35, []);
});

test("woninglijngrafiek gebruikt veilige standaardwaarden als browseropslag onbruikbaar is", t => {
  const original = window.localStorage;
  t.after(() => {
    window.localStorage = original;
    state.houseLearningCapacitySupplyC = 35;
    state.houseLearningHiddenSeries = [];
  });
  window.localStorage = {
    getItem: key => key.endsWith("supply") ? "55" : '["records","unknown","records",null]',
  };
  assert.deepEqual(readHouseLearningChartPreferences(), { houseLearningCapacitySupplyC: 35, houseLearningHiddenSeries: ["records"] });
  window.localStorage = {
    getItem: key => key.endsWith("supply") ? "45" : "invalid JSON",
    setItem: () => { throw new Error("storage blocked"); },
  };
  assert.deepEqual(readHouseLearningChartPreferences(), { houseLearningCapacitySupplyC: 45, houseLearningHiddenSeries: [] });
  changeHouseCapacitySupply({ value: "45" });
  handleHouseLearningAction("toggle-house-learning-series", { dataset: { oqHouseLearningSeries: "learned" } });
  assert.equal(state.houseLearningCapacitySupplyC, 45);
  assert.deepEqual(state.houseLearningHiddenSeries, ["learned"]);
  window.localStorage = { getItem: () => { throw new Error("storage blocked"); } };
  assert.deepEqual(readHouseLearningChartPreferences(), { houseLearningCapacitySupplyC: 35, houseLearningHiddenSeries: [] });
});

test("fitvoortgang blijft optioneel en accepteert alleen samenhangende firmwarevelden", () => {
  const fit = { metadata_prepared: true, train_segments: 18, holdout_segments: 3, train_days: 18, holdout_days: 3,
    train_p10_c: 8.28, train_p90_c: 11.88, train_min_c: 7.55, train_max_c: 12.34 };
  const status = normalizeHouseLearningStatus(statusPayload({ records: 21, batch_fit: fit }));
  assert.deepEqual(status.batchFit, { trainCount: 18, checkCount: 3, trainDays: 18, checkDays: 3,
    p10: 8.28, p90: 11.88, minC: 7.55, maxC: 12.34 });
  assert.equal(status.batchAdviceReady, false);
  assert.equal(normalizeHouseLearningStatus(statusPayload()).batchFit, null);
  for (const change of [{ metadata_prepared: false }, { metadata_prepared: undefined }, { metadata_prepared: 1 },
    { train_days: -1 }, { holdout_segments: "3" }, { train_days: 19 },
    { train_segments: 129 }, { train_min_c: null }, { train_max_c: 4 }, { train_p90_c: NaN }]) {
    assert.equal(normalizeHouseLearningStatus(statusPayload({ records: 21,
      batch_fit: { ...fit, ...change } })).batchFit, null);
  }
});

function statusPayload(overrides = {}) {
  return {
    schema: 1,
    mode: "passive",
    enabled: false,
    control_mode: 0,
    storage_ready: true,
    status: "paused",
    source_status: "blocked",
    model_validation_status: "batch_model_unavailable",
    journal_status: "ready",
    invalid_reasons: ["essential_source"],
    records: 42,
    batch_status: "collecting",
    batch_advice_ready: false,
    advice_ready: false,
    auto_apply_allowed: false,
    h_batch: null,
    t0_batch: null,
    u_rls: "NaN",
    c_rls_wh_per_k: null,
    rls_samples: 18,
    rls_ready: false,
    rls_readiness_reasons: ["not_enough_samples"],
    tick_epoch: Math.floor(Date.now() / 1000),
    blocked_reasons: [],
    collection: {
      batch_active: true,
      batch_elapsed_s: 125,
      batch_target_s: 300,
      thermal_active: false,
      thermal_elapsed_s: 0,
      thermal_target_s: 900,
      thermal_intervals: 0,
    },
    sources: {
      room: { route: "selected_room_temperature", valid: true },
      setpoint: { route: "selected_room_setpoint", valid: true },
      outside: { route: "selected_outside_temperature", valid: true },
      flow: { route: "selected_flow", valid: false },
    },
    memory: {},
    ...overrides,
  };
}

test("woninglijnadvies en grafiek tonen dezelfde lijn bij een voorlopig voorstel", (context) => {
  const entities = state.entities;
  context.after(() => { state.entities = entities; });
  state.entities = {
    houseLearningEnabled: switchEntity(true),
    houseColdTemp: { value: -10 },
    houseOutdoorMax: { value: 16, min_value: 5, max_value: 25, step: 0.5 },
    housePower: { value: 7020, min_value: 1000, max_value: 15000, step: 10 },
  };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningChart = [{ startEpoch: 1700000000, endEpoch: 1700086400, recordKind: 1, outsideC: 5, heatW: 2800 }];
  const payload = statusPayload({
    enabled: true, journal_status: "restored", reference_room_c: 20, manual_line_restore: false,
    batch_status: "ready", batch_advice_ready: true, records: 29, h_batch: 242.986, t0_batch: 16.4804,
    batch_fit: { metadata_prepared: true, train_segments: 26, holdout_segments: 3, train_days: 26, holdout_days: 3,
      train_min_c: 1.43502, train_p10_c: 1.9738, train_p90_c: 11.7135, train_max_c: 12.3412,
      cov_00: 10000, cov_01: 0, cov_11: 0 },
    batch_check: { passed: false, min_c: 0.818111, max_c: 6.82557, min_spread_c: 4, error_w: 725.431, error_limit_w: 300 },
    batch_preview: { h: 245.184, t0: 16.4723, min_c: 0.818111, max_c: 12.3412, days: 29, segments: 29 },
  });
  state.houseLearningStatus = normalizeHouseLearningStatus(payload);
  const rendered = renderHouseLearningSettings();
  assert.match(rendered, /data-rated-w="6430" data-zero-c="16.5"/);
  assert.match(rendered, /<strong>6,43 kW<\/strong>/);
  assert.match(rendered, /Bij -10 °C<\/dt><dd>6,43 kW<\/dd>/);
  assert.match(rendered, /Bij 16,5 °C<\/dt><dd>0 kW<\/dd>/);
  assert.match(rendered, /chart-line--learned-dashed/);
  assert.match(rendered, /chart-swatch--interval/);
  assert.match(rendered, /95%/);
  assert.doesNotMatch(rendered, /6,49 kW|29 bruikbare dagmetingen, gewogen/);

  state.houseLearningStatus = normalizeHouseLearningStatus({ ...payload, batch_check: null, batch_advice_ready: false });
  const preview = renderHouseLearningSettings();
  assert.match(preview, /data-rated-w="6490" data-zero-c="16.5"/);
  assert.match(preview, /Bij -10 °C<\/dt><dd>6,49 kW<\/dd>/);

  state.houseLearningStatus = normalizeHouseLearningStatus({ ...payload, manual_line_restore: undefined, batch_advice_ready: false });
  const legacy = renderHouseLearningSettings();
  assert.match(legacy, /Bij -10 °C<\/dt><dd>6,49 kW<\/dd>/);
  assert.doesNotMatch(legacy, /data-oq-action="apply-house-line"/);

  // The display precision of the fit would put this value on the wrong side of a 10 W rounding step.
  state.houseLearningStatus = normalizeHouseLearningStatus({ ...payload, h_batch: 250, t0_batch: 16.26,
    manual_line_proposal: { cold_c: -10, rated_w: 6560, cutoff_c: 16.5 } });
  const exact = renderHouseLearningSettings();
  assert.match(exact, /data-rated-w="6560" data-zero-c="16.5"/);
  assert.match(exact, /Bij -10 °C<\/dt><dd>6,56 kW<\/dd>/);
  state.entities.houseColdTemp.value = -9;
  assert.doesNotMatch(renderHouseLearningSettings(), /data-oq-action="apply-house-line"/);

  state.entities.houseColdTemp.value = -10;
  state.houseLearningStatus = normalizeHouseLearningStatus({ ...payload, batch_status: "no_holdout_improvement",
    batch_advice_ready: false, batch_check: { ...payload.batch_check, passed: true, error_w: 100 } });
  const checked = renderHouseLearningSettings();
  assert.match(checked, /chart-line--learned"/);
  assert.match(checked, /onafhankelijke controledagen goedgekeurd/);
});

test("Terugzetten behoudt het vorige advies tot een verse, afgeronde toets", async (context) => {
  const entities = state.entities;
  const view = state.appView;
  context.after(() => { state.entities = entities; state.appView = view; });
  state.appView = "learning";
  state.houseLearningEndpointAvailable = true;
  state.entities = {
    houseLearningEnabled: switchEntity(true),
    houseColdTemp: { value: -10 },
    houseOutdoorMax: { value: 16.5, min_value: 5, max_value: 25, step: 0.5 },
    housePower: { value: 6430, min_value: 1000, max_value: 15000, step: 10 },
  };
  state.houseLearningChart = [{ startEpoch: 1700000000, endEpoch: 1700086400, recordKind: 1, outsideC: 5, heatW: 2800 }];
  const previous = statusPayload({
    enabled: true, journal_status: "restored", reference_room_c: 20, records: 29,
    manual_line_restore: true, manual_line_retesting: false, batch_status: "no_holdout_improvement",
    h_batch: 242.986, t0_batch: 16.4804,
    batch_fit: { metadata_prepared: true, train_segments: 26, holdout_segments: 3, train_days: 26, holdout_days: 3,
      train_min_c: 1.43502, train_p10_c: 1.9738, train_p90_c: 11.7135, train_max_c: 12.3412 },
    batch_check: { passed: false, min_c: 0.818111, max_c: 6.82557, min_spread_c: 4, error_w: 725.431, error_limit_w: 300 },
    batch_preview: { h: 245.184, t0: 16.4723, min_c: 0.818111, max_c: 12.3412, days: 29, segments: 29 },
  });
  state.houseLearningStatus = normalizeHouseLearningStatus(previous);

  let status = previous;
  let writes = 0;
  context.mock.method(globalThis, "fetch", async (url, options) => {
    if (url === "/auth/status") return Response.json({ csrf_token: "test-token" });
    if (url === "/openquatt/learning/status") return Response.json(status);
    if (url === "/openquatt/learning/line?ticket=12") return Response.json({ stored: true });
    assert.equal(url, "/openquatt/learning/line");
    assert.equal(options.method, "POST");
    assert.equal(options.body.get("action"), "restore");
    writes += 1;
    return Response.json({ ticket: 12 }, { status: 202 });
  });
  const button = { dataset: { coldC: "-10", expectedRatedW: "6430", expectedZeroC: "16.5", ratedW: "6430", zeroC: "16.5" } };
  handleHouseLearningAction("restore-house-line", button, null, async () => {
    state.entities.housePower.value = 7020;
    state.entities.houseOutdoorMax.value = 16;
  });
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(state.houseLearningLineNotice, "restored");

  const assertRetained = () => {
    const html = renderHouseLearningSettings();
    assert.match(html, /Modelstatus · Wordt opnieuw getoetst/);
    assert.match(html, /role="status">Wordt opnieuw getoetst/);
    assert.match(html, /Vorige waarden teruggezet/);
    assert.match(html, /<strong>6,43 kW<\/strong>/);
    assert.match(html, /Bij -10 °C<\/dt><dd>6,43 kW<\/dd>/);
    assert.match(html, /chart-line--learned-dashed/);
    assert.match(html, /data-oq-action="apply-house-line"[^>]*\sdisabled>Overnemen/);
    assert.doesNotMatch(html, /6,49 kW|Nog geen geleerde woninglijn/);
  };
  assertRetained(); // A response that still describes the previous active line.
  status = { ...previous, manual_line_restore: false, manual_line_retesting: true, batch_status: "fit_in_progress",
    h_batch: null, t0_batch: null, batch_check: null, batch_preview: null };
  await refreshHouseLearningStatus({ force: true });
  assertRetained();
  status = { ...status, batch_preview: previous.batch_preview };
  await refreshHouseLearningStatus({ force: true });
  assertRetained(); // The provisional fit is back, the separate checks are still running.
  handleHouseLearningAction("apply-house-line", button);
  assert.equal(writes, 1);

  status = { ...previous, manual_line_restore: false, manual_line_retesting: false, h_batch: 244.5, t0_batch: 16.5 };
  await refreshHouseLearningStatus({ force: true });
  const complete = renderHouseLearningSettings();
  assert.doesNotMatch(complete, /Wordt opnieuw getoetst|data-oq-action="apply-house-line"[^>]*\sdisabled/);
  assert.match(complete, /data-oq-action="apply-house-line"/);
  assert.match(complete, /Bij -10 °C<\/dt><dd>6,48 kW<\/dd>/);
});

test("passieve leerstatus normaliseert onbeschikbare getallen naar null", () => {
  const status = normalizeHouseLearningStatus(statusPayload());
  assert.equal(status.hBatch, null);
  assert.equal(status.uRls, null);
  assert.equal(status.records, 42);
  assert.equal(status.sources.flow.valid, false);
  assert.deepEqual(status.collection.batch, { active: true, gapPending: false, elapsedSeconds: 125, targetSeconds: 300, intervals: null });
  assert.equal(normalizeHouseLearningStatus(statusPayload({ collection: undefined })).collection, null);
  assert.throws(() => normalizeHouseLearningStatus({ schema: 2, mode: "passive" }), /statusformaat/);
});

test("dagmeetgat is optioneel en accepteert uitsluitend een expliciete boolean", () => {
  for (const value of [undefined, null, false, "true", 1, {}, []]) {
    const payload = statusPayload();
    if (value !== undefined) payload.collection.batch_gap_pending = value;
    assert.equal(normalizeHouseLearningStatus(payload).collection.batch.gapPending, false);
  }
  const status = normalizeHouseLearningStatus(statusPayload({ collection: { batch_gap_pending: true } }));
  assert.equal(status.collection.batch.gapPending, true);
  assert.equal(status.collection.batch.active, false);
  assert.equal(status.collection.batch.elapsedSeconds, null);
  assert.equal(status.collection.thermal, null);
});

test("kort dagmeetgat houdt voortgang vast en hervatting toont opnieuw verzamelen", () => {
  const payload = statusPayload({
    enabled: true, status: "collecting", control_mode: 2, daily_record_count: 3,
    collection: { batch_active: false, batch_gap_pending: true, batch_elapsed_s: 36000,
      batch_target_s: 86400, thermal_active: false, thermal_target_s: 1800 },
  });
  const waiting = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(payload));
  assert.match(waiting, /Woninglijn uit dagmetingen[\s\S]*Wacht kort op meetwaarde[\s\S]*10:00:00 \/ 24:00:00/);
  assert.match(waiting, /Dagmeting blijft kort behouden; wacht op een geldige meetwaarde/);
  assert.doesNotMatch(waiting, /Verzamelt dagmeting|Verzamelt nu|Verzamelt tijdens/);
  assert.match(waiting, /Opwarmen en afkoelen[\s\S]*Wacht/);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  const english = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(payload));
  assert.match(english, /Heat demand curve from daily measurements[\s\S]*Briefly waiting for a reading[\s\S]*10:00:00 \/ 24:00:00/);
  assert.match(english, /up to 2 minutes may be bridged if the operating state is known/);
  assert.doesNotMatch(english, /Wacht kort|Dagmeting blijft/);
  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  const resumed = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({
    ...payload, collection: { ...payload.collection, batch_active: true,
      batch_gap_pending: false, batch_elapsed_s: 36060 },
  }));
  assert.match(resumed, /Verzamelt dagmeting/);
  assert.match(resumed, /Woninglijn uit dagmetingen[\s\S]*Verzamelt[\s\S]*10:01:00 \/ 24:00:00/);
  assert.doesNotMatch(resumed, /Wacht kort op meetwaarde|Dagmeting blijft kort behouden/);
});

test("dagherstel toont opgeslagen voortgang en ondersteunt beide talen", () => {
  const payload = statusPayload({ enabled: true, daily_record_count: 0,
    collection: { batch_active: false, batch_restore_pending: true, batch_resume_status: "waiting_for_sources",
      batch_elapsed_s: 64800, batch_target_s: 86400, batch_missing_energy_uncertainty_wh: 0 },
  });
  const waiting = normalizeHouseLearningStatus(payload);
  assert.equal(waiting.collection.batch.restorePending, true);
  assert.equal(waiting.collection.batch.missingEnergyUncertaintyWh, 0);
  assert.match(renderHouseLearningStatusMarkup(waiting), /Dagmeting herstellen[\s\S]*18:00:00 \/ 24:00:00/);
  const resumed = { ...payload, collection: { ...payload.collection, batch_active: true,
    batch_restore_pending: false, batch_resume_status: "restored", batch_elapsed_s: 64890 } };
  assert.match(renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(resumed)), /Hervat na OTA of herstart/);
  assert.match(renderHouseLearningStatusMarkup(waiting), /Bij OTA of een normale herstart wordt de lopende dag opgeslagen/);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.match(renderHouseLearningStatusMarkup(waiting), /Restoring daily measurement[\s\S]*18:00:00 \/ 24:00:00/);
  assert.match(renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(resumed)), /Resumed after OTA or restart/);
  for (const override of [{ enabled: false }, { tick_epoch: 1 }]) {
    assert.doesNotMatch(renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({ ...payload, ...override })), /Restoring daily measurement/);
  }
});

test("dagherstelreden en werkelijk firmwarebudget zijn optioneel, vertaald en vers", () => {
  const payload = statusPayload({ enabled: true, daily_record_count: 0,
    collection: { batch_active: true, batch_elapsed_s: 3600, batch_target_s: 86400,
      batch_resume_status: "discarded", batch_resume_reason: "checkpoint_context_mismatch",
      batch_source_status: "ok", batch_missing_energy_uncertainty_wh: 1500,
      batch_missing_energy_budget_wh: 2400 },
  });
  const status = normalizeHouseLearningStatus(payload);
  assert.equal(status.collection.batch.resumeReason, "checkpoint_context_mismatch");
  assert.equal(status.collection.batch.sourceStatus, "ok");
  assert.equal(status.collection.batch.missingEnergyBudgetWh, 2400);
  const nl = renderHouseLearningStatusMarkup(status);
  assert.match(nl, /Dagherstel afgewezen: de opgeslagen meetcontext/);
  const nextDay = normalizeHouseLearningStatus({ ...payload, daily_record_count: 1,
    collection: { ...payload.collection, batch_elapsed_s: 10,
      batch_resume_status: "none", batch_resume_reason: "none" },
  });
  assert.doesNotMatch(renderHouseLearningStatusMarkup(nextDay), /Dagherstel afgewezen/);
  assert.match(nl, /Conditionele onzekerheidslast door meetgaten: 1\.500 \/ 2\.400 Wh/);
  assert.match(nl, /Dit is geen gemeten energiefout/);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  const en = renderHouseLearningStatusMarkup(status);
  assert.match(en, /Daily recovery rejected: the saved measurement context/);
  assert.match(en, /1,500 \/ 2,400 Wh/);
  for (const override of [{ enabled: false }, { tick_epoch: 1 }]) {
    const hidden = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({ ...payload, ...override }));
    assert.doesNotMatch(hidden, /Daily recovery rejected|Conditional uncertainty allowance/);
  }
  const unknown = normalizeHouseLearningStatus({ ...payload,
    collection: { ...payload.collection, batch_resume_reason: '<img src=x onerror="bad()">',
      batch_missing_energy_uncertainty_wh: null },
  });
  const unknownHtml = renderHouseLearningStatusMarkup(unknown);
  assert.match(unknownHtml, /no known recovery reason/);
  assert.doesNotMatch(unknownHtml, /<img|Conditional uncertainty allowance/);
  const old = normalizeHouseLearningStatus(statusPayload());
  assert.equal(old.collection.batch.resumeReason, undefined);
  assert.equal(old.collection.batch.missingEnergyBudgetWh, undefined);
  assert.doesNotMatch(renderHouseLearningStatusMarkup(old), /Daily recovery rejected|Conditional uncertainty allowance/);
});

test("oude wachtstatus zonder meetgat claimt geen behouden dag en actuele status blijft nodig", () => {
  const payload = statusPayload({
    enabled: true, status: "blocked", daily_record_count: 0,
    collection: { batch_active: false, batch_elapsed_s: 36000, batch_target_s: 86400 },
  });
  const old = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(payload));
  assert.doesNotMatch(old, /Wacht kort op meetwaarde|Dagmeting blijft kort behouden/);
  for (const overrides of [{ enabled: false }, { tick_epoch: 1 }]) {
    const html = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({
      ...payload, ...overrides, collection: { ...payload.collection, batch_gap_pending: true },
    }));
    assert.doesNotMatch(html, /Wacht kort op meetwaarde|Dagmeting blijft kort behouden/);
    assert.match(html, overrides.enabled === false ? /Gepauzeerd/ : /Status verouderd/);
  }
});

test("budgetscope beperkt de limiet tot modeladvies en behoudt oude firmwarecopy", () => {
  const payload = statusPayload({ enabled: true, daily_record_count: 1,
    collection: { batch_active: true, batch_elapsed_s: 3600, batch_target_s: 86400,
      batch_resume_status: "none", batch_missing_energy_uncertainty_wh: 3000,
      batch_missing_energy_budget_wh: 2400, batch_budget_scope: "model_advice_only" },
  });
  const status = normalizeHouseLearningStatus(payload);
  assert.equal(status.collection.batch.budgetScope, "model_advice_only");
  assert.equal(normalizeHouseLearningStatus(statusPayload()).collection.batch.budgetScope, undefined);
  for (const locale of ["nl", "en"]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    const html = renderHouseLearningStatusMarkup(status);
    assert.match(html, locale === "nl" ? /De dag blijft bewaard; de limiet geldt alleen voor modeladvies/ : /The day is retained; the limit applies only to model advice/);
    assert.match(html, locale === "nl" ? /bevestigde geplande softwareherstart.*5 minuten/ : /verified planned software restart.*5 minutes/);
    const old = normalizeHouseLearningStatus({ ...payload, collection: { ...payload.collection, batch_budget_scope: undefined } });
    assert.match(renderHouseLearningStatusMarkup(old), locale === "nl" ? /Conditionele onzekerheidslast door meetgaten/ : /Conditional uncertainty allowance/);
    assert.doesNotMatch(renderHouseLearningStatusMarkup(old), /The day is retained|De dag blijft bewaard/);
    const stale = normalizeHouseLearningStatus({ ...payload, tick_epoch: 1 });
    assert.doesNotMatch(renderHouseLearningStatusMarkup(stale), /The day is retained|De dag blijft bewaard/);
  }
});

test("leerstatus wordt alleen op het zichtbare leerscherm opgehaald", async () => {
  state.appView = "learning";
  state.entities = { houseLearningEnabled: switchEntity(false) };
  state.houseLearningLastFetchAt = 0;
  state.houseLearningFetchPromise = null;
  let payload = statusPayload();
  globalThis.fetch = async () => ({ ok: true, status: 200, json: async () => payload });

  assert.equal(HOUSE_LEARNING_STATUS_INTERVAL_MS, 10000);
  assert.equal(await refreshHouseLearningStatus(), true);
  assert.equal(state.houseLearningEndpointAvailable, true);

  state.entities.strategy = { value: "Water Temperature Control" };
  let fetches = 0;
  globalThis.fetch = async () => {
    fetches += 1;
    return { ok: true, status: 200, json: async () => payload };
  };
  assert.equal(shouldRefreshHouseLearningStatusSurface(), true);
  assert.equal(await refreshHouseLearningStatus({ force: true }), false);
  assert.equal(fetches, 1);

  payload = { ...payload, records: payload.records + 1 };
  assert.equal(await refreshHouseLearningStatus({ force: true }), true);
  assert.equal(state.houseLearningStatus.records, payload.records);
  assert.equal(fetches, 2);

  state.appView = "settings";
  assert.equal(await refreshHouseLearningStatus({ force: true }), false);
  assert.equal(fetches, 2);

  state.entities.strategy = { value: "Power House" };
  state.appView = "overview";
  assert.equal(await refreshHouseLearningStatus({ force: true }), false);
  assert.equal(fetches, 2);
});

test("directe learning-entry vervangt de eerste capabilitycheck na de statusrespons", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(false) };
  let respond;
  globalThis.fetch = () => new Promise((resolve) => { respond = resolve; });

  const refresh = refreshHouseLearningStatus({ force: true });
  assert.match(renderHouseLearningSettings(), /Beschikbaarheid van passief leren wordt gecontroleerd/);
  respond({ ok: false, status: 404, json: async () => ({}) });
  assert.equal(await refresh, true);
  assert.equal(renderHouseLearningSettings(), "");
});

test("directe learning-entry vervangt de laadstatus ook na een geslaagde respons", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  state.houseLearningChart = [];
  let rendered = "";
  let renders = 0;
  const statusNode = { innerHTML: "" };
  const panel = { removed: false, remove() { this.removed = true; }, querySelector: (selector) => selector === "[data-oq-house-learning-status]" ? statusNode : null };
  state.root = { querySelector: (selector) => selector === "[data-oq-house-learning]" ? panel : null };
  setRenderCallback(() => { renders += 1; rendered = renderHouseLearningSettings(); });
  let respond;
  globalThis.fetch = () => new Promise((resolve) => { respond = resolve; });

  const refresh = refreshHouseLearningStatus({ force: true });
  assert.match(rendered, /Beschikbaarheid van passief leren wordt gecontroleerd/);
  assert.equal(patchHouseLearningSettingsStatus(), true);
  assert.equal(panel.removed, false);
  assert.match(statusNode.innerHTML, /Beschikbaarheid van passief leren wordt gecontroleerd/);
  respond({ ok: true, status: 200, json: async () => statusPayload({ enabled: true, control_mode: 2, status: "collecting" }) });

  assert.equal(await refresh, true);
  assert.match(rendered, /Verzamelt nu/);
  assert.equal(renders, 2);
  globalThis.fetch = async () => ({ ok: true, status: 200, json: async () => statusPayload({ enabled: true, control_mode: 2, status: "collecting", records: 43 }) });
  assert.equal(await refreshHouseLearningStatus({ force: true }), true);
  assert.equal(renders, 2, "normale statusupdates bouwen het leerscherm niet opnieuw op");
});

test("een herhaalde 404-probe toont geen laadblok opnieuw", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(false) };
  const responses = [];
  globalThis.fetch = () => new Promise((resolve) => responses.push(resolve));

  const firstProbe = refreshHouseLearningStatus({ force: true });
  responses.shift()({ ok: false, status: 404, json: async () => ({}) });
  await firstProbe;
  assert.equal(renderHouseLearningSettings(), "");

  const panel = {
    remove() { this.removed = true; },
    querySelector: () => ({ innerHTML: "" }),
  };
  state.root = { querySelector: (selector) => selector === "[data-oq-house-learning]" ? panel : null };
  const retry = refreshHouseLearningStatus({ force: true });

  assert.equal(renderHouseLearningSettings(), "");
  assert.equal(patchHouseLearningSettingsStatus(), false);
  assert.equal(panel.removed, undefined);
  responses.shift()({ ok: false, status: 404, json: async () => ({}) });
  assert.equal(await retry, false);
});

test("een late statusrespons na navigatie bevestigt de capability niet", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(false) };
  let respond;
  globalThis.fetch = () => new Promise((resolve) => { respond = resolve; });

  const refresh = refreshHouseLearningStatus({ force: true });
  state.appView = "overview";
  respond({ ok: true, status: 200, json: async () => statusPayload() });

  assert.equal(await refresh, false);
  assert.equal(state.houseLearningEndpointChecked, false);
  assert.equal(state.houseLearningEndpointChecking, false);
});

test("annuleren verstuurt geen reset en een geweigerde reset blijft als fout zichtbaar", async () => {
  document.hidden = false;
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  state.busyAction = "";
  state.controlError = "";
  state.houseLearningReset = "";
  state.houseLearningResetError = "";
  let presses = 0;
  const press = async () => { presses += 1; };

  assert.equal(await resetHouseLearningData(press, { confirmReset: () => false, pollDelays: [0] }), false);
  assert.equal(presses, 0);
  assert.equal(state.houseLearningReset, "");

  const failedPress = async () => {
    presses += 1;
    state.controlError = "Actie mislukt voor reset. HTTP 500";
  };
  assert.equal(await resetHouseLearningData(failedPress, { confirmReset: () => true, pollDelays: [0] }), false);
  assert.equal(presses, 1);
  assert.equal(state.houseLearningReset, "error");
  assert.match(renderHouseLearningStatusMarkup(), /HTTP 500/);
});

test("wisbevestiging noemt model, pauze en behoud van het beschikbare Meetarchief", async (t) => {
  state.busyAction = state.houseLearningReset = "";
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const confirmations = [];
  const root = state.root;
  state.root = {};
  setRenderCallback(() => {
    const markup = renderPendingConfirmation();
    if (markup) {
      confirmations.push(markup);
      resolveConfirmation(false);
    }
  });
  t.after(() => {
    setRenderCallback(null);
    state.root = root;
    setLocale("nl", { persist: false, applyDocument: false, notify: false });
  });
  const press = async () => assert.fail("Annuleren mag geen wisopdracht versturen");
  assert.equal(await resetHouseLearningData(press), false);
  assert.doesNotMatch(confirmations.at(-1), /Meetarchief/);

  state.entities.measurementArchiveEnabled = switchEntity(false);
  state.entities.measurementArchiveStatus = { value: "off|0|0|0" };
  assert.equal(await resetHouseLearningData(press), false);
  assert.match(confirmations.at(-1), /geleerde woningmodel.*Passief leren wordt gepauzeerd.*Meetarchief blijft bewaard/);

  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.equal(await resetHouseLearningData(press), false);
  assert.match(confirmations.at(-1), /learned home model.*Passive learning is paused.*measurement archive is kept/);
});

test("reset negeert een oude status en meldt pas succes na leeg, gepauzeerd en gewist journal", async () => {
  document.hidden = false;
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  state.busyAction = "";
  state.controlError = "";
  state.controlNotice = "";
  state.houseLearningReset = "";
  state.houseLearningResetError = "";
  state.houseLearningRequestId = 0;
  state.houseLearningLastFetchAt = 0;
  state.houseLearningFetchPromise = null;

  let releaseOldResponse;
  let fetches = 0;
  globalThis.fetch = async () => {
    fetches += 1;
    if (fetches === 1) return new Promise((resolve) => { releaseOldResponse = resolve; });
    return {
      ok: true,
      status: 200,
      json: async () => statusPayload({ enabled: false, records: 0, journal_status: "cleared" }),
    };
  };
  const oldRequest = refreshHouseLearningStatus({ force: true });
  const reset = resetHouseLearningData(async () => { state.controlError = ""; }, {
    confirmReset: () => true,
    pollDelays: [0],
  });
  releaseOldResponse({
    ok: true,
    status: 200,
    json: async () => statusPayload({ enabled: true, records: 99, journal_status: "ready" }),
  });

  assert.equal(await oldRequest, false);
  assert.equal(await reset, true);
  assert.equal(fetches, 2);
  assert.equal(isHouseLearningResetConfirmed(), true);
  assert.equal(isHouseLearningResetConfirmed({ ...state.houseLearningStatus, status: "reset_pending" }), false);
  assert.equal(state.houseLearningStatus.records, 0);
  assert.equal(state.entities.houseLearningEnabled.value, false);
  assert.match(state.controlNotice, /gewist.*gepauzeerd/);
});

test("reset wist een lopende grafiekexport en laat de laadtoestand niet hangen", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  let releaseExport;
  let requests = 0;
  globalThis.fetch = async () => {
    requests += 1;
    if (requests === 1) return new Promise((resolve) => { releaseExport = resolve; });
    return { ok: true, status: 200, json: async () => statusPayload({ enabled: false, records: 0, journal_status: "cleared" }) };
  };
  const load = loadHouseLearningChart();
  assert.equal(state.houseLearningChartLoading, true);
  assert.equal(await resetHouseLearningData(async () => { state.controlError = ""; }, { confirmReset: () => true, pollDelays: [0] }), true);
  assert.equal(state.houseLearningChartLoading, false);
  assert.equal(state.houseLearningChart, null);
  releaseExport({ ok: true, status: 200, json: async () => ({ schema: 1, mode: "passive", record_columns: ["start_epoch_s", "end_epoch_s", "mean_outside_c", "mean_heat_w"], records: [[1, 2, 5, 1000]] }) });
  assert.equal(await load, false);
  assert.equal(state.houseLearningChart, null);
});

test("geaccepteerde maar onbevestigde reset blijft onzeker en wordt niet opnieuw verstuurd", async () => {
  state.busyAction = "";
  state.controlError = "";
  state.controlNotice = "";
  state.houseLearningReset = "";
  state.houseLearningResetError = "";
  state.houseLearningFetchPromise = null;
  state.houseLearningLastFetchAt = 0;
  let presses = 0;
  globalThis.fetch = async () => ({
    ok: true,
    status: 200,
    json: async () => statusPayload({ enabled: false, records: 7, journal_status: "reset_pending" }),
  });

  assert.equal(await resetHouseLearningData(async () => {
    presses += 1;
    state.controlError = "";
  }, { confirmReset: () => true, pollDelays: [0, 0] }), false);
  assert.equal(presses, 1);
  assert.equal(state.houseLearningReset, "uncertain");
  assert.match(renderHouseLearningStatusMarkup(), /nog niet bevestigd/);
  assert.equal(state.controlNotice, "");
});

test("endpointfouten blijven zichtbaar en een late JSON-body wordt genegeerd", async () => {
  document.hidden = false;
  state.appView = "learning";
  state.entities = { houseLearningEnabled: switchEntity(false) };
  state.houseLearningEndpointAvailable = false;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({ enabled: true, advice_ready: true }));
  state.houseLearningLastFetchAt = 0;
  globalThis.fetch = async () => ({ ok: false, status: 503 });

  assert.equal(await refreshHouseLearningStatus({ force: true }), true);
  assert.equal(state.houseLearningEndpointAvailable, true);
  assert.equal(state.houseLearningStatus, null);
  assert.match(renderHouseLearningSettings(), /HTTP 503/);

  let releaseJson;
  let markJsonStarted;
  const jsonStarted = new Promise((resolve) => { markJsonStarted = resolve; });
  globalThis.fetch = async () => ({
    ok: true,
    status: 200,
    json: () => {
      markJsonStarted();
      return new Promise((resolve) => { releaseJson = resolve; });
    },
  });
  const pending = refreshHouseLearningStatus({ force: true });
  await jsonStarted;
  document.hidden = true;
  releaseJson(statusPayload({ enabled: true }));
  assert.equal(await pending, false);
  assert.equal(state.houseLearningStatus, null);
  document.hidden = false;
});

test("gecombineerde validatie en statusleeftijd bepalen de leerkwaliteit", () => {
  state.houseLearningStatusError = "";
  const ready = normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    invalid_reasons: [],
    blocked_reasons: [],
    batch_advice_ready: true,
    rls_ready: true,
    advice_ready: false,
  }));
  assert.match(renderHouseLearningStatusMarkup(ready), /niet gezamenlijk gevalideerd/);
  assert.doesNotMatch(renderHouseLearningStatusMarkup(ready), />Warmteverlies komt overeen</);
  assert.match(renderHouseLearningStatusMarkup({ ...ready, adviceReady: true }), />Warmteverlies komt overeen</);
  assert.match(renderHouseLearningStatusMarkup({ ...ready, tickEpoch: Math.floor(Date.now() / 1000) - 31 }), /Status verouderd/);
  assert.match(renderHouseLearningStatusMarkup({ ...ready, blockedReasons: ["model_disagreement"] }), /woninglijn en model voor opwarmen en afkoelen verschillen/);
});

test("modelovereenstemming valideert C niet, ook bij oude firmware", () => {
  for (const extra of [{}, { capacity_validated: false }]) {
    const status = normalizeHouseLearningStatus(statusPayload({
      enabled: true, advice_ready: true, rls_ready: true, rls_samples: 100,
      c_rls_wh_per_k: 12000, invalid_reasons: [], blocked_reasons: [], ...extra,
    }));
    assert.equal(status.capacityValidated, false);
    const markup = renderHouseLearningStatusMarkup(status);
    assert.match(markup, /Warmteverlies komt overeen/);
    assert.match(markup, /Warmteopslag \(C\)[\s\S]*Voorlopig; nog niet gevalideerd/);
    assert.doesNotMatch(markup, />Gevalideerd<|>Gereed</);
  }
});

test("voorlopige 1R1C-data staat boven batchdiagnostiek", () => {
  const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "collecting",
    invalid_reasons: [],
    records: 0,
    rls_samples: 5,
    u_rls: 196.3,
    c_rls_wh_per_k: 4803.5,
    rls_readiness_reasons: ["not_enough_samples", "outside_span"],
    sources: { ...statusPayload().sources, flow: { route: "selected_flow", valid: true } },
  })));
  assert.match(markup, /Modelstatus[\s\S]*Voorlopige schatting/);
  assert.match(markup, /5 geaccepteerde perioden/);
  assert.match(markup, /Geldige meetperioden[\s\S]*>5</);
  assert.match(markup, /Warmteverlies \(U\)[\s\S]*196,3 W\/K/);
  assert.match(markup, /Warmteopslag \(C\)[\s\S]*4\.803,5 Wh\/K/);
  assert.doesNotMatch(markup, /Nog geen metingen/);
  assert.ok(markup.indexOf("Warmteverlies (U)") < markup.indexOf("Bronnen en technische details"));
  assert.ok(markup.indexOf("Bronnen en technische details") < markup.indexOf("Warmteverlies per graad (H)"));
});

test("leerstatus toont actuele verzameling, losse bronnen en wachtredenen", () => {
  const collecting = normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "collecting",
    invalid_reasons: ["source_stale"],
    collection: { ...statusPayload().collection, batch_active: false, thermal_active: true },
    sources: { ...statusPayload().sources, setpoint: { route: "selected_room_setpoint", valid: false }, flow: { route: "selected_flow", valid: true } },
  }));
  const markup = renderHouseLearningStatusMarkup(collecting);
  assert.match(markup, /Verzamelt nu/);
  assert.match(markup, /Woninglijn[\s\S]*Wacht[\s\S]*Wacht op kamer setpoint/);
  assert.match(markup, /Opwarmen en afkoelen[\s\S]*Verzamelt/);
  assert.match(markup, /Kamer[\s\S]*Geldig/);
  assert.match(markup, /Kamer setpoint[\s\S]*Ongeldig/);
  assert.doesNotMatch(markup, /kamer: .* · setpoint:/);
});

test("leerstatus vertaalt labels, routes en getallen tijdens een localewissel", () => {
  const status = normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "collecting",
    invalid_reasons: [],
    c_rls_wh_per_k: 4803.5,
    sources: { ...statusPayload().sources, flow: { route: "selected_flow", valid: true } },
  }));
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  const markup = renderHouseLearningStatusMarkup(status);
  assert.match(markup, /Collecting now/);
  assert.match(markup, /Heat demand curve \(old 4-hour measurement\)/);
  assert.match(markup, /Room temperature[\s\S]*Via selected room source/);
  assert.match(markup, /Thermal capacity \(C\)[\s\S]*4,803\.5 Wh\/K/);
});

test("oude firmware toont setpointherstel voor de oude woninglijn terwijl 1R1C verzamelt", () => {
  const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true, control_mode: 2, status: "collecting",
    invalid_reasons: ["setpoint_recovery"], blocked_reasons: [],
    collection: { ...statusPayload().collection, batch_active: false, thermal_active: true },
    sources: { ...statusPayload().sources, flow: { route: "selected_flow", valid: true } },
  })));
  assert.match(markup, /Verzamelt nu/);
  assert.match(markup, /Wacht tot de kamer stabiel is na de setpointwijziging/);
  assert.match(markup, /Opwarmen en afkoelen[\s\S]*Verzamelt/);
});

test("CM0 en CM1 tonen een echte blokkade in plaats van wachten op verwarming", () => {
  for (const controlMode of [0, 1]) {
    const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
      enabled: true,
      control_mode: controlMode,
      status: "blocked",
      invalid_reasons: ["boiler_heat"],
      sources: { ...statusPayload().sources, flow: { route: "selected_flow", valid: true } },
    })));
    assert.match(markup, /Wacht op meting/);
    assert.match(markup, /Verzamelen wacht tot alleen de warmtepomp verwarmt/);
    assert.doesNotMatch(markup, /ketelbijdrage nog niet uitgesloten/);
  }
});

test("CM0 en CM1 tonen verzamelen tijdens een geldige verwarmingspauze", () => {
  for (const controlMode of [0, 1]) {
    const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
      enabled: true, control_mode: controlMode, status: "collecting",
      invalid_reasons: [], blocked_reasons: [],
      collection: { ...statusPayload().collection, batch_active: true, thermal_active: true },
    })));
    assert.match(markup, /Verzamelt tijdens verwarmingspauze/);
    assert.doesNotMatch(markup, /Wacht op verwarming/);
  }
});

test("blijvende runtimeblokkade vraagt ook na pauzeren om herstart met behoud van opgeslagen leerdata", () => {
  for (const enabled of [true, false]) {
    const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
      enabled, status: enabled ? "blocked" : "paused", source_status: "ok",
      invalid_reasons: [], blocked_reasons: ["runtime_blocked"],
      collection: { ...statusPayload().collection, batch_active: false, thermal_active: false },
    })));
    assert.match(markup, /Herstart nodig/);
    assert.match(markup, /Herstart de regelaar\. Je leerkeuze/);
    assert.match(markup, /opgeslagen leerdata blijven behouden/);
    assert.doesNotMatch(markup, /Wacht op meting/);
  }
  const stale = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true, status: "blocked", blocked_reasons: ["runtime_blocked"],
    tick_epoch: Math.floor(Date.now() / 1000) - 31,
  })));
  assert.doesNotMatch(stale, /Herstart nodig/);
});

test("serie-koppelpunt toont de watermetingen als gerichte uitleg", () => {
  state.entities = {
    hp1WaterOut: { value: 35.1, state: 35.1 },
    hp2WaterIn: { value: 30.1, state: 30.1 },
  };
  const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "blocked",
    source_status: "series_junction_mismatch",
  })));
  assert.match(markup, /Watertemperaturen sluiten nog niet op elkaar aan/);
  assert.match(markup, /Controleer HP1 water uit en HP2 water in/);
  assert.match(markup, /HP1 water uit[\s\S]*35.1 °C/);
  assert.match(markup, /HP2 water in[\s\S]*30.1 °C/);
});

test("bronroutes en leerwaterwaarden gebruiken bestaande entities", () => {
  state.entities = {
    hp1WaterIn: { value: 28.4, state: 28.4 },
    hp1WaterOut: { value: 35.1, state: 35.1 },
    hp2WaterIn: { value: 29.8, state: 29.8 },
    hp2WaterOut: { value: 34.6, state: 34.6 },
  };
  const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "collecting",
    collection: { ...statusPayload().collection, thermal_active: true, thermal_intervals: 0 },
    sources: {
      ...statusPayload().sources,
      flow: { route: "HP1/HP2 composition", valid: true },
      outside: { route: "Synthesized zero", valid: true },
    },
  })));
  assert.match(markup, /HP1 en HP2/);
  assert.match(markup, /0 bij stilstand/);
  assert.match(markup, /0 meetperioden afgerond/);
  state.appView = "learning";
  for (const key of ["hp1WaterIn", "hp1WaterOut", "hp2WaterIn", "hp2WaterOut", "houseLearningEnabled", "houseLearningReset", "housePower", "outsideTempSelected"]) {
    assert.ok(getInitialPrimeKeys().includes(key), key);
  }
});

test("gepauzeerde en verouderde status claimen geen actuele verzameling of geldige bron", () => {
  const paused = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload()));
  assert.doesNotMatch(paused, /Verzamelt|>Geldig</);
  const stale = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    control_mode: 2,
    status: "collecting",
    tick_epoch: Math.floor(Date.now() / 1000) - 31,
    sources: { ...statusPayload().sources, flow: { route: "selected_flow", valid: true } },
  })));
  assert.doesNotMatch(stale, /Verzamelt|>Geldig</);
});

test("oude firmware houdt verzamelvoortgang expliciet onbekend", () => {
  const markup = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus(statusPayload({
    enabled: true,
    status: "collecting",
    collection: undefined,
    invalid_reasons: [],
  })));
  assert.match(markup, /Woninglijn[\s\S]*Onbekend/);
  assert.match(markup, /Opwarmen en afkoelen[\s\S]*Onbekend/);
  assert.match(markup, /geeft geen voortgang door/);
});

test("diagnostische export gebruikt de bestaande browserdownload", async () => {
  let clicked = false;
  const previousCreateObjectURL = URL.createObjectURL;
  const previousRevokeObjectURL = URL.revokeObjectURL;
  const previousCreateElement = document.createElement;
  const previousBody = document.body;
  URL.createObjectURL = () => "blob:house-learning";
  URL.revokeObjectURL = () => {};
  document.createElement = () => ({ click: () => { clicked = true; }, remove: () => {} });
  document.body = { appendChild: () => {} };
  globalThis.fetch = async () => ({ ok: true, status: 200, json: async () => ({ schema: 1, records: [] }) });
  state.busyAction = "";
  try {
    await downloadHouseLearningExport();
    assert.equal(clicked, true);
    assert.equal(state.busyAction, "");
  } finally {
    URL.createObjectURL = previousCreateObjectURL;
    URL.revokeObjectURL = previousRevokeObjectURL;
    document.createElement = previousCreateElement;
    document.body = previousBody;
  }
});

for (const operation of ["export", "status"]) {
  for (const failure of ["HTTP 500", "timeout"]) {
    test(`Diagnose toont ${operation}-${failure} bij render en live patches in beide talen`, async t => {
      state.appView = "learning";
      state.learningPanel = "diagnostics";
      state.entities = { houseLearningEnabled: switchEntity(true) };
      state.houseLearningEndpointAvailable = state.houseLearningEndpointChecked = true;
      state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload());
      state.houseLearningReset = "";
      state.loadingEntities = false;
      const errorNode = { innerHTML: "" };
      const panel = { querySelector: () => null };
      state.root = { querySelector: selector => ({
        "[data-oq-house-learning]": panel,
        "[data-oq-house-learning-status-error]": errorNode,
      })[selector] };
      if (failure === "timeout") t.mock.method(window, "setTimeout", callback => setTimeout(callback, 0));
      t.mock.method(globalThis, "fetch", async (_path, { signal }) => failure === "HTTP 500"
        ? { ok: false, status: 500 }
        : { ok: true, json: () => new Promise((_resolve, reject) => {
          signal.addEventListener("abort", () => reject(signal.reason), { once: true });
        }) });
      if (operation === "export") await downloadHouseLearningExport();
      else await refreshHouseLearningStatus({ force: true });
      assert.ok(state.houseLearningStatusError);
      for (const locale of ["nl", "en"]) {
        setLocale(locale, { persist: false, applyDocument: false, notify: false });
        const errorText = operation === "export"
          ? locale === "nl" ? /Leerdata kon niet worden gedownload/ : /Learning data could not be downloaded/
          : locale === "nl" ? /Leerstatus kon niet worden opgehaald/ : /Learning status could not be retrieved/;
        const markup = renderLearningView();
        assert.match(markup, /data-oq-house-learning-status-error><p[^>]*role="alert"/);
        assert.match(markup, errorText);
        assert.equal(patchHouseLearningSettingsStatus(), true);
        assert.match(errorNode.innerHTML, errorText);
        assert.match(errorNode.innerHTML, failure === "HTTP 500" ? /HTTP 500/ : /reageert niet|did not respond|time-out|timed out/i);
      }
      state.houseLearningStatusError = "";
      patchHouseLearningSettingsStatus();
      assert.equal(errorNode.innerHTML, "", "herstel wist de fout zonder volledige render");
    });
  }
}

test("stilgevallen exportbody laat de grafiek en download na hun timeout opnieuw toe", async () => {
  const originalTimer = window.setTimeout;
  const originalFetch = globalThis.fetch;
  window.setTimeout = (callback) => setTimeout(callback, 0);
  globalThis.fetch = async (_path, { signal }) => ({
    ok: true,
    json: () => new Promise((_resolve, reject) => {
      signal.addEventListener("abort", () => reject(signal.reason), { once: true });
    }),
  });
  try {
    assert.equal(await loadHouseLearningChart(), false);
    assert.equal(state.houseLearningChartLoading, false);
    assert.equal(state.houseLearningChartError.vars.error.translationKey, "houseLearning.errors.chartTimeout");

    await downloadHouseLearningExport();
    assert.equal(state.busyAction, "");
    assert.equal(state.houseLearningStatusError.vars.error.translationKey, "houseLearning.errors.exportTimeout");
  } finally {
    window.setTimeout = originalTimer;
    globalThis.fetch = originalFetch;
  }
});

test("learnerpaneel vereist switch plus endpoint zonder installatie-instellingen", () => {
  state.entities = {};
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload());
  assert.equal(renderHouseLearningSettings(), "");

  state.entities = {
    houseLearningEnabled: switchEntity(false),
    houseLearningReset: {},
  };
  state.houseLearningChart = [];
  const markup = renderHouseLearningSettings();
  assert.match(renderLearningView(), /Huismodel volgen/);
  assert.doesNotMatch(markup, /data-oq-field="houseLearning(?:Hydraulics|Fluid)"/);
  assert.doesNotMatch(markup, /Hydraulische opstelling|Warmtedragende vloeistof/);
  assert.match(renderLearningView(), /Passief leren past je instellingen niet aan/);
  assert.doesNotMatch(markup, /Andere warmtebron|No other heat in CM2|R1-uit is geen bewijs/);
  assert.doesNotMatch(markup, /Meetcontract en grenzen|Calorimetrie gecontroleerd|Onzekerheid warmtevermogen|Maximale meetflow|Temperatuurtolerantie koppelpunt|Grens externe warmtebijdrage/);
  assert.match(renderHouseLearningSettings("diagnostics"), /Nog niet beoordeeld/);
  assert.match(renderHouseLearningSettings("export"), /data-oq-action="download-house-learning"/);
  assert.ok(SETTINGS_GROUP_KEY_MAP.heating.includes("houseLearningEnabled"));
  assert.ok(!SETTINGS_GROUP_KEY_MAP.heating.includes("houseLearningHydraulics"));
  assert.ok(!SETTINGS_GROUP_KEY_MAP.heating.includes("houseLearningFluid"));
  for (const key of ["houseLearningCalorimetryConfirmed", "houseLearningHeatUncertainty", "houseLearningMaximumFlow", "houseLearningJunctionTolerance", "houseLearningGainBound"]) {
    assert.ok(!SETTINGS_GROUP_KEY_MAP.heating.includes(key));
    assert.ok(!markup.includes(`data-oq-field="${key}"`));
  }
});

test("meetgegevens staan open in een eigen kaart onder het leerpaneel", () => {
  state.entities = { houseLearningEnabled: switchEntity(true), houseLearningReset: {} };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({ enabled: true, daily_record_count: 12 }));
  state.houseLearningChart = null;
  state.busyAction = "";
  const waiting = renderHouseLearningSettings();
  assert.doesNotMatch(waiting, /data-oq-action="load-house-learning-chart"[^>]*aria-expanded/);
  assert.match(waiting, /Woninglijn uit dagmetingen/);
  assert.match(waiting, /role="status">Meetgegevens laden…/);
  assert.doesNotMatch(waiting, /data-oq-house-learning-secondary|data-oq-action="download-house-learning"/);
  state.houseLearningChart = [];
  const html = renderHouseLearningSettings();
  assert.doesNotMatch(html, /Meetgegevens laden…/);
  assert.match(html, /<section class="oq-settings-section" data-oq-house-learning-chart-panel[^>]*><div class="oq-settings-section-head">[\s\S]*<h3>Meetgegevens<\/h3><button[^>]*data-oq-action="load-house-learning-chart"[^>]*>Vernieuwen<\/button>/);
  assert.doesNotMatch(html, /<details|role="switch"|download-house-learning|houseLearningReset/);
  const diagnostics = renderHouseLearningSettings("diagnostics");
  assert.match(diagnostics, /data-oq-house-learning-secondary[\s\S]*Bronnen en technische details/);
  assert.doesNotMatch(diagnostics, /data-oq-action="download-house-learning"/);
  assert.doesNotMatch(diagnostics, /data-oq-button-key="houseLearningReset"/);
  const settings = renderHouseLearningSettings("configuration");
  assert.match(settings, /role="switch"[\s\S]*data-control-key="houseLearningEnabled"[\s\S]*aria-checked="true"/);
  assert.doesNotMatch(settings, /data-oq-button-key="houseLearningReset"/);
  assert.match(renderHouseLearningSettings("export"), /download-house-learning[\s\S]*data-oq-button-key="houseLearningReset"/);
});

test("een gewist leerjournaal toont de lege grafiek zonder export te laden", () => {
  state.entities = { houseLearningEnabled: switchEntity(false) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({ records: 0, journal_status: "cleared" }));
  state.houseLearningChart = null;
  const html = renderHouseLearningSettings();
  assert.doesNotMatch(html, /Meetgegevens laden…/);
  assert.match(html, /Nog geen grafiek beschikbaar/);
});

test("de oude leerstatus-uitklapper opent de nieuwe technische details niet vanzelf", () => {
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({ enabled: true }));
  state.houseLearningChart = [];
  const before = state.settingsAdvancedOpen;
  try {
    state.settingsAdvancedOpen = { "house-learning-details": true };
    const details = renderHouseLearningSettings("diagnostics").match(/<details\b[^>]*>/)?.[0];
    assert.match(details, /house-learning-technical/);
    assert.doesNotMatch(details, /\bopen\b/);
  } finally {
    state.settingsAdvancedOpen = before;
  }
});

test("mislukte grafieklading houdt beheer bereikbaar en Vernieuwen probeert opnieuw", async () => {
  state.entities = { houseLearningEnabled: switchEntity(true), houseLearningReset: {} };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload());
  state.houseLearningChart = null;
  state.houseLearningChartLoading = false;
  state.houseLearningChartError = "Meetgegevens niet beschikbaar";
  const html = renderHouseLearningSettings();
  assert.match(html, /Meetgegevens niet beschikbaar/);
  assert.doesNotMatch(html, /Meetgegevens laden…/);
  assert.match(renderHouseLearningSettings("export"), /data-oq-action="download-house-learning"/);
  assert.match(renderHouseLearningSettings("export"), /data-oq-button-key="houseLearningReset"/);
  assert.doesNotMatch(html, /oq-house-learning-chart-wrap/);
  let requests = 0;
  globalThis.fetch = async () => { requests += 1; return { ok: true, json: async () => ({ schema: 1, mode: "passive", record_columns: ["start_epoch_s", "end_epoch_s", "mean_outside_c", "mean_heat_w"], records: [] }) }; };
  assert.equal(handleHouseLearningAction("load-house-learning-chart"), true);
  assert.equal(state.houseLearningChartError, "");
  assert.equal(requests, 1);
  for (let tick = 0; tick < 20 && state.houseLearningChartLoading; tick += 1) await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(state.houseLearningChart, []);
});

test("de compacte leerschakelaar behoudt de bestaande loading- en schrijfgates", () => {
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  const loadingBefore = state.loadingEntities;
  try {
    for (const [loading, busy] of [[true, ""], [false, "switch-houseLearningEnabled"], [false, "houseLearningReset"]]) {
      state.loadingEntities = loading;
      state.busyAction = busy;
      const switchTag = renderHouseLearningSettings("configuration").match(/<button\b[^>]*role="switch"[^>]*>/)?.[0];
      assert.ok(switchTag);
      assert.match(switchTag, /\bdisabled/);
    }
  } finally {
    state.loadingEntities = loadingBefore;
    state.busyAction = "";
  }
});

test("een nieuwe firmware-fitreden vernieuwt de grafiekuitleg zonder ongewijzigde polls te renderen", () => {
  const status = normalizeHouseLearningStatus(statusPayload({ enabled: true, batch_status: "insufficient_spread", reference_room_c: 20 }));
  state.houseLearningChart = [];
  assert.equal(status.batchStatus, "insufficient_spread");
  assert.equal(normalizeHouseLearningStatus(statusPayload({ batch_status: undefined })).batchStatus, "unknown");
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningStatus = status;
  state.houseLearningEndpointAvailable = true;
  const statusNode = { innerHTML: "" };
  const secondaryNode = { innerHTML: "" };
  const technicalNode = { innerHTML: "" };
  let signature;
  let writes = 0;
  const chartNode = { getAttribute: () => signature, setAttribute: (_key, value) => { signature = value; }, set innerHTML(_value) { writes += 1; },
    querySelector: (selector) => selector === "[data-oq-house-learning-secondary]" ? secondaryNode : null };
  const panel = { querySelector: (selector) => ({ "[data-oq-house-learning-status]": statusNode, "[data-oq-house-learning-secondary]": secondaryNode, "[data-oq-house-learning-technical]": technicalNode })[selector] };
  state.root = { querySelector: (selector) => ({ "[data-oq-house-learning-chart-panel]": chartNode, "[data-oq-house-learning]": panel })[selector] };
  patchHouseLearningSettingsStatus();
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 1);
  status.batchStatus = "unstable_fit";
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 2);
  status.batchFit = { trainCount: 18, checkCount: 2, trainDays: 18, checkDays: 2,
    minC: 7.55, maxC: 12.34, p10: 8.28, p90: 11.88 };
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 3, "nieuwe firmware-leersplit en bereik vernieuwen de uitleg");
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 3, "een ongewijzigde leersplit behoudt de grafiek en focus");
  assert.match(secondaryNode.innerHTML, /Opwarmen en afkoelen/);
  assert.match(technicalNode.innerHTML, /Bronnen en technische details/);
});

test("mock biedt de capability alleen voor Q-edition", async () => {
  const mockSource = await readFile(new URL("../js/mock-device.js", import.meta.url), "utf8");
  assert.match(mockSource, /return state\.hardware === "heatpump_controller_q";/);
  assert.doesNotMatch(mockSource, /state\.hardware === "waveshare"/);
  assert.match(mockSource, /entities\.delete\(entityKey\(domain, name\)\)/);
  assert.match(mockSource, /\/openquatt\/learning\/status/);
  assert.doesNotMatch(mockSource, /Power House Learning (Calorimetry Confirmed|Heat Uncertainty|Maximum Flow|Junction Tolerance|Gain Bound|External Heat)|No other heat in CM2/);
  assert.match(mockSource, /records: 32/);
});

test("firmware-endpoint bewaart caches en requestscratch uitsluitend in PSRAM", async () => {
  const [header, source, runtime] = await Promise.all([
    readFile(new URL("../../../components/openquatt_house_learning_status/OpenQuattHouseLearningStatus.h", import.meta.url), "utf8"),
    readFile(new URL("../../../components/openquatt_house_learning_status/OpenQuattHouseLearningStatus.cpp", import.meta.url), "utf8"),
    readFile(new URL("../../includes/control/oq_ph_learning_runtime.h", import.meta.url), "utf8"),
  ]);
  assert.match(header, /STATUS_BUFFER_SIZE = 5U \* 1024U/);
  assert.match(header, /EXPORT_BUFFER_SIZE = 37U \* 1024U/);
  assert.match(header, /REQUEST_BUFFER_SIZE = EXPORT_BUFFER_SIZE/);
  assert.match(source, /status_buffer_\.allocate_external/);
  assert.match(source, /export_buffer_\.allocate_external/);
  assert.match(source, /request_buffer_\.allocate_external/);
  assert.match(source, /xSemaphoreTake\(this->request_mutex_, 0\)/);
  assert.match(source, /openquatt_common::send_http_status\(\*request,\s*openquatt_common::HttpStatus::TOO_MANY_REQUESTS/);
  assert.match(source, /request_is_authenticated/);
  assert.match(source, /snapshot_(?:status|export).*write_snapshot/s);
  assert.match(runtime, /\\\"invalid_reasons\\\":/);
  assert.match(runtime, /\\\"invalid_reasons_mask\\\"/);
  assert.match(runtime, /\\\"rls_readiness_reasons_mask\\\"/);
  assert.match(runtime, /\\\"tick_epoch\\\"/);
  assert.match(runtime, /\\\"model_validation_status\\\"/);
  assert.match(runtime, /ModelValidationStatus::MODEL_DISAGREEMENT/);
  assert.match(runtime, /enabled && summary\.cross_validated_advice_ready/);
  assert.match(runtime, /__DATE__[\s\S]*__TIME__[\s\S]*ph-passive-1/);
});


test("preview-reset pauzeert leren en bevestigt gewiste opslag zoals de firmware", async () => {
  const source = await readFile(new URL("../js/mock-device.js", import.meta.url), "utf8");
  const functionSource = (name) => {
    const start = source.indexOf(`  function ${name}(`);
    assert.ok(start >= 0);
    return source.slice(start, source.indexOf("\n  function ", start + 1));
  };
  let enabled = true;
  const mockState = { boiler: "off", houseLearning: { records: 32, rlsSamples: 174, resetCount: 0, journalStatus: "ready" } };
  const mock = runInNewContext(`${functionSource("handleButtonPress")}\n${functionSource("getHouseLearningStatusPayload")}\n({ handleButtonPress, getHouseLearningStatusPayload })`, {
    state: mockState,
    mockLineCanRestore: () => false,
    isSwitchEnabled: (name) => name === "Power House Passive Learning" ? enabled : true,
    setSwitch: (name, value) => { assert.equal(name, "Power House Passive Learning"); enabled = value; },
    getEntity: (domain) => ({ value: domain === "text_sensor" ? "CM2 - Heatpump" : 50 }),
    notifyMockUpdated: () => {},
  });
  assert.equal(isHouseLearningResetConfirmed(normalizeHouseLearningStatus(mock.getHouseLearningStatusPayload())), false);
  mock.handleButtonPress("Power House Learning Reset");
  const status = normalizeHouseLearningStatus(mock.getHouseLearningStatusPayload());
  assert.equal(isHouseLearningResetConfirmed(status), true);
  assert.equal(status.rlsSamples, 0);
  assert.equal(mockState.houseLearning.resetCount, 1);
  mockState.houseLearning.preview = "checks";
  const cleared = mock.getHouseLearningStatusPayload();
  assert.equal(cleared.batch_fit, undefined);
  assert.equal(cleared.batch_preview, undefined);
});


test("grafiekpatch behoudt meetpuntfocus bij ongewijzigde data en volgt nieuwe fit", () => {
  state.entities = { houseLearningEnabled: switchEntity(true), houseColdTemp: { value: -10 }, houseOutdoorMax: { value: 16 }, housePower: { value: 5200 } };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({ enabled: true }));
  state.houseLearningChart = [];
  state.houseLearningChartFetchedAt = 100;
  const statusNode = { innerHTML: "" };
  let signature;
  let writes = 0;
  const point = { dataset: { oqHouseLearningTip: "Meetpunt van 5 °C" } };
  const originalActive = document.activeElement;
  let pointFocus = 0;
  const chartNode = {
    contains: active => active === point,
    querySelectorAll: () => [{ dataset: point.dataset, focus: () => { pointFocus += 1; } }],
    getAttribute: () => signature,
    setAttribute: (_key, value) => { signature = value; },
    set innerHTML(_value) { writes += 1; },
    querySelector: () => null,
  };
  const panel = { querySelector: (selector) => selector === "[data-oq-house-learning-status]" ? statusNode : null };
  state.root = { querySelector: (selector) => ({ "[data-oq-house-learning-chart-panel]": chartNode, "[data-oq-house-learning]": panel })[selector] };
  patchHouseLearningSettingsStatus();
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 1);
  state.houseLearningStatus.hBatch = 210;
  document.activeElement = point;
  try {
    patchHouseLearningSettingsStatus();
    assert.equal(pointFocus, 0, "een uitsluitend diagnostische parameter vervangt de grafiek niet");
    assert.equal(document.activeElement, point);
  } finally {
    document.activeElement = originalActive;
  }
  assert.equal(writes, 1);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  patchHouseLearningSettingsStatus();
  assert.equal(writes, 2, "een localewissel vernieuwt de charttekst");
});

test("een bestaande grafiekfout wordt na taalwissel opnieuw vertaald", async () => {
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  globalThis.fetch = async () => ({ ok: true, status: 200, json: async () => ({ schema: 2 }) });

  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  assert.equal(await loadHouseLearningChart(), false);
  assert.match(renderHouseLearningSettings(), /Meetgegevens konden niet worden geladen\. onbekend exportformaat/);

  setLocale("en", { persist: false, applyDocument: false, notify: false });
  assert.match(renderHouseLearningSettings(), /Measurement data could not be loaded\. unknown export format/);
});


test("Vernieuwen laadt de meetgegevens opnieuw en houdt de grafiek zichtbaar tijdens het laden", async () => {
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningChart = [];
  state.houseLearningChartFetchedAt = 100;
  let requests = 0;
  let respond;
  globalThis.fetch = () => { requests += 1; return new Promise((resolve) => { respond = resolve; }); };
  assert.equal(handleHouseLearningAction("load-house-learning-chart"), true);
  assert.equal(requests, 1);
  assert.equal(state.houseLearningChartLoading, true);
  const loading = renderHouseLearningSettings();
  assert.match(loading, /data-oq-action="load-house-learning-chart" disabled/);
  assert.match(loading, /Nog geen grafiek beschikbaar/);
  assert.doesNotMatch(loading, /Meetgegevens laden…/);
  respond({ ok: true, json: async () => ({ schema: 1, mode: "passive", record_columns: ["start_epoch_s", "end_epoch_s", "mean_outside_c", "mean_heat_w"], records: [] }) });
  for (let tick = 0; tick < 20 && state.houseLearningChartLoading; tick += 1) await new Promise(resolve => setImmediate(resolve));
  assert.equal(state.houseLearningChartLoading, false);
  assert.ok(state.houseLearningChartFetchedAt > 100);
  assert.doesNotMatch(renderHouseLearningSettings(), /data-oq-action="load-house-learning-chart" disabled/);
});

test("meetgegevens laden vanzelf zodra de leerstatus bekend is en niet opnieuw na een fout", async () => {
  state.appView = "learning";
  state.entities = { strategy: { value: "Power House" }, houseLearningEnabled: switchEntity(true) };
  const requests = [];
  globalThis.fetch = async (url) => {
    requests.push(String(url));
    return String(url).endsWith("/export")
      ? { ok: false, status: 503, json: async () => ({}) }
      : { ok: true, status: 200, json: async () => statusPayload({ enabled: true }) };
  };
  await refreshHouseLearningStatus({ force: true });
  for (let tick = 0; tick < 20 && state.houseLearningChartLoading; tick += 1) await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(requests.map(url => url.split("/").pop()), ["status", "export"]);
  assert.ok(state.houseLearningChartError);
  await refreshHouseLearningStatus({ force: true });
  assert.deepEqual(requests.map(url => url.split("/").pop()), ["status", "export", "status"]);
});

test("optionele eerdere woninglijnafwijzing blijft compatibel met oude statuspayloads", () => {
  for (const value of [undefined, null, "", "   ", 17, {}]) {
    const status = normalizeHouseLearningStatus(statusPayload({
      collection: { ...statusPayload().collection, batch_last_rejection: value },
    }));
    assert.equal(status.collection.batchLastRejection, null);
    assert.doesNotMatch(renderHouseLearningStatusMarkup(status), /Laatste onderbroken/);
  }
  assert.equal(normalizeHouseLearningStatus(statusPayload({
    collection: { batch_last_rejection: " room_unstable " },
  })).collection.batchLastRejection, "room_unstable");
});

test("eerdere onderbreking staat apart van actuele verzameling en geldige bronnen", () => {
  const status = normalizeHouseLearningStatus(statusPayload({
    enabled: true, control_mode: 2, status: "collecting", invalid_reasons: [], records: 0, daily_record_count: 0, legacy_record_count: 0, rls_samples: 362,
    collection: { ...statusPayload().collection, batch_active: true, batch_target_s: 86400, batch_last_rejection: "room_unstable" },
    sources: Object.fromEntries(Object.entries(statusPayload().sources).map(([key, value]) => [key, { ...value, valid: true }])),
  }));
  const nl = renderHouseLearningStatusMarkup(status);
  assert.match(nl, /Woninglijn uit dagmetingen[\s\S]*Verzamelt/);
  assert.match(nl, /Laatste onderbroken of afgewezen woninglijnperiode: de kamertemperatuur was niet stabiel genoeg/);
  assert.match(nl, /Actuele status hierboven/);
  assert.doesNotMatch(nl, />Ongeldig</);
  assert.match(nl, /Geldige meetperioden[\s\S]*>362</);
  assert.match(nl, /Dagmetingen \(24 uur\)[\s\S]*>0</);
  assert.ok(nl.indexOf("Dagmetingen (24 uur)") < nl.indexOf("Bronnen en technische details"));
  assert.match(nl, /Verwarmingsgrens \(T₀\)[\s\S]*woninglijn nul raakt; geen inschakelgrens/);
  assert.doesNotMatch(nl, /batch-|Batch /);

  setLocale("en", { persist: false, applyDocument: false, notify: false });
  const en = renderHouseLearningStatusMarkup(status);
  assert.match(en, /Last interrupted or rejected heat demand period: the room temperature was not stable enough/);
  assert.match(en, /Current status above/);
  assert.match(en, /Valid measurement periods[\s\S]*>362</);
  assert.match(en, /Daily measurements \(24 hours\)[\s\S]*>0</);
  assert.match(en, /Heating threshold \(T₀\)[\s\S]*curve reaches zero; not the heating switch-on threshold/);
  assert.doesNotMatch(en, /batch |Batch /);

  assert.doesNotMatch(renderHouseLearningStatusMarkup({ ...status, collection: { ...status.collection, batchLastRejection: null } }), /Last interrupted/);
});

test("bekende collectieredenen worden vertaald en onbekende waarden blijven intern", () => {
  for (const locale of ["nl", "en"]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    for (const reason of ["invalid_measurement", "mixed_context", "time_discontinuity", "segment_ineligible", "nonpositive_heat", "setpoint_changed", "room_unstable", "water_storage_unstable", "invalid_configuration", "stale_data", "toString", "constructor", "__proto__", "<img src=x onerror=alert(1)>"]) {
      const status = normalizeHouseLearningStatus(statusPayload({
        collection: { ...statusPayload().collection, batch_last_rejection: reason },
      }));
      const markup = renderHouseLearningStatusMarkup(status);
      assert.doesNotMatch(markup, /onerror=|unknownBlock|undefined/);
      assert.ok(!markup.includes(reason));
      assert.match(markup, locale === "nl" ? /Laatste onderbroken/ : /Last interrupted/);
    }
  }
});


test("concrete bronafwijzing blijft vertaald, optioneel en gekoppeld aan de laatste meetafwijzing", () => {
  const examples = {
    boiler_unavailable: ["cv-keteltoestand", "boiler state"],
    boiler_command_stale: ["cv-ketelcommando ontbrak of was verouderd", "boiler command was missing or stale"],
    boiler_command_active: ["cv-ketelaansturing was nog actief", "outputs were still active"],
    boiler_active: ["cv-activiteit", "central heating"],
    missing_measurement: ["bedrijfsstatus ontbrak", "operating status was missing"],
    source_stale: ["bedrijfsstatus was verouderd", "operating status was stale"],
    time_skew: ["te ver uiteen", "out of sync"],
  };
  for (const [locale, index] of [["nl", 0], ["en", 1]]) {
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
    for (const [source, text] of Object.entries(examples)) {
      const status = normalizeHouseLearningStatus(statusPayload({
        collection: { ...statusPayload().collection, batch_active: true, batch_last_rejection: "invalid_measurement", batch_last_source_status: source },
      }));
      assert.equal(status.collection.batchLastSourceStatus, source);
      assert.ok(renderHouseLearningStatusMarkup(status).includes(text[index]));
      assert.ok(!renderHouseLearningStatusMarkup({ ...status, collection: { ...status.collection, batchLastRejection: "room_unstable" } }).includes(text[index]));
    }
    for (const value of [undefined, null, "", 17, {}, "toString", "__proto__", "<img src=x onerror=alert(1)>"]) {
      const status = normalizeHouseLearningStatus(statusPayload({
        collection: { ...statusPayload().collection, batch_last_rejection: "invalid_measurement", batch_last_source_status: value },
      }));
      const markup = renderHouseLearningStatusMarkup(status);
      assert.ok(markup.includes(locale === "nl" ? "een meetwaarde was ongeldig" : "a measurement value was invalid"));
      assert.doesNotMatch(markup, /onerror=|undefined/);
    }
  }
});

test("dagtelling blijft onbekend bij oude firmware en legacyhistorie blijft zichtbaar", () => {
  const old = normalizeHouseLearningStatus(statusPayload());
  assert.equal(old.dailyRecordCount, null);
  assert.equal(old.legacyRecordCount, null);
  assert.equal(old.referenceRoomC, null);
  const markup = renderHouseLearningStatusMarkup(old);
  assert.match(markup, /Dagmetingen \(24 uur\)[\s\S]*>—</);
  assert.match(markup, /Dagtelling ontbreekt/);
  assert.match(markup, /42 oude 4-uursmetingen blijven bewaard/);
  for (const value of [null, -1, 1.5, "NaN", "   ", {}, true, false]) {
    assert.equal(normalizeHouseLearningStatus(statusPayload({ daily_record_count: value })).dailyRecordCount, null);
  }
});

test("dagmeting loopt onafhankelijk door tijdens pauze van het 30-minutenmodel", () => {
  const status = normalizeHouseLearningStatus(statusPayload({
    enabled: true, control_mode: 2, status: "blocked", source_status: "blocked",
    daily_record_count: 3, legacy_record_count: 2, reference_room_c: 20, records: 5,
    invalid_reasons: ["defrost_or_oil_return"],
    collection: { ...statusPayload().collection, batch_active: true, batch_target_s: 86400,
      batch_elapsed_s: 36000, thermal_active: false, thermal_target_s: 1800 },
    sources: Object.fromEntries(Object.entries(statusPayload().sources).map(([key, value]) => [key, { ...value, valid: true }])),
  }));
  assert.equal(status.referenceRoomC, 20);
  const html = renderHouseLearningStatusMarkup(status);
  assert.match(html, /Verzamelt dagmeting/);
  assert.match(html, /Woninglijn uit dagmetingen[\s\S]*Verzamelt[\s\S]*10:00:00 \/ 24:00:00/);
  assert.match(html, /Opwarmen en afkoelen[\s\S]*Wacht[\s\S]*na ontdooien of olieretour/);
  assert.match(html, /Dagmetingen \(24 uur\)[\s\S]*>3</);
  assert.match(html, /2 oude 4-uursmetingen/);
  assert.match(html, /tot 2 minuten kan worden overbrugd als de bedrijfstoestand bekend is/);
  assert.match(html, /onbekende bedrijfstoestand of herstart: de lopende dag begint opnieuw/);
  assert.doesNotMatch(html, /Wacht op bron|>Ongeldig</);
  assert.match(html, /Voorlopige schatting/);
  assert.doesNotMatch(html, /Warmteverlies komt overeen/);
});

test("setpointwijziging onderbreekt dagverzameling niet en dagtelling lokaliseert zonder schrijftoegang", () => {
  const status = normalizeHouseLearningStatus(statusPayload({
    enabled: true, status: "collecting", control_mode: 2, daily_record_count: 0, legacy_record_count: 0,
    invalid_reasons: ["setpoint_recovery"],
    collection: { ...statusPayload().collection, batch_active: true, batch_target_s: 86400, thermal_active: true },
  }));
  const nl = renderHouseLearningStatusMarkup(status);
  assert.match(nl, /Woninglijn uit dagmetingen[\s\S]*Verzamelt/);
  assert.doesNotMatch(nl, /Wacht tot de kamer stabiel/);
  assert.match(nl, /Verwarmingspauzes en setpointwijzigingen tellen mee/);
  setLocale("en", { persist: false, applyDocument: false, notify: false });
  const en = renderHouseLearningStatusMarkup(status);
  assert.match(en, /Daily measurements \(24 hours\)[\s\S]*>0</);
  assert.match(en, /Heating pauses and setpoint changes count/);
  assert.doesNotMatch(en, /old 4-hour measurements remain/);
});

test("preview export en status beschrijven expliciet dagmetingen naast legacyhistorie", async () => {
  const source = await readFile(new URL("../js/mock-device.js", import.meta.url), "utf8");
  const functionSource = (name) => {
    const start = source.indexOf(`  function ${name}(`);
    return source.slice(start, source.indexOf("\n  function ", start + 1));
  };
  const mock = runInNewContext(`${functionSource("getHouseLearningStatusPayload")}\n${functionSource("getHouseLearningExportPayload")}\n({ getHouseLearningStatusPayload, getHouseLearningExportPayload })`, {
    state: { boiler: "off", houseLearning: { records: 32, rlsSamples: 174, journalStatus: "ready" } },
    mockLineCanRestore: () => false,
    isSwitchEnabled: () => true, getEntity: () => ({ value: "CM2 - Heatpump" }),
  });
  const status = normalizeHouseLearningStatus(mock.getHouseLearningStatusPayload());
  const { normalizeHouseLearningExport } = await import("../js/src/settings/house-learning-chart.js");
  const records = normalizeHouseLearningExport(mock.getHouseLearningExportPayload());
  assert.equal(status.collection.batch.targetSeconds, 86400);
  assert.equal(status.collection.thermal.targetSeconds, 1800);
  assert.equal(status.batchCheck?.passed, true);
  assert.equal(records.filter((record) => record.recordKind === 1).length, status.dailyRecordCount);
  assert.equal(records.filter((record) => record.recordKind === 0).length, status.legacyRecordCount);
  for (const record of records.filter((record) => record.recordKind === 1)) {
    assert.equal(record.endEpoch - record.startEpoch, 86400);
    assert.equal(record.referenceRoomC, 20);
  }
});


test("ontbrekende thermische voortgang wordt niet als bevestigde pauze gepresenteerd", () => {
  const status = normalizeHouseLearningStatus(statusPayload({
    enabled: true, daily_record_count: 0, status: "blocked",
    collection: { batch_active: true, batch_elapsed_s: 60, batch_target_s: 86400 },
  }));
  const html = renderHouseLearningStatusMarkup(status);
  assert.match(html, /Verzamelt dagmeting/);
  assert.match(html, /Opwarmen en afkoelen[\s\S]*Onbekend/);
  assert.doesNotMatch(html, /opwarmen en afkoelen wacht op geschikte metingen/);
});


test("negatief dagpunt blijft beschikbaar na opnieuw laden", async () => {
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({
    enabled: true, daily_record_count: 1, legacy_record_count: 0, reference_room_c: 20,
  }));
  let requests = 0;
  globalThis.fetch = async () => {
    requests += 1;
    return { ok: true, json: async () => ({
      schema: 1, mode: "passive", reference_room_c: 20,
      record_columns: ["start_epoch_s", "end_epoch_s", "mean_outside_c", "mean_heat_w", "effective_outside_c", "record_kind"],
      records: [[1, 86401, 5, -20, 4, 1]],
    }) };
  };
  assert.equal(await loadHouseLearningChart(), true);
  assert.equal(state.houseLearningChart[0].heatW, -20);
  assert.match(renderHouseLearningSettings(), /Netto warmte: -20 W/);
  assert.equal(await loadHouseLearningChart(), true);
  assert.equal(requests, 2);
  assert.equal(state.houseLearningChart[0].heatW, -20);
  assert.match(renderHouseLearningSettings(), /Netto warmte: -20 W/);
});

test("Leren toont twee aparte voortgangsbalken bij een kleine klokafwijking", (testContext) => {
  testContext.mock.timers.enable({ apis: ["Date"], now: 1_793_963_600_000 });
  const payload = statusPayload({
    enabled: true, daily_record_count: 4, rls_samples: 10,
    h_batch: 220, t0_batch: 20, batch_advice_ready: true, journal_status: "saved_verified",
    u_rls: 220, c_rls_wh_per_k: 8000, rls_ready: true, rls_readiness_reasons: [], capacity_validated: false,
    collection: { batch_active: true, batch_elapsed_s: 43200, batch_target_s: 86400,
      thermal_active: true, thermal_elapsed_s: 450, thermal_target_s: 1800 },
  });
  for (const offset of [0, 2, -30, 30]) {
    const status = normalizeHouseLearningStatus({ ...payload, tick_epoch: payload.tick_epoch + offset });
    const html = renderHouseLearningStatusMarkup(status, "primary");
    assert.match(html, /12:00:00 \/ 24:00:00[\s\S]*width:50%[\s\S]*Modelstatus · Beoordeeld/, `offset ${offset} s`);
    assert.match(html, /7:30 \/ 30:00[\s\S]*width:25%[\s\S]*Modelstatus · Voorlopige schatting/, `offset ${offset} s`);
  }
  const afterDefrost = normalizeHouseLearningStatus({
    ...payload,
    collection: { ...payload.collection, thermal_target_s: 900 },
  });
  const shortInterval = renderHouseLearningStatusMarkup(afterDefrost, "primary");
  assert.match(shortInterval, /12:00:00 \/ 24:00:00[\s\S]*width:50%/);
  assert.match(shortInterval, /7:30 \/ 15:00[\s\S]*width:50%/);
  for (const overrides of [
    { enabled: false },
    { tick_epoch: 0 },
    { tick_epoch: payload.tick_epoch - 31 },
    { tick_epoch: payload.tick_epoch + 31 },
    { tick_epoch: payload.tick_epoch + 3600 },
  ]) {
    const inactive = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({ ...payload, ...overrides }), "primary");
    assert.doesNotMatch(inactive, /width:[0-9]|Modelstatus · Beoordeeld/);
  }
});

test("Leren biedt een bruikbaar scherm zonder leerendpoint", () => {
  state.loadingEntities = false;
  state.entities = {};
  assert.match(renderLearningView(), /Passief leren is niet beschikbaar/);
  state.entities = { houseLearningEnabled: switchEntity(false) };
  assert.match(renderLearningView(), /Laden/);
  state.houseLearningEndpointChecked = true;
  assert.match(renderLearningView(), /Passief leren is niet beschikbaar/);
});

test("leerschakelaar bevestigt de readback en verwerpt oude switch- en statusresponsen", async () => {
  state.appView = "learning";
  state.entities = { houseLearningEnabled: switchEntity(true) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningEndpointChecked = true;
  let releaseStatus;
  let releaseSwitch;
  let releaseDuringWrite;
  let markReadback;
  const readback = new Promise(resolve => { markReadback = resolve; });
  const responses = { status: 0, switch: 0, write: 0 };
  const ok = payload => ({ ok: true, status: 200, json: async () => payload });
  const switchPayload = value => ({ entities: { houseLearningEnabled: { value, state: value ? "ON" : "OFF" } }, missing: [] });
  globalThis.fetch = async (url, options = {}) => {
    if (url === "/openquatt/learning/status") {
      if (++responses.status === 1) return new Promise(resolve => { releaseStatus = resolve; });
      return ok(statusPayload({ enabled: false, records: 43 }));
    }
    if (url === "/openquatt/entities") {
      if (++responses.switch === 1) return new Promise(resolve => { releaseSwitch = resolve; });
      if (responses.switch === 3) return new Promise(resolve => { releaseDuringWrite = resolve; });
      markReadback();
      return ok(switchPayload(false));
    }
    assert.equal(url, "/switch/Power%20House%20Passive%20Learning/turn_off");
    assert.equal(options.method, "POST");
    responses.write += 1;
    return ok({});
  };
  const oldStatus = refreshHouseLearningStatus({ force: true });
  const oldSwitch = refreshEntities(["houseLearningEnabled"], "all");
  const write = commitSwitch("houseLearningEnabled", false);
  await readback;
  const duringWrite = refreshEntities(["houseLearningEnabled"], "all");
  assert.equal(state.controlNotice, "");
  releaseStatus(ok(statusPayload({ enabled: true, records: 99 })));
  assert.equal(await oldStatus, false);
  await write;
  releaseSwitch(ok(switchPayload(true)));
  await oldSwitch;
  releaseDuringWrite(ok(switchPayload(true)));
  await duringWrite;
  assert.deepEqual(responses, { status: 2, switch: 3, write: 1 });
  assert.equal(state.entities.houseLearningEnabled.value, false);
  assert.equal(state.houseLearningStatus.records, 43);
  assert.match(state.controlNotice, /uitgeschakeld/);
});

test("geopende meetgegevens verbergen live details bij een afwijkende schakelstand", () => {
  state.appView = "learning";
  state.entities = { houseLearningEnabled: switchEntity(false) };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningEndpointChecked = true;
  state.houseLearningChart = [];
  state.houseLearningStatus = normalizeHouseLearningStatus(statusPayload({
    enabled: true, storage_ready: true, status: "collecting",
    collection: { thermal_active: true, thermal_elapsed_s: 450, thermal_target_s: 1800 },
  }));
  const markup = renderLearningView();
  assert.match(markup, /Wacht op de actuele leerstatus/);
  assert.doesNotMatch(markup, /7:30|class="oq-house-learning-thermal"/);
  state.learningPanel = "diagnostics";
  const diagnostic = renderLearningView();
  assert.match(diagnostic, /Leerdata downloaden/);
  assert.doesNotMatch(diagnostic, /7:30|class="oq-house-learning-thermal"/);
});

test("leerschakelaar wacht op verwerking na een eerste oude readback", async () => {
  state.appView = "learning";
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const originalFetch = globalThis.fetch;
  let reads = 0;
  let writes = 0;
  globalThis.fetch = async (url) => {
    if (url === "/openquatt/entities") {
      const value = ++reads === 1;
      return { ok: true, json: async () => ({ entities: { houseLearningEnabled: { value, state: value ? "ON" : "OFF" } }, missing: [] }) };
    }
    if (url === "/openquatt/learning/status") {
      return { ok: true, json: async () => statusPayload({ enabled: false }) };
    }
    assert.equal(url, "/switch/Power%20House%20Passive%20Learning/turn_off");
    writes += 1;
    return { ok: true };
  };
  try {
    await commitSwitch("houseLearningEnabled", false);
    assert.equal(writes, 1);
    assert.equal(reads, 2);
    assert.equal(state.entities.houseLearningEnabled.value, false);
    assert.match(state.controlNotice, /uitgeschakeld/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("een geaccepteerde leerschakelaar zonder geldige verse readback meldt geen succes", async () => {
  state.appView = "learning";
  state.houseLearningEndpointAvailable = true;
  state.houseLearningEndpointChecked = true;
  const cases = [
    { entities: { houseLearningEnabled: { value: true, state: "ON" } }, missing: [] },
    { entities: { houseLearningEnabled: { value: null, state: "unknown" } }, missing: [] },
    { entities: { houseLearningEnabled: { value: false, state: "ON" } }, missing: [] },
    { entities: {}, missing: ["houseLearningEnabled"] },
    { entities: { houseLearningEnabled: { value: false, state: "OFF" } }, missing: ["houseLearningEnabled"] },
  ];
  for (const payload of cases) {
    state.entities = { houseLearningEnabled: switchEntity(true) };
    globalThis.fetch = async (url) => ({
      ok: true, status: 200,
      json: async () => url === "/openquatt/entities" ? payload : statusPayload({ enabled: true }),
    });
    await commitSwitch("houseLearningEnabled", false);
    assert.equal(state.entities.houseLearningEnabled.value, true);
    assert.equal(state.controlNotice, "");
    assert.match(state.controlError, /nieuwe leerstand nog niet bevestigd/);
  }
});

test("een stilvallende readback- of statusbody houdt de leerbediening niet geblokkeerd", async () => {
  const originalTimeout = window.setTimeout;
  window.setTimeout = (callback) => setTimeout(callback, 5);
  try {
    for (const stallEndpoint of ["/openquatt/entities", "/openquatt/learning/status"]) {
      state.appView = "learning";
      state.houseLearningEndpointAvailable = true;
      state.houseLearningEndpointChecked = true;
      state.entities = { houseLearningEnabled: switchEntity(true) };
      globalThis.fetch = async (url, { signal } = {}) => ({
        ok: true, status: 200,
        json: async () => {
          if (url === stallEndpoint) {
            return new Promise((_resolve, reject) => signal.addEventListener("abort", () => reject(signal.reason), { once: true }));
          }
          return url === "/openquatt/entities"
            ? { entities: { houseLearningEnabled: { value: false, state: "OFF" } }, missing: [] }
            : statusPayload({ enabled: false });
        },
      });
      await commitSwitch("houseLearningEnabled", false);
      assert.equal(state.busyAction, "");
      if (stallEndpoint === "/openquatt/entities") {
        assert.equal(state.controlNotice, "");
        assert.match(state.controlError, /nog niet bevestigd/);
      } else {
        assert.match(state.controlNotice, /uitgeschakeld/);
        assert.match(renderLearningView(), /Leerstatus kon niet worden opgehaald\. leerstatus-time-out/);
      }
    }
  } finally {
    window.setTimeout = originalTimeout;
  }
});

test("een uitgestelde vergelijkingsbody kan terugnavigatie niet overleven", async () => {
  state.appView = "learning";
  state.learningPanel = "measurements";
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const originalFetch = globalThis.fetch;
  const ready = statusPayload({
    enabled: true, journal_status: "saved_verified", batch_advice_ready: true, context_revision: 8, shadow_ttl_ms: 10000,
    shadow: {
      schema: 1, semantics: "one_step_from_observed_state", scope: "base_before_start_stop_dispatch",
      source: "actual", state_origin: "live_pre_tick", run_id: null, context_revision: 8, tick_ms: 10000,
      available: true, reason: "ready", manual_w: 3100, candidate_w: 2750, delta_w: -350, auto_apply_allowed: false,
    },
  });
  let release;
  const body = new Promise(resolve => { release = resolve; });
  globalThis.fetch = async () => ({ ok: true, json: () => body });
  try {
    const oldRequest = refreshHouseLearningStatus({ force: true });
    setAppView("settings");
    setAppView("learning");
    release(ready);
    await oldRequest;
    assert.equal(state.houseLearningStatus.batchAdviceReady, true);
    assert.equal(state.houseLearningStatus.shadow, null);
    assert.equal(state.houseLearningLastFetchAt, 0);
    await refreshHouseLearningStatus();
    assert.equal(state.houseLearningStatus.shadow.available, true);
    setAppView("settings");
    assert.equal(state.houseLearningStatus.shadow, null);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("warmtevraag vergelijkt alleen een actuele en goedgekeurde berekening", (testContext) => {
  testContext.mock.timers.enable({ apis: ["Date"], now: 1_793_963_600_000 });
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const payload = statusPayload({
    enabled: true, journal_status: "saved_verified", batch_advice_ready: true, context_revision: 8, shadow_ttl_ms: 10000,
    shadow: {
      schema: 1, semantics: "one_step_from_observed_state", scope: "base_before_start_stop_dispatch",
      source: "actual", state_origin: "live_pre_tick", run_id: null, context_revision: 8, tick_ms: 10000,
      available: true, reason: "ready", manual_w: 3100, candidate_w: 2750, delta_w: -350, auto_apply_allowed: false,
    },
  });
  const render = (changes = {}) => renderHouseLearningShadow(normalizeHouseLearningStatus({ ...payload, ...changes }));
  const html = render();
  assert.match(html, /Ingestelde woninglijn/);
  assert.match(html, /Geleerde woninglijn/);
  assert.match(html, /3[.]100 W/);
  assert.match(html, /2[.]750 W/);
  assert.match(html, /-350 W/);
  assert.doesNotMatch(html, /<button[^>]+(?:apply|commit)/);

  for (const override of [
    { auto_apply_allowed: true }, { source: "simulation" }, { context_revision: 7 },
    { manual_w: "3100" }, { candidate_w: -1 }, { delta_w: 350 }, { tick_ms: 0 },
    { available: false, reason: "external_override" },
  ]) {
    const invalid = { ...payload.shadow, ...override };
    assert.doesNotMatch(render({ shadow: invalid }), /3[.]100 W/);
    assert.equal(normalizeHouseLearningStatus({ ...payload, shadow: invalid }).shadow.reason, "invalid_inputs");
  }
  const waiting = { ...payload.shadow, available: false, reason: "batch_not_ready", manual_w: null, candidate_w: null, delta_w: null };
  assert.match(render({ batch_advice_ready: false, shadow: waiting }), /zodra de geleerde woninglijn is goedgekeurd/);
  assert.doesNotMatch(render({ batch_advice_ready: false, shadow: waiting }), /\d W<\/strong>/);
  assert.doesNotMatch(render({ enabled: false }), /\d W<\/strong>/);
  assert.doesNotMatch(render({ tick_epoch: payload.tick_epoch - 31 }), /\d W<\/strong>/);
  assert.match(render({ tick_epoch: payload.tick_epoch + 30 }), /\d W<\/strong>/);
  assert.doesNotMatch(render({ tick_epoch: payload.tick_epoch + 31 }), /\d W<\/strong>/);
  assert.doesNotMatch(render({ shadow_ttl_ms: undefined }), /\d W<\/strong>/);
  assert.doesNotMatch(render({ shadow_ttl_ms: 30001 }), /\d W<\/strong>/);
  assert.match(render({ shadow: undefined, shadow_expired: true }), /actuele vergelijking/);
  const expired = normalizeHouseLearningStatus(payload, performance.now() - 10001);
  assert.match(renderHouseLearningShadow(expired), /actuele vergelijking/);
  assert.doesNotMatch(renderHouseLearningShadow(expired), /\d W<\/strong>/);
  state.houseLearningReset = "pending";
  assert.match(render(), /bevestiging van het wissen/);
  assert.doesNotMatch(render(), /\d W<\/strong>/);
  assert.equal(renderHouseLearningShadow(normalizeHouseLearningStatus(statusPayload())), "");
});

test("buiten het getoetste bereik toont de vergelijking twee lijnschattingen", (testContext) => {
  state.entities = {
    houseLearningEnabled: switchEntity(true), outsideTempSelected: { value: 4.3 },
    houseColdTemp: { value: -10 }, houseOutdoorMax: { value: 16 }, housePower: { value: 7100 },
  };
  const drafts = state.drafts;
  testContext.after(() => { state.drafts = drafts; });
  state.drafts = { housePower: 10000 };
  const shadow = {
    schema: 1, semantics: "one_step_from_observed_state", scope: "base_before_start_stop_dispatch",
    source: "actual", state_origin: "live_pre_tick", run_id: null, context_revision: 8, tick_ms: 10000,
    available: false, reason: "outside_range", manual_w: null, candidate_w: null, delta_w: null, auto_apply_allowed: false,
  };
  const payload = statusPayload({ enabled: true, journal_status: "saved_verified", batch_advice_ready: true,
    h_batch: 205, t0_batch: 17.7, context_revision: 8, shadow });
  const render = (overrides = {}) => renderHouseLearningShadow(normalizeHouseLearningStatus({ ...payload, ...overrides }));
  const html = render();
  assert.match(html, /Schatting uit de woninglijnen bij 4,3 °C buiten/);
  assert.match(html, /≈ 3,2 kW/);
  assert.match(html, /≈ 2,7 kW/);
  assert.doesNotMatch(html, /Verschil|Laatst berekende basiswarmtevraag/);

  for (const overrides of [
    { h_batch: null }, { batch_advice_ready: false }, { tick_epoch: payload.tick_epoch - 31 },
    { sources: { outside: { valid: false } } }, { shadow_expired: true },
    { shadow: { ...shadow, reason: "external_override" } }, { shadow: { ...shadow, context_revision: 7 } },
  ]) assert.doesNotMatch(render(overrides), /≈/);
  state.entities.outsideTempSelected.value = " ";
  assert.match(render(), /buiten het getoetste bereik/);
  assert.doesNotMatch(render(), /≈/);
  state.entities.outsideTempSelected.value = 4.3;
  state.entities.houseOutdoorMax.value = -10;
  assert.doesNotMatch(render(), /≈/);
});

test("warmtevraag vergelijkt de voorlopige grafieklijn met de ingestelde lijn", (testContext) => {
  testContext.mock.timers.enable({ apis: ["Date"], now: 1_793_963_600_000 });
  state.entities = {
    houseLearningEnabled: switchEntity(true), outsideTempSelected: { value: 4.3 },
    houseColdTemp: { value: -10 }, houseOutdoorMax: { value: 16 }, housePower: { value: 7100 },
  };
  const shadow = {
    schema: 1, semantics: "one_step_from_observed_state", scope: "base_before_start_stop_dispatch",
    source: "actual", state_origin: "live_pre_tick", run_id: null, context_revision: 8, tick_ms: 10000,
    available: false, reason: "batch_not_ready", manual_w: null, candidate_w: null, delta_w: null, auto_apply_allowed: false,
  };
  const payload = statusPayload({ enabled: true, journal_status: "saved_verified", context_revision: 8, shadow,
    records: 29, batch_status: "no_holdout_improvement", h_batch: 228.101, t0_batch: 16.9219,
    batch_preview: { h: 245.262, t0: 16.4044, segments: 28, days: 28, min_c: 0.818111, max_c: 12.3412 } });
  const render = (changes = {}) => renderHouseLearningShadow(normalizeHouseLearningStatus({ ...payload, ...changes }));
  assert.match(render(), /Schatting bij 4,3 °C buiten en 20 °C binnen[\s\S]*Ingestelde woninglijn[\s\S]*≈ 3,2 kW[\s\S]*Voorlopige woninglijn[\s\S]*≈ 3 kW[\s\S]*op de controledagen nog niet voldoende beter/);
  for (const outsideC of [0.818111, 4.3, 12.3412]) {
    state.entities.outsideTempSelected.value = outsideC;
    assert.doesNotMatch(render(), /Buiten het meetbereik/);
  }
  for (const outsideC of [0.8, 12.4]) {
    state.entities.outsideTempSelected.value = outsideC;
    assert.match(render(), /Buiten het meetbereik van de voorlopige lijn \(0,82 tot 12,34 °C\)/);
  }
  state.entities.outsideTempSelected.value = 4.3;
  assert.match(render({ batch_status: "fit_in_progress" }), /De controller toetst de woninglijn/);
  assert.match(render({ batch_status: "insufficient_data" }), /meer bruikbare leer- of controledagen nodig/);
  for (const batchStatus of ["segment_ready", "dataset_full", "room_unstable", "constructor"]) {
    const preview = render({ batch_status: batchStatus });
    assert.match(preview, /≈ 3 kW[\s\S]*De voorlopige lijn is nog niet goedgekeurd voor modeladvies/);
    assert.doesNotMatch(preview, /De vergelijking verschijnt zodra/);
  }
  for (const [batchStatus, message] of [
    ["invalid_active_model", /De ingestelde woninglijn is ongeldig/],
    ["invalid_configuration", /[Ii]nstellingen/],
  ]) {
    const preview = render({ batch_status: batchStatus });
    assert.match(preview, message);
    assert.doesNotMatch(preview, /≈|De vergelijking verschijnt zodra/);
  }
  for (const reason of ["warmup_active", "external_override", "inactive", "startup"]) {
    assert.match(render({ shadow: { ...shadow, reason } }),
      /Schatting bij 4,3 °C buiten[\s\S]*De lijn voor modeladvies presteert op de controledagen/);
  }
  for (const changes of [
    { batch_preview: undefined }, { tick_epoch: payload.tick_epoch - 31 }, { enabled: false },
    { batch_advice_ready: true }, { sources: { outside: { valid: false } } },
    { shadow: { ...shadow, reason: "context_mismatch" } }, { shadow_expired: true },
  ]) assert.doesNotMatch(render(changes), /≈/);
  state.houseLearningReset = "pending";
  assert.doesNotMatch(render(), /≈/);
});

test("display preview is optional and cannot replace the independent advice candidate", () => {
  const preview = {h:190,t0:18,segments:21,days:21,min_c:1.97,max_c:12.34};
  const raw = statusPayload({records:21,h_batch:213,t0_batch:17.4,batch_preview:preview});
  const normalized = normalizeHouseLearningStatus(raw);
  assert.deepEqual(normalized.batchPreview,{h:190,t0:18,count:21,days:21,minC:1.97,maxC:12.34});
  assert.equal(normalized.hBatch,213); assert.equal(normalized.t0Batch,17.4);
  assert.equal(normalized.batchAdviceReady,false); assert.equal(normalized.adviceReady,false);
  assert.equal(normalizeHouseLearningStatus(statusPayload()).batchPreview,undefined);
  for (const change of [{segments:22},{days:-1},{h:"190"},{h:null},{t0:NaN},{min_c:13},{days:5},{segments:129}]) {
    assert.equal(normalizeHouseLearningStatus({...raw,batch_preview:{...preview,...change}}).batchPreview,null);
  }
  const unavailable = normalizeHouseLearningStatus({...raw,batch_preview:{...preview,h:null,t0:null}});
  assert.equal(unavailable.batchPreview.h,null);
  assert.equal(unavailable.hBatch,213);
});

test("onvoorbereide fitmetadata wist de geladen dagmetingen niet", async () => {
  const { renderHouseLearningReadiness } = await import("../js/src/settings/house-learning-readiness.js");
  const records = Array.from({ length: 12 }, (_, index) => ({
    recordKind: 1, outsideC: 4 + index, startEpoch: 1700000000 + index * 86400,
  }));
  for (const metadata_prepared of [false, undefined]) {
    const status = normalizeHouseLearningStatus(statusPayload({ records: 12, batch_fit: {
      metadata_prepared, train_segments: 0, holdout_segments: 0, train_days: 0, holdout_days: 0,
      train_p10_c: null, train_p90_c: null, train_min_c: null, train_max_c: null,
    } }));
    assert.equal(status.batchFit, null);
    const html = renderHouseLearningReadiness(records, { fit: status.batchFit });
    assert.match(html, /Leerdagen<\/dt><dd>9 <span>\/ 6 nodig/);
    assert.match(html, /Controledagen<\/dt><dd>3 <span>\/ 3 nodig/);
    assert.doesNotMatch(html, /Leren: 0|0 <span>\/ 9 nodig/);
  }
});

test("statuskaart en grafiek kiezen dezelfde voorlopige lijn", async () => {
  const { getHouseLearningChartModel } = await import("../js/src/settings/house-learning-chart.js");
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const preview = { h: 190, t0: 18, segments: 8, days: 8, min_c: 4, max_c: 10 };
  for (const overrides of [
    { h_batch: null, t0_batch: null, batch_preview: preview, available: true },
    { h_batch: 213, t0_batch: 17.4, batch_preview: { ...preview, h: null, t0: null }, available: false },
  ]) {
    const status = normalizeHouseLearningStatus(statusPayload({ enabled: true, journal_status: "saved_verified", records: 8, ...overrides }));
    const html = renderHouseLearningStatusMarkup(status, "primary");
    const chart = getHouseLearningChartModel([], {}, { h: status.hBatch, t0: status.t0Batch,
      preview: status.batchPreview, ready: false });
    assert.equal(chart.learnedValid, overrides.available);
    assert.match(html, overrides.available ? /Modelstatus · Voorlopige schatting/ : /Modelstatus · Nog geen schatting/);
  }
});

test("RLS-fitgereedheid vervangt geen onafhankelijke warmteopslagvalidatie", () => {
  state.entities = { houseLearningEnabled: switchEntity(true) };
  const raw = statusPayload({ enabled: true, journal_status: "saved_verified",
    u_rls: 220, c_rls_wh_per_k: 8000, rls_ready: true, rls_readiness_reasons: [] });
  for (const capacity_validated of [false, true]) {
    const html = renderHouseLearningStatusMarkup(normalizeHouseLearningStatus({ ...raw, capacity_validated }), "primary");
    const thermal = html.slice(html.indexOf("Opwarmen en afkoelen"));
    assert.match(thermal, capacity_validated ? /Modelstatus · Beoordeeld/ : /Modelstatus · Voorlopige schatting/);
  }
});


test("onzekere resetmelding staat bij Leerdata wissen", () => {
  state.entities = { houseLearningEnabled: switchEntity(true), houseLearningReset: {} };
  state.houseLearningEndpointAvailable = true;
  state.houseLearningReset = "uncertain";
  state.houseLearningResetError = "Wissen is niet bevestigd.";
  assert.match(renderHouseLearningSettings("export"), /houseLearningReset[\s\S]*role="alert">Wissen is niet bevestigd/);
  for (const section of ["configuration", "diagnostics"]) {
    assert.doesNotMatch(renderHouseLearningSettings(section), /Wissen is niet bevestigd/);
  }
});

test("95% confidence band renders for ready fit, 2-day preview and 1-point fan", async () => {
  const { renderHouseLearningChart } = await import("../js/src/settings/house-learning-chart.js");
  const conf = { coldC: -10, zeroC: 20, ratedW: 6000 };
  const ready = normalizeHouseLearningStatus(statusPayload({ h_batch: 200, t0_batch: 18, batch_advice_ready: true, batch_fit: { metadata_prepared: true, train_segments: 18, holdout_segments: 3, train_days: 18, holdout_days: 3, train_p10_c: 4, train_p90_c: 12, train_min_c: 2, train_max_c: 14, cov_00: 10000, cov_01: -500, cov_11: 30 } }));
  const readyHtml = renderHouseLearningChart([], conf, { h: ready.hBatch, t0: ready.t0Batch, cov00: ready.batchFit.cov00, cov01: ready.batchFit.cov01, cov11: ready.batchFit.cov11, ready: true });
  assert.match(readyHtml, /oq-house-learning-chart-interval/);
  assert.match(readyHtml, /95% Interval/);
  const earlyRecords = [{ outsideC: 4, heatW: 3200, recordKind: 1, startEpoch: 1, endEpoch: 2 }, { outsideC: 10, heatW: 2000, recordKind: 1, startEpoch: 3, endEpoch: 4 }];
  const earlyHtml = renderHouseLearningChart(earlyRecords, conf, { ready: false });
  assert.match(earlyHtml, /oq-house-learning-chart-interval/);
  assert.match(earlyHtml, /Onzekerheidsband|Uncertainty band/);
  const bandTag = (h) => { const i = h.indexOf("oq-house-learning-chart-interval"); return h.slice(h.lastIndexOf("<", i), h.indexOf(">", i) + 1); };
  assert.ok(bandTag(earlyHtml).length > 10);
  const fanFallbackHtml = renderHouseLearningChart([{ outsideC: 4, heatW: 3200, recordKind: 1, startEpoch: 1, endEpoch: 2 }, { outsideC: 5, heatW: 3000, recordKind: 1, startEpoch: 3, endEpoch: 4 }], conf, { ready: false });
  assert.notEqual(bandTag(earlyHtml), bandTag(fanFallbackHtml));
  const threePtHtml = renderHouseLearningChart([...earlyRecords, { outsideC: 7, heatW: 2650, recordKind: 1, startEpoch: 5, endEpoch: 6 }], conf, { ready: false });
  assert.ok(bandTag(threePtHtml).length > 10);
  const onePt = renderHouseLearningChart([{ outsideC: 8, heatW: 2400, recordKind: 1, startEpoch: 1, endEpoch: 2 }], conf, { ready: false });
  assert.match(onePt, /oq-house-learning-chart-interval/);
});
