import { createCancellationController, downloadBlobFile } from "../core/browser-utils.js";
import { getEntityValue, hasEntity } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { getLearningPanelHref } from "../core/navigation.js";
import { state } from "../core/state.js";
import { archiveDate, archiveDownloadPath, assembleMeasurementArchive, readMeasurementArchivePeriod } from "../features/measurement-archive-export.js";
import { formatDateTime, formatNumber, getIntlLocale, t } from "../i18n/index.js";
import { renderSettingsCompactSwitchControl } from "./controls.js";
import { getSettingsSwitchModel } from "./field-models.js";

const switchKey = "measurementArchiveEnabled";
const statusKey = "measurementArchiveStatus";
const archiveLockId = "measurement-archive-lock";
const statusTranslations = new Map([
  ["off", "measurementArchive.off"],
  ["waiting", "measurementArchive.waiting"],
  ["waiting_clock", "measurementArchive.waiting_clock"],
  ["waiting_sources", "measurementArchive.waiting_sources"],
  ["paused", "measurementArchive.paused"],
  ["recording", "measurementArchive.recording"],
  ["recording_unregistered", "measurementArchive.recording_unregistered"],
  ["storage_unavailable", "measurementArchive.storage_unavailable"],
  ["storage_error", "measurementArchive.storage_error"],
  ["preference_error", "measurementArchive.preference_error"],
  ["archive_unlinked", "measurementArchive.archive_unlinked"],
  ["clearing", "measurementArchive.clearing"],
  ["cleared", "measurementArchive.cleared"],
  ["clear_error", "measurementArchive.clear_error"],
  ["clear_unavailable", "measurementArchive.clear_unavailable"],
]);

let exportRequest = null;
let exportFeedback = null;

const supported = () => hasEntity(switchKey) && hasEntity(statusKey);
const label = (key) => escapeHtml(t(key));

function getArchiveStatusLabel(code) {
  return t(statusTranslations.get(code) ?? "measurementArchive.loading");
}

function readArchiveStatus() {
  const raw = getEntityValue(statusKey);
  const [code] = String(raw ?? "").split("|");
  return {
    code,
    status: getArchiveStatusLabel(code),
    locked: ["archive_unlinked", "storage_unavailable", "clearing", "clear_error"].includes(code),
    snapshot: readMeasurementArchivePeriod(raw),
  };
}

export function canClearMeasurementArchive() {
  const { code, locked } = readArchiveStatus();
  return supported() && hasEntity("measurementArchiveClear") && !exportRequest && !state.loadingEntities
    && !state.busyAction && !state.settingsBackupBusy && statusTranslations.has(code)
    && (code === "clear_error" || (!locked && !["cleared", "clear_unavailable", "storage_error", "preference_error"].includes(code)));
}

export function getMeasurementArchiveStorageSummary() {
  if (!supported()) return null;
  const { code, locked, snapshot, status } = readArchiveStatus();
  const summary = { title: t("measurementArchive.title"), locked, statusPending: !statusTranslations.has(code) };
  if (code === "archive_unlinked") {
    return { ...summary, status: t("settingsStorage.archiveLocked"), message: status };
  }

  const detail = code === "recording_unregistered" ? t("measurementArchive.recording") : status;
  const storageProblem = ["storage_unavailable", "storage_error", "preference_error", "clear_unavailable"].includes(code);
  if (snapshot) {
    const key = snapshot.count === 1 ? "settingsStorage.archiveCountOne" : "settingsStorage.archiveCountOther";
    return { ...summary, status: t(key, { count: formatNumber(snapshot.count) }), detail,
      period: periodText(snapshot), message: storageProblem ? status : "" };
  }
  if (locked || summary.statusPending || storageProblem) return { ...summary, status: detail };
  return { ...summary, status: t("settingsStorage.archiveEmpty"), detail };
}

function archiveModel() {
  const { code, locked, snapshot, status } = readArchiveStatus();
  const offLabel = locked ? t("measurementArchive.blocked") : null;
  const toggle = getSettingsSwitchModel(switchKey, {
    title: t("measurementArchive.enable"), enabled: locked ? false : undefined, offLabel: offLabel ?? undefined,
  });
  toggle.offLabel = offLabel;
  return {
    status,
    snapshot,
    firstDay: snapshot ? archiveDate(snapshot.first) : "",
    lastDay: snapshot ? archiveDate(snapshot.last) : "",
    toggle, locked, empty: code === "off" && !snapshot,
  };
}

