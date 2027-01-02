import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  clearTimeout,
  localStorage: { getItem: () => null },
  matchMedia: () => ({ matches: false }),
  setTimeout,
};

const { state } = await import("../js/src/core/state.js");
const { setRenderCallback } = await import("../js/src/core/render-scheduler.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");
const { installFirmwareTestUpdate, installFirmwareUpdate, triggerFirmwareUpdateCheck, handleFirmwareAction, hydrateFirmwareUpdateModal, scheduleFirmwareTestPrTitleLookup } = await import("../js/src/features/firmware-actions.js");
const {
  getFirmwareModalCopy,
  compareFirmwareVersions,
  hasInstalledFirmwareLatestVersion,
  hasInstalledFirmwareTargetVersion,
  isFirmwareChannelTransition,
  isFirmwareInstallSettled,
  getFirmwareProgressModel,
  getFirmwareTestAssetUrls,
  getFirmwareUpdateVersions,
  getUpdateStatus,
  isFirmwareDowngradeAvailable,
  isFirmwareInstallCompletionConfirmed,
  isFirmwareUpdateAvailable,
  isFirmwareUpdateJustCompleted,
  pollFirmwareUpdateState,
  primeFirmwareInstallProgressHints,
  renderFirmwareTestSection,
  renderUpdateModal,
} = await import("../js/src/features/firmware-update.js");

function setDevToMainDowngradeState() {
  state.drafts = {};
  state.entities = {
    firmwareUpdate: {
      state: "UPDATE AVAILABLE",
      value: "v0.47.0",
      current_version: "v0.48.0-dev.696+86f5997",
      latest_version: "v0.47.0",
      release_url: "https://github.com/OpenQuatt/OpenQuatt/releases/tag/v0.47.0",
    },
    firmwareUpdateChannel: { state: "main", value: "main", option: ["main", "dev"] },
    installFirmwareUpdateTarget: { state: "" },
    projectVersionText: { state: "v0.48.0-dev.696+86f5997", value: "v0.48.0-dev.696+86f5997" },
    releaseChannelText: { state: "dev", value: "dev" },
  };
  state.updateCheckBusy = false;
  state.updateInstallBusy = false;
  state.updateInstallCompleted = false;
  state.updateInstallCompletedVersion = "";
  state.updateInstallMode = "";
  state.updateInstallTargetVersion = "";
  state.updateInstallPhaseHint = "";
  state.updateInstallProgressHint = Number.NaN;
  state.updateInstallStatusPollObserved = false;
  state.firmwareDowngradeConfirmedVersion = "";
  state.updateModalOpen = true;
}

function setPrToDevState() {
  state.drafts = {};
  state.entities = {
    firmwareUpdate: {
      state: "UPDATE AVAILABLE",
      value: "v0.49.0-dev.740+2f65a08",
      current_version: "v0.49.0-pr.555.1321+222bde1",
      latest_version: "v0.49.0-dev.740+2f65a08",
      release_url: "https://github.com/OpenQuatt/OpenQuatt/releases/tag/dev-latest",
    },
    firmwareUpdateChannel: { state: "dev", value: "dev", option: ["main", "dev"] },
    projectVersionText: { state: "v0.49.0-pr.555.1321+222bde1", value: "v0.49.0-pr.555.1321+222bde1" },
    releaseChannelText: { state: "dev", value: "dev" },
  };
  state.updateCheckBusy = false;
  state.updateInstallBusy = false;
  state.updateInstallCompleted = false;
  state.updateInstallCompletedVersion = "";
  state.updateInstallMode = "";
  state.updateInstallTargetVersion = "";
  state.updateInstallPhaseHint = "";
  state.updateInstallProgressHint = Number.NaN;
  state.updateInstallStatusPollObserved = false;
  state.firmwareDowngradeConfirmedVersion = "";
  state.updateModalOpen = true;
}

test("PR firmware uses deterministic release URLs without the GitHub REST API", () => {
  const target = {
    available: true,
    label: "Heatpump Controller Q Duo",
    artifactName: "openquatt-heatpump-controller-q-duo",
    otaFileName: "openquatt-heatpump-controller-q-duo.firmware.ota.bin",
    manifestFileName: "openquatt-heatpump-controller-q-duo-ota.manifest.json",
  };

  assert.deepEqual(getFirmwareTestAssetUrls(395, target), {
    otaUrl: "https://github.com/OpenQuatt/OpenQuatt/releases/download/pr-395/openquatt-heatpump-controller-q-duo.firmware.ota.bin",
    md5Url: "https://github.com/OpenQuatt/OpenQuatt/releases/download/pr-395/openquatt-heatpump-controller-q-duo.firmware.ota.bin.md5",
    manifestUrl: "https://github.com/OpenQuatt/OpenQuatt/releases/download/pr-395/openquatt-heatpump-controller-q-duo-ota.manifest.json",
    manifestFileName: "openquatt-heatpump-controller-q-duo-ota.manifest.json",
    label: "PR 395 · Heatpump Controller Q Duo",
  });
  assert.equal(getFirmwareTestAssetUrls("395/../../dev-latest", target), null);
});

