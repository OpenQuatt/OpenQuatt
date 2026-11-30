import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;
globalThis.window = {
  location: { href: "http://openquatt.local/", pathname: "/" },
  history: {},
  localStorage: { getItem: () => null, setItem: () => {} },
  setTimeout,
  clearTimeout,
};

const {
  ENERGY_HISTORY_IMPORT_MODAL_TOKEN,
  SYSTEM_RECORDER_MODAL_ID,
  getUrlSystemModal,
  normalizeSystemModalToken,
  syncUrlAppView,
} = await import("../js/src/core/navigation.js");
const { state } = await import("../js/src/core/state.js");
const { handleSystemAction } = await import("../js/src/features/system-actions.js");
const { handleStorageHistoryAction } = await import("../js/src/features/storage-history.js");

function setHref(href) {
  window.location.href = href;
  try {
    const url = new URL(href);
    window.location.pathname = url.pathname;
    window.location.search = url.search;
    window.location.hash = url.hash;
  } catch (_error) {
    // Keep raw href for error-path coverage.
  }
}

test("systeemrecorder-tokens normaliseren naar de recorder-modal", () => {
  assert.equal(normalizeSystemModalToken("systeemrecorder"), SYSTEM_RECORDER_MODAL_ID);
  assert.equal(normalizeSystemModalToken("SysteemRecorder"), SYSTEM_RECORDER_MODAL_ID);
  assert.equal(normalizeSystemModalToken("debug-recording"), SYSTEM_RECORDER_MODAL_ID);
  assert.equal(normalizeSystemModalToken("system-recorder"), SYSTEM_RECORDER_MODAL_ID);
  assert.equal(normalizeSystemModalToken(""), "");
  assert.equal(normalizeSystemModalToken("settings"), "");
});

test("deep link via query herkent de recorder-modal", () => {
  setHref("http://openquatt.local/?view=settings&section=system&modal=systeemrecorder");
  assert.equal(getUrlSystemModal(), SYSTEM_RECORDER_MODAL_ID);

  setHref("http://openquatt.local/?modal=debug-recording");
  assert.equal(getUrlSystemModal(), SYSTEM_RECORDER_MODAL_ID);

  setHref("http://openquatt.local/?systeemrecorder");
  assert.equal(getUrlSystemModal(), SYSTEM_RECORDER_MODAL_ID);

  setHref("http://openquatt.local/?view=overview");
  assert.equal(getUrlSystemModal(), "");
});

test("deep link via hash herkent de recorder-modal", () => {
  setHref("http://openquatt.local/#systeemrecorder");
  assert.equal(getUrlSystemModal(), SYSTEM_RECORDER_MODAL_ID);

  setHref("http://openquatt.local/#debug-recording");
  assert.equal(getUrlSystemModal(), SYSTEM_RECORDER_MODAL_ID);

  setHref("http://openquatt.local/#overview");
  assert.equal(getUrlSystemModal(), "");
});

test("open recorder-modal zet een deelbare modal-param, sluiten vervangt de history-entry", () => {
  const calls = [];
  window.history.replaceState = (_data, _title, url) => { calls.push({ mode: "replace", url: String(url) }); };
  window.history.pushState = (_data, _title, url) => { calls.push({ mode: "push", url: String(url) }); };

  setHref("http://openquatt.local/?view=settings&section=system");
  state.appView = "settings";
  state.settingsGroup = "system";
  state.systemModal = SYSTEM_RECORDER_MODAL_ID;
  syncUrlAppView("push");
  assert.equal(calls.at(-1).mode, "push");
  assert.match(calls.at(-1).url, /modal=systeemrecorder/);
  assert.match(calls.at(-1).url, /view=settings/);
  assert.match(calls.at(-1).url, /section=system/);

  setHref(calls.at(-1).url);
  handleSystemAction("close-system-modal");
  assert.equal(calls.at(-1).mode, "replace");
  assert.doesNotMatch(calls.at(-1).url, /modal=systeemrecorder/);
  assert.doesNotMatch(calls.at(-1).url, /systeemrecorder/);
});

test("historie-importlink blijft actief tot de modal sluit of naar het opslagoverzicht gaat", () => {
  const original = {
    appView: state.appView,
    settingsGroup: state.settingsGroup,
    systemModal: state.systemModal,
    settingsStoragePage: state.settingsStoragePage,
    settingsStorageImportLink: state.settingsStorageImportLink,
    energyHistoryImportFileName: state.energyHistoryImportFileName,
  };
  window.history.replaceState = (_data, _title, url) => setHref(String(url));
  try {
    for (const exit of [
      () => handleSystemAction("close-system-modal"),
      () => handleStorageHistoryAction("back-storage-overview"),
    ]) {
      setHref("http://openquatt.local/?modal=history-import");
      assert.equal(getUrlSystemModal(), ENERGY_HISTORY_IMPORT_MODAL_TOKEN);
      Object.assign(state, {
        appView: "settings",
        settingsGroup: "system",
        systemModal: "history-storage",
        settingsStoragePage: "energy",
        settingsStorageImportLink: "active",
        energyHistoryImportFileName: "openquatt.json",
      });
      syncUrlAppView();
      assert.equal(getUrlSystemModal(), ENERGY_HISTORY_IMPORT_MODAL_TOKEN);
      exit();
      assert.equal(getUrlSystemModal(), "");
      assert.equal(state.settingsStorageImportLink, "");
      assert.equal(state.energyHistoryImportFileName, "openquatt.json");
    }
  } finally {
    Object.assign(state, original);
  }
});