function periodText({ first, last }) {
  const start = new Date(first * 1000);
  const end = new Date(last * 1000);
  const options = { dateStyle: "medium" };
  if (start.toDateString() === end.toDateString()) options.timeStyle = "short";
  const formatter = new Intl.DateTimeFormat(getIntlLocale(), options);
  if (typeof formatter.formatRange === "function") return formatter.formatRange(start, end);
  return `${formatDateTime(start, options)} – ${formatDateTime(end, options)}`;
}

const measureCount = ({ count }) => t("measurementArchive.blockCount", { count: formatNumber(count) });
const progressText = () => exportRequest
  ? t("measurementArchive.progress", { done: formatNumber(exportRequest.done), total: formatNumber(exportRequest.total) })
  : exportFeedback === null ? "" : t(exportFeedback);

function archiveLink(panel, target, key) {
  return `<a class="oq-learning-section-link" href="${escapeHtml(getLearningPanelHref(panel))}" data-oq-action="select-learning-panel" data-learning-panel="${panel}" data-learning-target="${target}">${label(key)}</a>`;
}

export function renderMeasurementArchiveSettings() {
  if (!supported()) return "";
  const { status, toggle, locked } = archiveModel();
  return `<section class="oq-settings-section oq-measurement-archive" data-oq-measurement-archive>
    <div class="oq-settings-section-head">
      <h3 id="measurement-archive-settings" tabindex="-1">${label("measurementArchive.title")}</h3>
    </div>
    <div class="oq-archive-heading">
      <div>
        <h4 class="oq-archive-setting-label" id="measurement-archive-switch-label">${label("measurementArchive.enable")}</h4>
        <p data-oq-archive-lock role="status" id="${archiveLockId}">${locked ? escapeHtml(status) : label("measurementArchive.settingsCopy")}</p>
      </div>
      <div data-oq-archive-switch>
        ${renderSettingsCompactSwitchControl(switchKey, t("measurementArchive.enable"), toggle.enabled, toggle.busy,
          null, toggle.offLabel, true, "measurement-archive-switch-label", { blocked: locked, describedBy: locked ? archiveLockId : null })}
      </div>
    </div>
    ${archiveLink("diagnostics", "measurement-archive-data", "measurementArchive.viewArchive")}
  </section>`;
}

export function renderMeasurementArchive() {
  if (!supported()) return "";
  const { status, snapshot, firstDay, lastDay, empty } = archiveModel();
  const inProgress = Boolean(exportRequest);
  return `<section class="oq-settings-section oq-measurement-archive" data-oq-measurement-archive>
    <div class="oq-archive-heading">
      <div><h4 class="oq-learning-diagnostic-title" id="measurement-archive-data" data-oq-focus-key="measurement-archive-data" tabindex="-1">${label("measurementArchive.title")}</h4>
        <p data-oq-archive-status role="status">${escapeHtml(status)}</p></div>
      ${archiveLink("configuration", "measurement-archive-settings", "measurementArchive.configureRecording")}
    </div>
    <p data-oq-archive-empty ${empty ? "" : "hidden"}>${label("measurementArchive.empty")}</p>
    <div class="oq-archive-data" data-oq-archive-data ${snapshot ? "" : "hidden"}>
      <div class="oq-archive-summary">
        <div>
          <span class="oq-archive-label">${label("measurementArchive.periodLabel")}</span>
          <strong data-oq-archive-period>${snapshot ? escapeHtml(periodText(snapshot)) : ""}</strong>
          <p data-oq-archive-count>${snapshot ? escapeHtml(measureCount(snapshot)) : ""}</p>
        </div>
        <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="download-measurement-archive" ${inProgress ? "disabled" : ""}>${label("measurementArchive.downloadAll")}</button>
      </div>
      <details class="oq-archive-day">
        <summary>${label("measurementArchive.chooseDay")}</summary>
        <form action="${escapeHtml(archiveDownloadPath())}" method="get">
          <label>${label("measurementArchive.date")}
            <input class="oq-helper-input" type="date" name="date" required
              min="${firstDay}" max="${lastDay}" value="${lastDay}" ${!snapshot || inProgress ? "disabled" : ""}>
          </label>
          <button class="oq-helper-button oq-helper-button--ghost" type="submit" ${!snapshot || inProgress ? "disabled" : ""}>${label("measurementArchive.download")}</button>
        </form>
      </details>
    </div>
    <div class="oq-archive-feedback" data-oq-archive-feedback ${inProgress || exportFeedback !== null ? "" : "hidden"}>
      <p data-oq-archive-progress role="status">${escapeHtml(progressText())}</p>
      <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="cancel-measurement-archive-download" ${inProgress ? "" : "hidden"}>${label("measurementArchive.cancel")}</button>
    </div>
    <details class="oq-archive-day oq-archive-info">
      <summary>${label("measurementArchive.fields")}</summary>
      <ul>
        <li>${label("measurementArchive.fieldsTemperature")}</li>
        <li>${label("measurementArchive.fieldsHeat")}</li>
        <li>${label("measurementArchive.fieldsOperation")}</li>
      </ul>
      <p>${label("measurementArchive.fieldsWeather")}</p>
    </details>
  </section>`;
}