test("opening the PR test panel prefills and confirms only an installed PR build", (t) => {
  const originalFetch = globalThis.fetch;
  const originalState = { ...state };
  t.after(() => {
    globalThis.fetch = originalFetch;
    Object.assign(state, originalState);
    setRenderCallback(null);
  });
  setRenderCallback(() => {});
  globalThis.fetch = async () => ({ ok: true, json: async () => ({ title: "Installed PR", labels: [{ name: "test-firmware" }] }) });

  setPrToDevState();
  state.updateTestFirmwareOpen = false;
  state.updateTestFirmwarePr = "";
  state.updateTestFirmwareConfirmed = false;
  handleFirmwareAction("toggle-firmware-test");

  assert.equal(state.updateTestFirmwarePr, "555");
  assert.equal(state.updateTestFirmwareConfirmed, true);

  handleFirmwareAction("toggle-firmware-test");
  state.entities.projectVersionText = { state: "v0.49.0-dev.740+2f65a08", value: "v0.49.0-dev.740+2f65a08" };
  state.entities.firmwareUpdate.current_version = "v0.49.0-dev.740+2f65a08";
  handleFirmwareAction("toggle-firmware-test");

  assert.equal(state.updateTestFirmwarePr, "");
  assert.equal(state.updateTestFirmwareConfirmed, false);
});

test("opening an installed PR looks up and safely renders its title", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalDocument = globalThis.document;
  const originalState = { ...state };
  const titleElement = { textContent: "Loading PR title…" };
  t.after(() => {
    globalThis.fetch = originalFetch;
    globalThis.document = originalDocument;
    Object.assign(state, originalState);
    setRenderCallback(null);
  });
  setPrToDevState();
  state.updateTestFirmwareOpen = false;
  globalThis.document = {
    querySelector: (selector) => selector === '[data-oq-firmware-test-pr-title="true"]' ? titleElement : null,
  };
  const requests = [];
  globalThis.fetch = async (url) => {
    requests.push(String(url));
    return { ok: true, json: async () => ({ title: "Fix heating <safety>", labels: [{ name: "test-firmware" }] }) };
  };
  let rendered = "";
  let renderCount = 0;
  setRenderCallback(() => {
    renderCount += 1;
    rendered = renderFirmwareTestSection();
  });

  handleFirmwareAction("toggle-firmware-test");
  assert.deepEqual(requests, ["https://api.github.com/repos/OpenQuatt/OpenQuatt/pulls/555"]);
  const renderCountAfterOpening = renderCount;
  await new Promise((resolve) => setImmediate(resolve));

  assert.equal(state.updateTestFirmwarePrTitle, "Fix heating <safety>");
  assert.equal(titleElement.textContent, "Fix heating <safety>");
  assert.equal(renderCount, renderCountAfterOpening);
  rendered = renderFirmwareTestSection();
  assert.match(rendered, /Fix heating &lt;safety&gt;/);
  assert.doesNotMatch(rendered, /Fix heating <safety>/);
});

test("PR title lookup hides titles without the exact test-firmware label", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalDocument = globalThis.document;
  const originalState = { ...state };
  const titleElement = { textContent: "Loading PR title…" };
  t.after(() => {
    globalThis.fetch = originalFetch;
    globalThis.document = originalDocument;
    Object.assign(state, originalState);
    setRenderCallback(null);
  });
  setPrToDevState();
  state.updateTestFirmwareOpen = true;
  state.updateTestFirmwarePr = "679";
  globalThis.document = {
    querySelector: (selector) => selector === '[data-oq-firmware-test-pr-title="true"]' ? titleElement : null,
  };
  globalThis.fetch = async () => ({ ok: true, json: async () => ({ title: "Unlabelled PR title", labels: [] }) });

  scheduleFirmwareTestPrTitleLookup("679", { debounce: false });
  await new Promise((resolve) => setImmediate(resolve));

  assert.equal(state.updateTestFirmwarePrTitle, "");
  assert.equal(state.updateTestFirmwarePrTitleStatus, "");
  assert.equal(titleElement.textContent, "");
});

test("manual PR title lookup is debounced without changing confirmation state", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalState = { ...state };
  t.after(() => {
    globalThis.fetch = originalFetch;
    Object.assign(state, originalState);
    setRenderCallback(null);
  });
  setPrToDevState();
  state.updateTestFirmwareOpen = true;
  state.updateTestFirmwareConfirmed = true;
  setRenderCallback(() => {});
  const requests = [];
  globalThis.fetch = async (url) => {
    requests.push(String(url));
    return { ok: true, json: async () => ({ title: "Manual PR title", labels: [{ name: "test-firmware" }] }) };
  };
  state.updateTestFirmwarePr = "678";
  state.updateTestFirmwareConfirmed = false;
  scheduleFirmwareTestPrTitleLookup("678");

  assert.equal(state.updateTestFirmwareConfirmed, false);
  assert.equal(state.updateTestFirmwarePrTitleStatus, "loading");
  assert.deepEqual(requests, []);
  await new Promise((resolve) => setTimeout(resolve, 300));

  assert.deepEqual(requests, ["https://api.github.com/repos/OpenQuatt/OpenQuatt/pulls/678"]);
  assert.equal(state.updateTestFirmwarePrTitle, "Manual PR title");
});

