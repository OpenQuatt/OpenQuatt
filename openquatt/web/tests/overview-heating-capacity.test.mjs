import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { requestAnimationFrame: (callback) => callback(), localStorage: { getItem: () => null } };
const { state } = await import("../js/src/core/state.js");
const { getOverviewStatusModel, getOverviewStrategySectionModel, renderOverviewStatusPanel } = await import("../js/src/views/overview.js");
const { getOverviewLikeHydrationKeys } = await import("../js/src/core/entity-sync.js");
const { setLocale } = await import("../js/src/i18n/index.js");

function setup(strategy, capacity) {
  state.entities = { strategy: { value: strategy, state: strategy } };
  if (capacity !== undefined) state.entities.hpCapacity = { value: capacity, state: String(capacity), uom: "W" };
}

test("Power House vergelijkt de warmtevraag met het geschatte maximum of de actuele levering", () => {
  setup("Power House", 8349.439);
  const controlMode = "CM2 - Heating - Heat Pump Only";
  Object.assign(state.entities, {
    openquattEnabled: { value: true },
    controlModeLabel: { value: controlMode },
    phouseReq: { value: 9085.5 },
    totalHeat: { value: 8233 },
  });

  try {
    setLocale("nl");
    const capacity = getOverviewStatusModel("Power House", controlMode);
    assert.equal(capacity.title, "Verwarmen");
    assert.equal(capacity.detail, "Warmtevraag boven geschat maximum");
    assert.equal(capacity.comparison, "9,09\u00a0kW gevraagd · 8,35\u00a0kW geschat maximum");
    assert.ok(renderOverviewStatusPanel("Power House", controlMode).includes(`<small>${capacity.comparison}</small>`));

    state.entities.phouseReq.value = 8000;
    state.entities.totalHeat.value = 7500;
    const output = getOverviewStatusModel("Power House", controlMode);
    assert.equal(output.detail, "Minder warmte geleverd dan gevraagd");
    assert.equal(output.comparison, "8,00\u00a0kW gevraagd · 7,50\u00a0kW geleverd");

    setLocale("en");
    assert.equal(getOverviewStatusModel("Power House", controlMode).comparison, "8.00\u00a0kW requested · 7.50\u00a0kW delivered");

    delete state.entities.hpCapacity;
    assert.equal(getOverviewStatusModel("Power House", controlMode).detail, "Heat output below demand");

    delete state.entities.phouseReq;
    state.entities.strategyRequestedPower = { value: 8000 };
    state.entities.totalHeat.value = 0;
    assert.equal(getOverviewStatusModel("Power House", controlMode).comparison, "8.00\u00a0kW requested · 0.00\u00a0kW delivered");

    delete state.entities.totalHeat;
    assert.equal(getOverviewStatusModel("Power House", controlMode).comparison, "");
  } finally {
    setLocale("nl");
  }
});

test("langer doorverwarmen vervangt onderlevering en balans met het actuele compressorlevel", () => {
  setup("Power House", 8349.439);
  Object.assign(state.entities, {
    installationTopology: { value: "single" },
    openquattEnabled: { value: true },
    controlModeLabel: { value: "CM2 - Heating - Heat Pump Only" },
    phouseReq: { value: 8000 },
    totalHeat: { value: 7500 },
    phRunExtensionStatus: { value: "extending" },
    hp1Compressor: { value: 4 },
    hp1Failures: { value: "None" },
  });

  try {
    setLocale("nl");
    const extending = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(extending.detail, "Langer doorverwarmen actief, compressorlevel 4");
    assert.equal(extending.comparison, "");

    state.entities.totalHeat.value = 8000;
    state.entities.hp1Compressor.value = 2;
    const balanced = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(balanced.detail, "Langer doorverwarmen actief, compressorlevel 2");
    assert.equal(balanced.comparison, "");

    state.entities.totalHeat.value = 7500;
    state.entities.phRunExtensionStatus.value = "normal";
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Minder warmte geleverd dan gevraagd",
    );

    state.entities.phRunExtensionStatus.value = "extending";
    state.entities.hp1Failures.value = "Compressor oil return";
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Minder warmte geleverd dan gevraagd",
    );

    state.entities.hp1Failures.value = "None";
    state.entities.installationTopology.value = "duo";
    state.entities.hp2Compressor = { value: 3 };
    state.entities.hp2Failures = { value: "None" };
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Langer doorverwarmen actief, compressorlevel HP1 2, HP2 3",
    );

    setLocale("en");
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Extended heating active, compressor level HP1 2, HP2 3",
    );
  } finally {
    setLocale("nl");
  }
});

test("Power House haalt de run-extensionstatus op in de overzichtspoll", () => {
  assert.ok(getOverviewLikeHydrationKeys("overview", { forceFast: true }).includes("phRunExtensionStatus"));
  assert.ok(getOverviewLikeHydrationKeys("overview", { includeBulk: true }).includes("phRunExtensionStatus"));
  assert.ok(getOverviewLikeHydrationKeys("overview", { forceFast: true }).includes("hp1Compressor"));
  assert.ok(getOverviewLikeHydrationKeys("overview", { forceFast: true }).includes("hp2Compressor"));
});

