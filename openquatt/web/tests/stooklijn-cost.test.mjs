import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { location: { pathname: "/" }, localStorage: { getItem: () => null } };
globalThis.document = Object.assign(new EventTarget(), { hidden: false });

const { STRATEGY_OPTION_CURVE, STRATEGY_OPTION_POWER_HOUSE } = await import("../js/src/core/config.js");
const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { readStooklijnCostAdvice, renderStooklijnCostAdvice, patchStooklijnCostAdvice } =
  await import("../js/src/settings/stooklijn-cost.js");
const { renderSettingsTariffSection } = await import("../js/src/settings/tariffs.js");

const epoch = 1_796_270_400;
const fresh = `heat_pump,${epoch + 12},0.067624,0.09,4.732`;

test("the browser rejects incomplete, stale and implausibly future results", () => {
  assert.deepEqual(readStooklijnCostAdvice(fresh, epoch * 1000), {
    status: "heat_pump", expires: (epoch + 12) * 1000, hp: 0.067624, boiler: 0.09, cop: 4.732,
  });
  assert.equal(readStooklijnCostAdvice(fresh, (epoch + 12) * 1000).status, "stale_advice");
  assert.equal(readStooklijnCostAdvice(fresh, (epoch - 10) * 1000).status, "stale_advice");
  for (const payload of ["heat_pump", `boiler,${epoch + 2},,0.09,4`, `equal,${epoch + 2},0.1,0.09,NaN`]) {
    assert.equal(readStooklijnCostAdvice(payload, epoch * 1000).status, "missing_cop");
  }
});

test("the tariff view shows both heat prices on the curve, with no advice control", t => {
  t.mock.method(Date, "now", () => epoch * 1000);
  setLocale("nl");
  state.entities = {
    strategy: { value: STRATEGY_OPTION_CURVE },
    electricityTariffsEnabled: { value: true },
    electricityTariffSource: { value: "Manual" },
    stooklijnCostAdvice: { value: fresh },
  };
  const card = renderStooklijnCostAdvice();
  assert.match(renderSettingsTariffSection(), /aria-labelledby="oq-tariff-advice-title"[\s\S]*Kostenadvies stooklijn/);
  assert.match(card, /Warmtepomp naar verwachting goedkoper/);
  assert.match(card, /Per kWh warmte[^<]*0,068[^<]*0,090[^<]*4,73/);
  assert.doesNotMatch(card, /<input|role="switch"|data-oq-field=|optimalisatie|omschakelen/);

  setLocale("en");
  assert.match(renderStooklijnCostAdvice(), /Per kWh of heat[^<]*0\.068[^<]*0\.090[^<]*4\.73/);
  state.entities.strategy.value = STRATEGY_OPTION_POWER_HOUSE;
  assert.equal(renderStooklijnCostAdvice(), "");
  assert.doesNotMatch(renderSettingsTariffSection(), /data-oq-curve-cost-label/);
  state.entities.strategy.value = STRATEGY_OPTION_CURVE;
  state.entities.stooklijnCostAdvice.value = "unsupported";
  assert.equal(renderStooklijnCostAdvice(), "");
  delete state.entities.stooklijnCostAdvice;
  assert.equal(renderStooklijnCostAdvice(), "");
});

test("displayed prices are cleared on stale or missing firmware inputs and on browser expiry", t => {
  t.mock.timers.enable({ apis: ["Date", "setTimeout"], now: epoch * 1000 });
  setLocale("nl");
  state.entities = {
    strategy: { value: STRATEGY_OPTION_CURVE },
    electricityTariffsEnabled: { value: true },
    stooklijnCostAdvice: { value: fresh },
  };
  const label = { textContent: "" };
  const detail = { textContent: "", hidden: true };
  const card = { querySelector: key => key.includes("label") ? label : detail };
  const root = { querySelector: () => card };
  patchStooklijnCostAdvice(root);
  assert.equal(detail.hidden, false);
  for (const [source, external] of [["gasTariffSource", "Home Assistant"], ["electricityTariffSource", "API input"]]) {
    state.entities[source] = { value: external };
    patchStooklijnCostAdvice(root);
    assert.match(label.textContent, /Stooklijnadvies vereist een vast gastarief/);
    assert.equal(detail.textContent, "");
    assert.equal(detail.hidden, true);
    delete state.entities[source];
  }
  patchStooklijnCostAdvice(root);
  assert.equal(detail.hidden, false);
  t.mock.timers.tick(11999);
  assert.equal(detail.hidden, false);
  t.mock.timers.tick(1);
  assert.equal(label.textContent, "Advies verlopen");
  assert.equal(detail.textContent, "");
  assert.equal(detail.hidden, true);

  for (const [status, message] of [
    ["missing_price", "Stroomprijs ontbreekt"], ["stale_price", "Stroomprijs verlopen"],
    ["missing_cop", "COP-schatting niet beschikbaar"], ["stale_cop", "COP-invoer verouderd"],
    ["missing_gas", "Gasprijs ontbreekt"], ["unbounded_price", "Prijsband ontbreekt"],
  ]) {
    state.entities.stooklijnCostAdvice.value = status;
    patchStooklijnCostAdvice(root);
    assert.equal(label.textContent, message);
    assert.equal(detail.hidden, true);
  }
  state.entities.electricityTariffsEnabled.value = false;
  state.entities.stooklijnCostAdvice.value = fresh;
  patchStooklijnCostAdvice(root);
  assert.equal(label.textContent, "Tarieven staan uit");
  state.entities.strategy.value = STRATEGY_OPTION_POWER_HOUSE;
  patchStooklijnCostAdvice(root);
  assert.equal(card.hidden, true);
});
