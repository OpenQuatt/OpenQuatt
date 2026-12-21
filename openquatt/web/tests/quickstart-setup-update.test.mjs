import assert from "node:assert/strict";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { fileURLToPath, pathToFileURL } from "node:url";
import { build } from "esbuild";

globalThis.__OQ_PREVIEW__ = false;
const storage = new Map();
globalThis.window = {
  clearTimeout,
  location: { pathname: "/" },
  localStorage: {
    getItem: () => null,
  },
  sessionStorage: {
    getItem: (key) => storage.get(key) ?? null,
    removeItem: (key) => storage.delete(key),
    setItem: (key, value) => storage.set(key, String(value)),
  },
  setTimeout,
};

const {
  clearQuickStartSetupInstall,
  getStoredQuickStartSetupInstall,
  hasCompletedQuickStartSetupInstallFor,
  restoreStoredQuickStartSetupInstall,
  state,
  storeQuickStartSetupInstall,
} = await import("../js/src/core/state.js");
const {
  getFirmwareBuildSwitchModel,
  getFirmwareTopologySwitchModel,
  getFirmwareProgressModel,
  getFirmwareTestTargetModel,
  hasKnownFirmwareTargetVersion,
  isFirmwareInstallCompletionConfirmed,
  isQuickStartSetupInstallCompletionConfirmed,
  pollFirmwareUpdateState,
  reconcileStoredQuickStartSetupInstall,
  isQuickStartSetupFirmwareCurrent,
} = await import("../js/src/features/firmware-update.js");
const quickStartBundle = await build({
  bundle: true,
  define: { __OQ_PREVIEW__: "false" },
  format: "esm",
  platform: "node",
  stdin: {
    contents: `
      export { getHeaderRenderSignature } from "../js/src/features/header-status.js";
      export { renderQuickStartModal, renderSetupWorkspace } from "../js/src/features/quickstart.js";
      export { confirmQuickStartSetup } from "../js/src/features/quickstart-ui-actions.js";
      export { installQuickStartSetupSwitch, keepCurrentQuickStartSetup } from "../js/src/features/firmware-actions.js";
      export { getQuickStartStepHydrationKeys } from "../js/src/features/quickstart-actions.js";
      export { state } from "../js/src/core/state.js";
    `,
    loader: "js",
    resolveDir: fileURLToPath(new URL(".", import.meta.url)),
  },
  plugins: [{
    name: "quickstart-test-assets",
    setup(pluginBuild) {
      pluginBuild.onResolve({ filter: /^virtual:embedded-assets$/ }, () => ({
        path: "embedded-assets",
        namespace: "quickstart-test-assets",
      }));
      pluginBuild.onLoad({ filter: /.*/, namespace: "quickstart-test-assets" }, () => ({
        contents: 'export const HP_GENERATION_IMAGE_V1 = ""; export const HP_GENERATION_IMAGE_V2 = ""; export const LOGO_MARKUP = "";',
        loader: "js",
      }));
    },
  }],
  write: false,
});
const quickStartBundleDirectory = await mkdtemp(join(tmpdir(), "openquatt-quickstart-test-"));
const quickStartBundlePath = join(quickStartBundleDirectory, "quickstart.mjs");
let quickStartModule;
try {
  await writeFile(quickStartBundlePath, quickStartBundle.outputFiles[0].text);
  quickStartModule = await import(pathToFileURL(quickStartBundlePath).href);
} finally {
  await rm(quickStartBundleDirectory, { force: true, recursive: true });
}
const {
  getHeaderRenderSignature,
  confirmQuickStartSetup,
  installQuickStartSetupSwitch,
  keepCurrentQuickStartSetup,
  getQuickStartStepHydrationKeys,
  renderQuickStartModal,
  renderSetupWorkspace,
  state: quickStartState,
} = quickStartModule;

test("Quick Start requests the compressor tables and minima for the quiet-hours sliders", () => {
  const keys = getQuickStartStepHydrationKeys("silent");
  for (const unit of ["hp1", "hp2"]) {
    assert.ok(keys.includes(`${unit}AutomaticFrequencies`));
    assert.ok(keys.includes(`${unit}MinimumHeatingHz`));
    assert.ok(keys.includes(`${unit}MinimumCoolingHz`));
  }
});

