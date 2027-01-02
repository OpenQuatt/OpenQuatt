import assert from "node:assert/strict";
import test from "node:test";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = { location: { pathname: "/" }, localStorage: { getItem: () => null }, setTimeout, clearTimeout };
const bundle = await build({
  bundle: true,
  define: { __OQ_PREVIEW__: "false" },
  format: "esm",
  platform: "node",
  stdin: {
    contents: `
      export { state } from "../js/src/core/state.js";
      export { ENTITY_DEFS, SETTINGS_GROUPS } from "../js/src/core/config.js";
      export { getSelectEntityOptions, getSettingsChoiceModel, getSettingsSelectModel, getSettingsSwitchModel } from "../js/src/settings/field-models.js";
      export { renderSettingsChoiceOption, renderSettingsCompactSwitchControl, renderSettingsSelectField, renderSettingsSwitchField, renderSettingsOptionCardsField, patchSettingsSelectControl } from "../js/src/settings/controls.js";
      export { renderSettingsStorageSelectRow } from "../js/src/settings/storage.js";
      export { renderControlledWarmupField, renderHeatingStrategyExplainCards } from "../js/src/settings/heating.js";
      export { patchSettingsDom } from "../js/src/settings/core.js";
      export { getSettingsGroupHydrationKeys, syncEntities } from "../js/src/core/entity-sync.js";
      export { getHeaderRenderSignature } from "../js/src/core/header-render-controls.js";
      export { getSettingsRenderSignature } from "../js/src/core/render-signatures.js";
      export { setLocale } from "../js/src/i18n/index.js";
      export { commitSelect } from "../js/src/core/entity-write-actions.js";
      export { handleFocusChange, handlePointerDown, handlePointerUp, handleClick } from "../js/src/core/entity-actions.js";
      export { renderSettingsGroupContent } from "../js/src/settings/core.js";
      export { getOverviewStatusModel } from "../js/src/views/overview.js";
      export { renderControlReplayView } from "../js/src/features/control-replay-view.js";
      export { setRenderCallback } from "../js/src/core/render-scheduler.js";
    `,
    resolveDir: fileURLToPath(new URL(".", import.meta.url)),
  },
  plugins: [{
    name: "field-test-assets",
    setup(pluginBuild) {
      pluginBuild.onResolve({ filter: /^virtual:embedded-assets$/ }, () => ({ path: "assets", namespace: "field-test-assets" }));
      pluginBuild.onLoad({ filter: /.*/, namespace: "field-test-assets" }, () => ({
        contents: 'export const HP_GENERATION_IMAGE_V1 = ""; export const HP_GENERATION_IMAGE_V2 = ""; export const LOGO_MARKUP = "";',
      }));
    },
  }],
  write: false,
});
const { state, ENTITY_DEFS, SETTINGS_GROUPS, getSelectEntityOptions, getSettingsChoiceModel, getSettingsSelectModel, getSettingsSwitchModel, renderSettingsChoiceOption, renderSettingsCompactSwitchControl, renderSettingsSelectField, renderSettingsSwitchField, renderSettingsOptionCardsField, patchSettingsSelectControl, renderSettingsStorageSelectRow, renderControlledWarmupField, renderHeatingStrategyExplainCards, patchSettingsDom, getSettingsGroupHydrationKeys, syncEntities, getHeaderRenderSignature, getSettingsRenderSignature, setLocale, commitSelect, handleFocusChange, handlePointerDown, handlePointerUp, handleClick, renderSettingsGroupContent, setRenderCallback, getOverviewStatusModel, renderControlReplayView } = await import(`data:text/javascript;base64,${Buffer.from(bundle.outputFiles[0].text).toString("base64")}`);
const initial = structuredClone(state);

test.beforeEach(() => {
  setRenderCallback(null);
  globalThis.document = { activeElement: null };
  Object.assign(state, structuredClone(initial));
  state.loadingEntities = false;
  state.appView = "settings";
  state.settingsGroup = "installation";
});

function selectNode(key, values) {
  const select = node({ oqField: key, oqSelectModel: "true" });
  select.options = values.map(value => ({ value, textContent: value }));
  select.optionWrites = 0;
  Object.defineProperty(select, "innerHTML", {
    set(html) {
      select.optionWrites++;
      select.options = [...html.matchAll(/<option value="([^"]*)"[^>]*>([^<]*)<\/option>/g)].map(([, value, textContent]) => ({ value, textContent }));
    },
  });
  return select;
}

function node(dataset = {}) {
  const classes = new Set();
  const attributes = {};
  return {
    dataset, disabled: false, value: "", textContent: "",
    classList: { toggle: (name, active) => active ? classes.add(name) : classes.delete(name), contains: name => classes.has(name) },
    setAttribute: (name, value) => { attributes[name] = value; },
    getAttribute: name => attributes[name],
    closest: () => null,
    querySelector: () => null,
    querySelectorAll: () => [],
  };
}

