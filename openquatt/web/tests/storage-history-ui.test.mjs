import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;

const { state } = await import("../js/src/core/state.js");
const { handleViewAction } = await import("../js/src/features/view-actions.js");
const { renderSettingsEnergyHistoryImportPanel, renderSettingsHistoryStorageModal, renderSettingsTrendSection } = await import("../js/src/settings/storage.js");
const { renderHeaderStatus, renderSystemModal } = await import("../js/src/features/header-status.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");

test("system storage and overlays render with enabled decision history in both languages", () => {
  const previous = {
    entities: state.entities,
    decisionLogStorageMetadata: state.decisionLogStorageMetadata,
    interfacePanelOpen: state.interfacePanelOpen,
    systemModal: state.systemModal,
  };
  const locale = getLocale();
  try {
    for (const language of ["nl", "en"]) {
      setLocale(language, { persist: false, applyDocument: false, notify: false });
      for (const metadata of [null, { storedEvents: 42 }]) {
        state.entities = { decisionLogHistoryEnabled: { value: true } };
        state.decisionLogStorageMetadata = metadata;
        const html = renderSettingsTrendSection();
        assert.match(html, /open-history-storage-modal/);
        if (metadata) assert.match(html, /42/);
        state.interfacePanelOpen = true;
        assert.match(renderHeaderStatus(), /toggle-interface-panel/);
        state.systemModal = "history-storage";
        assert.match(renderSystemModal(), /close-system-modal/);
      }
    }
  } finally {
    Object.assign(state, previous);
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  }
});

test("advanced storage details remain open across export renders", () => {
  const previous = {
    energyHistoryExportBusy: state.energyHistoryExportBusy,
    entities: state.entities,
    settingsStorageAdvancedOpen: state.settingsStorageAdvancedOpen,
    settingsStoragePage: state.settingsStoragePage,
  };

  try {
    state.entities = {
      lifetimeEnergyHistoryEnabled: { value: true },
    };
    state.settingsStoragePage = "energy";
    state.settingsStorageAdvancedOpen = false;

    let prevented = false;
    const button = {
      closest(selector) {
        assert.equal(selector, ".oq-settings-storage-advanced");
        return { hasAttribute: () => false };
      },
    };
    const event = {
      preventDefault() {
        prevented = true;
      },
    };

    assert.equal(handleViewAction("toggle-storage-advanced", button, event), true);
    assert.equal(prevented, true);
    assert.equal(state.settingsStorageAdvancedOpen, true);

    state.energyHistoryExportBusy = true;
    const html = renderSettingsHistoryStorageModal();
    assert.match(html, /<details class="oq-settings-storage-advanced" open><summary data-oq-action="toggle-storage-advanced">/);
  } finally {
    Object.assign(state, previous);
  }
});

test("history import shows both localized exporter links and handles an unsupported deep link", () => {
  const original = {
    entities: state.entities,
    loadingEntities: state.loadingEntities,
    settingsStorageImportLink: state.settingsStorageImportLink,
  };
  const locale = getLocale();
  try {
    state.loadingEntities = false;
    state.settingsStorageImportLink = "pending";
    for (const [language, label] of [["nl", "CiC Insights-exporter downloaden"], ["en", "Download CiC Insights exporter"]]) {
      setLocale(language, { persist: false, applyDocument: false, notify: false });
      state.entities = { lifetimeEnergyHistoryEnabled: { value: true } };
      const html = renderSettingsEnergyHistoryImportPanel();
      assert.ok(html.includes(label));
      assert.match(html, /href="https:\/\/github\.com\/OpenQuatt\/cic-insights-exporter\/releases"/);
      assert.match(html, /id="oq-energy-history-import-title" tabindex="-1"/);
    }
    state.entities = {};
    const unavailable = renderSettingsEnergyHistoryImportPanel();
    assert.match(unavailable, /History import is unavailable/);
    assert.doesNotMatch(unavailable, /select-energy-history-import-file/);
  } finally {
    Object.assign(state, original);
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  }
});

test("diagnosis storage details expose full flush and index timing", () => {
  const previous = {
    entities: state.entities,
    settingsStoragePage: state.settingsStoragePage,
    trendHistoryMetadata: state.trendHistoryMetadata,
    trendHistoryMetadataSignature: state.trendHistoryMetadataSignature,
  };

  try {
    state.entities = {
      trendHistoryEnabled: { value: true },
      trendHistoryFlashEnabled: { value: true },
    };
    state.settingsStoragePage = "diagnosis";
    state.trendHistoryMetadataSignature = "test";
    state.trendHistoryMetadata = {
      available: "30 dagen",
      maxEraseDurationMs: 3,
      maxFlushDurationMs: 6,
      maxIndexUpdateDurationMs: 2,
      maxWriteDurationMs: 2,
    };

    const html = renderSettingsHistoryStorageModal();
    assert.match(html, /Langste volledige opslagactie<\/span>\s*<strong>6 ms<\/strong>/);
    assert.match(html, /Langste flashwrite<\/span>\s*<strong>2 ms<\/strong>/);
    assert.match(html, /Langste index-update<\/span>\s*<strong>2 ms<\/strong>/);
  } finally {
    Object.assign(state, previous);
  }
});
