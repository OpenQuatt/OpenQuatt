import { syncPerformanceTelemetryPrompt } from "../features/performance-telemetry-prompt.js";
import { getAppNavItem, getNavItemViews, renderAppNav, syncDocumentTheme, syncDocumentTitle } from "../core/app-shared.js";
import { APP_VIEWS, renderOqIcon } from "../core/config.js";
import { LOGO_MARKUP } from "../core/embedded-assets.js";
import { getSettingsRenderSignature } from "../core/render-signatures.js";
import { escapeHtml } from "../core/html.js";
import { renderTariffCorrections } from "../features/tariff-corrections.js";
import { renderModalShell, syncModalFocus } from "../core/modal-shell.js";
import { renderPendingConfirmation, syncPendingConfirmationFocus } from "../core/confirmation.js";
import { captureModalContinuity, restoreModalContinuity } from "../core/modal-continuity.js";
import { captureSettingsFocusContinuity, restoreSettingsFocusContinuity } from "../core/settings-focus-continuity.js";
import { setRenderCallback } from "../core/render-scheduler.js";
import { state } from "../core/state.js";
import { deferTimeInputRender } from "../core/time-input.js";
import { clearLegacyMotionVariables, syncMotionAnimations } from "../core/motion.js";
import { bindHeaderDevControls, syncNativeVisibility } from "../core/runtime.js";
import { renderDeviceReconnectModal, renderUpdateModal } from "../features/firmware-update.js";
import { getDeviceVersionLabel, getHeaderRenderSignature, renderControlModeOverrideBanner, renderDevPanel, renderHeaderAlert, renderHeaderStatus, renderNativeSurfaceShell, renderSystemModal } from "../features/header-status.js";
import { getMqttSensorsModalRenderSignature } from "../features/mqtt-actions.js";
import { updateMqttState } from "../core/feature-state.js";
import { captureQuickStartScrollState, queueQuickStartScrollRestore, renderQuickStartModal } from "../features/quickstart.js";
import { captureCm100CommissioningScrollState, captureHistoryStorageModalScrollState, captureServiceTaskModalScrollState, captureSettingsBackupRestoreModalScrollState, captureWebServerLogScrollState, queueCm100CommissioningScrollRestore, queueHistoryStorageModalScrollRestore, queueServiceTaskModalScrollRestore, queueSettingsBackupRestoreModalScrollRestore, queueWebServerLogScrollRestore, syncWebServerLogStream } from "../features/webserver-logs.js";
import { patchTariffSettings, renderContractPlanner, renderSettingsGroupContent, renderSettingsGroupNav } from "../settings/core.js";
import { renderSettingsFeedback, syncSettingsFeedback } from "../features/settings-feedback.js";
import { renderEnergyView, renderResultsView } from "./energy.js";
import { renderLearningView } from "./learning.js";
import { renderControlReplayView } from "../features/control-replay-view.js";
import { renderOverviewView, syncTechTooltipLayers } from "./heatpump.js";
import { renderDiagnosisView, syncOverviewTrendInteractions } from "./overview.js";
import { renderChillView } from "./chill.js";
import { t } from "../i18n/index.js";

const captureFocusedSettingsField = () => captureSettingsFocusContinuity(state.root, state.appView);
const restoreFocusedSettingsField = (focusState) => restoreSettingsFocusContinuity(state.root, focusState);