function mount({ selects = [], choices = [], switches = [], pills = [], inputs = [], additionalCards = [], warmupMarkup = "", sourceChoiceStatus = null } = {}) {
  const card = node({ oqSettingsField: "strategy" });
  card.querySelectorAll = selector => selector === "select[data-oq-field]" ? selects : selector === "input[data-oq-field]" ? inputs : [];
  const groups = SETTINGS_GROUPS.map(({ id }) => node({ groupId: id }));
  const nav = { querySelectorAll: () => groups };
  const stack = node();
  const section = node({ oqWarmupEnabled: warmupMarkup.match(/data-oq-warmup-enabled="([^"]+)"/)?.[1] || "" });
  const status = node();
  status.textContent = warmupMarkup.match(/data-oq-warmup-status>([^<]*)<\/span>/)?.[1] || "";
  const visibility = Object.fromEntries([...warmupMarkup.matchAll(/data-oq-warmup-visible="([^"]+)"([^>]*)>/g)]
    .map(([, key, attributes]) => [key, { ...node(), hidden: /\bhidden\b/.test(attributes) }]));
  const detailsCopy = node();
  const progress = node();
  const readings = Object.fromEntries([...warmupMarkup.matchAll(/data-oq-warmup-reading="([^"]+)">([^<]*)<\/strong>/g)]
    .map(([, key, text]) => [key, { ...node(), textContent: text }]));
  stack.querySelector = selector => selector === "[data-oq-heating-source-status]" ? sourceChoiceStatus
    : selector === "[data-oq-warmup-enabled]" && warmupMarkup ? section
    : selector === "[data-oq-warmup-status]" && warmupMarkup ? status
    : selector === "[data-oq-warmup-details-copy]" ? detailsCopy
    : selector === "[data-oq-warmup-progress]" ? progress
    : visibility[selector.match(/^\[data-oq-warmup-visible="([^"]+)"\]$/)?.[1]]
    || readings[selector.match(/^\[data-oq-warmup-reading="([^"]+)"\]$/)?.[1]] || null;
  const collections = {
    "[data-oq-settings-field]": [card, ...additionalCards],
    "[data-select-key]": choices,
    '[data-oq-action="toggle-overview-control"][data-control-key]': switches,
    "[data-oq-switch-pill]": pills,
  };
  stack.querySelectorAll = selector => collections[selector] || [];
  state.root = { querySelector: selector => selector === ".oq-settings-group-nav" ? nav : selector === ".oq-settings-group-stack" ? stack : null, querySelectorAll: () => [] };
  return { status, readings, visibility, detailsCopy, progress };
}

test("live instellingen verversen het ampèrelabel zonder het numerieke invoerformaat te wijzigen", () => {
  const key = "electricalCurrentLimit";
  const reading = node();
  const field = { ...node({ oqField: key }), type: "range", value: "16.5" };
  const card = node({ oqSettingsField: key });
  card.querySelector = selector => selector === ".oq-helper-slider-meta strong" ? reading
    : selector === 'input[type="range"][data-oq-field]' ? field : null;
  card.querySelectorAll = selector => selector === "input[data-oq-field]" ? [field] : [];
  state.entities[key] = { value: 16.5, state: "16.5 A", min_value: 6, max_value: 20, step: 0.5, uom: "A" };
  mount({ additionalCards: [card] });
  try {
    for (const [locale, label] of [["nl", "16,5 A"], ["en", "16.5 A"]]) {
      setLocale(locale);
      assert.equal(patchSettingsDom(), true);
      assert.equal(reading.textContent, label);
      assert.equal(field.value, "16.5");
    }
    state.entities[key].value = 17;
    assert.equal(patchSettingsDom(), true);
    assert.equal(reading.textContent, "17 A");
    assert.equal(field.value, "17");
  } finally {
    setLocale("nl");
  }
});

test("focused settings polls patch live warmup status and targets while preserving the input draft and cursor", async () => {
  const originalFetch = globalThis.fetch;
  let renders = 0;
  setRenderCallback(() => { renders++; });
  state.settingsGroup = "heating";
  state.entities = {
    strategy: { value: "Power House" }, setupComplete: { value: true },
    warmupEnabled: { value: true }, warmupActive: { value: false },
    roomTemp: { value: 18.06 }, roomSetpoint: { value: 20.5 }, warmupEffectiveTarget: { value: 18.1 },
    warmupTrigger: { value: 1.5 },
  };
  for (const key of getSettingsGroupHydrationKeys()) {
    if (!ENTITY_DEFS[key]?.optional && !state.entities[key]) state.entities[key] = {};
    if (ENTITY_DEFS[key]?.optional && !state.entities[key]) state.optionalMissingEntities[key] = Date.now();
  }
  state.complete = true;
  state.lastEntitySyncAt = Date.now();
  state.lastEntitySyncSuccessAt = Date.now();
  state.lastStaticEntitySyncAt = Date.now();
  state.headerRenderSignature = getHeaderRenderSignature();
  state.focusedField = "warmupTrigger";
  state.inputDrafts.warmupTrigger = "1.8";
  const input = node({ oqField: "warmupTrigger" });
  Object.assign(input, { type: "number", value: "1.8", selectionStart: 1, selectionEnd: 2 });
  document.activeElement = input;
  const { status, readings, visibility } = mount({ inputs: [input], warmupMarkup: renderControlledWarmupField() });
  assert.equal(status.textContent, "Klaar voor een nieuwe thermostaatverhoging");
  assert.equal(visibility.step.hidden, true);
  assert.equal(visibility.details.hidden, true);
  assert.equal(visibility.boost.hidden, true);
  assert.equal(readings.warmupEffectiveTarget.textContent, "18,10 °C");
  state.settingsRenderSignature = getSettingsRenderSignature();
  const previousSignature = state.settingsRenderSignature;
  assert.equal(readings.roomTemp.textContent, "18,06 °C");
  let deviceValues = { roomTemp: { value: 18.07 }, warmupActive: { value: true }, warmupEffectiveTarget: { value: 18.4 }, roomSetpoint: { value: 21 } };
  const requested = new Set();
  globalThis.fetch = async (url, options) => {
    assert.equal(url, "/openquatt/entities");
    assert.equal(options.method, "POST");
    const keys = new URLSearchParams(options.body).get("entities").split("\n").map(line => line.split("\t")[0]);
    keys.forEach(key => requested.add(key));
    return { ok: true, json: async () => ({
      entities: Object.fromEntries(keys.filter(key => deviceValues[key] || state.entities[key] || !ENTITY_DEFS[key]?.optional)
        .map(key => [key, deviceValues[key] || state.entities[key] || {}])),
      missing: keys.filter(key => !deviceValues[key] && !state.entities[key] && ENTITY_DEFS[key]?.optional),
    }) };
  };
  try {
    await syncEntities();
    assert.equal(state.controlError, "");
    assert.equal(state.entities.warmupActive.value, true);
    assert.equal(state.headerRenderSignature, getHeaderRenderSignature());
    assert.equal(renders, 0);
    assert.notEqual(state.settingsRenderSignature, previousSignature);
    assert.equal(state.settingsRenderSignature, getSettingsRenderSignature());
    assert.equal(status.textContent, "Bezig");
    assert.equal(visibility.step.hidden, false);
    assert.equal(visibility.details.hidden, false);
    assert.equal(readings.roomTemp.textContent, "18,07 °C");
    assert.equal(readings.roomSetpoint.textContent, "21,00 °C");
    assert.equal(readings.warmupEffectiveTarget.textContent, "18,40 °C");
    for (const key of ["warmupActive", "warmupEffectiveTarget", "roomSetpoint", "roomTemp"]) assert.ok(requested.has(key));

    deviceValues = { roomTemp: { value: 18.08 } };
    await syncEntities();
    assert.equal(readings.roomTemp.textContent, "18,08 °C");
    assert.equal(readings.warmupEffectiveTarget.textContent, "18,40 °C");
    assert.equal(renders, 0);

    setLocale("en", { persist: false });
    state.headerRenderSignature = getHeaderRenderSignature();
    deviceValues = { roomTemp: { value: null, state: null }, warmupActive: { value: null, state: null }, warmupEffectiveTarget: { value: null, state: null } };
    await syncEntities();
    assert.equal(status.textContent, "Status unknown");
    assert.equal(visibility.step.hidden, true);
    assert.equal(visibility.details.hidden, true);
    assert.equal(readings.warmupEffectiveTarget.textContent, "—");
    assert.equal(readings.roomTemp.textContent, "—");
    assert.equal(readings.roomSetpoint.textContent, "21.00 °C");

    deviceValues = { warmupEnabled: { value: false }, warmupActive: { value: false }, warmupEffectiveTarget: { value: 21 } };
    await syncEntities();
    assert.equal(status.textContent, "Disabled");
    assert.equal(visibility.step.hidden, true);
    assert.equal(visibility.boost.hidden, true);
    assert.equal(visibility.details.hidden, true);
    assert.equal(readings.warmupEffectiveTarget.textContent, "21.00 °C");
    assert.equal(renders, 0);
    assert.equal(document.activeElement, input);
    assert.equal(state.focusedField, "warmupTrigger");
    assert.equal(input.value, "1.8");
    assert.deepEqual([input.selectionStart, input.selectionEnd], [1, 2]);
    assert.equal(state.inputDrafts.warmupTrigger, "1.8");
    assert.equal(state.entities.warmupTrigger.value, 1.5);
  } finally {
    globalThis.fetch = originalFetch;
    setLocale("nl", { persist: false });
  }
});

test("select fields retain firmware options and hide missing entities", () => {
  assert.equal(getSettingsSelectModel("missing").available, false);
  assert.equal(renderSettingsSelectField("missing", "Absent", ""), "");
  assert.equal(renderSettingsSwitchField("missing", "Absent", ""), "");
  state.entities.missing = null;
  assert.equal(renderSettingsSelectField("missing", "Absent", ""), "");
  assert.deepEqual(getSelectEntityOptions(), []);
  assert.deepEqual(getSelectEntityOptions({ option: "invalid", options: ["Fallback"] }), ["Fallback"]);
  state.entities.strategy = { value: "B", option: ["A", "B"], options: ["Ignored"] };
  const model = getSettingsSelectModel("strategy");
  assert.deepEqual(model, { available: true, value: "B", options: ["A", "B"], busy: false });
  assert.match(renderSettingsSelectField("strategy", "Strategy", ""), /<option value="B" selected>/);
  state.entities.strategy = { value: "B" };
  assert.deepEqual(getSettingsSelectModel("strategy").options, []);
  assert.doesNotMatch(renderSettingsSelectField("strategy", "Strategy", ""), /<option /);
});

test("select and choice models share loading and coupled strategy busy rules", () => {
  state.entities.strategy = { value: "A", options: ["A"] };
  for (const busyAction of ["save-strategy", "save-heatingEnableSource", "save-other", ""]) {
    for (const loading of [false, true]) {
      state.busyAction = busyAction;
      state.loadingEntities = loading;
      const expected = loading || ["save-strategy", "save-heatingEnableSource"].includes(busyAction);
      assert.equal(getSettingsSelectModel("strategy").busy, expected);
      assert.equal(getSettingsChoiceModel("strategy", "A").busy, expected);
      assert.equal(/<select[^>]*\bdisabled\b/.test(renderSettingsSelectField("strategy", "Strategy", "")), expected);
      assert.equal(/<button\b[^>]*\bdisabled\b/.test(renderSettingsChoiceOption({ key: "strategy", option: "A" })), expected);
    }
  }
});

test("explicit choice/switch values and stricter disabled gates survive rendering", () => {
  state.entities.strategy = { value: "server" };
  const choice = getSettingsChoiceModel("strategy", "draft", { currentValue: "draft", busy: true });
  assert.equal(choice.active, true);
  assert.equal(choice.busy, true);
  const choiceHtml = renderSettingsChoiceOption({ key: "strategy", option: "draft", currentValue: "draft", busy: true });
  assert.match(choiceHtml, /aria-pressed="true"/);
  assert.match(choiceHtml, /<button\b[^>]*\bdisabled\b/);
  const switchHtml = renderSettingsCompactSwitchControl("enabled", "Warmte & water", true, true, "Actief", "Gestopt");
  assert.match(switchHtml, /aria-checked="true"/);
  assert.match(switchHtml, /aria-label="Warmte &amp; water: Actief"/);
  assert.match(switchHtml, /data-control-state="off"/);
  assert.match(switchHtml, /<button\b[^>]*\bdisabled\b/);
  state.loadingEntities = true;
  assert.equal(getSettingsChoiceModel("strategy", "draft", { busy: false }).busy, false);
  assert.equal(getSettingsSwitchModel("enabled", { busy: false }).busy, false);
});

test("live field patches reuse models without replacing nodes or overwriting select gates/options", () => {
  state.entities.strategy = { value: "server", options: ["server", "draft"] };
  state.drafts.strategy = "draft";
  state.entities.enabled = { value: true };
  state.busyAction = "save-heatingEnableSource";
  const select = node({ oqField: "strategy" });
  select.disabled = true;
  select.options = ["original options"];
  const choice = node({ selectKey: "strategy", selectOption: "draft", oqSelectModel: "true" });
  const customChoice = node({ selectKey: "customSafety", selectOption: "draft" });
  customChoice.disabled = true;
  const control = node({ controlKey: "enabled", switchTitle: "Warmte", onLabel: "Actief", offLabel: "Gestopt" });
  const pill = node({ oqSwitchPill: "enabled", onLabel: "Actief", offLabel: "Gestopt" });
  mount({ selects: [select], choices: [choice, customChoice], switches: [control], pills: [pill] });
  assert.equal(patchSettingsDom(), true);
  assert.equal(select.value, "draft");
  assert.equal(select.disabled, true);
  assert.deepEqual(select.options, ["original options"]);
  assert.equal(choice.getAttribute("aria-pressed"), "true");
  assert.equal(choice.disabled, true);
  assert.equal(customChoice.disabled, true);
  assert.equal(control.getAttribute("aria-label"), "Warmte: Actief");
  assert.equal(control.dataset.controlState, "off");
  assert.equal(pill.textContent, "Actief");
  state.busyAction = "switch-enabled";
  state.entities.enabled.value = false;
  assert.equal(patchSettingsDom(), true);
  assert.equal(choice.disabled, false);
  assert.equal(control.disabled, true);
  assert.equal(control.getAttribute("aria-checked"), "false");
  assert.equal(control.getAttribute("aria-label"), "Warmte: Gestopt");
  assert.equal(pill.textContent, "Gestopt");
});

test("all shared field models retain draft precedence and switch labels", () => {
  state.entities.strategy = { value: "server" };
  state.entities.enabled = { value: true };
  state.drafts.strategy = "draft";
  state.drafts.enabled = false;
  assert.equal(getSettingsSelectModel("strategy").value, "draft");
  assert.equal(getSettingsChoiceModel("strategy", "draft").active, true);
  assert.deepEqual(getSettingsSwitchModel("enabled", { title: "Warmte", onLabel: "Actief", offLabel: "Gestopt" }), {
    enabled: false, busy: false, label: "Gestopt", nextState: "on", ariaLabel: "Warmte: Gestopt",
  });
});

test("focused integrations and service retain their existing full-render fallback", () => {
  const select = node({ oqField: "strategy" });
  select.value = "typing";
  mount({ selects: [select] });
  state.settingsGroup = "integrations";
  state.focusedField = "strategy";
  assert.equal(patchSettingsDom(), false);
  assert.equal(select.value, "typing");
  state.settingsGroup = "service";
  state.focusedField = "";
  assert.equal(patchSettingsDom(), false);
  assert.equal(select.value, "typing");
});

test("dropdowns, option cards and storage rows render one field snapshot", () => {
  state.entities.coolingWithoutDewPointMode = { value: "A", options: ["A", "B"] };
  state.drafts.coolingWithoutDewPointMode = "B";
  state.busyAction = "save-coolingWithoutDewPointMode";
  const model = getSettingsSelectModel("coolingWithoutDewPointMode");
  const cards = renderSettingsOptionCardsField("coolingWithoutDewPointMode", "Beveiliging", "", { A: "Eerste", B: "Tweede" });
  assert.match(cards, /data-select-option="B"[^>]*aria-pressed="true"[^>]*disabled/);
  assert.equal((cards.match(/data-oq-select-model="true"/g) || []).length, 2);
  assert.match(renderSettingsStorageSelectRow("coolingWithoutDewPointMode", "Bewaren", ""), /<select[^>]*disabled[^>]*>.*<option value="B" selected>/s);
  state.entities.coolingWithoutDewPointMode.value = "changed after snapshot";
  state.busyAction = "";
  assert.deepEqual(getSettingsChoiceModel("coolingWithoutDewPointMode", "B", { model }), { active: true, busy: true });
});

test("managed fields follow loading, saving, rollback and missing-entity states", () => {
  const key = "coolingWithoutDewPointMode";
  const select = selectNode(key, ["A", "B"]);
  const choice = node({ selectKey: key, selectOption: "B", oqSelectModel: "true" });
  const shell = node();
  choice.closest = () => shell;
  mount({ selects: [select], choices: [choice] });
  for (const [available, value, busyAction, loading, disabled] of [
    [true, "A", "", true, true],
    [true, "B", `save-${key}`, false, true],
    [true, "A", "", false, false],
    [false, "", "", false, true],
    [true, "B", "save-other", false, false],
  ]) {
    state.entities[key] = available ? { value, options: ["A", "B"] } : null;
    state.busyAction = busyAction;
    state.loadingEntities = loading;
    assert.equal(patchSettingsDom(), true);
    assert.equal(select.value, value);
    assert.equal(select.disabled, disabled);
    assert.equal(choice.disabled, disabled);
    assert.equal(choice.getAttribute("aria-pressed"), value === "B" ? "true" : "false");
    assert.equal(shell.classList.contains("is-active"), value === "B");
  }
});

test("live option changes preserve the select node and only rewrite changed options", () => {
  state.entities.flowControlMode = { value: "A", option: ["A", "B"] };
  const select = selectNode("flowControlMode", ["A", "B"]);
  const originalOption = select.options[0];
  patchSettingsSelectControl(select, getSettingsSelectModel("flowControlMode"));
  assert.equal(select.options[0], originalOption);
  assert.equal(select.optionWrites, 0);
  state.entities.flowControlMode = { value: "C", options: ["B", "C"] };
  patchSettingsSelectControl(select, getSettingsSelectModel("flowControlMode"));
  assert.equal(select.optionWrites, 1);
  assert.deepEqual(select.options.map(option => option.value), ["B", "C"]);
  assert.equal(select.value, "C");
  patchSettingsSelectControl(select, getSettingsSelectModel("flowControlMode"));
  assert.equal(select.optionWrites, 1);
});

test("focused native selects defer option and value updates until focus leaves", () => {
  const select = selectNode("flowControlMode", ["A", "B"]);
  select.value = "A";
  document.activeElement = select;
  state.entities.flowControlMode = { value: "C", options: ["B", "C"] };
  patchSettingsSelectControl(select, getSettingsSelectModel("flowControlMode"));
  assert.equal(select.value, "A");
  assert.equal(select.optionWrites, 0);
  document.activeElement = null;
  patchSettingsSelectControl(select, getSettingsSelectModel("flowControlMode"));
  assert.equal(select.value, "C");
  assert.equal(select.optionWrites, 1);
});

test("custom choice gates are not enrolled in automatic busy updates", () => {
  state.entities.strategy = { value: "A", option: ["A"] };
  const html = renderSettingsChoiceOption({ key: "strategy", option: "A", busy: true });
  assert.doesNotMatch(html, /data-oq-select-model/);
  const custom = node({ selectKey: "strategy", selectOption: "A" });
  custom.disabled = true;
  mount({ choices: [custom] });
  patchSettingsDom();
  assert.equal(custom.disabled, true);
  assert.equal(custom.getAttribute("aria-pressed"), "true");
});

test("unknown strategy is not presented as an active Power House selection", () => {
  state.entities.strategy = { value: "Unknown" };
  const html = renderHeatingStrategyExplainCards();
  assert.doesNotMatch(html, /aria-pressed="true"/);
  assert.equal((html.match(/data-oq-select-model="true"/g) || []).length, 2);
});

test("firmware option text is escaped in both dropdown and choice rendering", () => {
  const option = '\"><img src=x onerror=alert(1)>';
  state.entities.strategy = { value: option, options: [option] };
  for (const html of [renderSettingsSelectField("strategy", "Strategy", ""), renderSettingsOptionCardsField("strategy", "Strategy", "", {})]) {
    assert.doesNotMatch(html, /<img/);
    assert.match(html, /&quot;&gt;&lt;img/);
  }
});

test("a failed select request restores both controls and releases their busy state", async (t) => {
  const key = "flowControlMode";
  state.entities[key] = { value: "Automatic", option: ["Automatic", "Manual"] };
  const select = selectNode(key, ["Automatic", "Manual"]);
  const choice = node({ selectKey: key, selectOption: "Manual", oqSelectModel: "true" });
  mount({ selects: [select], choices: [choice] });
  setRenderCallback(patchSettingsDom);
  let rejectRequest;
  t.mock.method(globalThis, "fetch", () => new Promise((resolve, reject) => { rejectRequest = reject; }));
  const result = commitSelect(key, "Manual");
  assert.equal(select.value, "Manual");
  assert.equal(select.disabled, true);
  assert.equal(choice.getAttribute("aria-pressed"), "true");
  assert.equal(choice.disabled, true);
  rejectRequest(new Error("connection lost"));
  assert.equal(await result, false);
  assert.equal(select.value, "Automatic");
  assert.equal(select.disabled, false);
  assert.equal(choice.getAttribute("aria-pressed"), "false");
  assert.equal(choice.disabled, false);
  assert.match(state.controlError, /connection lost/);
});


test("external warmup toggles defer structural rendering until blur without losing drafts", async () => {
  const originalFetch = globalThis.fetch;
  try {
    for (const enabled of [false, true]) {
      for (const locale of ["nl", "en"]) {
        setLocale(locale, { persist: false });
        state.settingsGroup = "heating";
        state.warmupSettingsRenderPending = false;
        state.entities = {
          strategy: { value: "Power House" }, setupComplete: { value: true },
          warmupEnabled: { value: enabled }, warmupStep: { value: 0.1 },
        };
        state.optionalMissingEntities = {};
        for (const key of getSettingsGroupHydrationKeys()) {
          if (!ENTITY_DEFS[key]?.optional && !state.entities[key]) state.entities[key] = {};
          if (ENTITY_DEFS[key]?.optional && !state.entities[key]) state.optionalMissingEntities[key] = Date.now();
        }
        Object.assign(state, {
          complete: true, lastEntitySyncAt: Date.now(), lastEntitySyncSuccessAt: Date.now(),
          lastStaticEntitySyncAt: Date.now(), focusedField: "phKp", inputDrafts: { phKp: "1234" },
        });
        state.headerRenderSignature = getHeaderRenderSignature();
        state.settingsRenderSignature = getSettingsRenderSignature();
        const originalSignature = state.settingsRenderSignature;
        const input = node({ oqField: "phKp" });
        Object.assign(input, { type: "number", value: "1234", selectionStart: 1, selectionEnd: 3 });
        document.activeElement = input;
        mount({ inputs: [input], warmupMarkup: renderControlledWarmupField() });
        let renders = 0;
        let currentMarkup = "";
        setRenderCallback(() => {
          renders++;
          currentMarkup = renderSettingsGroupContent();
          state.settingsRenderSignature = getSettingsRenderSignature();
          mount({ inputs: [input], warmupMarkup: renderControlledWarmupField() });
        });
        let remoteEnabled = !enabled;
        globalThis.fetch = async (url, options) => {
          assert.equal(url, "/openquatt/entities");
          const keys = new URLSearchParams(options.body).get("entities").split("\n").map(line => line.split("\t")[0]);
          return { ok: true, json: async () => ({
            entities: Object.fromEntries(keys.filter(key => state.entities[key]).map(key =>
              [key, key === "warmupEnabled" ? { value: remoteEnabled } : state.entities[key]])),
            missing: keys.filter(key => !state.entities[key] && ENTITY_DEFS[key]?.optional),
          }) };
        };
        await syncEntities();
        assert.equal(state.entities.warmupEnabled.value, !enabled);
        assert.equal(renders, 0);
        assert.equal(state.warmupSettingsRenderPending, true);
        assert.equal(state.settingsRenderSignature, originalSignature);
        assert.equal(input.value, "1234");
        assert.equal(input.selectionStart, 1);
        assert.equal(input.selectionEnd, 3);
        assert.equal(state.inputDrafts.phKp, "1234");
        // A second poll cannot consume the pending structural change.
        await syncEntities();
        assert.equal(renders, 0);
        assert.equal(state.warmupSettingsRenderPending, true);
        // Moving to another input must keep the render deferred.
        document.activeElement = node({ oqField: "phComfortAbove" });
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 0);
        document.activeElement = null;
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 1);
        assert.equal(state.warmupSettingsRenderPending, false);
        assert.equal(state.inputDrafts.phKp, "1234");
        assert.equal(/data-oq-field="warmupStep"/.test(currentMarkup), !enabled);
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 1);
        // An external toggle back before blur needs no structural render.
        state.focusedField = "phKp";
        document.activeElement = input;
        remoteEnabled = enabled;
        await syncEntities();
        assert.equal(state.warmupSettingsRenderPending, true);
        remoteEnabled = !enabled;
        await syncEntities();
        assert.equal(state.warmupSettingsRenderPending, false);
        document.activeElement = null;
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 1);
      }
    }
  } finally {
    globalThis.fetch = originalFetch;
    setLocale("nl", { persist: false });
    setRenderCallback(null);
  }
});


