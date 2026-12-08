import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  localStorage: { getItem: () => null },
  location: { pathname: "/" },
  setTimeout: globalThis.setTimeout,
  clearTimeout: globalThis.clearTimeout,
};

const { ENTITY_DEFS } = await import("../js/src/core/config.js");
const { state } = await import("../js/src/core/state.js");
const { handleControlAction } = await import("../js/src/core/control-actions.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");

const NAME_TO_KEY = Object.fromEntries(Object.entries(ENTITY_DEFS).map(([key, entity]) => [entity.name, key]));

function dayMask(value) {
  return { value, state: String(value), min_value: 0, max_value: 127, step: 1, uom: "" };
}

async function runWeekAction(action, dataset, masks, { failWrite = "" } = {}) {
  const originalFetch = globalThis.fetch;
  const writes = [];
  state.entities = {
    silentDaysA: dayMask(127),
    silentDaysB: dayMask(0),
    coolingScheduleDaysA: dayMask(masks.a),
    coolingScheduleDaysB: dayMask(masks.b),
  };
  state.drafts = {};
  state.inputDrafts = {};
  state.weekDaysSaving = false;
  state.loadingEntities = false;
  state.appView = "overview";
  try {
    globalThis.fetch = async (url, options = {}) => {
      const parsed = new URL(url, "http://controller.local");
      if (options.method === "POST" && parsed.pathname.startsWith("/number/")) {
        const name = decodeURIComponent(parsed.pathname.split("/")[2] || "");
        const value = Number(parsed.searchParams.get("value"));
        writes.push(`${name}=${value}`);
        if (`${name}=${value}` === failWrite) return { ok: false, status: 500, json: async () => ({}) };
        state.entities[NAME_TO_KEY[name]] = dayMask(value);
        return { ok: true, status: 200, json: async () => ({}) };
      }
      const entities = Object.fromEntries(Object.entries(state.entities).map(([key, entity]) => [key, { value: entity.value }]));
      return { ok: true, status: 200, json: async () => ({ entities, missing: [] }) };
    };
    // The mask writes finish with a render once weekDaysSaving is released.
    let settled;
    const done = new Promise((resolve) => { settled = resolve; });
    let sawSaving = false;
    setRenderCallback(() => {
      if (state.weekDaysSaving) sawSaving = true;
      else if (sawSaving) settled();
    });
    const handled = handleControlAction(action, { dataset });
    await Promise.race([done, new Promise((resolve) => setTimeout(resolve, 500))]);
    return { handled, writes };
  } finally {
    setRenderCallback(null);
    globalThis.fetch = originalFetch;
  }
}

test("dagknoppen van het koelschema schrijven alleen de koelmaskers", async () => {
  const { handled, writes } = await runWeekAction("toggle-week-day", { oqWeek: "cooling", oqWeekSchedule: "a", oqWeekDay: "5" }, { a: 31, b: 0 });
  assert.equal(handled, true);
  assert.deepEqual(writes, ["Cooling schedule 1 days=63"]);
  assert.equal(state.weekDaysSaving, false);
});

test("een dag die al in schema 1 staat kan ook in schema 2", async () => {
  const { writes } = await runWeekAction("toggle-week-day", { oqWeek: "cooling", oqWeekSchedule: "b", oqWeekDay: "0" }, { a: 127, b: 96 });
  assert.deepEqual(writes, ["Cooling schedule 2 days=97"]);
});

test("tweede koelschema toevoegen en verwijderen houdt elke dag gedekt", async () => {
  let run = await runWeekAction("add-week-schedule", { oqWeek: "cooling" }, { a: 127, b: 0 });
  // The mask that gains days goes first.
  assert.deepEqual(run.writes, ["Cooling schedule 2 days=96", "Cooling schedule 1 days=31"]);
  run = await runWeekAction("remove-week-schedule", { oqWeek: "cooling" }, { a: 31, b: 96 });
  assert.deepEqual(run.writes, ["Cooling schedule 1 days=127", "Cooling schedule 2 days=0"]);
});

test("een onbekend weekschema schrijft niets", async () => {
  const { writes } = await runWeekAction("toggle-week-day", { oqWeek: "other", oqWeekSchedule: "a", oqWeekDay: "1" }, { a: 31, b: 0 });
  assert.deepEqual(writes, []);
  assert.equal(state.entities.coolingScheduleDaysA.value, 31);
});

test("een mislukte tweede maskerwrite draait de eerste terug", async () => {
  const run = await runWeekAction("remove-week-schedule", { oqWeek: "cooling" }, { a: 31, b: 96 }, { failWrite: "Cooling schedule 2 days=0" });
  assert.deepEqual(run.writes, ["Cooling schedule 1 days=127", "Cooling schedule 2 days=0", "Cooling schedule 1 days=31"]);
  assert.equal(state.entities.coolingScheduleDaysA.value, 31);
  assert.equal(state.entities.coolingScheduleDaysB.value, 96);
  assert.equal(state.weekDaysSaving, false);
});