function textEntity(value) {
  return { state: value, value };
}

function resetSetupState(targetState = state) {
  targetState.entities = {
    firmwareUpdate: {
      current_version: "v0.48.0",
      latest_version: "v0.48.0",
      release_url: "https://github.com/OpenQuatt/OpenQuatt/releases/tag/v0.48.0",
      state: "up_to_date",
      title: "Heatpump Controller Q Single",
    },
    firmwareUpdateChannel: { ...textEntity("main"), option: ["main", "dev"] },
    firmwareUpdateProgress: textEntity(0),
    firmwareUpdateStatus: textEntity("Idle"),
    firmwareUpdateTarget: {
      ...textEntity("current build"),
      option: ["current build", "alternate topology"],
    },
    hardwareProfileText: textEntity("heatpump_controller_q"),
    installFirmwareUpdateTarget: textEntity(""),
    installationTopology: textEntity("single"),
    projectVersionText: textEntity("v0.48.0"),
    releaseChannelText: textEntity("main"),
    setupComplete: textEntity(false),
  };
  targetState.currentStep = "setup";
  targetState.quickStartSetupDraft = "";
  targetState.quickStartSetupConfirmation = "";
  targetState.quickStartSetupUpdateComplete = false;
  targetState.quickStartModalMode = "wizard";
  targetState.quickStartModalOpen = true;
  targetState.complete = false;
  targetState.loadingEntities = false;
  targetState.updateInstallBusy = false;
  targetState.updateInstallMode = "";
  targetState.updateInstallPhaseHint = "";
  targetState.updateInstallProgressHint = Number.NaN;
  targetState.updateInstallStatusPollObserved = false;
  targetState.updateInstallSuccessfulPhaseObserved = false;
  targetState.updateInstallResumedAfterReload = false;
  targetState.updateInstallTargetTopology = "";
  targetState.updateInstallTargetVersion = "";
  targetState.ota = { on: false, ok: 0, id: null, wait: false, base: null };
  targetState.controlError = "";
  targetState.controlNotice = "";
}

test("de actuele main-versie en configuratie hebben geen OTA nodig", () => {
  resetSetupState();
  storage.clear();

  const model = getFirmwareBuildSwitchModel("single");
  assert.equal(model.targetOption, "current build");
  assert.equal(model.canSwitch, false);
  assert.equal(model.canInstall, true);
  assert.equal(hasKnownFirmwareTargetVersion(), true);
  assert.equal(isQuickStartSetupFirmwareCurrent(model), true);

  delete state.entities.firmwareUpdate.latest_version;
  state.entities.firmwareUpdate.value = "v0.48.0";
  state.entities.firmwareUpdate.state = "NO UPDATE";
  assert.equal(hasKnownFirmwareTargetVersion(), true);
  assert.equal(isQuickStartSetupFirmwareCurrent(model), true);

  const changedModel = getFirmwareBuildSwitchModel("duo");
  assert.equal(changedModel.targetOption, "alternate topology");
  assert.equal(changedModel.canSwitch, true);
  assert.equal(changedModel.canInstall, true);
  assert.equal(isQuickStartSetupFirmwareCurrent(changedModel), false);

  state.entities.firmwareUpdate.latest_version = "v0.49.0";
  assert.equal(isQuickStartSetupFirmwareCurrent(model), false);

  state.entities.firmwareUpdate.latest_version = "v0.48.0";
  state.entities.releaseChannelText = textEntity("dev");
  assert.equal(isQuickStartSetupFirmwareCurrent(model), false);

  resetSetupState();
  delete state.entities.installFirmwareUpdateTarget;
  assert.equal(getFirmwareBuildSwitchModel("single").canInstall, false);

  resetSetupState();
  delete state.entities.firmwareUpdateChannel;
  assert.equal(getFirmwareBuildSwitchModel("single").canInstall, false);
});

function displayedSelection() {
  return renderSetupWorkspace().match(/data-oq-quickstart-setup-confirm="([^"]*)"/)[1];
}

const topologyOnly = ["current build", "alternate topology"];