test("pending warmup rendering waits for pointerup and the following navigation click", async () => {
  state.settingsGroup = "heating";
  state.focusedField = "phKp";
  state.warmupSettingsRenderPending = true;
  let renders = 0;
  let removedButton = false;
  setRenderCallback(() => { renders++; removedButton = true; renderSettingsGroupContent(); });
  const button = node({ oqAction: "select-settings-group", groupId: "cooling" });
  button.closest = selector => selector === '[data-oq-action]' || selector === "button, [data-oq-action]" ? button : null;
  document.activeElement = button;
  handlePointerDown({ target: button });
  handleFocusChange({ type: "focusout", target: node({ oqField: "phKp" }) });
  await new Promise(resolve => setTimeout(resolve, 5));
  assert.equal(renders, 0);
  assert.equal(removedButton, false);
  handlePointerUp();
  // The browser dispatches the click after pointerup, before the queued task.
  assert.equal(removedButton, false);
  state.loadingEntities = true;
  handleClick({ target: button });
  await new Promise(resolve => setTimeout(resolve, 5));
  assert.equal(state.settingsGroup, "cooling");
  assert.equal(renders, 1);
  assert.equal(state.warmupSettingsPointerActive, false);
  assert.equal(state.warmupSettingsRenderPending, false);
  // A pointer action without navigation still flushes the queued change.
  state.settingsGroup = "heating";
  state.warmupSettingsRenderPending = true;
  document.activeElement = null;
  handlePointerDown({ target: node() });
  handlePointerUp();
  assert.equal(renders, 1);
  await new Promise(resolve => setTimeout(resolve, 5));
  assert.equal(renders, 2);
});


