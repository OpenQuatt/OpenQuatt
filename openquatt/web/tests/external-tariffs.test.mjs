import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { location: { pathname: "/" }, localStorage: { getItem: () => null } };
globalThis.document = Object.assign(new EventTarget(), { hidden: false });

const { state } = await import("../js/src/core/state.js");
const { setLocale } = await import("../js/src/i18n/index.js");
const { getExternalTariffQuote, renderTariffPrices } = await import("../js/src/settings/electricity-tariff-chart.js");
const { renderSettingsTariffSection } = await import("../js/src/settings/tariffs.js");

test("external status must be from the selected source and strictly before expiry", () => {
  const until = 1796300000000;
  const status = "HA,-0.035000,1796300000";
  assert.deepEqual(getExternalTariffQuote(status, "Home Assistant", until - 1), { price: -0.035, until });
  assert.equal(getExternalTariffQuote(status, "API input", until - 1), null);
  assert.equal(getExternalTariffQuote(status, "Manual", until - 1), null);
  assert.equal(getExternalTariffQuote(status, "Home Assistant", until), null);
  assert.deepEqual(getExternalTariffQuote("HA,0.000000,1796300000", "Home Assistant", until - 1), { price: 0, until });
  assert.equal(getExternalTariffQuote("HA,,1796300000", "Home Assistant", until - 1), null);
  assert.equal(getExternalTariffQuote("HA, ,1796300000", "Home Assistant", until - 1), null);
});

test("stroom en gas tonen elk hun actuele tarief buiten de kwartiergrafiek", () => {
  setLocale("nl");
  const until = Math.ceil(Date.now() / 1000) + 60;
  state.entities = {
    electricityTariffsEnabled: { value: true },
    electricityFixedTariff: { value: .42 },
    electricityContractExtras: { value: .33 },
    electricityTariffSource: { value: "Home Assistant", options: ["Manual", "Dynamic NL", "Home Assistant", "API input"] },
    gasTariffSource: { value: "API input", options: ["Manual", "Home Assistant", "API input"] },
    gasFixedTariff: { value: 1.12 },
    externalElectricityTariff: { value: `HA,-0.035125,${until}` },
    externalGasTariff: { value: `API,1.235674,${until}` },
  };
  const html = renderSettingsTariffSection();
  assert.match(html, /Stroom nu/);
  assert.match(html, /-0,035125 €\/kWh/);
  assert.match(html, /1,235674 €\/m³/);
  assert.doesNotMatch(html, /data-oq-tariff-chart|data-oq-field="gasFixedTariff"|0,42 €|0,33 €|1,12 €/);
  state.entities.gasTariffSource.value = "Home Assistant";
  const masked = renderTariffPrices();
  assert.match(masked.electricity, /-0,035125 €\/kWh/);
  assert.match(masked.gas, /Geen geldige actuele prijs van deze bron\./);
  assert.doesNotMatch(masked.gas, /1,235674 €\/m³|1,12 €/);
  state.entities.electricityTariffsEnabled.value = false;
  state.entities.gasTariffSource.value = "API input";
  const disabled = renderTariffPrices();
  assert.match(disabled.electricity, /Zet Tarieven gebruiken aan/);
  assert.doesNotMatch(disabled.electricity, /-0,035125 €\/kWh/);
  assert.match(disabled.gas, /1,235674 €\/m³/);

  state.entities.electricityTariffsEnabled.value = true;
  state.entities.gasTariffSource.value = "Home Assistant";
  state.entities.externalGasTariff.value = `HA,0.000000,${until}`;
  state.entities.externalElectricityTariff.value = `HA,0.000000,${until}`;
  const zero = renderTariffPrices();
  assert.match(zero.gas, /<strong>0 €\/m³<\/strong>/);
  assert.match(zero.electricity, /<strong>0 €\/kWh<\/strong>/);

  const expiredUntil = Math.floor(Date.now() / 1000) - 1;
  state.entities.externalElectricityTariff.value = `HA,0.000000,${expiredUntil}`;
  state.entities.externalGasTariff.value = "";
  const unknown = renderTariffPrices();
  for (const card of [unknown.electricity, unknown.gas]) {
    assert.match(card, /Geen geldige actuele prijs van deze bron\./);
    assert.doesNotMatch(card, /<strong>/);
  }
});