test("Quick Start en PR-firmware gebruiken alleen de opstelling", () => {
  for (const topology of ["single", "duo"]) {
    resetSetupState();
    state.entities.installationTopology = textEntity(topology);
    state.entities.firmwareUpdateTarget = { ...textEntity("current build"), options: topologyOnly };
    const other = topology === "single" ? "duo" : "single";
    assert.equal(getFirmwareTestTargetModel().artifactName, `openquatt-heatpump-controller-q-${topology}`);
    assert.equal(getFirmwareBuildSwitchModel(topology).targetOption, "current build");
    assert.equal(getFirmwareTopologySwitchModel().targetTopology, other);
    assert.equal(getFirmwareTopologySwitchModel().canSwitch, true);
    resetSetupState(quickStartState);
    quickStartState.entities = state.entities;
    const html = renderSetupWorkspace();
    assert.deepEqual([...html.matchAll(/data-setup-target="([^"]+)"/g)].map((match) => match[1]), ["single", "duo"]);
    assert.doesNotMatch(html, /Wi-Fi|Ethernet/);
    state.entities.firmwareUpdateTarget.options = ["current build"];
    assert.equal(getFirmwareTopologySwitchModel().canSwitch, false);
    assert.equal(getFirmwareBuildSwitchModel(other).canInstall, false);
  }
});

test("de eerste firmwaregegevens verversen alleen de geopende configuratiestap", () => {
  resetSetupState(quickStartState);
  const target = quickStartState.entities.firmwareUpdateTarget;
  delete target.option;
  const before = getHeaderRenderSignature();
  target.option = topologyOnly;
  assert.notEqual(getHeaderRenderSignature(), before);
  quickStartState.complete = true;
  const overview = getHeaderRenderSignature();
  delete target.option;
  assert.equal(getHeaderRenderSignature(), overview);
});

test("de bevestiging blijft geldig bij een netwerkwissel, maar vervalt bij een andere opstelling of actie", () => {
  resetSetupState(quickStartState);
  const entities = quickStartState.entities;
  const before = displayedSelection();
  confirmQuickStartSetup(before);
  for (const connection of ["Automatic", "WiFi", "Ethernet"]) {
    entities.preferredConnection = textEntity(connection);
    entities.connectionText = textEntity(connection === "Ethernet" ? "eth" : "wifi");
    assert.equal(displayedSelection(), before);
    assert.equal(quickStartState.quickStartSetupConfirmation, before);
  }
  entities.firmwareUpdate.latest_version = "v0.49.0";
  assert.notEqual(displayedSelection(), before);
  assert.equal(quickStartState.quickStartSetupConfirmation, "");
  const check = displayedSelection();
  quickStartState.quickStartSetupDraft = "duo";
  confirmQuickStartSetup(check);
  assert.equal(quickStartState.quickStartSetupConfirmation, "");
  confirmQuickStartSetup(displayedSelection());
  entities.firmwareUpdateTarget.option = ["current build"];
  assert.equal(displayedSelection(), "");
  assert.equal(quickStartState.quickStartSetupConfirmation, "");
});

test("een wijziging tussen bevestigen en de doelcontrole stopt Quick Start vóór de eerste write", async (t) => {
  resetSetupState(quickStartState);
  const calls = [];
  t.mock.method(globalThis, "fetch", async (path) => {
    calls.push(path);
    return { ok: false, status: 503 };
  });
  quickStartState.entities.firmwareUpdateTarget.option = topologyOnly;
  confirmQuickStartSetup(displayedSelection());
  const pending = installQuickStartSetupSwitch();
  quickStartState.entities.installationTopology = textEntity("duo");
  await pending;
  assert.deepEqual(calls, []);
  assert.equal(quickStartState.quickStartSetupUpdateComplete, false);
  assert.equal(quickStartState.updateInstallBusy, false);
});

test("Quick Start gebruikt alleen een volledige doelcontrole uit dezelfde poging", async (t) => {
  let attempt, scenario;
  t.mock.method(window, "setTimeout", (fn, ms) => {
    if (ms !== 900 && ms !== 1200) return setTimeout(fn, ms);
    attempt += 1;
    queueMicrotask(fn);
    return 0;
  });
  t.mock.method(globalThis, "fetch", async () => {
    const entities = {
      firmwareUpdate: { ...state.entities.firmwareUpdate, manifest_revision: 8 },
      firmwareUpdateChannel: textEntity("main"),
      firmwareUpdateTarget: textEntity("current build"),
      weatherEnabled: textEntity(scenario === "weather"),
    };
    if (scenario === "retry" && attempt === 1) return new Response(null, { status: 503 });
    if (scenario === "retry" && attempt <= 4) {
      delete entities[["firmwareUpdateTarget", "firmwareUpdateChannel", "firmwareUpdate"][attempt - 2]];
    }
    if (scenario === "weather" && attempt <= 25) delete entities.firmwareUpdateChannel;
    if (scenario === "timeout") delete entities.firmwareUpdateTarget;
    if (scenario === "channel" || scenario === "target") {
      delete entities.firmwareUpdate;
      if (scenario === "channel") entities.firmwareUpdateChannel = textEntity("dev");
      else entities.firmwareUpdateTarget = textEntity("alternate topology");
    }
    return Response.json({ entities });
  });

  for (const [mode, ready, polls] of [
    ["retry", true, 5], ["weather", true, 26], ["timeout", false, 25],
    ["channel", false, 1], ["target", false, 1],
  ]) {
    resetSetupState();
    attempt = 0;
    scenario = mode;
    const result = await pollFirmwareUpdateState({ expectedTarget: "current build", afterCheckRevision: "7" });
    assert.equal(result, ready, mode);
    assert.equal(attempt, polls, mode);
  }
});

test("Quick Start controleert het teruggelezen doel en verwerkt een dubbele klik maar één keer", async (t) => {
  const writes = [];
  let reply, baseline;
  t.mock.method(window, "setTimeout", (fn, ms) => setTimeout(fn, [900, 1100, 1200].includes(ms) ? 0 : ms));
  t.mock.method(globalThis, "fetch", async (path) => {
    if (path === "/openquatt/entities") return Response.json({ entities: writes.some((url) => url.includes("Target/set")) ? reply : baseline });
    writes.push(path);
    return new Response(null, { status: path.startsWith("/select/") ? 200 : 503 });
  });
  for (const change of ["none", "target", "channel", "missing", "empty", "upgrade", "topology", "stale", "no-consent", "legacy", "first-check"]) {
    storage.clear();
    resetSetupState(quickStartState);
    const entities = quickStartState.entities;
    entities.firmwareUpdateTarget.option = topologyOnly;
    entities.firmwareUpdate.title = "Heatpump Controller Q Single";
    delete entities.firmwareUpdate.latest_version;
    entities.firmwareUpdate.value = change === "upgrade" ? "v0.49.0" : "v0.48.0";
    if (change !== "legacy") entities.firmwareUpdate.manifest_revision = 7;
    baseline = structuredClone(entities);
    reply = structuredClone(entities);
    if (!["legacy", "stale"].includes(change)) reply.firmwareUpdate.manifest_revision = 8;
    if (change === "target") Object.assign(reply.firmwareUpdateTarget, textEntity("alternate topology"));
    if (change === "channel") Object.assign(reply.firmwareUpdateChannel, textEntity("dev"));
    if (change === "missing") delete reply.firmwareUpdateTarget;
    if (change === "empty") reply.firmwareUpdateTarget = {};
    if (change === "no-consent") reply.firmwareUpdate.value = "v0.49.0";
    if (change === "topology") {
      quickStartState.quickStartSetupDraft = "duo";
      Object.assign(reply.firmwareUpdateTarget, textEntity("alternate topology"));
      reply.firmwareUpdate.title = "Heatpump Controller Q Duo";
    }
    if (change === "first-check") {
      entities.firmwareUpdate.value = "";
      entities.firmwareUpdate.title = "";
      entities.firmwareUpdate.manifest_revision = 0;
    }
    writes.length = 0;
    confirmQuickStartSetup(displayedSelection());
    await Promise.all([installQuickStartSetupSwitch(), installQuickStartSetupSwitch()]);
    const option = change === "topology" ? "alternate%20topology" : "current%20build";
    const expected = [`/select/Firmware%20Update%20Target/set?option=${option}`];
    if (change === "first-check") expected.unshift("/select/Firmware%20Update%20Channel/set?option=main");
    if (change === "upgrade" || change === "topology") {
      expected.push("/button/Install%20Firmware%20Update%20Target/press");
    }
    assert.deepEqual(writes, expected, quickStartState.controlError);
    assert.equal(quickStartState.quickStartSetupUpdateComplete, ["none", "legacy", "first-check"].includes(change), change + quickStartState.controlError);
    if (!quickStartState.quickStartSetupUpdateComplete) assert.equal(quickStartState.quickStartSetupConfirmation, "", change);
    assert.equal(quickStartState.updateInstallBusy, false);
  }
  storage.clear();
});

test("Quick Start opent na eerste synchronisatie voor een factory-resetstatus", () => {
  resetSetupState(quickStartState);
  quickStartState.loadingEntities = true;
  assert.equal(renderQuickStartModal(), "");

  quickStartState.loadingEntities = false;
  const modalHtml = renderQuickStartModal();
  assert.match(modalHtml, /Rond eerst de Quick Start af/);
  assert.match(modalHtml, /data-setup-target="single"/);
  assert.doesNotMatch(modalHtml, /Eerste synchronisatie/);
});

test("Quick Start staat de expliciet bevestigde overstap van dev naar main toe", () => {
  resetSetupState();
  state.entities.firmwareUpdate.current_version = "v0.49.0";
  state.entities.firmwareUpdate.latest_version = "v0.48.0";
  state.entities.firmwareUpdate.state = "available";
  state.entities.projectVersionText = textEntity("v0.49.0");
  state.entities.releaseChannelText = textEntity("dev");

  const model = getFirmwareBuildSwitchModel("single");
  assert.equal(model.downgradeAvailable, true);
  assert.equal(model.mainChannelAvailable, true);
  assert.equal(model.canInstall, true);
});

test("Quick Start kan dezelfde actieve build zonder OTA behouden", () => {
  resetSetupState(quickStartState);
  storage.clear();
  quickStartState.entities.firmwareUpdate.current_version = "v0.49.0";
  quickStartState.entities.firmwareUpdate.latest_version = "v0.48.0";
  quickStartState.entities.firmwareUpdate.state = "available";
  quickStartState.entities.projectVersionText = textEntity("v0.49.0");
  quickStartState.entities.releaseChannelText = textEntity("dev");

  let setupHtml = renderSetupWorkspace();
  assert.match(setupHtml, /data-oq-action="keep-current-quickstart-setup"/);
  assert.match(setupHtml, /Huidige software behouden en doorgaan/);
  assert.match(setupHtml, /Stabiele main controleren\/installeren/);

  quickStartState.quickStartSetupDraft = "duo";
  setupHtml = renderSetupWorkspace();
  assert.doesNotMatch(setupHtml, /data-oq-action="keep-current-quickstart-setup"/);
});

test("een Quick Start-installatie vereist doelconfiguratie én bewezen reboot", () => {
  resetSetupState();
  state.updateInstallMode = "quickstart-setup";
  state.updateInstallTargetTopology = "single";
  state.ota = { on: true, ok: 1, id: null, wait: true, base: [3600000, "v0.48.0", 0] };
  state.updateInstallTargetVersion = "v0.48.0";

  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);
  assert.equal(isFirmwareInstallCompletionConfirmed(), false);

  state.ota.id = {};
  state.ota.wait = false;
  state.entities.firmwareUpdateStatus = textEntity("Uploading");
  state.updateInstallSuccessfulPhaseObserved = true;
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);

  state.entities.firmwareUpdateStatus = textEntity("Idle");
  state.entities.releaseChannelText = textEntity("dev");
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);

  state.entities.releaseChannelText = textEntity("main");
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), true);
  assert.equal(isFirmwareInstallCompletionConfirmed(), true);

  state.entities.installationTopology = textEntity("duo");
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);
  assert.equal(isFirmwareInstallCompletionConfirmed(), false);
});

