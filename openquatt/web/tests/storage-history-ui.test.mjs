import assert from "node:assert/strict";
import test from "node:test";

globalThis.__OQ_PREVIEW__ = false;

const { renderPendingConfirmation, resolveConfirmation } = await import("../js/src/core/confirmation.js");
const { state } = await import("../js/src/core/state.js");
const { getInitialPrimeKeys } = await import("../js/src/core/entity-sync.js");
const { handleViewAction } = await import("../js/src/features/view-actions.js");
const { handleStorageHistoryAction, importEnergyHistoryRecords } = await import("../js/src/features/storage-history.js");
const { renderSettingsEnergyHistoryImportPanel, renderSettingsHistoryStorageModal, renderSettingsTrendSection } = await import("../js/src/settings/storage.js");
const { renderHeaderStatus, renderSystemModal } = await import("../js/src/features/header-status.js");
const { getLocale, setLocale } = await import("../js/src/i18n/index.js");

test("system storage separates missing, empty and paused decision history in both languages", () => {
  const previous = {
    entities: state.entities,
    decisionLogStorageMetadata: state.decisionLogStorageMetadata,
    decisionLogStorageMetadataError: state.decisionLogStorageMetadataError,
    decisionLogStorageMetadataSignature: state.decisionLogStorageMetadataSignature,
    interfacePanelOpen: state.interfacePanelOpen,
    systemModal: state.systemModal,
  };
  const locale = getLocale();
  try {
    for (const language of ["nl", "en"]) {
      setLocale(language, { persist: false, applyDocument: false, notify: false });
      const loading = language === "nl" ? "Laden" : "Loading";
      const error = language === "nl" ? "Niet geladen" : "Not loaded";
      const none = language === "nl" ? "Nog geen historie" : "No history yet";
      const paused = language === "nl" ? "Nieuwe opslag uit" : "New data not saved";
      state.entities = { decisionLogHistoryEnabled: { value: false } };
      for (const [metadata, signature, metadataError, label] of [
        [null, "", "", loading],
        [null, "", "HTTP 503", error],
        [{ available: true, storedEvents: 0 }, "empty", "", none],
        [{ available: true, storedEvents: 42 }, "stored", "", "42"],
      ]) {
        state.decisionLogStorageMetadata = metadata;
        state.decisionLogStorageMetadataError = metadataError;
        state.decisionLogStorageMetadataSignature = signature;
        const html = renderSettingsTrendSection();
        assert.match(html, /data-oq-action="open-storage-decision-log"/);
        assert.doesNotMatch(html, /open-history-storage-modal|open-storage-energy|open-storage-diagnosis/);
        assert.ok(html.includes(label));
        assert.ok(html.includes(paused));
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

test("system storage opens compact learning dialogs and keeps locked archives read-only", () => {
  const previous = {
    appView: state.appView,
    busyAction: state.busyAction,
    entities: state.entities,
    houseLearningReset: state.houseLearningReset,
    loadingEntities: state.loadingEntities,
    settingsGroup: state.settingsGroup,
    settingsStoragePage: state.settingsStoragePage,
  };
  const locale = getLocale();
  try {
    state.appView = "settings";
    state.busyAction = "";
    state.houseLearningReset = "";
    state.loadingEntities = false;
    state.settingsGroup = "system";
    state.settingsStoragePage = "overview";
    setLocale("nl", { persist: false, applyDocument: false, notify: false });
    const keys = ["houseLearningEnabled", "measurementArchiveEnabled", "measurementArchiveStatus"];
    assert.ok(keys.every((key) => getInitialPrimeKeys().includes(key)));

    state.entities = { lifetimeEnergyHistoryEnabled: { value: true } };
    assert.doesNotMatch(renderSettingsTrendSection(), /open-storage-(learning-data|measurement-archive)/);

    Object.assign(state.entities, {
      houseLearningEnabled: { value: false },
      houseLearningReset: { value: "" },
      measurementArchiveEnabled: { value: false },
      measurementArchiveClear: { value: "" },
      measurementArchiveStatus: { value: "off|1700000000|1700000300|2" },
    });
    let markup = renderSettingsTrendSection();
    assert.match(markup, /aria-haspopup="dialog" data-oq-action="open-storage-learning-data"/);
    assert.match(markup, /aria-haspopup="dialog" data-oq-action="open-storage-measurement-archive"/);
    assert.match(markup, /Passief leren uit/);
    assert.match(markup, /2 meetblokken/);
    assert.match(markup, /Opname uit/);
    assert.doesNotMatch(markup, /data-learning-target/);
    assert.doesNotMatch(renderSettingsHistoryStorageModal(), /open-storage-(learning-data|measurement-archive)/);

    state.settingsStoragePage = "learning-data";
    let dialog = renderSettingsHistoryStorageModal();
    assert.match(dialog, /role="dialog"/);
    assert.match(dialog, /data-oq-storage-page="learning-data"/);
    assert.match(dialog, /data-control-key="houseLearningEnabled"/);
    assert.match(dialog, /href="\?view=learning&amp;section=diagnostics"/);
    assert.match(dialog, /data-learning-target="learning-data"/);
    assert.match(dialog, /data-oq-action="clear-house-learning-data"/);
    assert.doesNotMatch(dialog, /data-control-key="houseLearningEnabled"[^>]*disabled/);
    state.houseLearningReset = "pending";
    assert.match(renderSettingsHistoryStorageModal(), /data-control-key="houseLearningEnabled"[^>]*disabled/);
    assert.match(renderSettingsHistoryStorageModal(), /data-oq-action="clear-house-learning-data"[^>]*disabled/);

    state.settingsStoragePage = "measurement-archive";
    dialog = renderSettingsHistoryStorageModal();
    assert.match(dialog, /Bewaarde periode/);
    assert.match(dialog, /data-learning-target="measurement-archive-data"/);
    assert.match(dialog, /data-oq-action="clear-measurement-archive"/);
    assert.doesNotMatch(dialog, /data-oq-action="clear-measurement-archive"[^>]*disabled/);
    assert.match(dialog, /data-control-key="measurementArchiveEnabled"/);
    assert.doesNotMatch(dialog, /data-control-key="measurementArchiveEnabled"[^>]*disabled/);

    state.entities.measurementArchiveStatus = { value: "archive_unlinked|0|0|0" };
    assert.match(renderSettingsTrendSection(), /Oude opname afgeschermd/);
    dialog = renderSettingsHistoryStorageModal();
    assert.match(dialog, /Oude opname afgeschermd/);
    assert.match(dialog, /De opname-instelling ontbreekt/);
    assert.match(dialog, /data-control-key="measurementArchiveEnabled"[^>]*data-oq-switch-blocked[^>]*disabled/);
    assert.match(dialog, /aria-describedby="oq-storage-measurementArchiveEnabled-reason"/);
    assert.match(dialog, />Geblokkeerd<\/span>/);
    assert.doesNotMatch(dialog, /Nog geen meetblokken/);
    assert.match(dialog, /data-oq-action="clear-measurement-archive"[^>]*disabled/);
    state.entities.measurementArchiveStatus = { value: "clear_unavailable|1700000000|1700000300|2" };
    dialog = renderSettingsHistoryStorageModal();
    assert.match(dialog, /opslag voor zoninstraling niet beschikbaar/);
    assert.match(dialog, /data-oq-action="clear-measurement-archive"[^>]*disabled/);
    assert.doesNotMatch(dialog, /data-control-key="measurementArchiveEnabled"[^>]*disabled/);
    state.entities.measurementArchiveStatus = { value: "clearing|0|0|0" };
    assert.match(renderSettingsHistoryStorageModal(), /data-oq-action="clear-measurement-archive"[^>]*disabled/);
    state.entities.measurementArchiveStatus = { value: "clear_error|0|0|0" };
    assert.doesNotMatch(renderSettingsHistoryStorageModal(), /data-oq-action="clear-measurement-archive"[^>]*disabled/);
    delete state.entities.measurementArchiveClear;
    assert.doesNotMatch(renderSettingsHistoryStorageModal(), /data-oq-action="clear-measurement-archive"/);

    state.entities.measurementArchiveStatus = { value: "off|0|0|0" };
    setLocale("en", { persist: false, applyDocument: false, notify: false });
    assert.match(renderSettingsHistoryStorageModal(), /No measurement blocks yet/);
  } finally {
    Object.assign(state, previous);
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  }
});

test("archive clear confirms access and requires controller readback", async (context) => {
  const { entities, root, loadingEntities, busyAction, settingsBackupBusy, nativeOpen, deviceReconnectMode, controlError } = state;
  const locale = getLocale();
  context.after(() => {
    resolveConfirmation(false);
    Object.assign(state, { entities, root, loadingEntities, busyAction, settingsBackupBusy, nativeOpen, deviceReconnectMode, controlError });
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
  });
  setLocale("nl", { persist: false, applyDocument: false, notify: false });
  state.entities = {
    measurementArchiveEnabled: { value: false },
    measurementArchiveStatus: { value: "off|1700000000|1700000300|2" },
    measurementArchiveClear: {},
  };
  Object.assign(state, { root: {}, loadingEntities: false, busyAction: "", settingsBackupBusy: false, nativeOpen: false, deviceReconnectMode: "" });
  const presses = [];
  let readback;
  const dependencies = { triggerNamedButton: (key, options) => {
    presses.push(key);
    assert.equal(options.successNotice, "");
    state.controlError = "";
    if (readback) state.entities.measurementArchiveStatus.value = readback;
  } };
  handleStorageHistoryAction("clear-measurement-archive", dependencies);
  assert.ok(renderPendingConfirmation());
  assert.equal(resolveConfirmation(false), true);
  await Promise.resolve();
  assert.deepEqual(presses, []);

  handleStorageHistoryAction("clear-measurement-archive", dependencies);
  state.entities.measurementArchiveStatus.value = "archive_unlinked|0|0|0";
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  assert.deepEqual(presses, []);

  state.entities.measurementArchiveStatus.value = "off|1700000000|1700000300|2";
  handleStorageHistoryAction("clear-measurement-archive", dependencies);
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  await Promise.resolve();
  assert.deepEqual(presses, ["measurementArchiveClear"]);
  assert.match(state.controlError, /wissen van het Meetarchief nog niet bevestigd/);

  readback = "clearing|0|0|0";
  handleStorageHistoryAction("clear-measurement-archive", dependencies);
  assert.equal(resolveConfirmation(true), true);
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(presses.length, 2);
  assert.equal(state.controlError, "");
});

test("energy file actions preserve their disclosure state and clear requires known records", async () => {
  const previous = {
    entities: state.entities,
    settingsStoragePage: state.settingsStoragePage,
    energyHistoryRaw: state.energyHistoryRaw,
    settingsStorageFilesOpen: state.settingsStorageFilesOpen,
    loadingEntities: state.loadingEntities,
    root: state.root,
    energyHistoryImportBusy: state.energyHistoryImportBusy,
  };
  const locale = getLocale();

  try {
    state.entities = {
      lifetimeEnergyHistoryEnabled: { value: true },
      lifetimeEnergyHistoryClear: { value: "" },
      lifetimeEnergyHourRetention: { value: "180 dagen", options: ["30 dagen", "180 dagen"] },
    };
    state.settingsStoragePage = "energy";
    state.settingsStorageFilesOpen = false;
    state.loadingEntities = false;
    state.energyHistoryRaw = "";
    state.root = {};
    const triggerNamedButton = () => assert.fail("Unconfirmed clear reached the device");

    let html = renderSettingsHistoryStorageModal();
    assert.match(html, /id="oq-history-storage-energy-title"/);
    assert.match(html, /<details class="oq-settings-storage-files">/);
    assert.match(html, /Importeren en exporteren/);
    const summaryButton = { closest: () => ({ hasAttribute: () => false }) };
    assert.equal(handleViewAction("toggle-storage-files", summaryButton, { preventDefault() {} }), true);
    assert.match(html, /id="oq-energy-history-import-title" tabindex="-1"/);
    assert.match(html, /aria-label="Gegevens voor export"/);
    assert.match(html, /data-oq-action="clear-lifetime-energy-history"\s+aria-label="Energiehistorie wissen…"\s+disabled/);
    handleStorageHistoryAction("clear-lifetime-energy-history", { triggerNamedButton });
    assert.equal(renderPendingConfirmation(), "");

    state.energyHistoryRaw = "@bounds|0|0|0|2|20261129|20261130";
    html = renderSettingsHistoryStorageModal();
    assert.match(html, /2 dagen uurgegevens/);
    assert.match(html, /<details class="oq-settings-storage-files" open>/);
    assert.doesNotMatch(html, /data-oq-action="clear-lifetime-energy-history"\s+aria-label="Energiehistorie wissen…"\s+disabled/);
    handleStorageHistoryAction("clear-lifetime-energy-history", { triggerNamedButton });
    assert.match(renderPendingConfirmation(), /dagtotalen en uurgegevens.+vandaag/);
    assert.equal(resolveConfirmation(false), true);
    await Promise.resolve();

    handleStorageHistoryAction("clear-lifetime-energy-history", { triggerNamedButton });
    state.energyHistoryImportBusy = true;
    assert.equal(resolveConfirmation(true), true);
    await Promise.resolve();

    setLocale("en", { persist: false, applyDocument: false, notify: false });
    html = renderSettingsHistoryStorageModal();
    assert.match(html, /value="180 dagen" selected>180 days</);
  } finally {
    resolveConfirmation(false);
    setLocale(locale, { persist: false, applyDocument: false, notify: false });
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
    for (const [language, label] of [["nl", "CiC Insights-exporter op GitHub"], ["en", "CiC Insights exporter on GitHub"]]) {
      setLocale(language, { persist: false, applyDocument: false, notify: false });
      state.entities = { lifetimeEnergyHistoryEnabled: { value: true } };
      const html = renderSettingsEnergyHistoryImportPanel();
      assert.ok(html.includes(label));
      assert.match(html, /href="https:\/\/github\.com\/OpenQuatt\/cic-insights-exporter"/);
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

test("all storage dialogs share the summary, settings and actions without technical counters", () => {
  const keys = ["entities", "settingsStoragePage", "trendHistoryMetadata", "trendHistoryMetadataSignature",
    "decisionLogStorageMetadata", "decisionLogStorageMetadataSignature", "energyHistoryRaw", "loadingEntities"];
  const previous = Object.fromEntries(keys.map((key) => [key, state[key]]));

  try {
    state.loadingEntities = false;
    state.entities = {
      trendHistoryEnabled: { value: true },
      trendHistoryFlashEnabled: { value: true },
      trendHistoryFlush: { value: "" },
      decisionLogHistoryEnabled: { value: true },
      decisionLogHistoryFlush: { value: "" },
      lifetimeEnergyHistoryEnabled: { value: true },
      lifetimeEnergyHistoryCapture: { value: "" },
    };
    state.trendHistoryMetadataSignature = "test";
    state.trendHistoryMetadata = {
      available: "Opgeslagen in flash: 28,2 dagen",
      lastFlush: "01-12 11:57",
      maxEraseDurationMs: 3,
      maxFlushDurationMs: 6,
    };
    state.decisionLogStorageMetadataSignature = "test";
    state.decisionLogStorageMetadata = { available: true, storedEvents: 14, retentionDays: 7 };
    state.energyHistoryRaw = "@bounds|9|20261121|20261129|0|0|0";

    for (const [page, saved, action] of [
      ["diagnosis", "28,2 dagen", "Nu opslaan"],
      ["decision-log", "14 gebeurtenissen", "Nu opslaan"],
      ["energy", "9 dagen", "Vandaag opslaan"],
    ]) {
      state.settingsStoragePage = page;
      const html = renderSettingsHistoryStorageModal();
      assert.match(html, /<dt>Bewaard<\/dt>[\s\S]*<dt>Laatst opgeslagen<\/dt>[\s\S]*<h3>Bewaarinstellingen<\/h3>[\s\S]*<h3>Acties<\/h3>/);
      assert.ok(html.includes(saved));
      assert.ok(html.includes(action), `Missing ${action} in ${page}`);
      assert.doesNotMatch(html, /Opslagdetails|Langste volledige opslagactie|Flashfouten|Opgeslagen in flash/);
      if (page === "diagnosis") assert.match(html, /Laatst opgeslagen<\/dt><dd>01-12 11:57/);
      else assert.match(html, /Laatst opgeslagen<\/dt><dd>—/);
    }
  } finally {
    Object.assign(state, previous);
  }
});

test("import of energy history cannot interrupt an active clear", async (t) => {
  const { busyAction, energyHistoryImportError } = state;
  t.after(() => Object.assign(state, { busyAction, energyHistoryImportError }));
  state.busyAction = "lifetimeEnergyHistoryClear";
  state.energyHistoryImportError = "";
  await importEnergyHistoryRecords();
  assert.equal(state.energyHistoryImportError, "");
});
