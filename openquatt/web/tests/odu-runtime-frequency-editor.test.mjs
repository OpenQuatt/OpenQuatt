import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";
import { setImmediate } from "node:timers/promises";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  localStorage: { getItem: () => null },
  location: { pathname: "/proxy/dev.html" },
  setTimeout,
  clearTimeout,
};
const { state } = await import("../js/src/core/state.js");
const { t: translate } = await import("../js/src/i18n/index.js");
const { getOduRuntimeFrequencyEndpoint, handleOduRuntimeFrequencyAction, renderOduRuntimeFrequencyModal } =
  await import("../js/src/features/odu-runtime-frequency.js");

const [
  configSource,
  featureSource,
  installationSource,
  viewActionsSource,
  mockSource,
  mockFixturesSource,
  devSource,
  cssSource,
] = await Promise.all([
  readFile(new URL("../js/src/core/config.js", import.meta.url), "utf8"),
  readFile(new URL("../js/src/features/odu-runtime-frequency.js", import.meta.url), "utf8"),
  readFile(new URL("../js/src/settings/installation.js", import.meta.url), "utf8"),
  readFile(new URL("../js/src/features/view-actions.js", import.meta.url), "utf8"),
  readFile(new URL("../js/mock-device.js", import.meta.url), "utf8"),
  readFile(new URL("../js/mock-fixtures.js", import.meta.url), "utf8"),
  readFile(new URL("../dev.html", import.meta.url), "utf8"),
  readFile(new URL("../css/src/12-settings-service.css", import.meta.url), "utf8"),
]);

test("gedeelde editor bewaart frequentie-gates en servicegebonden getalvelden", () => {
  state.entities = { installationTopology: { value: "single" }, hp1Mode: { value: "Standby" }, hp1Freq: { value: 0 } };
  state.oduRuntimeFrequencyDrafts = {};
  state.busyAction = "";
  const table = Array.from({ length: 11 }, (_, level) => level * 5);
  const status = { available: true, loaded: true, armed: true, busy: false, levelCount: 11, cooling: table, heating: table };
  for (const patch of [{}, { loaded: false }, { armed: false }, { busy: true }, { available: false }]) {
    state.oduRuntimeFrequencyStatuses = { 1: { ...status, ...patch } };
    const markup = renderOduRuntimeFrequencyModal();
    const button = markup.match(/<button[^>]*data-oq-action="odu-runtime-apply"[^>]*>/)[0];
    assert.equal(/\bdisabled\b/.test(button), Object.keys(patch).length > 0);
    assert.doesNotMatch(markup, /data-oq-field=/);
    if (patch.loaded !== false) {
      assert.equal((markup.match(/type="number"/g) || []).length, 22);
      assert.match(markup, /aria-label="HP1 koelen F0 in Hz"/);
      assert.match(markup, /aria-label="HP1 verwarmen F10 in Hz"/);
      assert.match(markup, /Koelen<br>Hz/);
      assert.match(markup, /Verwarmen<br>Hz/);
      assert.doesNotMatch(markup, /oq-helper-control--suffix|oq-helper-unit-chip/);
    }
  }
  state.oduRuntimeFrequencyStatuses = { 1: status };
  for (const [mode, frequency] of [["Heating", 30], ["Standby", 30], ["Unknown", 0], ["Standby", "Unknown"]]) {
    state.entities.hp1Mode.value = mode;
    state.entities.hp1Freq.value = frequency;
    const button = renderOduRuntimeFrequencyModal().match(/<button[^>]*data-oq-action="odu-runtime-apply"[^>]*>/)[0];
    assert.match(button, /\bdisabled\b/, `${mode} / ${frequency} must remain blocked`);
  }
});