test("de wizard bewaart een lopende en afgeronde Quick Start-update in de sessie", () => {
  storage.clear();
  const pending = {
    status: "pending",
    targetTopology: "duo",
    targetChannel: "main",
    targetVersion: "v0.49.0",
    startedAt: 1234,
  };
  storeQuickStartSetupInstall(pending);
  assert.deepEqual(getStoredQuickStartSetupInstall(), pending);

  resetSetupState();
  restoreStoredQuickStartSetupInstall();
  assert.equal(state.updateInstallMode, "quickstart-setup");
  assert.equal(state.updateInstallTargetTopology, "duo");
  assert.equal(state.updateInstallResumedAfterReload, true);

  storeQuickStartSetupInstall({ ...pending, status: "complete" });
  assert.equal(getStoredQuickStartSetupInstall().status, "complete");
  assert.equal(hasCompletedQuickStartSetupInstallFor("duo"), true);
  assert.equal(hasCompletedQuickStartSetupInstallFor("single"), false);

  storeQuickStartSetupInstall({
    ...pending,
    status: "skipped",
    targetChannel: "current",
    targetVersion: "v0.50.0",
  });
  assert.equal(getStoredQuickStartSetupInstall().status, "skipped");
  assert.equal(getStoredQuickStartSetupInstall().targetChannel, "current");
  assert.equal(hasCompletedQuickStartSetupInstallFor("duo"), true);
  resetSetupState();
  restoreStoredQuickStartSetupInstall();
  assert.equal(state.updateInstallMode, "");

  clearQuickStartSetupInstall();
  assert.equal(getStoredQuickStartSetupInstall(), null);

  storage.set("oq-quickstart-setup-install", JSON.stringify({
    ...pending,
    targetChannel: undefined,
  }));
  assert.equal(getStoredQuickStartSetupInstall(), null);
});