test("Tab focus on a settings button is retained while a warmup render is pending", async () => {
  state.settingsGroup = "heating";
  state.warmupSettingsRenderPending = true;
  let renders = 0;
  setRenderCallback(() => { renders++; renderSettingsGroupContent(); });
  const button = node();
  button.closest = selector => selector === "button, [data-oq-action]" ? button : null;
  document.activeElement = button;
  handleFocusChange({ type: "focusout", target: node({ oqField: "phKp" }) });
  await new Promise(resolve => setTimeout(resolve, 5));
  assert.equal(renders, 0);
  assert.equal(state.warmupSettingsRenderPending, true);
  document.activeElement = null;
  handleFocusChange({ type: "focusout", target: button });
  await new Promise(resolve => setTimeout(resolve, 5));
  assert.equal(renders, 1);
});


test("late warmup entity hydration defers structural rendering until blur without losing drafts", async () => {
  const originalFetch = globalThis.fetch;
  try {
    for (const enabled of [false, true]) {
      for (const locale of ["nl", "en"]) {
        setLocale(locale, { persist: false });
        state.settingsGroup = "heating";
        state.warmupSettingsRenderPending = false;
        state.entities = {
          strategy: { value: "Power House" }, setupComplete: { value: true },
          warmupStep: { value: 0.1 },
        };
        state.optionalMissingEntities = {};
        for (const key of getSettingsGroupHydrationKeys()) {
          if (!ENTITY_DEFS[key]?.optional && !state.entities[key]) state.entities[key] = {};
          if (ENTITY_DEFS[key]?.optional && !state.entities[key]) state.optionalMissingEntities[key] = Date.now();
        }
        Object.assign(state, {
          complete: true, lastEntitySyncAt: Date.now(), lastEntitySyncSuccessAt: Date.now(),
          lastStaticEntitySyncAt: Date.now(), focusedField: "phKp", inputDrafts: { phKp: "1234" },
        });
        state.headerRenderSignature = getHeaderRenderSignature();
        state.settingsRenderSignature = getSettingsRenderSignature();
        const originalSignature = state.settingsRenderSignature;
        const input = node({ oqField: "phKp" });
        Object.assign(input, { type: "number", value: "1234", selectionStart: 1, selectionEnd: 3 });
        document.activeElement = input;
        mount({ inputs: [input], warmupMarkup: renderControlledWarmupField() });
        let renders = 0;
        let currentMarkup = "";
        setRenderCallback(() => {
          renders++;
          currentMarkup = renderSettingsGroupContent();
          state.settingsRenderSignature = getSettingsRenderSignature();
          mount({ inputs: [input], warmupMarkup: renderControlledWarmupField() });
        });
        let remoteEnabled = enabled;
        globalThis.fetch = async (url, options) => {
          assert.equal(url, "/openquatt/entities");
          const keys = new URLSearchParams(options.body).get("entities").split("\n").map(line => line.split("\t")[0]);
          return { ok: true, json: async () => ({
            entities: Object.fromEntries(keys.filter(key => key === "warmupEnabled" || state.entities[key]).map(key =>
              [key, key === "warmupEnabled" ? { value: remoteEnabled } : state.entities[key]])),
            missing: keys.filter(key => key !== "warmupEnabled" && !state.entities[key] && ENTITY_DEFS[key]?.optional),
          }) };
        };
        delete state.optionalMissingEntities.warmupEnabled;
        await syncEntities();
        assert.equal(state.entities.warmupEnabled.value, enabled);
        assert.equal(renders, 0);
        assert.equal(state.warmupSettingsRenderPending, true);
        assert.equal(state.settingsRenderSignature, originalSignature);
        assert.equal(input.value, "1234");
        assert.equal(input.selectionStart, 1);
        assert.equal(input.selectionEnd, 3);
        assert.equal(state.inputDrafts.phKp, "1234");
        // A second poll cannot consume the pending structural change.
        await syncEntities();
        assert.equal(renders, 0);
        assert.equal(state.warmupSettingsRenderPending, true);
        // Moving to another input must keep the render deferred.
        document.activeElement = node({ oqField: "phComfortAbove" });
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 0);
        document.activeElement = null;
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 1);
        assert.equal(state.warmupSettingsRenderPending, false);
        assert.equal(state.inputDrafts.phKp, "1234");
        assert.equal(/data-oq-field="warmupStep"/.test(currentMarkup), enabled);
        assert.match(currentMarkup, /data-oq-warmup-status/);
        handleFocusChange({ type: "focusout", target: input });
        await new Promise(resolve => setTimeout(resolve, 5));
        assert.equal(renders, 1);

      }
    }
  } finally {
    globalThis.fetch = originalFetch;
    setLocale("nl", { persist: false });
    setRenderCallback(null);
  }
});

