import assert from "node:assert/strict";
import test, { beforeEach } from "node:test";
import { fileURLToPath } from "node:url";
import { build } from "esbuild";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { pathname: "/", search: "", hash: "" },
  history: { replaceState() {}, pushState() {} },
  setTimeout, clearTimeout, localStorage: { getItem: () => null, setItem() {} },
};
globalThis.document = { activeElement: null };

const bundle = await build({
  bundle: true, write: false, format: "esm", platform: "node", define: { __OQ_PREVIEW__: "false" },
  stdin: {
    resolveDir: fileURLToPath(new URL(".", import.meta.url)),
    contents: `
      export { state } from "../js/src/core/state.js";
      export { ENTITY_DEFS, CHILL_SLOT_CONFIGS, HP_PANEL_CONFIGS } from "../js/src/core/config.js";
      export { getOverviewStatusModel } from "../js/src/views/overview.js";
      export { renderHeatPumpSummary } from "../js/src/views/heatpump.js";
      export { isChillConfigured, isChillSupported, renderAppNav } from "../js/src/core/app-shared.js";
      export { normalizeAppView } from "../js/src/core/navigation.js";
      export { renderSettingsChillSection } from "../js/src/settings/chill.js";
      export { renderSettingsPrivacySection } from "../js/src/settings/privacy.js";
      export { renderChillView } from "../js/src/views/chill.js";
      export { getChillTrouble } from "../js/src/features/chill-trouble.js";
      export { getSettingsRenderSignature } from "../js/src/core/render-signatures.js";
      export { setLocale } from "../js/src/i18n/index.js";
      export { getOverviewChillKeys, getSettingsGroupHydrationKeys, isChillNumberMetadataMissing } from "../js/src/core/entity-sync.js";
      export { commitSelect, commitSwitch } from "../js/src/core/entity-write-actions.js";
      export { handleViewAction } from "../js/src/features/view-actions.js";
      export {
        confirmChillPairing, confirmChillUnpair, requestChillUnpair, getChillDiscovered, normalizeChillPairingCode, startChillPairing, updateChillPairingDraft,
      } from "../js/src/features/chill-pairing.js";
      export {
        chillNeedsCommissioning, chooseChillCommissioningPath, finishChillCommissioning, restartChillCommissioning,
        startChillFlowTest, startChillPurge, tickChillPurge, toggleChillCommissioningCheck,
      } from "../js/src/features/chill-commissioning.js";
    `,
  },
  plugins: [{ name: "test-assets", setup(plugin) {
    plugin.onResolve({ filter: /^virtual:embedded-assets$/ }, () => ({ path: "assets", namespace: "test-assets" }));
    plugin.onLoad({ filter: /.*/, namespace: "test-assets" }, () => ({
      contents: 'export const HP_GENERATION_IMAGE_V1 = "", HP_GENERATION_IMAGE_V2 = "", LOGO_MARKUP = "";',
    }));
  } }],
});
const {
  state, ENTITY_DEFS, CHILL_SLOT_CONFIGS, HP_PANEL_CONFIGS, getOverviewStatusModel, renderHeatPumpSummary, getOverviewChillKeys,
  isChillConfigured, isChillSupported,
  renderAppNav, normalizeAppView, renderSettingsChillSection, renderChillView, getChillTrouble, setLocale,
  renderSettingsPrivacySection,
  getSettingsRenderSignature,
  confirmChillPairing, confirmChillUnpair, requestChillUnpair, getChillDiscovered, normalizeChillPairingCode, startChillPairing, updateChillPairingDraft,
  getSettingsGroupHydrationKeys, isChillNumberMetadataMissing, commitSelect, commitSwitch, handleViewAction,
  chillNeedsCommissioning, chooseChillCommissioningPath, finishChillCommissioning, restartChillCommissioning,
  startChillFlowTest, startChillPurge, tickChillPurge, toggleChillCommissioningCheck,
} = await import(`data:text/javascript;base64,${Buffer.from(bundle.outputFiles[0].text).toString("base64")}`);

const on = { value: true, state: "on" };
const off = { value: false, state: "off" };
const num = (value, uom = "") => ({ value, state: String(value), uom, min_value: 0, max_value: 100, step: 0.5 });
const text = (value) => ({ value, state: value });

beforeEach(() => {
  setLocale("nl");
  Object.assign(state, {
    appView: "overview", appViewGroupLast: {}, entities: {}, drafts: {},
    overviewTheme: "light", loadingEntities: false, busyAction: "", settingsInfoOpen: "",
    chillPairing: null, chillUnpairConfirm: 0, chillCommissioning: {}, controlNotice: "", controlError: "", inputDrafts: {},
    // Cards open, as most tests read the details; the collapsed default has its own test.
    chillCardOpen: { 1: true, 2: true },
  });
});