test("PR title lookup failures show a localized status without affecting confirmation or OTA URLs", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalDocument = globalThis.document;
  const originalState = { ...state };
  const originalLocale = getLocale();
  const titleElement = { textContent: "" };
  t.after(() => {
    globalThis.fetch = originalFetch;
    globalThis.document = originalDocument;
    Object.assign(state, originalState);
    setLocale(originalLocale);
    setRenderCallback(null);
  });
  setPrToDevState();
  state.updateTestFirmwareOpen = true;
  state.updateTestFirmwarePr = "654";
  state.updateTestFirmwareConfirmed = true;
  setLocale("en");
  let rendered = "";
  setRenderCallback(() => { rendered = renderFirmwareTestSection(); });
  globalThis.document = {
    querySelector: (selector) => selector === '[data-oq-firmware-test-pr-title="true"]' ? titleElement : null,
  };
  let shouldReject = false;
  globalThis.fetch = async () => {
    if (shouldReject) {
      throw new Error("offline");
    }
    return { ok: false, status: 403 };
  };

  scheduleFirmwareTestPrTitleLookup("654", { debounce: false });
  assert.equal(state.updateTestFirmwarePrTitleStatus, "loading");
  await new Promise((resolve) => setImmediate(resolve));

  assert.equal(state.updateTestFirmwarePrTitleStatus, "unavailable");
  assert.equal(state.updateTestFirmwareConfirmed, true);
  assert.equal(titleElement.textContent, "PR title unavailable.");
  assert.equal(getFirmwareTestAssetUrls("654", { available: true, label: "Target", artifactName: "target", otaFileName: "target.bin", manifestFileName: "target.manifest.json" }).otaUrl, "https://github.com/OpenQuatt/OpenQuatt/releases/download/pr-654/target.bin");

  shouldReject = true;
  state.updateTestFirmwarePr = "655";
  scheduleFirmwareTestPrTitleLookup("655", { debounce: false });
  await new Promise((resolve) => setImmediate(resolve));
  assert.equal(state.updateTestFirmwarePrTitleStatus, "unavailable");
  assert.equal(state.updateTestFirmwareConfirmed, true);

  setLocale("nl");
  rendered = renderFirmwareTestSection();
  assert.match(rendered, /PR-titel niet beschikbaar\./);
});

test("invalid and stale PR title responses are ignored", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalState = { ...state };
  t.after(() => {
    globalThis.fetch = originalFetch;
    Object.assign(state, originalState);
    setRenderCallback(null);
  });
  setPrToDevState();
  state.updateTestFirmwareOpen = true;
  const pending = [];
  globalThis.fetch = (url) => new Promise((resolve) => pending.push({ url: String(url), resolve }));

  scheduleFirmwareTestPrTitleLookup("not-a-pr", { debounce: false });
  assert.deepEqual(pending, []);
  assert.equal(state.updateTestFirmwarePrTitleStatus, "");

  state.updateTestFirmwarePr = "100";
  scheduleFirmwareTestPrTitleLookup("100", { debounce: false });
  state.updateTestFirmwarePr = "200";
  scheduleFirmwareTestPrTitleLookup("200", { debounce: false });
  pending[1].resolve({ ok: true, json: async () => ({ title: "Current PR title", labels: [{ name: "test-firmware" }] }) });
  await new Promise((resolve) => setImmediate(resolve));
  pending[0].resolve({ ok: true, json: async () => ({ title: "Stale PR title", labels: [{ name: "test-firmware" }] }) });
  await new Promise((resolve) => setImmediate(resolve));

  assert.equal(state.updateTestFirmwarePrTitle, "Current PR title");
  assert.equal(state.updateTestFirmwarePrTitleStatus, "ready");

  state.updateTestFirmwarePr = "300";
  scheduleFirmwareTestPrTitleLookup("300", { debounce: false });
  handleFirmwareAction("toggle-firmware-test");
  pending[2].resolve({ ok: true, json: async () => ({ title: "Title after close", labels: [{ name: "test-firmware" }] }) });
  await new Promise((resolve) => setImmediate(resolve));

  assert.equal(state.updateTestFirmwarePrTitle, "");
  assert.equal(state.updateTestFirmwarePrTitleStatus, "");
});

test("PR test firmware can return to the dev channel", () => {
  setPrToDevState();

  assert.equal(isFirmwareUpdateAvailable(), true);
  assert.deepEqual(getFirmwareUpdateVersions(), {
    current: "v0.49.0-pr.555.1321+222bde1",
    latest: "v0.49.0-dev.740+2f65a08",
  });
  assert.equal(getUpdateStatus(), "Beschikbaar");
  assert.match(getFirmwareModalCopy(), /Dev-firmware kan de PR-testfirmware vervangen/);

  const modal = renderUpdateModal();
  const installButton = modal.match(/<button class="oq-helper-button[^"]*" type="button" data-oq-action="install-firmware-update"[^>]*>/)?.[0] || "";
  assert.doesNotMatch(installButton, /disabled/);
});

function setMainToDevState(target = "v0.49.1-dev.780+abcdef0") {
  setPrToDevState();
  state.entities.projectVersionText = { state: "v0.49.1" };
  state.entities.releaseChannelText = { state: "main" };
  Object.assign(state.entities.firmwareUpdate, {
    state: "NO UPDATE",
    current_version: "v0.49.1",
    latest_version: target,
    value: target,
  });
}

test("main to dev remains available regardless of semantic version ordering", () => {
  for (const target of ["v0.49.1-dev.780+abcdef0", "v0.50.0-dev.1+abcdef0", "v0.48.0-dev.1+abcdef0"]) {
    setMainToDevState(target);
    assert.equal(isFirmwareChannelTransition(), true);
    assert.equal(isFirmwareUpdateAvailable(), true);
    assert.equal(getUpdateStatus(), "Beschikbaar");
    assert.equal(getFirmwareUpdateVersions().latest, target);
    assert.equal(hasInstalledFirmwareLatestVersion(), false);
    assert.match(getFirmwareModalCopy(), /Dev-firmware kan de huidige main-firmware vervangen/);
    const button = renderUpdateModal().match(/<button[^>]*data-oq-action="install-firmware-update"[^>]*>/)?.[0];
    assert.ok(button);
    assert.doesNotMatch(button, /disabled/);
  }
  assert.equal(compareFirmwareVersions("v0.49.1", "v0.49.1-dev.780"), 1);
});