function mockSupplySelection(t, key, previous, read) {
  state.entities[key] = { state: previous, value: previous };
  const requests = [];
  t.mock.method(globalThis, "fetch", async (url, options = {}) => {
    requests.push({ url: String(url), options });
    if (String(url).includes("/set?")) return { ok: true };
    if (String(url).includes("/select/")) return read(options);
    const lines = new URLSearchParams(options.body).get("entities")?.split("\n") || [];
    const entities = Object.fromEntries(lines.map((line) => {
      const field = line.split("\t")[0];
      return [field, { value: "unknown", state: "unknown" }];
    }));
    return { ok: true, json: async () => ({ entities }) };
  });
  return requests;
}

function mockSelectConfirmationClock(t) {
  t.mock.timers.enable({ apis: ["Date", "setTimeout"], now: 0 });
  t.mock.method(performance, "now", Date.now);
  t.mock.method(window, "setTimeout", setTimeout);
  t.mock.method(window, "clearTimeout", clearTimeout);
  return async (...delays) => {
    for (const delay of delays) {
      // Let promise continuations schedule the next retry or request timeout.
      await new Promise(resolve => setImmediate(resolve));
      t.mock.timers.tick(delay);
    }
  };
}

for (const [key, previous, selected] of [
  ["qFlowPath", "Auto", "Emergency pump curve"],
  ["waterSupplySource", "CIC", "Local"],
  ["localWaterSupplyTempSource", "DS18B20", "PT1000"],
  ["hpOperationMode", "HP1 only", "HP2 only"],
  ["heatingSourceChoice", "Automatic", "Auxiliary only"],
  ["electricityTariffSource", "Fixed", "Dynamic"],
  ["gasTariffSource", "Dynamic", "Off"],
  ["electricityFixedPlan", "Single rate", "Dual rate NL"],
]) {
  test(`${key}: HTTP 200 without the requested controller state is not success`, async (t) => {
    const advanceTime = mockSelectConfirmationClock(t);
    const requests = mockSupplySelection(t, key, previous, () => ({
      ok: true, json: async () => ({ value: previous, state: previous }),
    }));
    const result = commitSelect(key, selected);
    assert.equal(state.entities[key].value, previous);
    assert.equal(state.controlNotice, "");
    await advanceTime(250, 500, 1000);
    assert.equal(await result, false);
    assert.equal(state.entities[key].value, previous);
    assert.equal(state.controlNotice, "");
    assert.match(state.controlError, new RegExp(previous));
    assert.equal(state.busyAction, "");
    assert.equal(requests.filter(({ url }) => url.includes("/set?")).length, 1);
    assert.ok(requests.filter(({ options }) => options.cache === "no-store").length > 1);
  });

  test(`${key}: delayed readback confirms the selection before reporting success`, async (t) => {
    const advanceTime = mockSelectConfirmationClock(t);
    let reads = 0;
    const requests = mockSupplySelection(t, key, previous, () => ({
      ok: true, json: async () => ({ state: ++reads === 1 ? previous : selected }),
    }));
    const result = commitSelect(key, selected);
    await advanceTime(250);
    assert.equal(await result, true);
    assert.equal(reads, 2);
    assert.equal(state.entities[key].value, selected);
    assert.equal(state.entities[key].state, selected);
    assert.equal(state.controlError, "");
    assert.match(state.controlNotice, /bijgewerkt/);
    assert.equal(requests.filter(({ url }) => url.includes("/set?")).length, 1);
    assert.equal(state.busyAction, "");
  });
}