test("een hervatte update vereist een waargenomen succesvolle OTA-fase", () => {
  resetSetupState();
  state.updateInstallMode = "quickstart-setup";
  state.updateInstallTargetTopology = "single";
  state.updateInstallTargetVersion = "v0.48.0";
  state.updateInstallResumedAfterReload = true;

  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);
  state.updateInstallSuccessfulPhaseObserved = true;
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), true);

  state.updateInstallTargetVersion = "v0.49.0";
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);
});

test("een hervatte update accepteert een duurzame overgang naar het OTA-doel", () => {
  resetSetupState();
  storage.clear();
  storeQuickStartSetupInstall({
    status: "pending",
    targetTopology: "single",
    targetChannel: "main",
    targetVersion: "v0.48.0",
    startedAt: Date.now(),
    sourceTopology: "single",
    sourceChannel: "dev",
    sourceVersion: "v0.48.0",
  });
  restoreStoredQuickStartSetupInstall();

  state.entities.releaseChannelText = textEntity("dev");
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);

  state.entities.releaseChannelText = textEntity("main");
  assert.equal(state.updateInstallSuccessfulPhaseObserved, false);
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), true);
});

test("hervatten controleert de exacte doelversie onafhankelijk van de actieve interface", () => {
  resetSetupState();
  storage.clear();
  storeQuickStartSetupInstall({
    status: "pending", targetTopology: "single", targetChannel: "main",
    targetVersion: "v0.48.0", startedAt: Date.now(), sourceTopology: "single",
    sourceChannel: "main", sourceVersion: "v0.47.0",
  });
  restoreStoredQuickStartSetupInstall();
  state.entities.connectionText = textEntity("eth");
  state.entities.projectVersionText = textEntity("v0.49.0");
  assert.equal(isQuickStartSetupInstallCompletionConfirmed(), false);
  state.entities.projectVersionText = textEntity("v0.48.0");
  assert.equal(reconcileStoredQuickStartSetupInstall(), true);
  assert.equal(state.currentStep, "generation");
  storage.clear();
});