test("channel transition requires the selected dev channel and a known dev target", () => {
  for (const target of ["", "onbekend", "v0.49.1"]) {
    setMainToDevState(target);
    assert.equal(isFirmwareChannelTransition(), false);
    assert.equal(isFirmwareUpdateAvailable(), false);
  }
  setMainToDevState();
  state.entities.firmwareUpdateChannel = { state: "main" };
  assert.equal(isFirmwareChannelTransition(), false);
  assert.equal(isFirmwareUpdateAvailable(), false);

  setMainToDevState();
  delete state.entities.releaseChannelText;
  assert.equal(isFirmwareChannelTransition(), false);
  assert.equal(isFirmwareUpdateAvailable(), false);

  setMainToDevState();
  state.entities.projectVersionText = { state: "onbekend" };
  assert.equal(isFirmwareChannelTransition(), false);
});

test("same-channel updates retain ordinary version ordering", () => {
  setMainToDevState();
  state.entities.projectVersionText = { state: "v0.49.1-dev.779" };
  state.entities.releaseChannelText = { state: "dev" };
  assert.equal(isFirmwareChannelTransition(), false);
  assert.equal(isFirmwareUpdateAvailable(), true);

  setMainToDevState("v0.49.1");
  state.entities.firmwareUpdateChannel = { state: "main" };
  state.entities.firmwareUpdate.release_url = "https://github.com/OpenQuatt/OpenQuatt/releases/tag/v0.49.1";
  assert.equal(isFirmwareUpdateAvailable(), false);
  assert.equal(getUpdateStatus(), "Actueel");
  assert.equal(getFirmwareUpdateVersions().latest, "—");
});

test("channel-switch completion fails closed until the exact dev build and channel are reported", () => {
  for (const setup of [setMainToDevState, setPrToDevState]) {
    setup();
    const target = state.entities.firmwareUpdate.latest_version;
    state.updateInstallMode = "channel-switch";
    state.updateInstallBusy = true;
    state.updateInstallTargetVersion = target;
    assert.equal(hasInstalledFirmwareTargetVersion(), false);
    assert.equal(hasInstalledFirmwareLatestVersion(), false);
    assert.equal(isFirmwareInstallSettled(), false);
    assert.equal(isFirmwareInstallCompletionConfirmed(), false);

    // New channel alone, stale/wrong version, or a different build hash is not success.
    state.entities.releaseChannelText = { state: "dev" };
    for (const version of ["onbekend", "v0.50.0", "v0.50.0-dev.999", target.replace(/\+.*$/, "+other")]) {
      state.entities.projectVersionText = { state: version };
      assert.equal(isFirmwareInstallCompletionConfirmed(), false);
    }
    state.entities.projectVersionText = { state: target };
    for (const channel of ["main", "onbekend", ""]) {
      state.entities.releaseChannelText = { state: channel };
      assert.equal(isFirmwareInstallCompletionConfirmed(), false);
    }
    state.entities.releaseChannelText = { state: "dev" };
    // Cached pre-reboot update entity must not override live build evidence.
    assert.equal(isFirmwareInstallCompletionConfirmed(), true);
    state.entities.firmwareUpdateStatus = { state: "Uploading" };
    assert.equal(isFirmwareInstallCompletionConfirmed(), false);
    delete state.entities.firmwareUpdateStatus;
  }
});

test("channel-switch action captures its target and never completes on a failed request", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalLocation = window.location;
  t.after(() => { globalThis.fetch = originalFetch; window.location = originalLocation; setRenderCallback(null); });
  window.location = { pathname: "/" };
  setMainToDevState();
  const observed = [];
  setRenderCallback(() => {});
  globalThis.fetch = async () => {
    observed.push([state.updateInstallMode, state.updateInstallTargetVersion]);
    assert.equal(isFirmwareInstallCompletionConfirmed(), false);
    return { ok: false, status: 503 };
  };
  await installFirmwareUpdate();
  assert.deepEqual(observed, [["channel-switch", "v0.49.1-dev.780+abcdef0"]]);
  assert.equal(state.updateInstallCompleted, false);
  assert.equal(state.updateInstallBusy, false);
  assert.match(state.controlError, /503/);
});

test("channel-switch aborts if target or channel changes while the target write is pending", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalLocation = window.location;
  t.after(() => { globalThis.fetch = originalFetch; window.location = originalLocation; setRenderCallback(null); });
  window.location = { pathname: "/" };
  setRenderCallback(() => {});
  for (const change of [
    () => { state.entities.firmwareUpdate.latest_version = "v0.49.1-dev.781+changed"; },
    () => { state.entities.firmwareUpdateChannel = { state: "main" }; },
  ]) {
    setMainToDevState();
    state.entities.firmwareUpdateTarget = { state: "current build" };
    let requests = 0;
    globalThis.fetch = async () => {
      requests += 1;
      change();
      return { ok: true };
    };
    await installFirmwareUpdate();
    assert.equal(requests, 1, "no install request after target/channel changes");
    assert.equal(state.updateInstallCompleted, false);
    assert.equal(state.updateInstallBusy, false);
    assert.match(state.controlError, /dev-doelversie is gewijzigd/);
  }
});