test("both tariff selects remain busy until the controller confirms the first write", async (t) => {
  let finish;
  const readback = new Promise(resolve => { finish = resolve; });
  const requests = mockSupplySelection(t, "electricityTariffSource", "Fixed", () => readback);
  state.entities.gasTariffSource = { value: "Fixed" };
  const writing = commitSelect("electricityTariffSource", "Dynamic");
  assert.equal(getSettingsSelectModel("electricityTariffSource").busy, true);
  assert.equal(getSettingsSelectModel("gasTariffSource").busy, true);
  assert.equal(await commitSelect("gasTariffSource", "Off"), false);
  assert.equal(state.entities.gasTariffSource.value, "Fixed");
  finish({ ok: true, json: async () => ({ value: "Dynamic" }) });
  assert.equal(await writing, true);
  assert.equal(requests.filter(({ url }) => url.includes("/set?")).length, 1);
  assert.equal(getSettingsSelectModel("gasTariffSource").busy, false);
});

test("an unavailable supply-source readback keeps the previous selection without success", async (t) => {
  const advanceTime = mockSelectConfirmationClock(t);
  mockSupplySelection(t, "waterSupplySource", "CIC", () => ({ ok: false, status: 503 }));
  const result = commitSelect("waterSupplySource", "Local");
  await advanceTime(250, 500, 1000);
  assert.equal(await result, false);
  assert.equal(state.entities.waterSupplySource.value, "CIC");
  assert.equal(state.controlNotice, "");
  assert.match(state.controlError, /HTTP 503/);
  assert.equal(state.busyAction, "");
});