export function renderSettingsView() {
    return `
      <section class="oq-settings-view">
        <aside class="oq-settings-view-aside">
          ${renderSettingsGroupNav()}
          <p class="oq-settings-view-note">${escapeHtml(t("shell.settingsNote"))}</p>
        </aside>
        <div class="oq-settings-view-main">
          ${renderSettingsGroupContent()}
        </div>
        ${renderSettingsFeedback()}
      </section>
    `;
  }

  // Results, Diagnose and Energy share the Consumption tab, laid out like Settings with their own side navigation.
  export function renderChartsView() {
    const item = getAppNavItem();
    const buttons = getNavItemViews(item).map((id) => {
      const view = APP_VIEWS.find((entry) => entry.id === id);
      const active = id === state.appView;
      return `<button class="oq-settings-group-button${active ? " is-active" : ""}" type="button" data-oq-action="select-view" data-view-id="${escapeHtml(id)}" aria-pressed="${active}">${renderOqIcon(view.icon, "oq-settings-group-button-icon")}<span class="oq-settings-group-button-label">${escapeHtml(t(view.labelKey))}</span></button>`;
    }).join("");
    return `
      <section class="oq-settings-view">
        <aside class="oq-settings-view-aside">
          <nav class="oq-settings-group-nav" aria-label="${escapeHtml(t("navigation.chartsNavLabel"))}">${buttons}</nav>
        </aside>
        <div class="oq-settings-view-main">
          ${state.appView === "energy" ? renderEnergyView() : state.appView === "diagnosis" ? renderDiagnosisView() : renderResultsView()}
        </div>
      </section>
    `;
  }

  export function renderInitialLoadingView() {
    return renderModalShell({
      modalId: "initial-load",
      titleId: "oq-loading-modal-title",
      kicker: t("navigation.appName"),
      title: t("shell.loadingTitle"),
      backdropClass: "oq-helper-modal-backdrop--loading",
      modalClass: "oq-helper-modal--reconnect oq-helper-modal--loading",
      role: "status",
      ariaLive: "polite",
      bodyMarkup: `
        <p class="oq-helper-modal-copy">${escapeHtml(t("shell.loadingCopy"))}</p>
        <div class="oq-helper-reconnect-status oq-helper-loading-status">
          <span class="oq-helper-reconnect-spinner" aria-hidden="true"></span>
          <div>
            <strong>${escapeHtml(t("shell.firstSync"))}</strong>
            <span>${escapeHtml(t("shell.firstSyncCopy"))}</span>
          </div>
        </div>
      `,
    });
  }

  export function renderCurrentAppView() {
    return state.appView === "overview"
      ? renderOverviewView()
      : state.appView === "control"
      ? renderControlReplayView()
      : state.appView === "energy" || state.appView === "diagnosis" || state.appView === "results"
      ? renderChartsView()
      : state.appView === "learning"
      ? renderLearningView()
      : state.appView === "chill"
      ? renderChillView()
      : renderSettingsView();
  }

  export function renderPoweredByFooter() {
    const version = getDeviceVersionLabel();
    const versionMarkup = version && version !== "—"
      ? `<span class="oq-helper-footer-version">OpenQuatt ${escapeHtml(version)}</span>`
      : "";
    return `
      <footer class="oq-helper-powered-by" aria-label="${escapeHtml(t("shell.platformAria"))}">
        ${versionMarkup}
        <nav class="oq-helper-footer-links" aria-label="${escapeHtml(t("shell.linksAria"))}">
          <a href="https://openquatt.github.io/OpenQuatt/" target="_blank" rel="noreferrer">Docs</a>
          <a href="https://github.com/OpenQuatt/OpenQuatt" target="_blank" rel="noreferrer">GitHub</a>
        </nav>
        <a class="oq-helper-powered-by-link" href="https://esphome.io/" target="_blank" rel="noreferrer" aria-label="${escapeHtml(t("shell.builtWithAria"))}">
          <span>${escapeHtml(t("shell.builtWith"))}</span>
          <img class="oq-helper-powered-by-logo" src="https://media.esphome.io/logo/logo-text-on-light.svg" alt="ESPHome" loading="lazy" decoding="async">
        </a>
      </footer>
    `;
  }

  let deferredProtectedSelect = null;

  export function getActiveProtectedSelect() {
    const active = typeof document !== "undefined" ? document.activeElement : null;
    if (!active || typeof active.matches !== "function") {
      return null;
    }
    const isOverrideDuration = state.systemModal === "control-mode-override-confirm"
      && active.matches("select[data-oq-control-mode-duration]");
    return isOverrideDuration || active.matches("select[data-oq-dev-control]") ? active : null;
  }

  export function deferRenderUntilProtectedSelectSettles(select) {
    if (!select || deferredProtectedSelect === select) {
      return;
    }

    deferredProtectedSelect = select;
    const flush = () => {
      select.removeEventListener("blur", flush);
      select.removeEventListener("change", flush);
      if (deferredProtectedSelect !== select) return;
      deferredProtectedSelect = null;
      window.setTimeout(() => render(), 0);
    };
    select.addEventListener("blur", flush, { once: true });
    select.addEventListener("change", flush, { once: true });
  }

  export function captureSettingsPageScrollState() {
    if (
      state.nativeOpen ||
      !["settings", "learning"].includes(state.appView) ||
      state.renderedAppView !== state.appView ||
      (state.appView === "settings" && state.renderedSettingsGroup !== state.settingsGroup) ||
      (state.appView === "learning" && state.renderedLearningPanel !== state.learningPanel)
    ) {
      return null;
    }

    const scroller = document.scrollingElement || document.documentElement;
    const top = Number(window.scrollY || scroller?.scrollTop || 0);
    if (!Number.isFinite(top) || top <= 0) {
      return null;
    }

    return {
      view: state.appView,
      group: state.settingsGroup,
      learningPanel: state.learningPanel,
      left: Number(window.scrollX || scroller?.scrollLeft || 0),
      top,
    };
  }

  export function queueSettingsPageScrollRestore(scrollState) {
    if (!scrollState) {
      return;
    }

    const token = (state.settingsPageScrollRestoreToken || 0) + 1;
    state.settingsPageScrollRestoreToken = token;
    const restore = () => {
      if (
        token !== state.settingsPageScrollRestoreToken ||
        state.nativeOpen ||
        state.appView !== scrollState.view ||
        (state.appView === "settings" && state.settingsGroup !== scrollState.group) ||
        (state.appView === "learning" && state.learningPanel !== scrollState.learningPanel)
      ) {
        return;
      }

      const scroller = document.scrollingElement || document.documentElement;
      if (!scroller) {
        return;
      }

      const maxTop = Math.max(0, scroller.scrollHeight - scroller.clientHeight);
      const top = Math.min(scrollState.top, maxTop);
      window.scrollTo({ left: scrollState.left, top, behavior: "auto" });
    };

    window.requestAnimationFrame(() => {
      restore();
      window.requestAnimationFrame(restore);
      window.setTimeout(restore, 80);
    });
  }

  // A full render resets the horizontally scrolling tab bars on narrow screens.
  function revealActiveNavItems() {
    for (const [navSelector, itemSelector] of [
      [".oq-helper-app-nav", ".oq-helper-app-tab.is-active"],
      [".oq-settings-group-nav", ".oq-settings-group-button.is-active"],
    ]) {
      const nav = state.root.querySelector(navSelector);
      const item = nav?.querySelector(itemSelector);
      if (!item || nav.scrollWidth <= nav.clientWidth) {
        continue;
      }
      const navBox = nav.getBoundingClientRect();
      const itemBox = item.getBoundingClientRect();
      if (itemBox.left < navBox.left || itemBox.right > navBox.right) {
        nav.scrollLeft += itemBox.left - navBox.left - (navBox.width - itemBox.width) / 2;
      }
    }
  }

  export function render() {
    if (!state.root) {
      return;
    }
    if (deferTimeInputRender()) {
      return;
    }

    const activeProtectedSelect = getActiveProtectedSelect();
    if (activeProtectedSelect) {
      deferRenderUntilProtectedSelectSettles(activeProtectedSelect);
      return;
    }

    deferredProtectedSelect = null;
    syncPerformanceTelemetryPrompt();
    const focusedSettingsField = captureFocusedSettingsField();
    const modalContinuity = captureModalContinuity(state.root);
    const confirmationMarkup = renderPendingConfirmation();
    const oduEepromLauncher = state.root.querySelector('[data-oq-action="open-odu-eeprom-dump-modal"]');
    const oduEepromLauncherFocused = oduEepromLauncher === document.activeElement;

    const webServerLogScrollState = state.systemModal === "webserver-logs"
      ? captureWebServerLogScrollState()
      : null;
    const cm100CommissioningScrollState = state.systemModal === "cm100-commissioning"
      ? captureCm100CommissioningScrollState()
      : null;
    const serviceTaskModalScrollState = String(state.systemModal || "").startsWith("service-task-")
      ? captureServiceTaskModalScrollState()
      : null;
    const pendingHistoryImportFocus = state.settingsStorageImportLink === "pending" || state.settingsStorageFileFocusPending;
    const renderedStoragePage = state.root.querySelector("[data-oq-history-storage-scroller]")?.dataset.oqStoragePage;
    const historyStorageModalScrollState = state.systemModal === "history-storage"
      && renderedStoragePage === state.settingsStoragePage && !pendingHistoryImportFocus
      ? captureHistoryStorageModalScrollState()
      : null;
    const settingsBackupRestoreModalScrollState = state.systemModal === "settings-backup-restore"
      ? captureSettingsBackupRestoreModalScrollState()
      : null;
    const quickStartScrollState = state.quickStartModalOpen
      ? captureQuickStartScrollState()
      : null;
    const settingsPageScrollState = captureSettingsPageScrollState();

    if (state.nativeOpen) {
      state.root.innerHTML = `
        ${renderDevPanel()}
        ${renderNativeSurfaceShell()}
      `;
      syncModalFocus(state.root);
      restoreModalContinuity(state.root, modalContinuity);
      state.renderedAppView = "native";
      state.renderedSettingsGroup = "";
      state.renderedLearningPanel = "";
      state.settingsRenderSignature = "";
      state.headerRenderSignature = getHeaderRenderSignature();
      updateMqttState({ mqttSensorsModalRenderSignature: "" });
      syncNativeVisibility();
      syncWebServerLogStream();
      bindHeaderDevControls();
      syncDocumentTheme();
      syncDocumentTitle();
      queueWebServerLogScrollRestore(webServerLogScrollState);
      queueCm100CommissioningScrollRestore(cm100CommissioningScrollState);
      queueServiceTaskModalScrollRestore(serviceTaskModalScrollState);
      queueHistoryStorageModalScrollRestore(historyStorageModalScrollState);
      queueSettingsBackupRestoreModalScrollRestore(settingsBackupRestoreModalScrollState);
      queueQuickStartScrollRestore(quickStartScrollState);
      return;
    }

    const currentViewContent = renderCurrentAppView();
    const mainContent = state.loadingEntities
      ? `${currentViewContent}${renderInitialLoadingView()}`
      : currentViewContent;
    state.root.innerHTML = `
      ${renderDevPanel()}
      <div class="oq-helper-shell${state.overviewTheme === "dark" ? " oq-helper-shell--dark" : ""}">
        <div class="oq-helper-card">
          <div class="oq-helper-head">
            <div class="oq-helper-brand">
              <div class="oq-helper-logo-lockup">
                <div data-oq-action="matrix-version-tap" style="display:contents">${LOGO_MARKUP}</div>
                ${renderHeaderAlert()}
              </div>
              <p class="oq-helper-lead">${escapeHtml(t("shell.lead"))}</p>
            </div>
            ${renderHeaderStatus()}
          </div>
      ${renderAppNav()}
      ${renderControlModeOverrideBanner()}
      ${mainContent}
      ${renderPoweredByFooter()}
        </div>
      </div>
      ${renderQuickStartModal()}
      ${renderUpdateModal()}
      ${renderSystemModal()}
      ${renderContractPlanner()}
      ${renderTariffCorrections()}
      ${renderDeviceReconnectModal()}
      ${confirmationMarkup}
    `;
    const replacementOduEepromLauncher = state.root.querySelector('[data-oq-action="open-odu-eeprom-dump-modal"]');
    if (oduEepromLauncher && replacementOduEepromLauncher) {
      replacementOduEepromLauncher.replaceWith(oduEepromLauncher);
      if (oduEepromLauncherFocused) oduEepromLauncher.focus({ preventScroll: true });
    }
    syncModalFocus(state.root);
    restoreModalContinuity(state.root, modalContinuity);
    restoreFocusedSettingsField(focusedSettingsField);
    if (confirmationMarkup) syncPendingConfirmationFocus(state.root);
    state.renderedAppView = state.appView;
    state.renderedSettingsGroup = state.appView === "settings" ? state.settingsGroup : "";
    state.renderedLearningPanel = state.appView === "learning" ? state.learningPanel : "";
    state.settingsRenderSignature = state.appView === "settings" ? getSettingsRenderSignature() : "";
    state.headerRenderSignature = getHeaderRenderSignature();
    updateMqttState({
      mqttSensorsModalRenderSignature: state.systemModal === "mqtt-sensors" ? getMqttSensorsModalRenderSignature() : "",
    });
    clearLegacyMotionVariables();
    syncTechTooltipLayers();
    syncWebServerLogStream();
    syncMotionAnimations();
    syncOverviewTrendInteractions();
    syncNativeVisibility();
    revealActiveNavItems();
    patchTariffSettings();
    syncSettingsFeedback(state.root);
    bindHeaderDevControls();
    syncDocumentTheme();
    syncDocumentTitle();
    queueWebServerLogScrollRestore(webServerLogScrollState);
    queueCm100CommissioningScrollRestore(cm100CommissioningScrollState);
    queueServiceTaskModalScrollRestore(serviceTaskModalScrollState);
    queueHistoryStorageModalScrollRestore(historyStorageModalScrollState);
    if (pendingHistoryImportFocus && !confirmationMarkup && !state.loadingEntities) {
      const dialog = state.root.querySelector('[role="dialog"][aria-modal="true"]');
      const heading = dialog?.querySelector("#oq-energy-history-import-title");
      if (heading) {
        state.settingsStorageFileFocusPending = false;
        if (state.settingsStorageImportLink === "pending") state.settingsStorageImportLink = "active";
        heading.focus({ preventScroll: true });
        heading.scrollIntoView({ block: "start" });
        queueHistoryStorageModalScrollRestore(captureHistoryStorageModalScrollState());
      }
    }
    queueSettingsBackupRestoreModalScrollRestore(settingsBackupRestoreModalScrollState);
    queueQuickStartScrollRestore(quickStartScrollState);
    queueSettingsPageScrollRestore(settingsPageScrollState);
  }

setRenderCallback(render);
