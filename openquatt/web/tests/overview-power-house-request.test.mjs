import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  requestAnimationFrame: (callback) => callback(),
  localStorage: { getItem: () => null },
  location: { pathname: "/" },
  setTimeout,
  clearTimeout,
};
const { state } = await import("../js/src/core/state.js");
const { getOverviewStrategySectionModel, renderOverviewNarrativePanel } = await import("../js/src/views/overview.js");
const { fetchPowerHouseRequestSnapshot, renderPowerHouseRequestModal } = await import("../js/src/features/power-house-request.js");
const { getOverviewLikeHydrationKeys } = await import("../js/src/core/entity-sync.js");
const { setLocale } = await import("../js/src/i18n/index.js");

function setupPowerHouse() {
  state.powerHouseRequestSnapshot = null;
  state.entities = {
    strategy: { value: "Power House", state: "Power House" },
    hpCapacity: { value: 8349.439, state: "8349.439", uom: "W" },
    phouseReq: { value: 3085.5, state: "3085.5", uom: "W" },
    phouseHouse: { value: 2500, state: "2500", uom: "W" },
    roomTemp: { value: 19.4, state: "19.4", uom: "°C" },
    roomSetpoint: { value: 20.0, state: "20.0", uom: "°C" },
    outsideTempSelected: { value: 5.2, state: "5.2", uom: "°C" },
    phComfortMemory: { value: 0.125, state: "0.125", uom: "°C" },
    phKp: { value: 3000, state: "3000", uom: "W/K" },
    phMemoryMaxC: { value: 0.2, state: "0.2", uom: "°C" },
    phComfortBelow: { value: 0.2, state: "0.2", uom: "°C" },
    phComfortAbove: { value: 0.1, state: "0.1", uom: "°C" },
    phIntegratorPower: { value: 375, state: "375", uom: "W" },
    phouseModelledBase: { value: 2400, state: "2400", uom: "W" },
    phouseSelectedFeedforward: { value: 2400, state: "2400", uom: "W" },
    phouseRoomFeedback: { value: 550, state: "550", uom: "W" },
    phouseRoomProportional: { value: 310, state: "310", uom: "W" },
    phouseRoomIntegrating: { value: 240, state: "240", uom: "W" },
    phouseAdaptive: { value: 0, state: "0", uom: "W" },
    warmupActive: { value: "ON", state: "ON" },
    warmupBoost: { value: 0.5, state: "0.5", uom: "°C" },
    warmupIntermediateTarget: { value: 19.5, state: "19.5", uom: "°C" },
    warmupEffectiveTarget: { value: 19.5, state: "19.5", uom: "°C" },
    warmupStatus: { value: "active", state: "active" },
  };
}

function setPowerHouseRequestSnapshot(overrides = {}) {
  state.powerHouseRequestSnapshot = {
    status: "ready",
    receivedAt: Date.now(),
    snapshot: {
      sample_id: 7,
      age_ms: 500,
      demand_source: "model",
      warmup_active: false,
      outside_c: 9.46,
      room_c: 19.29,
      setpoint_c: 19.5,
      effective_target_c: 19.5,
      comfort_memory_c: 0.251,
      kp_w_per_k: 2000,
      memory_max_c: 0.6,
      comfort_below_c: 0,
      comfort_above_c: 0.3,
      modelled_base_w: 2467,
      selected_feedforward_w: 2467,
      room_feedback_w: 946,
      room_proportional_w: 422,
      room_integrating_w: 524,
      adaptive_w: 0,
      composed_w: 3413,
      requested_w: 3022,
      warmup_intermediate_c: Number.NaN,
      warmup_extra_w: 0,
      ...overrides,
    },
  };
}

test("Power House overzicht toont een berekeningslink na de uitleg in beide talen", () => {
  setupPowerHouse();
  try {
    setLocale("nl");
    const model = getOverviewStrategySectionModel();
    assert.equal(model.focusLabel, "Gevraagd vermogen");
    assert.equal(model.focusAction, "open-power-house-request-modal");
    assert.equal(model.focusActionLabel, "Toon berekening.");
    const markup = renderOverviewNarrativePanel(model);
    assert.match(markup, /<p>De warmtevraag waar Power House nu naartoe stuurt\. <button type="button" class="oq-overview-focus-action" data-oq-action="open-power-house-request-modal">Toon berekening.<\/button><\/p>/);

    setLocale("en");
    const englishModel = getOverviewStrategySectionModel();
    assert.equal(englishModel.focusActionLabel, "Show calculation.");
    assert.match(renderOverviewNarrativePanel(englishModel), /The heat demand Power House is currently steering towards\. <button[^>]*>Show calculation.<\/button>/);
  } finally {
    setLocale("nl");
  }
});