test("a temporary readback error can recover without repeating the source write", async (t) => {
  const advanceTime = mockSelectConfirmationClock(t);
  let reads = 0;
  const requests = mockSupplySelection(t, "waterSupplySource", "CIC", () => {
    if (++reads === 1) throw new Error("connection lost");
    return { ok: true, json: async () => ({ value: "Local" }) };
  });
  const result = commitSelect("waterSupplySource", "Local");
  await advanceTime(250);
  assert.equal(await result, true);
  assert.equal(reads, 2);
  assert.equal(state.entities.waterSupplySource.value, "Local");
  assert.equal(state.controlError, "");
  assert.equal(requests.filter(({ url }) => url.includes("/set?")).length, 1);
});

test("missing source state cannot confirm an accepted write", async (t) => {
  const advanceTime = mockSelectConfirmationClock(t);
  mockSupplySelection(t, "waterSupplySource", "CIC", () => ({ ok: true, json: async () => ({}) }));
  const result = commitSelect("waterSupplySource", "Local");
  await advanceTime(250, 500, 1000);
  assert.equal(await result, false);
  assert.equal(state.entities.waterSupplySource.value, "CIC");
  assert.equal(state.controlNotice, "");
  assert.match(state.controlError, /controllerstatus kon niet worden bevestigd/);
});