test("runtime-editor gebruikt de native per-HP service zonder ESPHome-entitydefinities", () => {
  assert.doesNotMatch(configSource, /ODU_RUNTIME_FREQUENCY_KEYS/);
  assert.doesNotMatch(configSource, /oduRuntimeCoolingF\d/);
  assert.match(featureSource, /ODU_RUNTIME_FREQUENCY_LEVELS = Array\.from\(\{ length: 21 \}/);
  assert.equal(getOduRuntimeFrequencyEndpoint(2, "apply"), "/proxy/openquatt/odu-runtime/hp2/apply");
  assert.match(featureSource, /if \(!status\?\.loaded\) return/);
  assert.match(featureSource, /state\.systemModal === "odu-frequency-settings"/);
  assert.match(featureSource, /renderOduRuntimeFrequencyModal/);
  assert.doesNotMatch(installationSource, /Runtime only/);
});

test("runtime arm stuurt het token voor de juiste buitenunit en meldt een onleesbaar antwoord als fout", async (t) => {
  const request = t.mock.method(globalThis, "fetch", async () => new Response("onvolledige JSON", { status: 200 }));
  state.oduRuntimeFrequencyStatuses = { 2: { loaded: true, armed: false, csrfToken: "hp2+/token" } };
  assert.equal(handleOduRuntimeFrequencyAction("odu-runtime-arm", { dataset: { hp: "2" } }), true);
  await setImmediate();
  assert.equal(request.mock.callCount(), 1);
  const [url, options] = request.mock.calls[0].arguments;
  assert.equal(url, "/proxy/openquatt/odu-runtime/hp2/arm");
  assert.equal(options.method, "POST");
  assert.equal(options.headers["Content-Type"], "application/x-www-form-urlencoded;charset=UTF-8");
  const body = new URLSearchParams(options.body);
  assert.equal(body.get("csrf_token"), "hp2+/token");
  assert.equal(body.get("enabled"), "true");
  assert.equal(state.controlError, translate("oduFrequency.armFailed", { hp: 2, error: translate("oduFrequency.reqDefault") }));
  assert.equal(state.controlNotice, "");
  assert.equal(state.oduRuntimeFrequencyStatuses[2].armed, false);
  assert.equal(state.busyAction, "");
});

test("runtime-editor hydrateert F0-F20 maar toont de uitbreiding alleen na native detectie", () => {
  assert.match(featureSource, /extendedLayout: payload\.extended_layout === true/);
  assert.match(featureSource, /slice\(0, status\?\.levelCount === 21 \? 21 : 11\)/);
  assert.match(featureSource, /Number\.isInteger\(value\)/);
  assert.match(featureSource, /level === 0 \? value !== 0 : value < 1/);
  assert.match(featureSource, /data-oq-odu-runtime-hp/);
  assert.match(featureSource, /!status\?\.loaded \|\| validation\.valid/);
  assert.doesNotMatch(featureSource, /data-oq-field="oduRuntime/);
  assert.match(mockSource, /ODU_RUNTIME_FREQUENCY_TABLE_V2_NEW/);
  assert.match(mockSource, /handleMockOduRuntimeRequest/);
  assert.match(mockSource, /status\|load\|arm\|apply/);
  assert.match(mockSource, /pathname\.match\(\/\\\/openquatt\\\/odu-runtime/);
  assert.match(mockSource, /Number\.isInteger\(value\)/);
  assert.match(mockSource, /service\.extendedLayout \? 21 : 11/);
});

test("dev-preview onderscheidt direct toepasbare bodemplaatinstellingen van de geblokkeerde frequentietabel", () => {
  assert.match(mockFixturesSource, /oduWriteState/);
  assert.match(mockFixturesSource, /Standby · 0 Hz/);
  assert.match(mockFixturesSource, /Heating · 30 Hz/);
  assert.match(mockSource, /data-oq-dev-control="odu-write-state"/);
  assert.match(mockSource, /function applyOduWriteTestState\(\)/);
  assert.match(mockSource, /window\.__OQ_DEV_ODU_WRITE_STATE__ = state\.oduWriteState/);
  assert.doesNotMatch(mockSource, /service\.status = "PENDING_SAFE"/);
  assert.match(mockSource, /service\.status = "IN_SYNC"/);
  assert.match(mockSource, /Write blocked: ODU is not in standby/);
  assert.match(featureSource, /__OQ_PREVIEW__ && typeof window !== "undefined"/);
  assert.match(featureSource, /window\.__OQ_DEV_ODU_WRITE_STATE__/);
  assert.match(devSource, /mock-fixtures\.js\?v=[^"']+/);
  assert.match(devSource, /mock-device\.js\?v=[^"']+/);
  assert.match(devSource, /openquatt-preview\.js\?v=[^"']+/);
});

test("buitenunitinstellingen openen beide editors zonder interne termen in de hoofdtekst", async () => {
  const { default: nlCatalogue } = await import("../js/src/i18n/nl.js");
  assert.match(installationSource, /t\("settingsInstallation\.oduKicker"\)/);
  assert.equal(nlCatalogue.settingsInstallation.oduKicker, "Buitenunit");
  assert.match(installationSource, /open-odu-bottom-plate-settings/);
  assert.match(installationSource, /open-odu-frequency-settings/);
  assert.doesNotMatch(installationSource, /runtime shadow/i);
  assert.doesNotMatch(installationSource, /EEPROM/);
  assert.match(viewActionsSource, /"open-odu-bottom-plate-settings": \(\) => \{\s+state\.controlNotice = "";/);
  assert.match(viewActionsSource, /"open-odu-frequency-settings": \(\) => \{\s+state\.controlNotice = "";/);
  assert.match(viewActionsSource, /"toggle-odu-frequency-technical-details"/);
  assert.match(featureSource, /oduRuntimeFrequencyTechnicalDetailsOpen \? " open"/);
  assert.match(cssSource, /\.oq-settings-odu-launcher-list \{\s+display: grid;\s+gap: 16px;/);
  assert.match(cssSource, /\.oq-settings-odu-runtime-warning \{[^}]*margin-bottom: 16px;/s);
  assert.match(cssSource, /\.oq-settings-odu-modal > \.oq-helper-modal-head > div \{\s+min-width: 0;\s+overflow-wrap: anywhere;/);
  assert.match(featureSource, /t\("oduFrequency\.modalWarn3"\)/);
  assert.match(nlCatalogue.oduFrequency.modalWarn3, /V1 en V1\.5 voorzichtig met koelwaarden onder 30 Hz/);
  assert.match(nlCatalogue.oduFrequency.modalWarn3, /Bij V2 is 20 Hz toegestaan/);
  assert.match(featureSource, /t\("oduFrequency\.modalWarn1"\)/);
  assert.match(nlCatalogue.oduFrequency.modalWarn1, /volledig stroomloos.*oorspronkelijke frequenties/);
  assert.doesNotMatch(featureSource, /OEM-ondergrens|suction superheat|natte zuigretour/i);
});