test("PR firmware starts with one complete render before the first device write", async (t) => {
  const originalFetch = globalThis.fetch;
  const originalLocation = window.location;
  const originalState = { ...state };
  t.after(() => {
    globalThis.fetch = originalFetch;
    if (originalLocation === undefined) {
      delete window.location;
    } else {
      window.location = originalLocation;
    }
    setRenderCallback(null);
    for (const key of Object.keys(state)) {
      if (!(key in originalState)) {
        delete state[key];
      }
    }
    Object.assign(state, originalState);
  });

  state.drafts = {};
  state.entities = {
    hardwareProfileText: { state: "heatpump_controller_q" },
    installationTopology: { state: "duo" },
    connectionText: { state: "wifi" },
    preferredConnection: { state: "Automatic", value: "Automatic", option: ["Automatic", "WiFi", "Ethernet"] },
    installFirmwareTestManifest: { state: "" },
    firmwareTestManifestUrl: { state: "" },
  };
  state.updateTestFirmwarePr = "528";
  state.updateTestFirmwareConfirmed = true;
  window.location = { pathname: "/" };

  const events = [];
  setRenderCallback(() => {
    events.push({
      type: "render",
      busy: state.updateInstallBusy,
      build: state.updateTestFirmwareBuild,
    });
  });

  globalThis.fetch = async () => {
    events.push({ type: "fetch" });
    return { ok: false, status: 503 };
  };

  const operation = installFirmwareTestUpdate();
  await operation;

  assert.deepEqual(events, [
    {
      type: "render",
      busy: true,
      build: "PR 528 · Heatpump Controller Q Duo",
    },
    { type: "fetch" },
    {
      type: "render",
      busy: false,
      build: "PR 528 · Heatpump Controller Q Duo",
    },
  ]);
});