test("Quick Start blijft een lopende installatie volgen als de sessieopslag faalt", (t) => {
  const denied = () => { throw new Error("storage unavailable"); };
  for (const mode of ["write", "read", "both"]) {
    resetSetupState();
    storage.clear();
    const record = {
      status: "pending", targetTopology: "single", targetChannel: "main",
      targetVersion: "v0.49.0", startedAt: Date.now(), sourceTopology: "single",
      sourceChannel: "main", sourceVersion: "v0.48.0",
    };
    if (mode !== "read") t.mock.method(window.sessionStorage, "setItem", denied);
    storeQuickStartSetupInstall(record);
    if (mode !== "write") t.mock.method(window.sessionStorage, "getItem", denied);
    state.updateInstallMode = "quickstart-setup";
    state.updateInstallTargetTopology = record.targetTopology;
    state.updateInstallTargetVersion = record.targetVersion;
    state.entities.firmwareUpdateStatus = textEntity("Uploading");
    assert.equal(reconcileStoredQuickStartSetupInstall(), false);
    assert.equal(state.controlError, "", mode);
    assert.equal(state.updateInstallTargetVersion, record.targetVersion);
    assert.ok(getFirmwareProgressModel());
    state.entities.firmwareUpdateStatus = textEntity("Idle");
    state.ota.id = 1;
    assert.equal(reconcileStoredQuickStartSetupInstall(), false);
    state.entities.projectVersionText = textEntity(record.targetVersion);
    assert.equal(reconcileStoredQuickStartSetupInstall(), true, mode);
    assert.equal(state.currentStep, "generation");
    clearQuickStartSetupInstall();
    assert.equal(getStoredQuickStartSetupInstall(), null);
    t.mock.restoreAll();
  }
});

