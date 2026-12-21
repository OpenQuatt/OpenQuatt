import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { requestAnimationFrame: (callback) => callback(), localStorage: { getItem: () => null } };
const { state } = await import("../js/src/core/state.js");
const { getOverviewStrategySectionModel } = await import("../js/src/views/overview.js");
const { renderPowerHouseRequestModal } = await import("../js/src/features/power-house-request.js");
const { setLocale } = await import("../js/src/i18n/index.js");

function setupPowerHouse() {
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
    phouseRoomFeedback: { value: 685, state: "685", uom: "W" },
    phouseAdaptive: { value: 0, state: "0", uom: "W" },
    warmupActive: { value: "ON", state: "ON" },
    warmupBoost: { value: 0.5, state: "0.5", uom: "°C" },
    warmupIntermediateTarget: { value: 19.5, state: "19.5", uom: "°C" },
    warmupEffectiveTarget: { value: 19.5, state: "19.5", uom: "°C" },
    warmupStatus: { value: "active", state: "active" },
  };
}

test("Power House overzicht maakt gevraagd vermogen klikbaar voor detailuitleg", () => {
  setupPowerHouse();
  try {
    setLocale("nl");
    const model = getOverviewStrategySectionModel();
    assert.equal(model.focusLabel, "Gevraagd vermogen");
    assert.equal(model.focusAction, "open-power-house-request-modal");
    assert.equal(model.focusActionLabel, "Toon hoe dit gevraagd vermogen is berekend");
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg toont opbouw inclusief integrerende bijsturing en warmup", () => {
  setupPowerHouse();
  try {
    setLocale("nl");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /Hoe dit gevraagd vermogen is berekend/);
    assert.match(html, /Berekende huisvraag/);
    assert.match(html, /Kamercorrectie/);
    assert.match(html, /Gevraagd vermogen/);
    assert.match(html, /Integrerende bijsturing/);
    assert.match(html, /Opgebouwd integrerend bijregelen/);
    assert.match(html, /Temperatuurreactie/);
    assert.match(html, /Vermogensbijdragen/);
    assert.match(html, /Gemodelleerde huisbasis/);
    assert.match(html, /Gekozen basisvermogen/);
    assert.match(html, /Kamercorrectie \(vermogen\)/);
    assert.match(html, /Adaptieve bijsturing/);
    assert.match(html, /Geleidelijk opwarmen/);
    assert.match(html, /Warmup-extra vermogen/);
    assert.match(html, /2\.500 W/);
    assert.match(html, /3086 W|3\.086 W|3085 W/); // formatted request
    assert.match(html, /375 W/); // integrator power
  } finally {
    setLocale("nl");
  }
});

test("Power House detailuitleg wisselt mee naar Engels", () => {
  setupPowerHouse();
  try {
    setLocale("en");
    const model = getOverviewStrategySectionModel();
    assert.equal(model.focusActionLabel, "Show how this requested power was calculated");
    const html = renderPowerHouseRequestModal();
    assert.match(html, /How this requested power was calculated/);
    assert.match(html, /Integrating adjustment power/);
    assert.match(html, /Accumulated integrating adjustment/);
    assert.match(html, /Power contributions/);
    assert.match(html, /Modelled house base/);
    assert.match(html, /Selected feedforward/);
    assert.match(html, /Room correction \(power\)/);
    assert.match(html, /Adaptive adjustment/);
    assert.match(html, /Gradual warmup/);
  } finally {
    setLocale("nl");
  }
});
