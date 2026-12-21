import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { localStorage: { getItem: () => null } };
const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { getEntityNumericValue } = await import("../js/src/core/app-shared.js");
const { getOverviewTempsRenderSignature, renderOverviewTempsPanel, renderOverviewStatCards, getPowerHouseOverviewModel } = await import("../js/src/views/overview.js");
const { replaceOuterHtmlIfSignatureChanged } = await import("../js/src/views/view-utils.js");

test("Temperatuurkaart volgt de webtaal en bewaart de sensorprecisie", () => {
  const entities = {
    roomTemp: { value: 18.691, state: "18.69 °C", uom: "°C" },
    roomSetpoint: { value: 18.5, state: "18.50 °C" },
    supplyTemp: { value: 26.601, state: "26.60 °C" },
    hp1WaterIn: { value: 23.91, state: "23.91 °C" },
    outsideTempSelected: { value: 5.71, state: "5.7 °C" },
  };
  state.entities = structuredClone(entities);
  setLocale("nl", { persist: false });
  const nl = renderOverviewTempsPanel();
  const nlSignature = getOverviewTempsRenderSignature();
  assert.match(nl, /Kamer · setpoint 18,50 °C · 0,2 °C erboven/);
  for (const display of ["18,69", "26,60", "23,91", "5,7"]) assert.ok(nl.includes(`<strong>${display} °C</strong>`));

  setLocale("en", { persist: false });
  const en = renderOverviewTempsPanel();
  assert.notEqual(getOverviewTempsRenderSignature(), nlSignature);
  assert.match(en, /Room · setpoint 18\.50 °C · 0\.2 °C above/);
  for (const display of ["18.69", "26.60", "23.91", "5.7"]) assert.ok(en.includes(`<strong>${display} °C</strong>`));
  assert.equal(getEntityNumericValue("roomTemp"), 18.691);
  assert.deepEqual(state.entities, entities);
});

test("Temperatuurkaart behoudt tekst en ontbrekende waarden", () => {
  setLocale("nl", { persist: false });
  state.entities = {
    roomTemp: { state: "", value: null },
    roomSetpoint: { state: "18.50 °C", value: 18.5 },
    outsideTempSelected: { state: "NA", value: null },
    hp1WaterIn: { state: "Sensor fout 2.5", value: null },
    supplyTemp: { state: "", value: null },
  };
  const html = renderOverviewTempsPanel();
  assert.match(html, /<strong>NA<\/strong>/);
  assert.match(html, /<strong>Sensor fout 2\.5<\/strong>/);
  assert.match(html, /<strong>—<\/strong>/);
  assert.doesNotMatch(html, /°C (?:erboven|eronder)/);
});

test("De meetkaarten gebruiken een duizendtalscheiding zonder sensordata te wijzigen", () => {
  state.entities = {
    totalPower: { state: "1234 W", value: 1234 },
    flowSelected: { state: "1200 L/h", value: 1200 },
  };
  const cards = [{ key: "totalPower", label: "Power" }, { key: "flowSelected", label: "Flow" }];
  setLocale("nl", { persist: false });
  const nl = renderOverviewStatCards(cards);
  assert.match(nl, />1\.234 W</);
  assert.match(nl, />1\.200 L\/h</);
  setLocale("en", { persist: false });
  const en = renderOverviewStatCards(cards);
  assert.match(en, />1,234 W</);
  assert.match(en, />1,200 L\/h</);
  assert.equal(getEntityNumericValue("totalPower"), 1234);
});

test("Live updates bewijzen het verschil tussen nul, negatief en ontbrekend in beide talen", () => {
  for (const [locale, zero, negative] of [["nl", "0,00", "-3,2"], ["en", "0.00", "-3.2"]]) {
    setLocale(locale, { persist: false });
    state.entities = {
      roomSetpoint: { value: 18.5, state: "18.50 °C" },
      outsideTempSelected: { value: 5.7, state: "5.7 °C" },
      supplyTemp: { value: 26.6, state: "26.60 °C" },
      hp1WaterIn: { value: 23.91, state: "23.91 °C" },
    };
    const node = { dataset: { renderSignature: getOverviewTempsRenderSignature() }, outerHTML: renderOverviewTempsPanel() };
    state.entities.outsideTempSelected = { value: -3.2, state: "-3.2 °C" };
    state.entities.supplyTemp = { value: 0, state: "0.00 °C" };
    state.entities.hp1WaterIn = { value: null, state: "NA" };
    const signature = getOverviewTempsRenderSignature();
    assert.equal(replaceOuterHtmlIfSignatureChanged(node, signature, renderOverviewTempsPanel), true);
    for (const display of [negative, zero]) assert.ok(node.outerHTML.includes(`<strong>${display} °C</strong>`));
    assert.match(node.outerHTML, /<strong>NA<\/strong>/);
    assert.match(node.outerHTML, /<strong>—<\/strong>/);
    assert.equal(node.outerHTML.split("<strong>" + zero + " °C</strong>").length, 2);
    assert.doesNotMatch(node.outerHTML, /°C (?:above|below|erboven|eronder)/);
  }
});

test("Vermogensbalans groepeert ook de gevraagde warmte en capaciteit in beide talen", () => {
  const values = {
    phouseReq: { value: 2547 }, phouseHouse: { value: 1297 }, hpCapacity: { value: 3500 },
  };
  state.entities = structuredClone(values);
  for (const [locale, requested, house, capacity, correction] of [
    ["nl", "2.547 W", "1.297 W", "3.500 W", "+1.250 W"],
    ["en", "2,547 W", "1,297 W", "3,500 W", "+1,250 W"],
  ]) {
    setLocale(locale, { persist: false });
    const m = getPowerHouseOverviewModel();
    assert.deepEqual([m.requestedText, m.houseText, m.capacityText, m.correctionText], [requested, house, capacity, correction]);
  }
  assert.deepEqual(state.entities, values);
});