test("Power House overview hydrateert geen modal-diagnostiek, maar Diagnose wel", () => {
  const overviewKeys = getOverviewLikeHydrationKeys("overview", { forceFast: true });
  assert.ok(overviewKeys.includes("phouseReq"));
  assert.ok(overviewKeys.includes("strategyRequestedPower"));
  for (const key of ["phouseModelledBase", "phouseSelectedFeedforward", "phouseRoomFeedback", "phouseRoomProportional", "phouseRoomIntegrating", "phouseAdaptive"]) {
    assert.ok(!overviewKeys.includes(key), key);
  }

  const diagnosisKeys = getOverviewLikeHydrationKeys("diagnosis");
  for (const key of ["phouseModelledBase", "phouseSelectedFeedforward", "phouseRoomFeedback", "phouseRoomProportional", "phouseRoomIntegrating", "phouseAdaptive"]) {
    assert.ok(diagnosisKeys.includes(key), key);
  }
});

test("Power House detailuitleg toont een coherente snapshot en de netto aanpassing", () => {
  setupPowerHouse();
  setPowerHouseRequestSnapshot();
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /Hoe dit gevraagd vermogen is berekend/);
    assert.match(html, /Berekende huisvraag/);
    assert.match(html, /Kamercorrectie/);
    assert.match(html, /Gevraagd vermogen/);
    assert.match(html, /Kp × comfort memory/);
    assert.match(html, /Opgebouwd integrerend bijregelen/);
    assert.match(html, /Temperatuurreactie/);
    assert.doesNotMatch(html, /Vermogensbijdragen/);
    assert.match(html, /Berekende huisvraag/);
    assert.match(html, /Gekozen basisvermogen/);
    assert.match(html, /Kamercorrectie \(vermogen, proportioneel\)/);
    assert.match(html, /Kamercorrectie \(vermogen, integrerend\)/);
    assert.match(html, /Adaptieve bijsturing/);
    assert.match(html, /Geleidelijk opwarmen/);
    assert.match(html, /Netto aanpassing na samenstelling/);
    assert.match(html, /Ruwe samenstelling/);
    assert.match(html, /Control-steekproef/);
    assert.match(html, /#7/);
    assert.match(html, /2\.467 W/);
    assert.match(html, /3\.413 W/);
    assert.match(html, /−391 W/);
    assert.match(html, /3\.022 W/);
    assert.match(html, /\+946 W/);
    assert.match(html, /\+422 W/);
    assert.match(html, /\+524 W/); // integrating feedback reconciles with total room feedback
    assert.doesNotMatch(html, /2\.500 W|3\.086 W|\+310 W|\+240 W/); // stale entity values are ignored
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg houdt de warme comfortgrens op het control-target bij positieve memory", () => {
  setupPowerHouse();
  setPowerHouseRequestSnapshot({ room_c: 19.9, comfort_memory_c: 0.25, comfort_below_c: 0, comfort_above_c: 0.3 });
  try {
    setLocale("nl");
    assert.match(renderPowerHouseRequestModal(), /De kamer zit boven de comfortband/);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg toont oorzaken per vermogensbijdrage en actieve dispatch-holds", () => {
  setupPowerHouse();
  state.entities.installationTopology = { value: "duo", state: "duo" };
  setPowerHouseRequestSnapshot({
    room_c: 19.6,
    setpoint_c: 19.5,
    adjustments: {
      warmup_w: 0,
      envelope_w: 0,
      slew_w: 0,
      water_limit_w: 90,
      recovery_floor_w: 0,
      run_extension_w: 150,
      supervisory_limit_w: -631,
    },
    dispatch_reason_code: 15,
    hp1_level: 1,
    hp2_level: 0,
  });
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /oq-working-pill--info/);
    assert.match(html, /vermogenslimiet/i);
    assert.doesNotMatch(html, /90 W/);
    assert.match(html, /doorverwarmen actief \(HP1 level 1; HP2 uit\): \+150 W/i);
    assert.match(html, /Compressorhold olieretourhold; HP1 level 1; HP2 uit/i);
    assert.match(html, /olieretourhold/i);
    assert.match(html, /level 1/i);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg toont alleen het compressorniveau bij een enkele installatie", () => {
  setupPowerHouse();
  state.entities.installationTopology = { value: "single", state: "single" };
  setPowerHouseRequestSnapshot({
    adjustments: { run_extension_w: 150 },
    dispatch_reason_code: 15,
    hp1_level: 1,
    hp2_level: 0,
  });
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /doorverwarmen actief \(level 1\): \+150 W/i);
    assert.match(html, /Compressorhold olieretourhold; level 1/i);
    assert.doesNotMatch(html, /doorverwarmen actief \(HP[12]/i);
    assert.doesNotMatch(html, /Compressorhold olieretourhold; HP[12]/i);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg meldt onbekende oorzaken bij elke niet-nul afwijking", () => {
  setupPowerHouse();
  setPowerHouseRequestSnapshot();
  try {
    setLocale("nl");
    assert.match(renderPowerHouseRequestModal(), /oorzaak onbekend/i);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg toont een actieve olieretour-dispatch-hold ook bij nulafwijking", () => {
  setupPowerHouse();
  setPowerHouseRequestSnapshot({
    composed_w: 3000,
    requested_w: 3000,
    dispatch_reason_code: 15,
    hp1_level: 4,
    hp2_level: 0,
  });
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /olieretourhold/i);
    assert.match(html, /oq-working-pill--info/);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg toont ontbrekende snapshots expliciet in plaats van actuele losse entiteiten", () => {
  setupPowerHouse();
  try {
    setLocale("nl");
    state.powerHouseRequestSnapshot = { status: "unavailable", snapshot: null };
    const html = renderPowerHouseRequestModal();
    assert.match(html, /Geen complete control-snapshot beschikbaar/);
    assert.doesNotMatch(html, /2\.500 W|3\.086 W|\+550 W/);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg markeert een oude control-snapshot als verouderd", () => {
  setupPowerHouse();
  setPowerHouseRequestSnapshot();
  state.powerHouseRequestSnapshot.receivedAt -= 40000;
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /ouder dan 30 seconden/);
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg haalt één niet-cachebare firmware-snapshot op", async () => {
  const originalFetch = globalThis.fetch;
  let requestUrl = "";
  let requestOptions = null;
  globalThis.fetch = async (url, options) => {
    requestUrl = String(url);
    requestOptions = options;
    return {
      ok: true,
      json: async () => ({ ok: true, available: true, snapshot: { sample_id: 12, age_ms: 0 } }),
    };
  };
  try {
    const result = await fetchPowerHouseRequestSnapshot();
    assert.equal(requestUrl, "/openquatt/power-house/snapshot");
    assert.equal(requestOptions.cache, "no-store");
    assert.equal(requestOptions.credentials, "same-origin");
    assert.equal(result.status, "ready");
    assert.equal(result.snapshot.sample_id, 12);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("Power House detailuitleg wisselt mee naar Engels", () => {
  setupPowerHouse();
  state.entities.installationTopology = { value: "duo", state: "duo" };
  setPowerHouseRequestSnapshot({
    adjustments: {
      warmup_w: 0,
      envelope_w: 0,
      slew_w: 0,
      water_limit_w: 0,
      recovery_floor_w: 0,
      run_extension_w: 0,
      supervisory_limit_w: -391,
    },
    dispatch_reason_code: 15,
    hp1_level: 4,
    hp2_level: 0,
  });
  try {
    setLocale("en");
    const model = getOverviewStrategySectionModel();
    assert.equal(model.focusActionLabel, "Show calculation.");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /How this requested power was calculated/);
    assert.match(html, /Kp × comfort memory/);
    assert.match(html, /Accumulated integrating adjustment/);
    assert.doesNotMatch(html, /Power contributions/);
    assert.match(html, /Calculated house demand/);
    assert.match(html, /Selected feedforward/);
    assert.match(html, /Room correction \(power, proportional\)/);
    assert.match(html, /Room correction \(power, integrating\)/);
    assert.match(html, /Adaptive adjustment/);
    assert.match(html, /Gradual warmup/);
    assert.match(html, /Power limit: −391 W/);
    assert.match(html, /oil-return hold/i);
    assert.match(html, /HP1 level 4/);
  } finally {
    setLocale("nl");
  }
});