// The timeout turns a confirmation that outlives the mocked clock into a failure instead of a stalled run.
test("a hanging readback response body times out and releases the source control", { timeout: 5000 }, async (t) => {
  const advanceTime = mockSelectConfirmationClock(t);
  mockSupplySelection(t, "waterSupplySource", "CIC", ({ signal }) => ({
    ok: true,
    json: () => new Promise((_resolve, reject) => {
      signal.addEventListener("abort", () => reject(new Error("aborted")), { once: true });
    }),
  }));
  const result = commitSelect("waterSupplySource", "Local");
  // Two request timeouts and retry delays leave 3250 ms of the 20 s deadline.
  await advanceTime(8000, 250, 8000, 500, 3249);
  assert.equal(state.busyAction, "save-waterSupplySource");
  await advanceTime(1);
  assert.equal(await result, false);
  assert.equal(state.entities.waterSupplySource.value, "CIC");
  assert.equal(state.controlNotice, "");
  assert.match(state.controlError, /timed out/);
  assert.equal(state.busyAction, "");
});

test("a supply-source mismatch preserves the actual controller selection", async (t) => {
  const advanceTime = mockSelectConfirmationClock(t);
  mockSupplySelection(t, "waterSupplySource", "CIC", () => ({
    ok: true, json: async () => ({ value: "HA input" }),
  }));
  const result = commitSelect("waterSupplySource", "Local");
  await advanceTime(250, 500, 1000);
  assert.equal(await result, false);
  assert.equal(state.entities.waterSupplySource.value, "HA input");
  assert.equal(state.entities.waterSupplySource.state, "HA input");
  assert.match(state.controlError, /HA input/);
  assert.equal(state.controlNotice, "");
});

test("pending supply-source writes do not submit a second source selection", async (t) => {
  let completeRead;
  const requests = mockSupplySelection(t, "waterSupplySource", "CIC", () => new Promise((resolve) => { completeRead = resolve; }));
  const pending = commitSelect("waterSupplySource", "Local");
  await new Promise((resolve) => setImmediate(resolve));
  assert.equal(await commitSelect("waterSupplySource", "HA input"), false);
  assert.equal(await commitSelect("localWaterSupplyTempSource", "PT1000"), false);
  completeRead({ ok: true, json: async () => ({ value: "Local" }) });
  assert.equal(await pending, true);
  assert.equal(requests.filter(({ url }) => url.includes("/set?")).length, 1);
});

test("auxiliary heat source type belongs inside the installed heat source and localizes display only", () => {
  const carrier = { value: "Electric", option: ["Not set", "Gas", "Electric"] };
  state.entities = { auxHeatSourcePresent: { value: true }, costAuxiliarySource: carrier };
  setLocale("nl");
  const nl = renderSettingsGroupContent();
  assert.equal((nl.match(/data-oq-field="costAuxiliarySource"/g) ?? []).length, 1);
  assert.match(nl, /Aanvullende warmtebron(?:(?!<\/section>)[\s\S])*aria-label="Type warmtebron"/);
  assert.match(nl, /<option value="Electric" selected>Elektrisch \(e-cv\)<\/option>/);
  assert.match(nl, /<option value="Not set"[^>]*>Niet ingesteld<\/option>/);
  setLocale("en");
  assert.match(renderSettingsGroupContent(), /<option value="Electric" selected>Electric \(e-boiler\)<\/option>/);
  state.entities.auxHeatSourcePresent.value = false;
  assert.doesNotMatch(renderSettingsGroupContent(), /data-oq-field="costAuxiliarySource"/);
});

test("auxiliary-only status follows the live mode across Installation, Overview and Decision Log", () => {
  setLocale("nl");
  const waiting = "Wacht op warmtevraag of veilige overdracht";
  const active = "Regelmodus: alleen aanvullend.";
  const selectedMode = "CM4 - Heating - Boiler only";
  const fallbackMode = "CM4 - Heating - Boiler Fallback";
  state.entities.heatingSourceChoice = { state: "Auxiliary only", option: ["Automatic", "Auxiliary only", "Lowest cost"] };
  state.entities.auxHeatSourcePresent = { value: true, state: true };
  state.entities.openquattEnabled = { value: true };
  state.entities.controlModeLabel = { state: "CM1 - Circulation" };

  assert.match(renderSettingsGroupContent(), /data-oq-field="heatingSourceChoice"/);
  assert.match(renderSettingsGroupContent(), /<option value="Auxiliary only" selected>Alleen aanvullend<\/option>/);
  assert.match(renderSettingsGroupContent(), /<option value="Lowest cost"\s*>Laagste kosten<\/option>/);
  assert.ok(renderSettingsGroupContent().includes(waiting));
  const status = node();
  mount({ sourceChoiceStatus: status });
  patchSettingsDom();
  assert.equal(status.textContent, waiting + ".");

  // The installation and control views do not poll incidents. An older fallback
  // snapshot must never hide current deliberate auxiliary-only operation.
  state.incidentMonitoringSnapshot = { valid: true, system: { controlMode: 4, boilerRole: "fallback" }, heatPumps: [] };
  state.entities.controlModeLabel.state = selectedMode;
  assert.equal(getSettingsRenderSignature().split("|").filter((part) => part.startsWith("controlModeLabel:")).length, 1);
  patchSettingsDom();
  assert.equal(status.textContent, active);
  assert.equal(status.hidden, false);
  assert.equal(getOverviewStatusModel("Power House", selectedMode).title, "Alleen aanvullend");
  assert.ok(renderControlReplayView().includes(active));

  // Also reject the converse: a stale selected role must not mask a real fault.
  state.incidentMonitoringSnapshot.system.boilerRole = "boiler_only";
  state.entities.controlModeLabel.state = fallbackMode;
  patchSettingsDom();
  assert.equal(status.textContent, waiting + ".");
  assert.equal(getOverviewStatusModel("Power House", fallbackMode).tone, "orange");
  assert.ok(!renderControlReplayView().includes(active));

  state.entities.heatingSourceChoice.state = "Automatic";
  patchSettingsDom();
  assert.equal(status.hidden, true);
  state.entities.auxHeatSourcePresent = { value: false, state: false };
  assert.doesNotMatch(renderSettingsGroupContent(), /data-oq-field="heatingSourceChoice"/);

  state.entities.auxHeatSourcePresent = { value: true, state: true };
  delete state.entities.heatingSourceChoice;
  assert.doesNotMatch(renderSettingsGroupContent(), /data-oq-field="heatingSourceChoice"/);
});