test("een afgebroken update of ontbrekende sessie geeft de keuze vrij zonder bevestiging", () => {
  for (const phase of ["Error", "Aborted", "Idle"]) {
    resetSetupState();
    storage.clear();
    storeQuickStartSetupInstall({
      status: "pending", targetTopology: "single", targetChannel: "main",
      targetVersion: "v0.49.0", startedAt: Date.now(),
    });
    restoreStoredQuickStartSetupInstall();
    if (phase === "Idle") storage.clear();
    state.quickStartSetupConfirmation = "expired";
    state.entities.firmwareUpdateStatus = textEntity(phase);
    assert.equal(reconcileStoredQuickStartSetupInstall(), false);
    assert.equal(state.currentStep, "setup");
    assert.equal(state.quickStartSetupConfirmation, "");
    assert.equal(getFirmwareProgressModel(), null);
    assert.ok(state.controlError);
    assert.equal(getStoredQuickStartSetupInstall(), null);
  }
});

test("een hervatte lopende update houdt de configuratiekeuze geblokkeerd", () => {
  resetSetupState();
  storage.clear();
  storeQuickStartSetupInstall({
    status: "pending",
    targetTopology: "single",
    targetChannel: "main",
    targetVersion: "v0.48.0",
    startedAt: Date.now(),
  });
  restoreStoredQuickStartSetupInstall();

  const progress = getFirmwareProgressModel();
  assert.equal(progress.phaseLabel, "Installeren");
  assert.match(progress.copy, /Single/i);
});

test("Quick Start-voortgang noemt de volledige doelbuild", () => {
  resetSetupState();
  storage.clear();
  state.updateInstallMode = "quickstart-setup";
  state.updateInstallBusy = true;
  state.updateInstallTargetTopology = "single";
  state.entities.firmwareUpdateStatus = textEntity("Starting");

  assert.match(getFirmwareProgressModel().copy, /Single/i);
});