function patchText(panel, selector, value) {
  const element = panel.querySelector(selector);
  if (element.textContent !== value) element.textContent = value;
  return element;
}

export function patchMeasurementArchive() {
  const panel = state.root?.querySelector("[data-oq-measurement-archive]");
  if (Boolean(panel) !== supported()) return false;
  if (!panel) return true;
  const { status, snapshot, firstDay, lastDay, toggle, locked, empty } = archiveModel();
  if (state.learningPanel === "configuration") {
    const control = panel.querySelector(`[data-control-key="${switchKey}"]`);
    const pill = panel.querySelector("[data-oq-switch-pill]");
    if (!control || !pill) return false;
    control.disabled = toggle.busy || locked;
    control.toggleAttribute("data-oq-switch-blocked", locked);
    if (locked) control.setAttribute("aria-describedby", archiveLockId);
    else control.removeAttribute("aria-describedby");
    control.setAttribute("aria-checked", String(toggle.enabled));
    control.setAttribute("aria-label", toggle.ariaLabel);
    control.dataset.controlState = toggle.nextState;
    control.classList.toggle("is-on", toggle.enabled);
    if (pill.textContent !== toggle.label) pill.textContent = toggle.label;
    pill.classList.toggle("is-on", toggle.enabled);
    patchText(panel, "[data-oq-archive-lock]", locked ? status : t("measurementArchive.settingsCopy"));
    return true;
  }
  const input = panel.querySelector("[name=date]");
  if (!input) return false;
  patchText(panel, "[data-oq-archive-status]", status);
  panel.querySelector("[data-oq-archive-empty]").hidden = !empty;
  patchText(panel, "[data-oq-archive-period]", snapshot ? periodText(snapshot) : "");
  patchText(panel, "[data-oq-archive-count]", snapshot ? measureCount(snapshot) : "");
  const inProgress = Boolean(exportRequest);
  panel.querySelector("[data-oq-archive-data]").hidden = !snapshot;
  panel.querySelector('[data-oq-action="download-measurement-archive"]').disabled = !snapshot || inProgress;
  panel.querySelector('[data-oq-action="cancel-measurement-archive-download"]').hidden = !inProgress;
  patchText(panel, "[data-oq-archive-progress]", progressText());
  panel.querySelector("[data-oq-archive-feedback]").hidden = !inProgress && exportFeedback === null;
  if (document.activeElement !== input && (!input.value || input.value === input.max || input.value < firstDay || input.value > lastDay)) {
    input.value = lastDay;
  }
  input.min = firstDay;
  input.max = lastDay;
  input.disabled = panel.querySelector("[type=submit]").disabled = !snapshot || inProgress;
  return true;
}

async function downloadArchive() {
  if (!supported() || exportRequest) return;
  const { snapshot, firstDay, lastDay } = archiveModel();
  if (!snapshot) return;
  const request = { cancel: createCancellationController(), done: 0, total: 0 };
  exportRequest = request;
  exportFeedback = null;
  try {
    const blob = await assembleMeasurementArchive(snapshot, request.cancel.signal, (done, total) => {
      if (state.appView !== "learning" || state.learningPanel !== "diagnostics") request.cancel.abort();
      Object.assign(request, { done, total });
      patchMeasurementArchive();
    });
    downloadBlobFile(blob, `openquatt-meetarchief-${firstDay}_${lastDay}.json`);
    exportFeedback = "measurementArchive.downloadStarted";
  } catch (_error) {
    exportFeedback = request.cancel.signal.aborted ? "measurementArchive.downloadCancelled" : "measurementArchive.downloadFailed";
  } finally {
    exportRequest = null;
    patchMeasurementArchive();
  }
}

export function handleMeasurementArchiveAction(action) {
  if (action === "download-measurement-archive") {
    void downloadArchive();
    return true;
  }
  if (action === "cancel-measurement-archive-download") {
    exportRequest?.cancel.abort();
    return true;
  }
  return false;
}