test("dev firmware exposes an explicit confirmed downgrade to the older main release", (context) => {
  setDevToMainDowngradeState();

  assert.equal(isFirmwareDowngradeAvailable(), true);
  assert.equal(isFirmwareUpdateAvailable(), false);
  assert.deepEqual(getFirmwareUpdateVersions(), {
    current: "v0.48.0-dev.696+86f5997",
    latest: "v0.47.0",
  });
  assert.equal(getUpdateStatus(), "Downgrade beschikbaar");
  assert.match(getFirmwareModalCopy(), /bewust teruggaan naar main/);

  let modal = renderUpdateModal();
  let installButton = modal.match(/<button class="oq-helper-button[^"]*" type="button" data-oq-action="install-firmware-update"[^>]*>/)?.[0] || "";
  assert.match(modal, /oq-firmware-downgrade-callout/);
  assert.match(modal, /data-oq-firmware-downgrade-confirm="true"/);
  assert.match(modal, /Main v0\.47\.0 vervangt de nieuwere dev-build v0\.48\.0-dev\.696\+86f5997/);
  assert.match(modal, /eerdere waarde of op de standaardwaarde/);
  assert.match(modal, /Losse back-ups → Instellingen/);
  assert.match(modal, /onderhoud\.md#backup-en-restore/);
  assert.match(installButton, /oq-helper-button--warning/);
  assert.match(installButton, /disabled/);

  state.firmwareDowngradeConfirmedVersion = "v0.47.0";
  modal = renderUpdateModal();
  installButton = modal.match(/<button class="oq-helper-button[^"]*" type="button" data-oq-action="install-firmware-update"[^>]*>/)?.[0] || "";
  assert.doesNotMatch(installButton, /disabled/);
  assert.match(modal, /Terug naar main v0\.47\.0/);

  const locale = getLocale();
  const localeOptions = { persist: false, applyDocument: false, notify: false };
  context.after(() => setLocale(locale, localeOptions));
  setLocale("en", localeOptions);
  modal = renderUpdateModal();
  assert.match(modal, /revert to an earlier value or to their defaults/);
  assert.match(modal, /Individual backups → Settings/);
});

test("firmware preview starts from a consistent running dev build", async () => {
  const mockSource = await readFile(new URL("../js/mock-device.js", import.meta.url), "utf8");

  assert.match(
    mockSource,
    /setEntity\("text_sensor", "OpenQuatt Version", \{ state: MOCK_DEV_VERSION, value: MOCK_DEV_VERSION \}\);/
  );
  assert.match(
    mockSource,
    /current_version: MOCK_DEV_VERSION,\s+latest_version: MOCK_DEV_VERSION,/
  );
});

test("opening the firmware modal closes the interface panel before rendering", async () => {
  const actionsSource = await readFile(new URL("../js/src/features/firmware-actions.js", import.meta.url), "utf8");
  const handlerStart = actionsSource.indexOf('    "open-update-modal": () => {');
  const handlerEnd = actionsSource.indexOf('\n    "close-update-modal":', handlerStart);
  const handlerSource = actionsSource.slice(handlerStart, handlerEnd);

  assert.notEqual(handlerStart, -1);
  assert.notEqual(handlerEnd, -1);
  assert.match(handlerSource, /state\.interfacePanelOpen = false;/);
  assert.ok(handlerSource.indexOf("state.interfacePanelOpen = false;") < handlerSource.indexOf("render();"));
});

test("downgrade remains unavailable outside the validated dev-to-main path", () => {
  setDevToMainDowngradeState();

  delete state.entities.installFirmwareUpdateTarget;
  assert.equal(isFirmwareDowngradeAvailable(), false);

  state.entities.installFirmwareUpdateTarget = { state: "" };
  state.entities.releaseChannelText = { state: "main", value: "main" };
  assert.equal(isFirmwareDowngradeAvailable(), false);

  state.entities.releaseChannelText = { state: "dev", value: "dev" };
  state.entities.firmwareUpdateChannel = { state: "dev", value: "dev", option: ["main", "dev"] };
  assert.equal(isFirmwareDowngradeAvailable(), false);

  state.entities.firmwareUpdateChannel = { state: "main", value: "main", option: ["main", "dev"] };
  state.entities.firmwareUpdate.latest_version = "onbekend";
  assert.equal(isFirmwareDowngradeAvailable(), false);
});

test("downgrade completion requires the device to boot the exact lower target", () => {
  setDevToMainDowngradeState();
  state.updateInstallBusy = true;
  state.updateInstallMode = "downgrade";
  state.updateInstallTargetVersion = "v0.47.0";

  assert.equal(isFirmwareInstallCompletionConfirmed(), false);

  state.entities.projectVersionText = { state: "onbekend", value: "onbekend" };
  assert.equal(isFirmwareInstallCompletionConfirmed(), false);

  state.entities.projectVersionText = { state: "v0.47.0", value: "v0.47.0" };
  state.entities.releaseChannelText = { state: "main", value: "main" };
  state.entities.firmwareUpdate = {
    ...state.entities.firmwareUpdate,
    state: "NO UPDATE",
    value: "v0.47.0",
    current_version: "v0.47.0",
    latest_version: "v0.47.0",
  };
  state.entities.firmwareUpdateStatus = { state: "Idle", value: "Idle" };

  assert.equal(isFirmwareInstallCompletionConfirmed(), true);
});

test("up-to-date firmware is only presented as completed after an install attempt", () => {
  setDevToMainDowngradeState();
  state.entities.projectVersionText = { state: "v0.47.0", value: "v0.47.0" };
  state.entities.releaseChannelText = { state: "main", value: "main" };
  state.entities.firmwareUpdate = {
    ...state.entities.firmwareUpdate,
    state: "up_to_date",
    value: "up_to_date",
    current_version: "v0.47.0",
    latest_version: "v0.47.0",
  };

  assert.equal(isFirmwareUpdateJustCompleted(), false);
  assert.doesNotMatch(renderUpdateModal(), /Firmware-update afgerond/);

  state.updateInstallCompleted = true;
  state.updateInstallCompletedVersion = "v0.47.0";

  assert.equal(isFirmwareUpdateJustCompleted(), true);
  assert.match(renderUpdateModal(), /Firmware-update afgerond/);
});

test("a new OTA attempt ignores cached reboot progress until a post-start poll", () => {
  state.entities = {
    firmwareUpdate: {
      current_version: "v0.41.0",
      latest_version: "v0.42.0",
    },
    firmwareUpdateProgress: { state: 100, value: 100 },
    firmwareUpdateStatus: { state: "Rebooting", value: "Rebooting" },
    projectVersionText: { state: "v0.41.0", value: "v0.41.0" },
  };
  state.updateInstallBusy = true;
  state.updateInstallMode = "normal";
  state.updateInstallTargetVersion = "v0.42.0";

  primeFirmwareInstallProgressHints();

  assert.deepEqual(getFirmwareProgressModel(), {
    phaseLabel: "Installeren",
    percent: 0,
    copy: "OTA-update is gestart voor OpenQuatt.",
  });
  assert.equal(state.entities.firmwareUpdateStatus.state, "Rebooting");
  assert.equal(state.entities.firmwareUpdateProgress.state, 100);

  state.entities.firmwareUpdateStatus = { state: "Rebooting", value: "Rebooting" };
  state.entities.firmwareUpdateProgress = { state: 100, value: 100 };

  assert.equal(getFirmwareProgressModel().phaseLabel, "Installeren");
  assert.equal(getFirmwareProgressModel().percent, 0);

  state.entities.firmwareUpdateStatus = { state: "Rebooting", value: "Rebooting" };
  state.entities.firmwareUpdateProgress = { state: 100, value: 100 };
  state.updateInstallStatusPollObserved = true;

  assert.equal(getFirmwareProgressModel().phaseLabel, "Herstarten");
  assert.equal(getFirmwareProgressModel().percent, 100);

  primeFirmwareInstallProgressHints();

  state.entities.firmwareUpdateStatus = { state: "Uploading", value: "Uploading" };
  state.entities.firmwareUpdateProgress = { state: 23, value: 23 };
  state.updateInstallStatusPollObserved = true;

  assert.deepEqual(getFirmwareProgressModel(), {
    phaseLabel: "Uploaden",
    percent: 23,
    copy: "Firmware wordt nu naar OpenQuatt verzonden.",
  });

  state.entities.firmwareUpdateStatus = { state: "Rebooting", value: "Rebooting" };
  state.entities.firmwareUpdateProgress = { state: 100, value: 100 };

  assert.equal(getFirmwareProgressModel().phaseLabel, "Herstarten");
  assert.equal(getFirmwareProgressModel().percent, 100);
});

test("local OTA hints do not create optional progress entities", () => {
  state.entities = {
    firmwareUpdate: {
      current_version: "v0.41.0",
      latest_version: "v0.42.0",
    },
    projectVersionText: { state: "v0.41.0", value: "v0.41.0" },
  };
  state.updateInstallBusy = true;
  state.updateInstallMode = "normal";
  state.updateInstallTargetVersion = "v0.42.0";

  primeFirmwareInstallProgressHints();

  assert.equal(state.entities.firmwareUpdateStatus, undefined);
  assert.equal(state.entities.firmwareUpdateProgress, undefined);
  assert.equal(getFirmwareProgressModel().phaseLabel, "Installeren");
  assert.equal(getFirmwareProgressModel().percent, 0);
});

test("manual OTA does not complete while live progress remains active", () => {
  state.entities = {
    firmwareUpdate: {
      current_version: "v0.42.0",
      latest_version: "v0.42.0",
    },
    firmwareUpdateProgress: { state: 100, value: 100 },
    firmwareUpdateStatus: { state: "Rebooting", value: "Rebooting" },
    projectVersionText: { state: "v0.42.0", value: "v0.42.0" },
  };
  state.updateInstallBusy = true;
  state.updateInstallMode = "";
  state.updateInstallTargetVersion = "v0.42.0";
  state.updateInstallStatusPollObserved = true;

  assert.equal(isFirmwareInstallCompletionConfirmed(), false);
});

test("manual OTA does not complete from an unchanged version without progress evidence", () => {
  state.entities = {
    firmwareUpdate: {
      current_version: "v0.42.0",
      latest_version: "v0.42.0",
    },
    projectVersionText: { state: "v0.42.0", value: "v0.42.0" },
  };
  state.updateInstallBusy = true;
  state.updateInstallMode = "";
  state.updateInstallTargetVersion = "v0.42.0";
  state.ota.on = true;
  state.ota.id = {};
  state.ota.wait = true;

  assert.equal(isFirmwareInstallCompletionConfirmed(), false);
});

test("normal OTA completes after its target version is inactive and installed", () => {
  state.entities = {
    firmwareUpdate: {
      current_version: "v0.43.0",
      latest_version: "v0.43.0",
      state: "up_to_date",
    },
    firmwareUpdateStatus: { state: "Idle", value: "Idle" },
    projectVersionText: { state: "v0.43.0", value: "v0.43.0" },
  };
  state.updateInstallBusy = true;
  state.updateInstallMode = "normal";
  state.updateInstallTargetVersion = "v0.43.0";

  assert.equal(isFirmwareInstallCompletionConfirmed(), true);
});

for (const scenario of ["slow-new-version", "weather-queued", "weather-queued-channel", "unchanged-version", "no-update", "timeout", "reset-target", "missing-revision", "invalid-revision", "failed-baseline"]) {
  test(`manual firmware check: ${scenario}`, async (t) => {
    const originalFetch = globalThis.fetch;
    const originalTimeout = window.setTimeout;
    const originalState = { ...state };
    t.after(() => {
      globalThis.fetch = originalFetch;
      window.setTimeout = originalTimeout;
      Object.assign(state, originalState);
      setRenderCallback(null);
    });
    setPrToDevState();
    state.entities.firmwareUpdateTarget = { state: scenario === "reset-target" ? "alternate topology" : "current build" };
    state.entities.firmwareUpdate.manifest_revision = 0;
    state.controlError = "";
    state.controlNotice = "";
    state.busyAction = "run-firmware-check";
    window.location = { pathname: "/" };
    t.after(() => { delete window.location; });
    setRenderCallback(() => {});
    window.setTimeout = (callback, delay) => {
      if (delay === 900 || delay === 1200) {
        queueMicrotask(callback);
        return 0;
      }
      return originalTimeout(callback, delay);
    };

    let polls = 0;
    const writes = [];
    const channelCheck = scenario === "weather-queued-channel";
    const weatherEnabled = channelCheck || scenario === "weather-queued";
    const completionPoll = weatherEnabled ? 27 : 3;
    const oldVersion = state.entities.firmwareUpdate.latest_version;
    const newVersion = scenario === "unchanged-version" ? oldVersion : scenario === "no-update" ? "v0.49.0-pr.555.1321+222bde1" : "v0.54.0-dev.900+3b9074b";
    globalThis.fetch = async (url, options = {}) => {
      if (url !== "/openquatt/entities") {
        writes.push(url);
        return { ok: true };
      }
      if (scenario === "failed-baseline") return { ok: false, status: 503 };
      const keys = new URLSearchParams(options.body).get("entities").split("\n").map((line) => line.split("\t")[0]);
      const isPoll = keys.includes("firmwareUpdateStatus");
      if (isPoll) {
        polls += 1;
        assert.equal(state.updateCheckBusy, true);
      }
      const complete = isPoll && polls >= completionPoll && scenario !== "timeout";
      const entities = Object.fromEntries(keys.map((key) => [key, { ...(state.entities[key] || {}) }]));
      const missing = [];
      if (keys.includes("weatherEnabled")) {
        if (weatherEnabled) entities.weatherEnabled = { state: "ON", value: true };
        else {
          delete entities.weatherEnabled;
          missing.push("weatherEnabled");
        }
      }
      if (isPoll) {
        entities.firmwareUpdate = {
          manifest_revision: complete ? 1 : 0,
          state: channelCheck && !complete ? "CHECKING" : complete && scenario === "no-update" ? "NO UPDATE" : "UPDATE AVAILABLE",
          current_version: "v0.49.0-pr.555.1321+222bde1",
          latest_version: complete ? newVersion : channelCheck ? "" : oldVersion,
          value: complete ? newVersion : channelCheck ? "" : oldVersion,
          release_url: "https://github.com/OpenQuatt/OpenQuatt/releases/tag/dev-latest",
        };
      }
      if (scenario === "missing-revision") delete entities.firmwareUpdate.manifest_revision;
      if (scenario === "invalid-revision") entities.firmwareUpdate.manifest_revision = -1;
      return { ok: true, json: async () => ({ entities, missing }) };
    };
    if (channelCheck) {
      state.updateCheckBusy = true;
      assert.equal(await pollFirmwareUpdateState(), true);
      assert.equal(polls, completionPoll);
      assert.equal(state.entities.firmwareUpdate.latest_version, newVersion);
      return;
    }
    const operation = triggerFirmwareUpdateCheck();
    await triggerFirmwareUpdateCheck(); // An overlapping click must not start another request.
    await operation;
    if (scenario === "missing-revision" || scenario === "invalid-revision" || scenario === "failed-baseline") {
      assert.equal(writes.length, 0);
      assert.equal(state.updateCheckBusy, false);
      assert.equal(state.controlNotice, "");
      assert.match(state.controlError, /Geen nieuw controleresultaat/);
      return;
    }
    assert.equal(writes.length, 1);
    assert.match(writes[0], scenario === "reset-target" ? /select.*set/ : /button.*press/);
    assert.equal(state.updateCheckBusy, false);
    if (scenario === "timeout") {
      assert.equal(polls, 25);
      assert.equal(state.controlNotice, "");
      assert.match(state.controlError, /Geen nieuw controleresultaat/);
    } else {
      assert.equal(polls, completionPoll);
      assert.equal(state.controlError, "");
      assert.equal(state.controlNotice, "Firmwarecontrole bijgewerkt.");
      assert.equal(state.entities.firmwareUpdate.latest_version, newVersion);
      assert.match(renderUpdateModal(), new RegExp((newVersion).replace(/[.*+?^${}()|[\]\\]/g, "\\$&")));
    }
  });
}


for (const phase of ["baseline", "write", "wait", "poll"]) {
  test(`closing manual firmware check during ${phase} cancels polling without repeating the write`, async (t) => {
    const originalFetch = globalThis.fetch;
    const originalTimeout = window.setTimeout;
    const originalState = { ...state };
    t.after(() => {
      globalThis.fetch = originalFetch;
      window.setTimeout = originalTimeout;
      Object.assign(state, originalState);
      setRenderCallback(null);
      delete window.location;
    });
    setPrToDevState();
    state.entities.firmwareUpdateTarget = { state: "current build" };
    state.entities.firmwareUpdate.manifest_revision = 0;
    state.controlError = "";
    state.controlNotice = "";
    state.busyAction = "run-firmware-check";
    window.location = { pathname: "/" };
    setRenderCallback(() => {});
    let reachPhase;
    const reached = new Promise((resolve) => { reachPhase = resolve; });
    let releaseRequest;
    const pending = new Promise((resolve) => { releaseRequest = resolve; });
    let reads = 0;
    let writes = 0;
    let reconciled = false;
    window.setTimeout = (callback, delay) => {
      if (delay === 900 || delay === 1200) {
        if (phase === "wait" && !reconciled) {
          reachPhase();
          return originalTimeout(callback, 60_000);
        }
        queueMicrotask(callback);
        return 0;
      }
      return originalTimeout(callback, delay);
    };
    globalThis.fetch = async (url, options = {}) => {
      if (url !== "/openquatt/entities") {
        writes += 1;
        if (phase === "write") {
          reachPhase();
          await pending;
        }
        return { ok: true };
      }
      reads += 1;
      const keys = new URLSearchParams(options.body).get("entities").split("\n").map((line) => line.split("\t")[0]);
      const isPoll = keys.includes("firmwareUpdateStatus");
      if (!reconciled && ((phase === "baseline" && !isPoll) || (phase === "poll" && isPoll))) {
        reachPhase();
        await pending;
      }
      const entities = Object.fromEntries(keys.map((key) => [key, { ...(state.entities[key] || {}) }]));
      entities.firmwareUpdate = {
        state: "UPDATE AVAILABLE",
        manifest_revision: reconciled ? 1 : 0,
        current_version: "v0.49.0-pr.555.1321+222bde1",
        latest_version: "v0.54.0-dev.900+3b9074b",
        value: "v0.54.0-dev.900+3b9074b",
        release_url: "https://github.com/OpenQuatt/OpenQuatt/releases/tag/dev-latest",
      };
      return { ok: true, json: async () => ({ entities, missing: [] }) };
    };
    const operation = triggerFirmwareUpdateCheck();
    await reached;
    handleFirmwareAction("close-update-modal");
    assert.equal(state.updateCheckBusy, false);
    const readsOnClose = reads;
    // Closing/reopening while an issued request is pending must not allow a second write.
    if (phase !== "wait") {
      await triggerFirmwareUpdateCheck();
      assert.equal(writes, phase === "baseline" ? 0 : 1);
    }
    releaseRequest();
    await operation;
    assert.equal(reads, readsOnClose, "closing must stop additional polls");
    assert.equal(writes, phase === "baseline" ? 0 : 1);
    assert.equal(state.controlError, "", "cancellation is not a failed firmware request");
    assert.equal(state.controlNotice, "", "cancellation must not report success");
    reconciled = true;
    handleFirmwareAction("open-update-modal");
    await hydrateFirmwareUpdateModal();
    assert.equal(state.updateCheckBusy, false);
    assert.equal(state.entities.firmwareUpdate.manifest_revision, 1);
    assert.equal(writes, phase === "baseline" ? 0 : 1, "reopening only reads current device state");
  });
}