test("de Quick Start-actie controleert current build en blokkeert vervolgstappen", async () => {
  const [actionsSource, viewSource, uiActionsSource] = await Promise.all([
    readFile(new URL("../js/src/features/firmware-actions.js", import.meta.url), "utf8"),
    readFile(new URL("../js/src/features/quickstart.js", import.meta.url), "utf8"),
    readFile(new URL("../js/src/features/quickstart-ui-actions.js", import.meta.url), "utf8"),
  ]);
  const start = actionsSource.indexOf("export async function installQuickStartSetupSwitch()");
  const end = actionsSource.indexOf("\n  export async function setFirmwareTestTextEntity", start);
  const action = actionsSource.slice(start, end);
  const installStart = actionsSource.indexOf("async function installQuickStartSetupFirmware(model)");
  const installEnd = actionsSource.indexOf("\n  export async function installQuickStartSetupSwitch()", installStart);
  const installAction = actionsSource.slice(installStart, installEnd);
  const skipStart = actionsSource.indexOf("export function keepCurrentQuickStartSetup()");
  const skipEnd = actionsSource.indexOf("\n  export async function setFirmwareTestTextEntity", skipStart);
  const skipAction = actionsSource.slice(skipStart, skipEnd);

  assert.notEqual(start, -1);
  assert.notEqual(end, -1);
  assert.notEqual(installStart, -1);
  assert.notEqual(installEnd, -1);
  assert.notEqual(skipStart, -1);
  assert.notEqual(skipEnd, -1);
  assert.doesNotMatch(action, /targetOption === "current build"/);
  assert.match(action, /await installQuickStartSetupFirmware\(model\);/);
  assert.match(viewSource, /getQuickStepTitleById\("setup"\)/);
  assert.match(viewSource, /data-oq-quickstart-setup-confirm=/);
  assert.match(viewSource, /t\("quickStart\.setupConfirmCheck"\)/);
  assert.match(viewSource, /t\("quickStart\.setupConfirmCurrent"\)/);
  assert.match(viewSource, /t\("quickStart\.setupKeepSoftware"\)/);
  assert.match(viewSource, /data-oq-action="keep-current-quickstart-setup"/);
  assert.match(viewSource, /const canKeepCurrentSoftware = model\.available/);
  assert.match(viewSource, /t\("quickStart\.setupLatestMain"\)/);
  assert.match(viewSource, /t\("quickStart\.setupPendingCheck"\)/);
  assert.doesNotMatch(viewSource, /als het kanaal, de versie of configuratie afwijkt/);
  assert.doesNotMatch(viewSource, /zet het kanaal op main/);
  assert.match(viewSource, /t\("quickStart\.setupReqOta"\)/);
  assert.match(viewSource, /t\("quickStart\.setupFirmwareCheck"\)/);
  assert.match(viewSource, /selectionAllowed \? "" : "disabled"/);
  assert.match(uiActionsSource, /isQuickStartStepSelectionAllowed\(stepId\)/);
  assert.match(uiActionsSource, /hasCompletedQuickStartSetupInstallFor\(target\)/);
  assert.match(uiActionsSource, /keepCurrentQuickStartSetup\(\)/);
  assert.match(skipAction, /t\("firmware\.setupUnconfirmed"\)/);
  assert.match(skipAction, /model\.currentTopology !== model\.targetTopology/);
  assert.match(skipAction, /isQuickStartSetupFirmwareCurrent\(model\)/);
  assert.match(skipAction, /status: "complete"/);
  assert.match(skipAction, /status: "skipped"/);
  assert.ok(
    skipAction.indexOf('status: "complete"')
      < skipAction.indexOf('status: "skipped"'),
  );
  assert.match(skipAction, /\["main", "dev"\]\.includes\(runningChannel\) \? runningChannel : "current"/);
  assert.match(skipAction, /state\.quickStartSetupUpdateComplete = true/);
  assert.doesNotMatch(skipAction, /requestFirmwareOta/);
  assert.match(actionsSource, /setQuickStartFirmwareUpdateChannelMain\(\)/);
  assert.match(actionsSource, /isFirmwareEntityAlignedWithChannel\(getFirmwareUpdateEntity\(\) \|\| \{\}, "main"\)/);
  assert.ok(
    installAction.indexOf("await setQuickStartFirmwareUpdateChannelMain()")
      < installAction.indexOf("await setFirmwareUpdateTarget(model.targetOption"),
  );
  assert.ok(
    installAction.indexOf("if (isQuickStartSetupFirmwareCurrent(model))")
      < installAction.indexOf('status: "pending"'),
  );
  assert.ok(
    installAction.indexOf("if (isQuickStartSetupFirmwareCurrent(model))")
      < installAction.indexOf("beginFirmwareOtaQuietWindow()"),
  );
  assert.match(actionsSource, /storeQuickStartSetupInstall\(/);
  assert.match(actionsSource, /targetChannel: "main"/);
  assert.match(actionsSource, /sourceChannel,/);
  assert.match(viewSource, /state\.complete === true/);
  assert.doesNotMatch(viewSource, /model\.changes \? `[\s\S]*data-oq-action="install-quickstart-setup"/);
});