test("every Chill entity is optional and uses the byte-exact firmware name", () => {
  assert.deepEqual(ENTITY_DEFS.chillSupportEnabled, { domain: "switch", name: "Chill-ondersteuning", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillCoordinationActive, { domain: "binary_sensor", name: "Chill-coördinatie actief", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillManualMode1, { domain: "select", name: "Chill 1 handmatige modus", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillWaterTank2, { domain: "text_sensor", name: "Chill 2 waterbak", optional: true });
  assert.equal(ENTITY_DEFS.chillSetpoint1.name, "Chill 1 doeltemperatuur");
  assert.equal(ENTITY_DEFS.chillCoolingSetpoint1, undefined);  // one target, like the Quatt app
  assert.equal(ENTITY_DEFS.chillWaterOut2.name, "Chill 2 water-uit (gemeten)");
  assert.equal(ENTITY_DEFS.chillFleetFaulted.name, "Chills met storing");
  assert.deepEqual(ENTITY_DEFS.chillUsageStatistics1, { domain: "switch", name: "Chill 1 usage statistics", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillUsageConfirmed2, { domain: "binary_sensor", name: "Chill 2 usage statistics confirmed", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillClearInstallationId1, { domain: "button", name: "Chill 1 clear linked installation ID", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillInstallationIdCleared2, { domain: "binary_sensor", name: "Chill 2 linked installation ID cleared", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillInstallationIdSynchronized1, { domain: "binary_sensor", name: "Chill 1 linked installation ID synchronized", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillHookupReversed2, { domain: "binary_sensor", name: "Chill 2 aansluiting omgedraaid", optional: true });
  // The whole per-slot/fleet entity set must be optional so the UI vanishes without the package.
  for (const panel of CHILL_SLOT_CONFIGS) {
    for (const key of Object.values(panel.keys)) {
      assert.equal(ENTITY_DEFS[key].optional, true, key);
    }
  }
});

function setupChillPrivacy(slot = 1) {
  state.entities.chillSupportEnabled = on;
  state.entities[`chillPeerId${slot}`] = text(`a0b1c2d3e44${slot}`);
  state.entities[`chillLabel${slot}`] = text(`Room ${slot}`);
  state.entities[`chillLinkState${slot}`] = text("connected");
  state.entities[`chillUsageStatistics${slot}`] = off;
  state.entities[`chillUsageConfirmed${slot}`] = off;
  state.entities[`chillClearInstallationId${slot}`] = {};
  state.entities[`chillInstallationIdCleared${slot}`] = off;
}

function response(payload = {}) {
  return { ok: true, status: 200, json: async () => payload, text: async () => "", headers: { get: () => null } };
}

test("sharing shows independent paired Chill choices including unknown and offline states", () => {
  setupChillPrivacy(1);
  setupChillPrivacy(2);
  state.entities.chillUsageStatistics2 = on;
  state.entities.chillUsageConfirmed2 = on;
  state.entities.chillLinkState2 = text("waiting");
  let html = renderSettingsPrivacySection();
  assert.match(html, /Room 1: gebruiksstatistieken/);
  assert.match(html, /Nog geen bevestigde keuze/);
  assert.match(html, /Room 2: gebruiksstatistieken/);
  assert.match(html, /Bevestigd: aan/);
  assert.match(html, /Verbinden met de Chill/);
  assert.match(html, /data-control-key="chillUsageStatistics2"[^>]*disabled/);
  assert.doesNotMatch(html, /data-control-key="usageTelemetryEnabled"/);
  setLocale("en");
  html = renderSettingsPrivacySection();
  assert.match(html, /Room 1: usage statistics/);
  assert.match(html, /No confirmed choice yet/);
  delete state.entities.chillUsageConfirmed1;
  assert.match(renderSettingsPrivacySection(), /does not support this choice/);
  for (const key of ["chillPeerId1", "chillLinkState2", "chillUsageStatistics1", "chillUsageConfirmed2", "chillInstallationIdSynchronized1"]) {
    assert.ok(getSettingsGroupHydrationKeys("sharing").includes(key), key);
  }
});

test("sharing reports each Chill's linked ID synchronization and never treats pending as cleared", () => {
  setupChillPrivacy(1);
  setupChillPrivacy(2);
  state.settingsGroup = "sharing";
  state.entities.usageTelemetryEnabled = off;
  state.entities.chillInstallationIdSynchronized1 = off;
  state.entities.chillInstallationIdSynchronized2 = on;
  const signature = getSettingsRenderSignature();
  let html = renderSettingsPrivacySection();
  assert.match(html, /Wissen van de gekoppelde installatie-ID wacht op bevestiging of is niet beschikbaar/);
  assert.match(html, /Synchronisatie van de gekoppelde installatie-ID is bevestigd/);
  state.entities.chillInstallationIdSynchronized1 = on;
  assert.notEqual(getSettingsRenderSignature(), signature);
  state.entities.usageTelemetryEnabled = on;
  state.entities.chillInstallationIdSynchronized1 = off;
  html = renderSettingsPrivacySection();
  assert.match(html, /Synchronisatie van de gekoppelde installatie-ID wacht/);
  delete state.entities.chillInstallationIdSynchronized1;
  assert.match(renderSettingsPrivacySection(), /synchronisatiestatus van de gekoppelde installatie-ID is niet beschikbaar/);
});

test("Chill statistics writes wait for matching confirmed readback and reject offline or duplicate writes", async () => {
  setupChillPrivacy();
  const originalFetch = globalThis.fetch;
  const posts = [];
  let resolveRead;
  globalThis.fetch = async (url) => {
    const path = decodeURIComponent(String(url));
    posts.push(path);
    if (path.startsWith("/switch/")) return response();
    return new Promise(resolve => { resolveRead = resolve; });
  };
  try {
    state.entities.chillLinkState1 = text("waiting");
    await commitSwitch("chillUsageStatistics1", false);
    assert.equal(posts.length, 0);
    state.entities.chillLinkState1 = text("connected");
    const pending = commitSwitch("chillUsageStatistics1", false);
    await new Promise(resolve => setTimeout(resolve, 0));
    assert.match(renderSettingsPrivacySection(), /Wachten op bevestiging/);
    assert.equal(state.entities.chillUsageConfirmed1.value, false);
    await commitSwitch("chillUsageStatistics1", true);
    assert.equal(posts.filter(path => path.startsWith("/switch/")).length, 1);
    resolveRead(response({ missing: [], entities: {
      chillPeerId1: text("a0b1c2d3e441"), chillLinkState1: text("connected"),
      chillUsageStatistics1: off, chillUsageConfirmed1: on,
    } }));
    await pending;
    assert.match(state.controlNotice, /bevestigd/);
    assert.equal(state.entities.chillUsageConfirmed1.value, true);
    assert.equal(state.entities.chillUsageStatistics1.value, false);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("a failed Chill statistics write is never shown as a successful choice", async () => {
  setupChillPrivacy();
  const originalFetch = globalThis.fetch;
  const posts = [];
  globalThis.fetch = async url => {
    posts.push(String(url));
    return { ok: false, status: 503 };
  };
  try {
    await commitSwitch("chillUsageStatistics1", true);
    assert.equal(posts.length, 1);
    assert.equal(state.entities.chillUsageStatistics1.value, false);
    assert.equal(state.entities.chillUsageConfirmed1.value, false);
    assert.match(state.controlError, /kon niet worden bevestigd/);
    assert.equal(state.controlNotice, "");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("a readback from a replaced Chill cannot confirm or overwrite its new slot", async () => {
  setupChillPrivacy();
  const originalFetch = globalThis.fetch;
  let resolveRead;
  globalThis.fetch = async url => String(url).startsWith("/switch/")
    ? response() : new Promise(resolve => { resolveRead = resolve; });
  try {
    const pending = commitSwitch("chillUsageStatistics1", true);
    await new Promise(resolve => setTimeout(resolve, 0));
    state.entities.chillPeerId1 = text("a0b1c2d3e499");
    resolveRead(response({ missing: [], entities: {
      chillPeerId1: text("a0b1c2d3e441"), chillLinkState1: text("connected"),
      chillUsageStatistics1: on, chillUsageConfirmed1: on,
    } }));
    await pending;
    assert.equal(state.entities.chillUsageStatistics1.value, false);
    assert.equal(state.controlNotice, "");
    assert.equal(state.busyAction, "");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("online unpair clears linked ID before forgetting the peer; offline unpair warns", async () => {
  setupChillPrivacy();
  state.entities.chillEnabled1 = on;
  state.entities.chillPairingCode1 = text("");
  const originalFetch = globalThis.fetch;
  const paths = [];
  let clearReads = 0;
  globalThis.fetch = async (url) => {
    const path = decodeURIComponent(String(url));
    paths.push(path);
    return response({ missing: [], entities: {
      chillPeerId1: text("a0b1c2d3e441"), chillLinkState1: text("connected"), chillInstallationIdCleared1: ++clearReads > 2 ? on : off,
    } });
  };
  try {
    requestChillUnpair(1);
    await confirmChillUnpair(1);
    const clear = paths.findIndex(path => path.includes("clear linked installation ID/press"));
    const peer = paths.findIndex(path => path.includes("controller-id/set"));
    assert.ok(clear >= 0 && peer > clear);
    assert.match(state.controlNotice, /ontkoppeld/);
    setupChillPrivacy();
    state.entities.chillLinkState1 = text("waiting");
    paths.length = 0;
    requestChillUnpair(1);
    assert.match(renderSettingsChillSection(), /installatie-ID kan niet worden gewist/);
    await confirmChillUnpair(1);
    assert.equal(paths.some(path => path.includes("clear linked installation ID/press")), false);
    assert.match(state.controlNotice, /installatie-ID kon niet worden gewist/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("online unpair does not forget a peer when clearing its ID fails", async () => {
  setupChillPrivacy();
  state.entities.chillEnabled1 = on;
  state.entities.chillPairingCode1 = text("");
  const originalFetch = globalThis.fetch;
  const paths = [];
  globalThis.fetch = async url => {
    const path = decodeURIComponent(String(url));
    paths.push(path);
    return path.includes("clear linked installation ID/press") ? { ok: false, status: 503 } : response({ missing: [], entities: {} });
  };
  try {
    requestChillUnpair(1);
    await confirmChillUnpair(1);
    assert.equal(paths.some(path => path.includes("controller-id/set")), false);
    assert.equal(state.entities.chillPeerId1.value, "a0b1c2d3e441");
    assert.match(state.controlError, /mislukt/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("online unpair keeps its peer when ID clearing never confirms", async () => {
  setupChillPrivacy();
  state.entities.chillPairingCode1 = text("");
  const originalFetch = globalThis.fetch;
  const originalPerformance = globalThis.performance;
  let now = 0;
  globalThis.performance = { now: () => now };
  const paths = [];
  globalThis.fetch = async url => {
    const path = decodeURIComponent(String(url));
    paths.push(path);
    if (path === "/openquatt/entities") {
      now = 51000;
      return response({ missing: [], entities: {
        chillPeerId1: text("a0b1c2d3e441"), chillLinkState1: text("connected"), chillInstallationIdCleared1: off,
      } });
    }
    return response();
  };
  try {
    requestChillUnpair(1);
    await confirmChillUnpair(1);
    assert.equal(paths.some(path => path.includes("controller-id/set")), false);
    assert.match(state.controlError, /niet bevestigd/);
  } finally {
    globalThis.fetch = originalFetch;
    globalThis.performance = originalPerformance;
  }
});

test("online unpair rejects stale true and accepts a fresh clear after 30 seconds", async () => {
  setupChillPrivacy();
  state.entities.chillPairingCode1 = text("");
  const originalFetch = globalThis.fetch;
  const originalPerformance = globalThis.performance;
  let now = 0;
  let reads = 0;
  let stale = true;
  const paths = [];
  globalThis.performance = { now: () => now };
  globalThis.fetch = async url => {
    const path = decodeURIComponent(String(url));
    paths.push(path);
    if (path === "/openquatt/entities") {
      reads += 1;
      if (reads === 2) now = stale ? 51000 : 31000;
      return response({ missing: [], entities: {
        chillPeerId1: text("a0b1c2d3e441"), chillLinkState1: text("connected"),
        chillInstallationIdCleared1: stale || reads > 1 ? on : off,
      } });
    }
    return response();
  };
  try {
    requestChillUnpair(1);
    await confirmChillUnpair(1);
    assert.equal(paths.some(path => path.includes("controller-id/set")), false);
    assert.match(state.controlError, /niet bevestigd/);
    setupChillPrivacy();
    paths.length = 0;
    reads = 0;
    now = 0;
    stale = false;
    requestChillUnpair(1);
    await confirmChillUnpair(1);
    assert.ok(paths.some(path => path.includes("controller-id/set")));
    assert.match(state.controlNotice, /ontkoppeld/);
  } finally {
    globalThis.fetch = originalFetch;
    globalThis.performance = originalPerformance;
  }
});

test("disabling Chill support reports reachable and offline IDs without blocking the off request", async () => {
  setupChillPrivacy(1);
  setupChillPrivacy(2);
  state.entities.chillLinkState2 = text("waiting");
  const originalFetch = globalThis.fetch;
  const originalPerformance = globalThis.performance;
  let now = 0;
  globalThis.performance = { now: () => now };
  const paths = [];
  let cleared = false;
  let clearReads = 0;
  globalThis.fetch = async url => {
    const path = decodeURIComponent(String(url));
    paths.push(path);
    if (path === "/openquatt/entities") {
      if (!cleared) now = 51000;
      return response({ missing: [], entities: {
        chillSupportEnabled: off, chillPeerId1: text("a0b1c2d3e441"),
        chillInstallationIdCleared1: cleared && ++clearReads > 1 ? on : off,
      } });
    }
    return response();
  };
  try {
    await commitSwitch("chillSupportEnabled", false);
    assert.ok(paths.some(path => path.includes("Chill-ondersteuning/turn_off")));
    assert.match(state.controlError, /niet bevestigd voor: Room 1/);
    assert.match(state.controlError, /niet-verbonden Chills: Room 2/);
    state.entities.chillSupportEnabled = on;
    now = 0;
    cleared = true;
    await commitSwitch("chillSupportEnabled", false);
    assert.equal(state.controlError, "");
    assert.match(state.controlNotice, /uitgeschakeld/);
    assert.match(state.controlNotice, /niet-verbonden Chills: Room 2/);
  } finally {
    globalThis.fetch = originalFetch;
    globalThis.performance = originalPerformance;
  }
});

test("disabling support requires a fresh clear confirmation for every reachable Chill", async () => {
  setupChillPrivacy(1);
  setupChillPrivacy(2);
  const originalFetch = globalThis.fetch;
  const originalPerformance = globalThis.performance;
  let now = 0;
  let reads = 0;
  globalThis.performance = { now: () => now };
  globalThis.fetch = async url => {
    if (String(url) === "/openquatt/entities") {
      reads += 1;
      if (reads === 3) now = 51000;
      return response({ missing: [], entities: {
        chillSupportEnabled: off,
        chillPeerId1: text("a0b1c2d3e441"), chillPeerId2: text("a0b1c2d3e442"),
        chillInstallationIdCleared1: reads > 1 ? on : off,
        chillInstallationIdCleared2: on,
      } });
    }
    return response();
  };
  try {
    await commitSwitch("chillSupportEnabled", false);
    assert.match(state.controlError, /Room 2/);
    assert.doesNotMatch(state.controlError, /Room 1/);
    assert.equal(state.entities.chillSupportEnabled.value, false);
  } finally {
    globalThis.fetch = originalFetch;
    globalThis.performance = originalPerformance;
  }
});

test("the Chill tab stays hidden until at least one Chill is configured", () => {
  assert.equal(isChillSupported(), false);
  assert.equal(isChillConfigured(), false);
  assert.equal(normalizeAppView("chill"), "");
  assert.doesNotMatch(renderAppNav(), /data-view-id="chill"/);

  // Master present but nothing configured yet: tab still hidden.
  state.entities.chillSupportEnabled = on;
  assert.equal(isChillSupported(), true);
  assert.equal(isChillConfigured(), false);
  assert.equal(normalizeAppView("chill"), "");
  assert.doesNotMatch(renderAppNav(), /data-view-id="chill"/);

  // One configured Chill reveals the tab and makes the route valid.
  state.entities.chillFleetConfigured = num(1);
  assert.equal(isChillConfigured(), true);
  assert.equal(normalizeAppView("chill"), "chill");
  assert.match(renderAppNav(), /data-view-id="chill"/);
  assert.match(renderAppNav(), /<span>Chill<\/span>/);
  // The tab shows the unit itself (grille and water tank), not a generic snowflake.
  assert.match(renderAppNav(), /data-view-id="chill"[\s\S]*?<rect x="5" y="2\.75" width="14" height="18\.5" rx="5"\/>/);

  // Right after pairing the count lags: a paired, enabled slot already reveals the tab.
  state.entities.chillFleetConfigured = num(0);
  state.entities.chillEnabled1 = on;
  state.entities.chillPeerId1 = text("a0b1c2d3e442");
  assert.equal(isChillConfigured(), true);
  state.entities.chillPeerId1 = text("");
  assert.equal(isChillConfigured(), false);
});

test("a Chill deep link survives the first load and leaves once data shows no Chill", () => {
  state.loadingEntities = true;
  assert.equal(normalizeAppView("chill"), "chill");
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(0);
  assert.equal(normalizeAppView("chill"), "");
  state.entities.chillFleetConfigured = num(1);
  assert.equal(normalizeAppView("chill"), "chill");
});

test("status entities are read-only and pairing entities are text", () => {
  assert.equal(ENTITY_DEFS.chillLink1.domain, "binary_sensor");
  assert.equal(ENTITY_DEFS.chillFault2.domain, "binary_sensor");
  assert.equal(ENTITY_DEFS.chillWaterOut1.domain, "sensor");
  assert.deepEqual(ENTITY_DEFS.chillPeerId1, { domain: "text", name: "Chill 1 controller-id", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillPairingCode2, { domain: "text", name: "Chill 2 koppelcode", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillLabel1, { domain: "text", name: "Chill 1 naam", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillLinkState2, { domain: "text_sensor", name: "Chill 2 verbindingsstatus", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillDiscovered, { domain: "text_sensor", name: "Chill gevonden controllers", optional: true });
});

test("pairing codes normalise exactly like the firmware", () => {
  assert.equal(normalizeChillPairingCode("7kq2 m9xd-4tpa w1hc"), "7KQ2M9XD4TPAW1HC");
  assert.equal(normalizeChillPairingCode("OIL0-abcd"), "0110ABCD");
  assert.equal(normalizeChillPairingCode("short"), "");
  assert.equal(normalizeChillPairingCode("0123456789ABCDEF0123456789ABCDEF0"), "");
});

test("the discovered list ignores malformed firmware data", () => {
  state.entities.chillDiscovered = text("not json");
  assert.deepEqual(getChillDiscovered(), []);
  state.entities.chillDiscovered = text('[{"id":"zz"},{"id":"a0b1c2d3e442","name":"Zolder","fw":"1.0","slot":0,"ip":"192.168.1.20"}]');
  assert.deepEqual(getChillDiscovered(), [{ id: "a0b1c2d3e442", name: "Zolder", fw: "1.0", updateAvailable: false, slot: 0, ip: "192.168.1.20" }]);
  // "up" is only an update when it is exactly 1.
  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e442","fw":"1.0","up":1},{"id":"a0b1c2d3e443","up":"1"}]');
  assert.deepEqual(getChillDiscovered().map((entry) => entry.updateAvailable), [true, false]);
  // Only a plain IPv4 address can become a link.
  for (const ip of ['javascript:alert(1)', '192.168.1.300', '0.0.0.0', '1.2.3.4/x', '"><b>']) {
    state.entities.chillDiscovered = text(JSON.stringify([{ id: "a0b1c2d3e442", name: "Z", fw: "", slot: 0, ip }]));
    assert.equal(getChillDiscovered()[0].ip, "", ip);
  }
});

function presentPairingEntities() {
  for (const slot of [1, 2]) {
    state.entities[`chillEnabled${slot}`] = off;
    state.entities[`chillPeerId${slot}`] = text("");
    state.entities[`chillPairingCode${slot}`] = { value: "", state: "********" };
    state.entities[`chillLabel${slot}`] = text("");
    state.entities[`chillLinkState${slot}`] = text("unpaired");
    state.entities[`chillCommissioned${slot}`] = on;  // firmware default
  }
}

test("adding a Chill needs support on, then lists discovered controllers to pair", () => {
  assert.equal(renderSettingsChillSection(), "");
  state.entities.chillSupportEnabled = off;
  presentPairingEntities();
  let markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-settings-field="chillSupportEnabled"/);
  assert.match(markup, /Zet Chill-ondersteuning aan/);
  assert.doesNotMatch(markup, /data-oq-chill-slot=/);

  state.entities.chillSupportEnabled = on;
  markup = renderSettingsChillSection();
  assert.match(markup, /Zoeken naar Chill-controllers/);

  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e442","name":"Chill <zolder>","fw":"0.4","slot":0,"ip":"192.168.1.21"}]');
  markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-action="start-chill-pairing"/);
  assert.match(markup, /data-chill-peer-id="a0b1c2d3e442"/);
  assert.match(markup, /Chill &lt;zolder&gt;/);  // controller-supplied names are escaped
  assert.doesNotMatch(markup, /<zolder>/);

  startChillPairing("A0:B1:C2:D3:E4:42", "Chill zolder");
  updateChillPairingDraft("code", "1989-rxs3");
  markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-chill-pairing="a0b1c2d3e442"/);
  assert.match(markup, /data-oq-chill-pairing-field="label"[^>]*|value="Chill zolder"/);
  assert.match(markup, /value="1989-rxs3"/);
  assert.match(markup, /data-oq-action="confirm-chill-pairing"/);
  assert.match(markup, /data-oq-focus-key="chill-pairing-code"/);
  // The form links straight to the controller's own page, where its code is shown.
  assert.match(markup, /href="http:\/\/192\.168\.1\.21\/" target="_blank" rel="noopener noreferrer"/);
  assert.match(markup, /Open de webpagina van de controller \(192\.168\.1\.21\)/);
});

test("the startup sound is offered only for a controller that takes it, with readable names", () => {
  state.entities.chillSupportEnabled = on;
  presentPairingEntities();
  state.entities.chillEnabled1 = on;
  state.entities.chillPeerId1 = text("a0b1c2d3e442");
  state.entities.chillLinkState1 = text("connected");
  state.entities.chillStartupSound1 = {
    value: "dansje", state: "dansje", option: ["zoals op de controller", "uit", "dansje", "wilhelm tell", "eigen melodie"],
  };
  // Older firmware (or no buzzer): no features in the telemetry, so no choice.
  state.entities.chillTelemetry1 = text('{"wi":21.0}');
  assert.doesNotMatch(renderSettingsChillSection(), /data-oq-field="chillStartupSound1"/);
  const before = getSettingsRenderSignature();
  // Live telemetry alone does not re-render settings; the feature appearing does.
  state.entities.chillTelemetry1 = text('{"wi":21.5}');
  assert.equal(getSettingsRenderSignature(), before);

  state.entities.chillTelemetry1 = text('{"wi":21.0,"fe":1}');
  assert.notEqual(getSettingsRenderSignature(), before);
  let markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-field="chillStartupSound1"/);
  assert.match(markup, /Opstartgeluid/);
  assert.match(markup, /<option value="dansje" selected>Dansje \(OpenChill\)<\/option>/);
  assert.match(markup, /<option value="uit" >Geen geluid<\/option>/);
  assert.match(markup, />Wilhelm Tell \(Rossini\)</);
  assert.match(markup, />Eigen melodie \(van de controller\)</);
  assert.match(markup, /<option value="zoals op de controller" >Zoals ingesteld op de controller<\/option>/);

  setLocale("en");
  markup = renderSettingsChillSection();
  assert.match(markup, /Startup sound/);
  assert.match(markup, />Little dance \(OpenChill\)</);
  assert.match(markup, />No sound</);
});

test("a paired slot shows its name, controller and link state, and asks for the code on auth failure", () => {
  state.entities.chillSupportEnabled = on;
  presentPairingEntities();
  state.entities.chillEnabled1 = on;
  state.entities.chillPeerId1 = text("a0b1c2d3e442");
  state.entities.chillLabel1 = text("Zolder");
  state.entities.chillLinkState1 = text("connected");
  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e442","name":"Chill","fw":"0.4","slot":1,"ip":"192.168.1.21"}]');
  let markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-chill-slot="1"/);
  assert.match(markup, /<h4>Zolder<\/h4>/);
  assert.match(markup, /Controller a0b1c2d3e442/);
  assert.match(markup, /oq-chill-link-badge--ok/);
  assert.match(markup, /data-oq-field="chillLabel1"/);
  assert.doesNotMatch(markup, /data-oq-field="chillSetpoint1"/);  // set on the card in the Chill tab
  assert.doesNotMatch(markup, /data-oq-field="chillPairingCode1"/);
  assert.doesNotMatch(markup, /oq-chill-controller-link/);  // connected: no need to fetch the code
  assert.match(markup, /data-oq-action="unpair-chill"/);
  // The paired controller is not offered again; slot 2 is still free.
  assert.doesNotMatch(markup, /data-oq-action="start-chill-pairing"/);
  assert.match(markup, /Zoeken naar Chill-controllers/);

  state.entities.chillLinkState1 = text("auth_failed");
  markup = renderSettingsChillSection();
  assert.match(markup, /oq-chill-link-badge--error/);
  assert.match(markup, /data-oq-field="chillPairingCode1"/);
  assert.match(markup, /href="http:\/\/192\.168\.1\.21\/"/);
  assert.match(markup, /type="password"/);

  // A paired controller without a stored key asks for the code as well.
  state.entities.chillLinkState1 = text("unpaired");
  markup = renderSettingsChillSection();
  assert.match(markup, /data-oq-field="chillPairingCode1"/);
  assert.match(markup, /Voer de koppelcode in die de controller toont/);

  // Both slots paired: no add flow left.
  state.entities.chillPeerId2 = text("a0b1c2d3e452");
  assert.doesNotMatch(renderSettingsChillSection(), /oq-chill-add/);
});

test("pairing writes the code before the controller id, clears commissioning, then enables the slot", async () => {
  state.entities.chillSupportEnabled = on;
  presentPairingEntities();
  const posts = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    const path = decodeURIComponent(String(url));
    if (options.method === "POST" && /^\/(text|switch)\//.test(path)) posts.push(path);
    return { ok: true, status: 200, json: async () => ({}), text: async () => "", headers: { get: () => null } };
  };
  try {
    startChillPairing("a0b1c2d3e442", "Chill zolder");
    updateChillPairingDraft("code", "abc-12");
    await confirmChillPairing();
    assert.equal(posts.length, 0);
    assert.match(state.chillPairing.error, /8 tot 32/);

    updateChillPairingDraft("code", "1989-rxs3-q4w0-9djm");
    updateChillPairingDraft("label", "Zolder");
    await confirmChillPairing();
    assert.deepEqual(posts.slice(0, 5), [
      "/text/Chill 1 koppelcode/set?value=1989RXS3Q4W09DJM",
      "/text/Chill 1 naam/set?value=Zolder",
      // Not commissioned before the id lands: the unit is never commanded before the wizard.
      "/switch/Chill 1 in bedrijf gesteld/turn_off",
      "/text/Chill 1 controller-id/set?value=a0b1c2d3e442",
      "/switch/Chill 1 ingeschakeld/turn_on",
    ]);
    assert.equal(state.chillPairing, null);
    assert.match(state.controlNotice, /Zolder is gekoppeld\. Rond nu de inbedrijfstelling af/);
    assert.equal(chillNeedsCommissioning(CHILL_SLOT_CONFIGS[0]), true);
    assert.equal(state.appView, "chill");  // the wizard waits on the unit's card
    // The secret never stays in local state.
    assert.equal(state.entities.chillPairingCode1.value, "");
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("each Chill gets a two-column card with status on the left and controls on the right", () => {
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillCoordinationActive = on;
  state.entities.chillCommissioningStatus = text("1/1 Chill(s) bruikbaar");
  state.entities.chillEnabled1 = on;
  state.entities.chillManualMode1 = text("koelen");
  state.entities.chillFlowOk1 = on;
  state.entities.chillFault1 = off;
  state.entities.chillWaterOut1 = num(12, "°C");
  state.entities.chillWaterTank1 = text("ok");
  state.entities.chillCommand1 = text("cool");
  state.entities.chillBlocked1 = text("geen");
  state.entities.chillCommandSetpoint1 = num(18, "°C");
  state.entities.chillSetpoint1 = { ...num(18, "°C"), min_value: 16, max_value: 31 };
  state.entities.chillHeatAssist1 = off;
  state.entities.chillLabel1 = text("Zolder");
  state.entities.chillLinkState1 = text("connected");

  const markup = renderChillView();
  assert.match(markup, /data-oq-chill-slot="1"/);
  assert.match(markup, /oq-chill-card-name">Zolder</);
  // Quick controls under the title, then the details: status left, remaining controls right.
  assert.match(markup, /oq-chill-quick[\s\S]*oq-chill-card-status[\s\S]*oq-chill-card-controls/);
  assert.match(markup, /oq-chill-link-badge--ok[^>]*>Verbonden/);
  assert.match(markup, /Co.{0,2}rdinatie actief/);
  assert.match(markup, /1\/1 Chill\(s\) bruikbaar/);
  // Big power button: on while the mode is not "uit".
  assert.match(markup, /data-oq-action="chill-power" data-chill-slot="1" aria-pressed="true"/);
  // Mode buttons with the current mode pressed; option values are firmware strings.
  assert.match(markup, /oq-chill-mode is-active"[^>]*data-chill-mode="koelen" aria-pressed="true"/);
  assert.match(markup, /data-chill-mode="auto" aria-pressed="false"/);
  // One "Doeltemperatuur" slider on the unit's single target, whatever the mode.
  assert.match(markup, /Doeltemperatuur<\/span>/);
  assert.equal(markup.match(/type="range"/g).length, 1);
  assert.match(markup, /type="range" data-oq-field="chillSetpoint1" min="16" max="31"/);
  // Facts list: water-out, flow, fault, water tank and the command with its setpoint.
  assert.match(markup, /Waterbak<\/dt><dd>In orde/);
  assert.match(markup, /cool · 18/);
  assert.doesNotMatch(markup, /Blokkade/);
  // The heat pumps' schematic, normal cycle while cooling (the water side condenses).
  assert.match(markup, /class="oq-hp-schematic-board oq-chill-schematic is-running is-water-flowing is-fan-running"/);
  assert.match(markup, /data-oq-bind="left-exchanger-title">Condensor</);
  assert.match(markup, /12,0 °C/);
});

test("Chill cards start collapsed to their quick controls and the title opens the details", () => {
  state.chillCardOpen = {};
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(2);
  for (const n of [1, 2]) {
    state.entities[`chillEnabled${n}`] = on;
    state.entities[`chillManualMode${n}`] = text("auto");
    state.entities[`chillSetpoint${n}`] = { ...num(21, "°C"), min_value: 16, max_value: 31 };
    state.entities[`chillFanMode${n}`] = text("normaal");
    state.entities[`chillFault${n}`] = off;
    state.entities[`chillLinkState${n}`] = text("connected");
  }
  state.entities.chillCommand1 = text("heat");
  state.entities.chillBlocked1 = text("geen");
  state.entities.chillTelemetry1 = text('{"rt":20.4}');
  state.entities.chillCommand2 = text("off");
  state.entities.chillBlocked2 = text("water te koud");

  let markup = renderChillView();
  // Collapsed: power, mode and the target beside the room temperature; no schematic, facts or fan.
  assert.equal(markup.match(/data-oq-action="toggle-chill-card" data-chill-slot="\d" aria-expanded="false">/g).length, 2);
  assert.equal(markup.match(/data-oq-action="chill-power"/g).length, 2);
  assert.equal(markup.match(/data-chill-mode="verwarmen"/g).length, 2);
  assert.equal(markup.match(/type="range"/g).length, 2);
  assert.match(markup, /Ruimte nu <strong>20,4 °C<\/strong>/);
  assert.doesNotMatch(markup, /oq-hp-schematic-board|oq-chill-facts|oq-chill-card-body|data-oq-action="chill-fan"|aria-controls/);
  // The header says what each unit does: the direction it was commanded in, or its block.
  assert.match(markup, /oq-chill-link-badge--heat">Verwarmen</);
  assert.match(markup, /oq-chill-link-badge--pending">Blokkade: water te koud</);
  // A fault goes before the direction.
  state.entities.chillFault1 = on;
  assert.match(renderChillView(), /oq-chill-link-badge--error">Storing</);
  state.entities.chillFault1 = off;

  // The title opens one card; the other stays collapsed. A second press closes it again.
  const toggle = { dataset: { chillSlot: "2" } };
  assert.equal(handleViewAction("toggle-chill-card", toggle, { preventDefault() {} }), true);
  markup = renderChillView();
  assert.match(markup, /data-chill-slot="1" aria-expanded="false">/);
  assert.match(markup, /data-chill-slot="2" aria-expanded="true" aria-controls="oq-chill-card-body-2"/);
  assert.match(markup, /class="oq-chill-card is-open" data-oq-chill-slot="2"/);
  assert.equal(markup.match(/oq-hp-schematic-board/g).length, 1);
  assert.match(markup, /id="oq-chill-card-body-2"[\s\S]*OpenQuatt beslist[\s\S]*data-chill-fan="normaal"/);
  handleViewAction("toggle-chill-card", toggle, { preventDefault() {} });
  assert.doesNotMatch(renderChillView(), /oq-hp-schematic-board/);
  // An unknown slot changes nothing.
  handleViewAction("toggle-chill-card", { dataset: { chillSlot: "9" } }, { preventDefault() {} });
  assert.deepEqual(state.chillCardOpen, { 2: false });
});

test("the overview says what the Chills do and why the heat pumps run", () => {
  const chillRow = () => getOverviewStatusModel("Power House", "CM2 - Heating").rows.find((row) => row.label === "Chill");
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.openquattEnabled = on;
  assert.equal(chillRow(), undefined);  // configured but no slot enabled yet
  state.entities.chillEnabled1 = on;
  state.entities.chillLabel1 = text("Zolder");
  state.entities.chillCommand1 = text("off");
  assert.deepEqual(chillRow(), { label: "Chill", value: "Uit", notes: [] });

  // One heating unit: room and target, then why the heat pump runs.
  state.entities.chillCommand1 = text("heat");
  state.entities.chillTelemetry1 = text('{"rt":16.3}');
  state.entities.chillSetpoint1 = num(22, "°C");
  state.entities.chillHeatPumpHelp = text("alleen chill");
  assert.deepEqual(chillRow(), { label: "Chill", value: "Zolder verwarmt", notes: ["16,3 °C → 22,0 °C", "Warmtepomp draait alleen voor de Chill"] });
  state.entities.chillHeatPumpHelp = text("met huis");
  assert.deepEqual(chillRow().notes, ["16,3 °C → 22,0 °C", "Draait mee met de warmtepomp"]);
  state.entities.chillHeatPumpHelp = text("geen");
  assert.deepEqual(chillRow().notes, ["16,3 °C → 22,0 °C"]);
  // A missing target or room reading is left out, never shown as zero.
  state.entities.chillSetpoint1 = { value: null, state: "NA" };
  assert.deepEqual(chillRow().notes, []);
  // Two active units: both named, no single room line.
  state.entities.chillSetpoint1 = num(22, "°C");
  state.entities.chillEnabled2 = on;
  state.entities.chillCommand2 = text("heat");
  assert.equal(chillRow().value, "Zolder verwarmt, Chill 2 verwarmt");
  assert.deepEqual(chillRow().notes, []);
  state.entities.chillEnabled2 = off;

  // The heat-pump line names the Chill only while the heat pumps run for it alone.
  state.entities.hp1Mode = text("Heating");
  state.entities.hp2Mode = text("Standby");
  state.entities.chillHeatPumpHelp = text("alleen chill");
  assert.match(renderHeatPumpSummary(HP_PANEL_CONFIGS), />HP1 verwarmt voor de Chill, HP2 stand-by</);
  state.entities.chillHeatPumpHelp = text("met huis");
  assert.match(renderHeatPumpSummary(HP_PANEL_CONFIGS), />HP1 verwarmt, HP2 stand-by</);
  // A stale "alleen chill" (no longer polled) is ignored once no Chill is configured any more.
  state.entities.chillHeatPumpHelp = text("alleen chill");
  state.entities.chillFleetConfigured = num(0);
  state.entities.chillEnabled1 = off;
  assert.match(renderHeatPumpSummary(HP_PANEL_CONFIGS), />HP1 verwarmt, HP2 stand-by</);
  assert.equal(chillRow(), undefined);
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;

  setLocale("en");
  state.entities.chillHeatPumpHelp = text("alleen chill");
  assert.deepEqual(chillRow(), { label: "Chill", value: "Zolder heating", notes: ["16.3 °C → 22.0 °C", "Heat pump runs only for the Chill"] });
  assert.match(renderHeatPumpSummary(HP_PANEL_CONFIGS), />HP1 heating for the Chill, HP2 standby</);
});

test("the overview polls the Chill line only once a Chill is configured", () => {
  assert.deepEqual(getOverviewChillKeys(true), []);
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  // First the enabled flags; a slot's details once it is enabled.
  assert.deepEqual(getOverviewChillKeys(false), ["chillHeatPumpHelp", "chillEnabled1", "chillEnabled2"]);
  state.entities.chillEnabled1 = on;
  state.entities.chillEnabled2 = off;
  assert.deepEqual(getOverviewChillKeys(false), ["chillHeatPumpHelp", "chillCommand1", "chillLabel1", "chillSetpoint1", "chillTelemetry1"]);
  // Name, target and readings once loaded only with the bulk sync; the command every time.
  state.entities.chillLabel1 = text("Zolder");
  state.entities.chillSetpoint1 = num(22, "°C");
  state.entities.chillTelemetry1 = text("{}");
  assert.deepEqual(getOverviewChillKeys(false), ["chillHeatPumpHelp", "chillCommand1"]);
  assert.deepEqual(getOverviewChillKeys(true), [
    "chillHeatPumpHelp", "chillEnabled1", "chillCommand1", "chillLabel1", "chillSetpoint1", "chillTelemetry1", "chillEnabled2",
  ]);
});

test("the Chill tab fetches slider limits once when only state is known", () => {
  assert.equal(isChillNumberMetadataMissing(), false);  // nothing loaded yet: nothing to ask for
  state.entities.chillSetpoint1 = { value: 18, state: "18" };
  assert.equal(isChillNumberMetadataMissing(), true);
  state.entities.chillSetpoint1 = { ...num(18, "°C"), min_value: 16, max_value: 31 };
  assert.equal(isChillNumberMetadataMissing(), false);
});

test("power off, heating mode and a full water tank render accordingly", () => {
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;
  state.entities.chillManualMode1 = text("uit");
  state.entities.chillSetpoint1 = num(18, "°C");
  state.entities.chillWaterTank1 = text("full");
  state.entities.chillCommand1 = text("off");
  let markup = renderChillView();
  assert.match(markup, /data-oq-action="chill-power" data-chill-slot="1" aria-pressed="false"/);
  assert.match(markup, />Uit</);
  assert.match(markup, /Deze Chill staat uit/);
  assert.match(markup, /oq-chill-link-badge--error">Waterbak vol/);
  assert.match(markup, /Waterbak<\/dt><dd>Vol/);
  assert.match(markup, /class="oq-hp-schematic-board oq-chill-schematic"/);
  assert.doesNotMatch(markup, /is-running/);

  state.entities.chillManualMode1 = text("verwarmen");
  state.entities.chillWaterTank1 = text("missing");
  markup = renderChillView();
  assert.equal(markup.match(/type="range"/g).length, 1);  // heating uses the same single target
  assert.match(markup, /data-oq-field="chillSetpoint1"/);
  assert.match(markup, /Waterbak ontbreekt/);
  // A unit that cannot report its tank says so instead of guessing.
  state.entities.chillWaterTank1 = text("bogus");
  assert.match(renderChillView(), /Waterbak<\/dt><dd>Onbekend/);
});

test("a Chill that looks hooked up the other way round says so beside its name and in its status", () => {
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;
  state.entities.chillManualMode1 = text("verwarmen");
  state.entities.chillCommand1 = text("heat");
  state.entities.chillHookupReversed1 = off;
  let markup = renderChillView();
  assert.doesNotMatch(markup, /Aansluiting omgedraaid\?/);
  assert.doesNotMatch(markup, /Aansluiting<\/dt>/);

  state.entities.chillHookupReversed1 = on;
  markup = renderChillView();
  assert.match(markup, /oq-chill-link-badge--pending">Aansluiting omgedraaid\?</);
  assert.match(markup, /Aansluiting<\/dt><dd>Inlaat en uitlaat lijken omgewisseld/);
  delete state.entities.chillHookupReversed1;
  assert.doesNotMatch(renderChillView(), /Aansluiting omgedraaid\?/);  // older firmware: nothing
});

test("a Chill in trouble says what is wrong, since when and what to do", () => {
  const panel = CHILL_SLOT_CONFIGS[0];
  const now = new Date(2026, 11, 7, 13, 28).getTime();
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;
  state.entities.chillManualMode1 = text("verwarmen");
  state.entities.chillCommand1 = text("heat");
  state.entities.chillLinkState1 = text("connected");
  state.entities.chillPeerId1 = text("a0b1c2d3e4f5");
  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e4f5","name":"Chill d3e4f5","fw":"openchill-0.4.8","slot":1,"ip":"192.168.1.20"}]');
  state.entities.chillFault1 = off;
  state.entities.chillTelemetry1 = text('{"wi":28.9,"at":0}');
  assert.equal(getChillTrouble(panel, now), null);
  assert.doesNotMatch(renderChillView(), /oq-chill-trouble/);

  // Frost protection: it clears by itself, so nothing to do yet; the card says since when.
  state.entities.chillFault1 = on;
  state.entities.chillTelemetry1 = text('{"wi":28.9,"at":4,"am":5}');
  let trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "frost_wait");
  assert.equal(trouble.since, "13:23");
  assert.deepEqual(trouble.steps, []);
  let markup = renderChillView();
  assert.match(markup, /data-oq-chill-trouble="frost_wait"/);
  assert.match(markup, /<strong>Vorstbeveiliging bij verwarmen<\/strong><span class="oq-chill-trouble-since">sinds \d\d:\d\d<\/span>/);
  assert.match(markup, /Je hoeft nu niets te doen\./);
  assert.match(markup, /<a href="http:\/\/192\.168\.1\.20\/" target="_blank" rel="noopener noreferrer">Controllerpagina openen<\/a>/);
  // Lasting long: the water side stays cold, so check the flow; a restart would start it cold.
  state.entities.chillTelemetry1 = text('{"at":4,"am":20}');
  trouble = getChillTrouble(panel, now);
  assert.match(trouble.note, /^Dit duurt al langer dan 15 minuten: de waterkant warmt niet op\..*Haal de stroom er nu niet af/);
  assert.match(trouble.steps.join(" "), /pompsnelheid .* hoger.*inlaat.*doorstroomtest/);
  assert.doesNotMatch(trouble.steps.join(" "), /Haal 30 seconden de stroom/);

  // Repeated frost protection: off until a fixed time, and how to prevent it.
  state.entities.chillTelemetry1 = text('{"at":5,"am":12,"aw":18}');
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "frost_pause");
  assert.match(trouble.body, /uit tot 13:46\.$/);
  assert.match(trouble.steps.join(" "), /pompsnelheid .* hoger.*inlaat van de Chill op de aanvoer/);

  state.entities.chillTelemetry1 = text('{"at":1,"am":0}');
  assert.match(getChillTrouble(panel, now).steps[0], /kabel tussen de controller en de Chill \(B \/ A \/ G \/ 12V\)/);
  state.entities.chillTelemetry1 = text('{"at":3}');
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "unit_locked");
  assert.equal(trouble.since, "");
  // The cause first, then the restart that unlocks the board.
  assert.match(trouble.steps[0], /pompsnelheid/);
  assert.match(trouble.steps.at(-1), /^Haal daarna 30 seconden de stroom van de Chill/);
  state.entities.chillTelemetry1 = text('{"at":2,"am":3}');
  assert.equal(getChillTrouble(panel, now).kind, "unit_fault");

  // An older controller gives no reason: general steps and a nudge to update.
  state.entities.chillTelemetry1 = text('{"wi":28.9}');
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "legacy");
  assert.match(trouble.body, /Na een update van OpenChill staat de reden hier/);
  state.entities.chillTelemetry1 = text('{"at":0}');
  assert.equal(getChillTrouble(panel, now).kind, "unknown");
  // A reason from newer controller firmware: OpenQuatt is the side to update.
  state.entities.chillTelemetry1 = text('{"at":9,"am":4}');
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "other");
  assert.match(trouble.body, /Werk OpenQuatt bij/);

  // A unit asked to run that holds a protection is no fault, but still worth a line.
  state.entities.chillFault1 = off;
  state.entities.chillTelemetry1 = text('{"at":6,"am":2}');
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "unit_protection");
  assert.equal(trouble.tone, "warn");
  assert.match(renderChillView(), /oq-chill-trouble oq-chill-trouble--warn/);
  assert.match(trouble.body, /te weinig water door de Chill/);
  state.entities.chillTelemetry1 = text('{"at":6,"am":16}');
  trouble = getChillTrouble(panel, now);
  assert.match(trouble.steps[0], /doorstroomtest/);
  assert.match(trouble.steps.at(-1), /^Helpt dat niet, haal dan 30 seconden de stroom/);
  state.entities.chillCommand1 = text("off");
  assert.equal(getChillTrouble(panel, now), null);

  // A broken link comes first: nothing else the card shows is current then.
  state.entities.chillFault1 = on;
  state.entities.chillLinkState1 = text("waiting");
  trouble = getChillTrouble(panel, now);
  assert.equal(trouble.kind, "waiting");
  assert.match(trouble.steps.join(" "), /stroom hebben.*wifi/);
  state.entities.chillLinkState1 = text("auth_failed");
  assert.match(getChillTrouble(panel, now).steps[0], /Koppel de Chill opnieuw onder Instellingen → Chill/);
  state.entities.chillLinkState1 = text("unpaired");
  assert.equal(getChillTrouble(panel, now), null);

  setLocale("en");
  state.entities.chillLinkState1 = text("connected");
  state.entities.chillTelemetry1 = text('{"at":4,"am":5}');
  assert.match(renderChillView(), /<strong>Frost protection while heating<\/strong>/);
  setLocale("nl");
});

test("the Chill uses the heat pumps' schematic with its real readings, four-way valve and EEV", () => {
  assert.deepEqual(ENTITY_DEFS.chillFanMode1, { domain: "select", name: "Chill 1 ventilatorstand", optional: true });
  assert.deepEqual(ENTITY_DEFS.chillTelemetry2, { domain: "text_sensor", name: "Chill 2 meetwaarden", optional: true });
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;
  state.entities.chillManualMode1 = text("verwarmen");
  state.entities.chillCommand1 = text("heat");
  state.entities.chillRunning1 = on;
  state.entities.chillFlowOk1 = on;
  state.entities.chillWaterOut1 = num(18.3, "°C");
  state.entities.chillFanMode1 = text("normaal");
  state.entities.chillPeerId1 = text("a0b1c2d3e4f5");
  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e4f5","name":"Chill d3e4f5","fw":"openchill-0.4.0","slot":1,"ip":"192.168.1.20"}]');
  // Compressor on, but the board still holds the fan back (fan target 0).
  state.entities.chillTelemetry1 = text('{"wi":19.0,"rt":10.8,"ac":31.4,"td":62.5,"ts":-3.2,"ps":2.7,"fr":0,"ft":0,"pr":4910,"rh":48,"ev":40,"fm":"normal","co":1,"4w":1,"sv":1}');
  state.entities.chillSetpoint1 = { ...num(20, "°C"), min_value: 16, max_value: 31 };
  let markup = renderChillView();
  // Heating its room the Chill evaporates on the water side: the heat pumps' reversed cycle.
  assert.match(markup, /class="oq-hp-schematic-board oq-chill-schematic is-running is-water-flowing is-reversed"/);  // fan still
  // Heating takes heat out of the water: water in (bottom) is the warm end, water out (top) the cold one.
  assert.match(markup, /oq-hp-tech-pipe--return" data-oq-pipe="supply"/);
  assert.match(markup, /oq-hp-tech-pipe--supply" data-oq-pipe="return"/);
  assert.match(markup, /fill="url\(#chill-1-cond-water-cool\)"/);
  assert.match(markup, /data-oq-bind="left-exchanger-title">Verdamper</);
  assert.match(markup, /data-oq-bind="right-exchanger-title">Condensor</);
  assert.match(markup, /oq-hp-tech-4way/);
  assert.match(markup, /Positie: 40 %/);  // EEV
  assert.match(markup, /Positie: Verwarmen/);  // four-way valve
  for (const value of ["19,0 °C", "18,3 °C", "4.910 rpm", "62,5 °C", "-3,2 °C", "2,7 bar", "31,4 °C", "10,8 °C", "0 rpm"]) {
    assert.ok(markup.includes(value), value);
  }
  assert.match(markup, />Aan</);  // compressor state where the heat pumps show their frequency
  assert.doesNotMatch(markup, /discharge-pressure|inner-coil-temp/);  // no such sensors on a Chill
  // Footer: mode, room with humidity, fan and the water temperature drop.
  assert.match(markup, /Verwarmen[\s\S]*10,8 °C · 48 %[\s\S]*0 rpm[\s\S]*0,7 K/);
  assert.match(markup, /Water uit \(gemeten\)<\/dt><dd>18,3 °C/);
  assert.match(markup, /Ventilator<\/dt><dd>0 rpm · wacht tot de luchtspiraal warm is · Normaal/);
  assert.match(markup, /Controller<\/dt><dd>openchill-0\.4\.0 · <a href="http:\/\/192\.168\.1\.20\/" target="_blank" rel="noopener noreferrer">192\.168\.1\.20<\/a>/);
  assert.doesNotMatch(markup, /Update beschikbaar/);
  // The room temperature stands beside the setpoint, and the schematic labels it.
  assert.match(markup, /Ruimte nu <strong>10,8 °C<\/strong>/);
  assert.match(markup, />Ruimte<\/text>/);
  // Fan-speed buttons write the firmware option strings.
  assert.match(markup, /oq-chill-mode is-active"[^>]*data-oq-action="chill-fan" data-chill-slot="1" data-chill-fan="normaal" aria-pressed="true"/);
  assert.match(markup, /data-chill-fan="laag" aria-pressed="false"/);
  assert.match(markup, /data-chill-fan="hoog"/);

  // A controller that found newer firmware says so beside its version (it updates itself).
  state.entities.chillDiscovered = text('[{"id":"a0b1c2d3e4f5","name":"Chill d3e4f5","fw":"openchill-0.4.0","up":1,"slot":1,"ip":"192.168.1.20"}]');
  markup = renderChillView();
  assert.match(markup, /oq-chill-fact--warn"><dt>Controller<\/dt><dd>openchill-0\.4\.0 · <a [^>]+>192\.168\.1\.20<\/a> · <span class="oq-chill-update-badge"[^>]*>Update beschikbaar<\/span>/);

  // The fan turns once it really runs.
  state.entities.chillTelemetry1 = text('{"fr":812,"ft":820,"co":1,"4w":1,"sv":1}');
  markup = renderChillView();
  assert.match(markup, /is-running is-water-flowing is-fan-running is-reversed"/);
  assert.match(markup, /Ventilator<\/dt><dd>812 rpm · doel 820 rpm/);

  // Off, valve at rest: the measured temperatures still decide which end is warm.
  state.entities.chillTelemetry1 = text('{"wi":17.0,"co":0,"4w":0,"sv":0}');
  markup = renderChillView();
  assert.match(markup, /oq-hp-tech-pipe--supply" data-oq-pipe="supply"/);  // out 18.3 is warmer than in 17.0
  assert.match(markup, /fill="url\(#chill-1-cond-water-heat\)"/);
  // Malformed or empty telemetry is ignored: the drawing falls back to the run state, no readings.
  state.entities.chillTelemetry1 = text("{not json");
  markup = renderChillView();
  assert.match(markup, /is-running is-water-flowing is-fan-running is-reversed"/);
  assert.doesNotMatch(markup, /4910 rpm|62\.5 °C/);
  assert.doesNotMatch(markup, /Ventilator<\/dt>/);
  state.entities.chillTelemetry1 = text('{"wi":"19","fr":-5,"ev":140,"fm":"turbo"}');
  markup = renderChillView();
  assert.doesNotMatch(markup, /Ventilator<\/dt>|-5 rpm|140 %/);
});

test("a unit with a wrong pairing code says so in the Chill tab", () => {
  state.entities.chillSupportEnabled = on;
  state.entities.chillFleetConfigured = num(1);
  state.entities.chillEnabled1 = on;
  state.entities.chillLinkState1 = text("auth_failed");
  const markup = renderChillView();
  assert.match(markup, /oq-chill-link-badge--error"[^>]*>Koppelcode onjuist/);
  assert.match(markup, /oq-chill-card-name">Chill 1</);
});

test("a paired Chill waits for commissioning: question, checklist, flow test, then the switch goes on", async () => {
  state.entities.chillSupportEnabled = on;
  presentPairingEntities();
  state.entities.chillEnabled1 = on;
  state.entities.chillPeerId1 = text("a0b1c2d3e442");
  state.entities.chillLabel1 = text("Zolder");
  state.entities.chillLinkState1 = text("connected");
  state.entities.chillManualMode1 = text("auto");
  state.entities.chillWaterTank1 = text("ok");
  state.entities.chillFlowTest1 = off;
  state.entities.chillTelemetry1 = text('{"wi":21.0,"pr":0,"co":0,"4w":0,"sv":0,"xt":0,"xs":0}');
  const panel = CHILL_SLOT_CONFIGS[0];

  // Commissioned (default, also for units paired before the wizard): normal controls.
  assert.equal(chillNeedsCommissioning(panel), false);
  assert.match(renderChillView(), /oq-chill-quick/);
  assert.match(renderSettingsChillSection(), /data-oq-action="chill-commission-restart"/);
  // An unknown state never opens the wizard.
  delete state.entities.chillCommissioned1;
  assert.equal(chillNeedsCommissioning(panel), false);

  state.entities.chillCommissioned1 = off;
  let markup = renderChillView();
  assert.doesNotMatch(markup, /oq-chill-quick|oq-chill-card-controls/);  // no power/mode buttons meanwhile
  assert.match(markup, /Is deze Chill nieuw of al aangesloten\?/);
  assert.match(markup, /data-chill-commission-path="connected"/);
  assert.match(markup, /data-chill-commission-path="new"/);
  assert.match(markup, /Waterbak<\/dt><dd>In orde/);
  // Settings point to the wizard in the Chill tab.
  const settings = renderSettingsChillSection();
  assert.match(settings, /data-oq-action="select-view" data-view-id="chill"/);
  assert.doesNotMatch(settings, /chill-commission-restart/);

  chooseChillCommissioningPath(1, "bogus");
  assert.match(renderChillView(), /Is deze Chill nieuw/);
  chooseChillCommissioningPath(1, "new");
  markup = renderChillView();
  assert.equal(markup.match(/data-oq-action="chill-commission-check"/g).length, 4);
  assert.doesNotMatch(markup, /ontluchter/);  // a Chill has no air vent
  chooseChillCommissioningPath(1, "connected");
  markup = renderChillView();
  assert.equal(markup.match(/data-oq-action="chill-commission-check"/g).length, 4);
  assert.match(markup, /De inlaat van de Chill zit op de aanvoer/);
  assert.doesNotMatch(markup, /chill-flow-start/);  // the flow test comes after the checklist
  assert.match(markup, /data-oq-action="chill-commission-finish" data-chill-slot="1" disabled/);

  const posts = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    const path = decodeURIComponent(String(url));
    if (options.method === "POST" && path.startsWith("/switch/")) posts.push(path);
    return { ok: true, status: 200, json: async () => ({}), text: async () => "", headers: { get: () => null } };
  };
  try {
    toggleChillCommissioningCheck(1, 0);
    toggleChillCommissioningCheck(1, 1);
    toggleChillCommissioningCheck(1, 7);  // out of range: ignored
    toggleChillCommissioningCheck(1, 2);
    markup = renderChillView();
    assert.doesNotMatch(markup, /chill-flow-start/);  // one point still open
    toggleChillCommissioningCheck(1, 3);
    markup = renderChillView();
    assert.match(markup, /Doorstroomtest/);
    assert.match(markup, /data-oq-action="chill-flow-start" data-chill-slot="1" >/);
    // A passed result from an earlier run never commissions the unit.
    state.entities.chillTelemetry1 = text('{"pr":0,"xt":2,"xs":0}');
    await finishChillCommissioning(1);
    assert.equal(posts.length, 0);

    await startChillFlowTest(1);
    assert.deepEqual(posts, ["/switch/Chill 1 doorstroomtest/turn_on"]);
    markup = renderChillView();
    assert.match(markup, /De doorstroomtest start/);
    assert.match(markup, /class="oq-chill-commission-progress is-waiting" role="progressbar"[^>]*aria-valuemax="60">/);
    state.entities.chillTelemetry1 = text('{"wi":21.4,"pr":4914,"co":0,"xt":1,"xs":23}');
    state.entities.chillFlowOk1 = on;
    markup = renderChillView();
    assert.match(markup, /De pomp draait: 23 van 60 seconden/);
    // Progress bar: 23 of 60 s, animating on over the remaining 37 s.
    assert.match(markup, /class="oq-chill-commission-progress" role="progressbar"[^>]*aria-valuenow="23"/);
    assert.match(markup, /style="--oq-chill-progress:38\.3%;--oq-chill-progress-left:37s"/);
    assert.match(markup, /<span>23 s<\/span><span>60 s<\/span>/);
    assert.match(markup, /4\.914 rpm/);
    assert.match(markup, /Doorstroming<\/dt><dd>ja/);
    assert.match(markup, /data-oq-action="chill-flow-stop"/);
    assert.match(markup, /chill-commission-finish" data-chill-slot="1" disabled/);
    // The firmware turns the request off with the result.
    state.entities.chillFlowTest1 = off;
    state.entities.chillTelemetry1 = text('{"pr":0,"xt":3,"xs":0}');
    markup = renderChillView();
    assert.match(markup, /Mislukt: de pomp draaide, maar er stroomde geen water/);
    assert.doesNotMatch(markup, /role="progressbar"/);
    assert.match(markup, /Opnieuw testen/);
    await finishChillCommissioning(1);
    assert.equal(posts.length, 1);

    await startChillFlowTest(1);
    state.entities.chillTelemetry1 = text('{"pr":4914,"xt":1,"xs":40}');
    renderChillView();
    state.entities.chillFlowTest1 = off;
    state.entities.chillTelemetry1 = text('{"pr":0,"xt":2,"xs":0}');
    markup = renderChillView();
    assert.match(markup, /Geslaagd: er stroomt water door de Chill/);
    assert.match(markup, /class="oq-chill-commission-progress is-done"[^>]*aria-valuenow="60"/);
    assert.doesNotMatch(markup, /chill-commission-finish" data-chill-slot="1" disabled/);
    await finishChillCommissioning(1);
    assert.equal(posts.at(-1), "/switch/Chill 1 in bedrijf gesteld/turn_on");
    assert.match(state.controlNotice, /Zolder is in bedrijf gesteld/);
    assert.equal(chillNeedsCommissioning(panel), false);

    // Running it again from settings turns the switch off and starts at the question.
    await restartChillCommissioning(1);
    assert.equal(posts.at(-1), "/switch/Chill 1 in bedrijf gesteld/turn_off");
    assert.match(renderChillView(), /Is deze Chill nieuw/);

    // An older controller without the flow test says so instead of offering it.
    chooseChillCommissioningPath(1, "connected");
    for (const index of [0, 1, 2, 3]) toggleChillCommissioningCheck(1, index);
    state.entities.chillTelemetry1 = text('{"wi":21.0,"pr":0}');
    markup = renderChillView();
    assert.match(markup, /kent de doorstroomtest nog niet/);
    assert.doesNotMatch(markup, /chill-flow-start/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("operating a Chill from its card stays out of the change log; its settings do not", async () => {
  state.entities.chillSupportEnabled = on;
  state.entities.chillFanMode1 = { ...text("normaal"), option: ["laag", "normaal", "hoog"] };
  state.entities.chillManualMode1 = { ...text("auto"), option: ["auto", "uit", "koelen", "verwarmen"] };
  state.entities.chillHeatAssist1 = off;
  const logged = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    const path = decodeURIComponent(String(url));
    if (path.includes("/openquatt/change-log") && options.method === "POST") logged.push(String(options.body || ""));
    if (path.endsWith("/auth/status")) {
      return { ok: true, status: 200, json: async () => ({ csrf_token: "t" }), text: async () => "", headers: { get: () => null } };
    }
    const match = /^\/select\/(.+)\/set\?option=(.+)$/.exec(path);
    const payload = match ? { value: match[2], state: match[2] } : { value: true, state: "ON" };
    return { ok: true, status: 200, json: async () => payload, text: async () => JSON.stringify(payload), headers: { get: () => null } };
  };
  try {
    const settle = () => new Promise((resolve) => setTimeout(resolve, 0));
    await commitSelect("chillFanMode1", "hoog");
    await commitSelect("chillManualMode1", "uit");
    await settle();
    assert.equal(logged.length, 0);
    await commitSwitch("chillHeatAssist1", true);
    await settle();
    assert.equal(logged.length, 1);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("a new Chill is bled: valve closed, then open, while OpenQuatt purges", async () => {
  state.entities.chillSupportEnabled = on;
  presentPairingEntities();
  Object.assign(state.entities, {
    chillEnabled1: on, chillPeerId1: text("a0b1c2d3e442"), chillLabel1: text("Zolder"), chillLinkState1: text("connected"),
    chillManualMode1: text("auto"), chillWaterTank1: text("ok"), chillCommissioned1: off, chillFlowTest1: off,
    chillPurge1: text("uit"), chillTelemetry1: text('{"wi":21.0,"pr":0,"sv":0,"xt":0,"xs":0,"pg":0}'),
    commissioningStatus: text("IDLE"), airPurgeActive: off, airPurgeStatus: text("IDLE"),
  });
  chooseChillCommissioningPath(1, "new");
  for (const index of [0, 1, 2, 3]) toggleChillCommissioningCheck(1, index);
  let markup = renderChillView();
  assert.match(markup, /Ontluchten<\/strong>/);
  assert.match(markup, /data-oq-action="chill-purge-start"/);
  assert.doesNotMatch(markup, /chill-flow-start/);  // the flow test waits for bleeding

  const posts = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    const path = decodeURIComponent(String(url));
    if (options.method === "POST" && /^\/(select|button)\//.test(path)) posts.push(path);
    return { ok: true, status: 200, json: async () => ({}), text: async () => "", headers: { get: () => null } };
  };
  try {
    const t0 = 1_000_000;
    await startChillPurge(1, t0);
    assert.deepEqual(posts, ["/select/Chill 1 ontluchten/set?option=klep dicht"]);
    assert.match(renderChillView(), /De Chill gaat in de ontluchtstand/);
    await tickChillPurge(1, t0 + 2000);  // the Chill is not there yet
    assert.equal(posts.length, 1);
    state.entities.chillTelemetry1 = text('{"wi":21.0,"pr":0,"sv":0,"xt":0,"xs":0,"pg":2}');
    await tickChillPurge(1, t0 + 4000);
    assert.equal(posts.at(-1), "/button/CM100 Start/press");
    state.entities.commissioningStatus = text("CM100 READY");
    state.entities.airPurgeStatus = text("REFUSED: heat pump active");  // waiting for the heat pumps
    await tickChillPurge(1, t0 + 6000);
    assert.equal(posts.at(-1), "/button/Air Purge Start/press");
    assert.match(renderChillView(), /wacht tot de warmtepompen stilstaan/);
    state.entities.commissioningStatus = text("AIR PURGE STARTED");
    state.entities.airPurgeActive = on;
    await tickChillPurge(1, t0 + 60_000);
    markup = renderChillView();
    assert.match(markup, /Ontluchten met de klep van de Chill dicht/);
    assert.match(markup, /data-oq-action="chill-purge-stop"/);
    await tickChillPurge(1, t0 + 60_000 + 121_000);
    assert.equal(posts.at(-1), "/select/Chill 1 ontluchten/set?option=klep open");
    assert.match(renderChillView(), /Ontluchten met de klep van de Chill open/);
    // OpenQuatt finishes its purge and returns to automatic.
    state.entities.commissioningStatus = text("IDLE");
    state.entities.airPurgeActive = off;
    await tickChillPurge(1, t0 + 60_000 + 301_000);
    assert.equal(posts.at(-1), "/select/Chill 1 ontluchten/set?option=uit");
    markup = renderChillView();
    assert.match(markup, /Ontluchten klaar/);
    assert.match(markup, /Nog een keer ontluchten/);
    assert.doesNotMatch(markup, /chill-flow-start/);  // first the pressure check
    toggleChillCommissioningCheck(1, 0, "after");
    assert.match(renderChillView(), /data-oq-action="chill-flow-start"/);

    // A refusal that waiting will not fix ends it and takes OpenQuatt out of service mode.
    await startChillPurge(1, t0);
    state.entities.chillTelemetry1 = text('{"pg":2}');
    await tickChillPurge(1, t0 + 2000);
    state.entities.commissioningStatus = text("REFUSED: CM Override must be Auto");
    posts.length = 0;
    await tickChillPurge(1, t0 + 4000);
    assert.match(renderChillView(), /Ontluchten lukte niet: OpenQuatt kon het ontluchten niet starten/);
    assert.deepEqual(posts, ["/select/Chill 1 ontluchten/set?option=uit", "/button/Air Purge Abort/press", "/button/CM100 Stop/press"]);
  } finally {
    globalThis.fetch = originalFetch;
  }
});

test("Aan/Uit returns to the mode the firmware remembers, shared with the button on the controller", async () => {
  const posts = [];
  const originalFetch = globalThis.fetch;
  globalThis.fetch = async (url, options = {}) => {
    const path = decodeURIComponent(String(url));
    if (options.method === "POST" && /^\/select\//.test(path)) posts.push(path);
    return { ok: true, status: 200, json: async () => ({}), text: async () => "", headers: { get: () => null } };
  };
  try {
    state.entities.chillManualMode1 = text("uit");
    state.entities.chillLastMode1 = text("verwarmen");
    handleViewAction("chill-power", { dataset: { chillSlot: "1" } }, { preventDefault() {} });
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.match(posts.at(-1), /^\/select\/Chill 1 handmatige modus\/set\?option=verwarmen$/);

    // Older firmware without the entity: this page's memory, else auto.
    delete state.entities.chillLastMode1;
    state.chillLastMode = {};
    state.entities.chillManualMode1 = text("uit");
    handleViewAction("chill-power", { dataset: { chillSlot: "1" } }, { preventDefault() {} });
    await new Promise((resolve) => setTimeout(resolve, 0));
    assert.match(posts.at(-1), /option=auto$/);
  } finally {
    globalThis.fetch = originalFetch;
  }
});