test("Power House toont de historische hydronic-correctie bij onder-, overlevering en balans", () => {
  setup("Power House", 8349.439);
  Object.assign(state.entities, {
    openquattEnabled: { value: true },
    controlModeLabel: { value: "CM2 - Heating - Heat Pump Only" },
    phouseReq: { value: 8000 },
    totalHeat: { value: 7000 },
    phHydronicCorrectionScaleFactor: { value: 1.2 },
    phHydronicCorrectionMeasured: { value: 4000 },
    phHydronicCorrectionModelBefore: { value: 3200 },
    phHydronicCorrectionModelAfter: { value: 3840 },
    phHydronicCorrectionHp1Level: { value: 3 },
    phHydronicCorrectionHp2Level: { value: 1 },
  });

  try {
    setLocale("nl");
    const overviewKeys = getOverviewLikeHydrationKeys("overview", { forceFast: true });
    assert.ok([
      "phHydronicCorrectionScaleFactor",
      "phHydronicCorrectionMeasured",
      "phHydronicCorrectionModelBefore",
      "phHydronicCorrectionModelAfter",
      "phHydronicCorrectionHp1Level",
      "phHydronicCorrectionHp2Level",
    ].every((key) => overviewKeys.includes(key)));
    const below = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(
      below.correction,
      "Laatste hydronische correctie: gemeten 4,00\u00a0kW; warmtemodel 3,20\u00a0kW → 3,84\u00a0kW; schaalfactor 1,20; compressorlevels HP1 3, HP2 1",
    );

    state.entities.phouseReq.value = 7000;
    state.entities.totalHeat.value = 8000;
    const above = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(above.detail, "Levert meer dan gevraagd");
    assert.equal(above.correction, below.correction);
    assert.ok(renderOverviewStatusPanel("Power House", "CM2 - Heating - Heat Pump Only").includes(above.correction));

    state.entities.phouseReq.value = 8000;
    state.entities.totalHeat.value = 8000;
    const balanced = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(balanced.detail, "In balans");
    assert.equal(balanced.correction, below.correction);
    assert.ok(renderOverviewStatusPanel("Power House", "CM2 - Heating - Heat Pump Only").includes(balanced.correction));

    state.entities.totalHeat.value = 6900;
    assert.equal(getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").correction, below.correction);

    setLocale("en");
    state.entities.totalHeat.value = 8000;
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").correction,
      "Last hydronic correction: measured 4.00\u00a0kW; heat model 3.20\u00a0kW → 3.84\u00a0kW; scale factor 1.20; compressor levels HP1 3, HP2 1",
    );

    delete state.entities.phHydronicCorrectionModelAfter;
    state.entities.totalHeat.value = 6000;
    assert.equal(getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").correction, "");
  } finally {
    setLocale("nl");
  }
});

for (const strategy of ["Power House", "Water Temperature Control (heating curve)"]) {
  test(`${strategy}: geschatte capaciteit en onbekende waarden`, () => {
    setLocale("nl");
    for (const [value, expected] of [[6000, "6.000 W"], [0, "0 W"], [undefined, "—"], [null, "—"], ["", "—"], ["nan", "—"], ["unavailable", "—"], [Infinity, "—"], [-1, "—"]]) {
      setup(strategy, value);
      const metric = getOverviewStrategySectionModel().metrics[2];
      assert.equal(metric.value, expected);
      assert.equal(metric.label, "Geschatte beschikbare warmtecapaciteit");
    }
  });
}

test("Power House labels a confirmed minimum off-time block in the Overview status card", () => {
  assert.ok(getOverviewLikeHydrationKeys("overview", { forceFast: true }).includes("heatingMinimumOffTimeRemaining"));
  setup("Power House", 0);
  Object.assign(state.entities, {
    openquattEnabled: { value: true },
    controlModeLabel: { value: "CM2 - Heating - Heat Pump Only" },
    phouseReq: { value: 3960 },
    totalHeat: { value: 0 },
    heatingMinimumOffTimeRemaining: { value: 240 },
  });

  try {
    setLocale("nl");
    const blocked = getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only");
    assert.equal(blocked.detail, "Start is nog 240 seconden geblokkeerd");
    assert.equal(blocked.comparison, "");
    assert.ok(!renderOverviewStatusPanel("Power House", "CM2 - Heating - Heat Pump Only").includes("3,96\u00a0kW gevraagd"));

    setLocale("en");
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Start is still blocked for 240 seconds",
    );

    setLocale("nl");
    state.entities.heatingMinimumOffTimeRemaining.value = 0;
    assert.equal(
      getOverviewStatusModel("Power House", "CM2 - Heating - Heat Pump Only").detail,
      "Warmtevraag boven geschat maximum",
    );
  } finally {
    setLocale("nl");
  }
});

test("capaciteitsuitleg wisselt mee naar Engels", () => {
  setup("Water Temperature Control (heating curve)", 6000);
  setLocale("en");
  try {
    const metric = getOverviewStrategySectionModel().metrics[2];
    assert.equal(metric.label, "Estimated available heating capacity");
    assert.match(metric.note, /temperatures.*frequency.*current limits/);
  } finally {
    setLocale("nl");
  }
});

test("vermogensbijsturing omvat ook langer doorverwarmen en wisselt mee van taal", () => {
  setup("Power House", 6726);
  state.entities.phouseHouse = { value: 999 };
  state.entities.phouseReq = { value: 4001 };
  try {
    for (const [locale, label, note, value] of [
      ["nl", "Vermogensbijsturing", /langer doorverwarmen/, "+3.002 W"],
      ["en", "Demand adjustment", /extended heating/, "+3,002 W"],
    ]) {
      setLocale(locale);
      const metric = getOverviewStrategySectionModel().metrics[1];
      assert.equal(metric.label, label);
      assert.equal(metric.value, value);
      assert.match(metric.note, note);
    }
  } finally {
    setLocale("nl");
  }
});
