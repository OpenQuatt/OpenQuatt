import { hasEntity, isEntityActive } from "../core/app-shared.js";
import { ENTITY_DEFS } from "../core/config.js";
import { parseEnergyHistoryDateKey, parseEnergyHistoryMetadata } from "../core/energy-history-domain.js";
import { getEntityValue } from "../core/entity-store.js";
import { getLearningPanelHref } from "../core/navigation.js";
import { settingsBackupMqttNeedsPassword } from "../core/settings-backup-domain.js";
import { state } from "../core/state.js";
import { getInstallationLabel, getInstallationTopology } from "../features/device-context.js";
import { getFirmwareCurrentVersion } from "../features/firmware-update.js";
import { canClearDecisionLogHistory, canClearLifetimeEnergyHistory, ENERGY_HISTORY_EXPORT_MODES, getSettingsBackupSelectionSummary, normalizeEnergyHistoryExportMode } from "../features/storage-history.js";
import { getSettingsStatValue, renderSettingsCompactSwitchControl, renderSettingsSection, renderSettingsSelectControl } from "./controls.js";
import { getSettingsSelectModel } from "./field-models.js";
import { getBackupSectionLabels } from "../features/installation-backup.js";
import { getSettingsBackupRestoreSections, getSettingsBackupRestoreSelection } from "../features/storage-history.js";
import { getElectricalLimitBackupRestoreWarning } from "./electrical-limit.js";
import { canClearMeasurementArchive, getMeasurementArchiveStorageSummary } from "./measurement-archive.js";
import { renderHouseLearningStatusMarkup } from "./house-learning.js";
import { escapeHtml } from "../core/html.js";
import { renderModalShell } from "../core/modal-shell.js";
import { formatDate, formatNumber, formatTime, t } from "../i18n/index.js";

  function formatSettingsStoredDaysLabel(value) {
    const text = String(value || "").trim();
    const match = text.match(/^(\d+(?:[.,]\d+)?)\s+(?:records?|dag(?:en)?|days?)$/i);
    if (!match) {
      return text;
    }
    return formatStorageDays(Number(match[1].replace(",", ".")));
  }

  function formatStorageDays(value) {
    if (!Number.isFinite(value) || value <= 0) return t("settingsStorage.eventCountNone");
    const count = formatNumber(value, { maximumFractionDigits: 1 });
    return value === 1
      ? t("settingsStorage.storedDaysOne", { count })
      : t("settingsStorage.storedDaysOther", { count });
  }

  function renderStorageRow(title, copy, control, attributes = "", className = "", copyId = "") {
    if (!control) return "";
    return `
      <div class="oq-settings-storage-row${className ? ` ${className}` : ""}"${attributes}>
        <div class="oq-settings-storage-row-copy">
          <h4>${escapeHtml(title)}</h4>
          ${copy ? `<p${copyId ? ` id="${escapeHtml(copyId)}"` : ""}>${escapeHtml(copy)}</p>` : ""}
        </div>
        ${control}
      </div>
    `;
  }

  function renderSettingsStorageSwitchRow(key, title, copy, { waiting = false, blocked = false, offLabel = null } = {}) {
    if (!hasEntity(key)) return "";
    const enabled = !blocked && isEntityActive(key);
    const busy = waiting || state.loadingEntities || state.busyAction === `switch-${key}`;
    const describedBy = blocked ? `oq-storage-${key}-reason` : "";
    return renderStorageRow(title, copy,
      renderSettingsCompactSwitchControl(key, title, enabled, busy, null, offLabel, true, null, { blocked, describedBy }),
      ` data-oq-settings-field="${escapeHtml(key)}"`, "", describedBy);
  }

  export function renderSettingsStorageSelectRow(key, title, copy) {
    const model = getSettingsSelectModel(key);
    if (!model.available || !model.options.length) return "";

    const control = `<label class="oq-settings-storage-select">${renderSettingsSelectControl(key, model, title)}
      <span class="oq-settings-select-caret" aria-hidden="true"></span>
    </label>`;
    return renderStorageRow(title, copy, control, ` data-oq-settings-field="${escapeHtml(key)}"`, "oq-settings-storage-row--select");
  }

  function shouldRenderSettingsStorageActionButton(key) {
    return hasEntity(key) || (Boolean(ENTITY_DEFS[key]) && !state.optionalMissingEntities?.[key]);
  }

  function renderSettingsStorageActionButton(key, buttonLabel, action, options = {}) {
    if (!shouldRenderSettingsStorageActionButton(key)) {
      return "";
    }

    const entityAvailable = hasEntity(key);
    const busy = entityAvailable && (state.loadingEntities || state.busyAction === key);
    const disabled = options.disabled === true || !entityAvailable;
    const buttonClass = options.buttonClass || "oq-helper-button oq-helper-button--ghost";
    return `
      <button
        class="${escapeHtml(buttonClass)}"
        type="button"
        data-oq-action="${escapeHtml(action)}"
        ${options.ariaLabel ? `aria-label="${escapeHtml(options.ariaLabel)}"` : ""}
        ${busy || disabled ? "disabled" : ""}
      >
        ${escapeHtml(busy ? (options.busyLabel || buttonLabel) : buttonLabel)}
      </button>
    `;
  }

  function getSettingsStorageLoadingLabel(error) {
    return error ? t("settingsStorage.loadingError") : t("settingsStorage.loadingBusy");
  }

  function formatSettingsStorageEventCount(value) {
    const count = Math.max(0, Math.round(Number(value) || 0));
    if (!count) return t("settingsStorage.eventCountNone");
    const formattedCount = formatNumber(count, { maximumFractionDigits: 0 });
    return count === 1
      ? t("settingsStorage.eventCountOne", { count: formattedCount })
      : t("settingsStorage.eventCountOther", { count: formattedCount });
  }

  function formatStorageDateTime(date) {
    const day = formatDate(date, { day: "2-digit", month: "2-digit" });
    const time = formatTime(date, { hour: "2-digit", minute: "2-digit" });
    return `${day} ${time}`;
  }

  function formatStorageTimestamp(seconds) {
    return Number.isFinite(seconds) && seconds > 0 ? formatStorageDateTime(new Date(seconds * 1000)) : "—";
  }

  function formatLegacyStorageTimestamp(value) {
    // Older firmware reports a local day and time without a year.
    const match = /^(\d{2})-(\d{2}) (\d{2}):(\d{2})$/.exec(value ?? "");
    if (!match) return "—";
    const [, day, month, hour, minute] = match.map(Number);
    const parsed = parseEnergyHistoryDateKey(2020 * 10000 + month * 100 + day);
    if (!parsed || hour > 23 || minute > 59) return "—";
    parsed.date.setHours(hour, minute);
    return formatStorageDateTime(parsed.date);
  }

  function getDiagnosisStorageLabel() {
    const value = hasEntity("trendHistoryFlashAvailable")
      ? getSettingsStatValue("trendHistoryFlashAvailable")
      : state.trendHistoryMetadataSignature
        ? state.trendHistoryMetadata?.available || t("settingsStorage.liveOnly")
        : getSettingsStorageLoadingLabel(state.trendHistoryMetadataError);
    if (/^Opgeslagen in flash: leeg$/.test(value)) {
      return t("settingsStorage.eventCountNone");
    }
    const match = value.match(/^Opgeslagen in flash: (\d+(?:[.,]\d+)?) (dagen|uur|min)$/);
    if (!match) {
      return formatSettingsStoredDaysLabel(value);
    }
    const duration = Number(match[1].replace(",", "."));
    const count = formatNumber(duration, { maximumFractionDigits: 1 });
    if (match[2] === "uur") return t("settingsStorage.durationHours", { count });
    if (match[2] === "min") return t("settingsStorage.durationMinutes", { count });
    return duration === 1 ? t("settingsStorage.storedDaysOne", { count }) : t("settingsStorage.storedDaysOther", { count });
  }

  function getDecisionStorageLabel(metadata) {
    if (!state.decisionLogStorageMetadataSignature) {
      return getSettingsStorageLoadingLabel(state.decisionLogStorageMetadataError);
    }
    if (!metadata.available) return t("settingsStorage.notAvailable");
    return formatSettingsStorageEventCount(metadata.storedEvents);
  }

  function getEnergyStorageLabel(metadata) {
    if (metadata.storedDayCount > 0) return formatStorageDays(metadata.storedDayCount);
    const legacy = hasEntity("lifetimeEnergyHistoryAvailable") ? getSettingsStatValue("lifetimeEnergyHistoryAvailable") : "";
    if (/^\d/.test(legacy)) return formatSettingsStoredDaysLabel(legacy);
    if (metadata.hourStoredDayCount > 0) {
      return t("settingsStorage.storedHourDays", { days: formatStorageDays(metadata.hourStoredDayCount) });
    }
    if (/^Niet beschikbaar$/.test(legacy) ||
        (String(state.energyHistoryRaw).includes("@day_retention|") && !metadata.dayPartitionAvailable)) {
      return t("settingsStorage.notAvailable");
    }
    if (state.energyHistoryRaw || state.energyHistorySignature || /^Geen data$/.test(legacy)) {
      return t("settingsStorage.eventCountNone");
    }
    return legacy || getSettingsStorageLoadingLabel(state.energyHistoryError);
  }

  function getStorageSection(page) {
    if (page === "diagnosis" && hasEntity("trendHistoryEnabled")) {
      const recording = isEntityActive("trendHistoryEnabled");
      const saving = recording && isEntityActive("trendHistoryFlashEnabled");
      return {
        title: t("settingsStorage.pageDiagnosisTitle"),
        status: getDiagnosisStorageLabel(),
        lastStored: formatLegacyStorageTimestamp(state.trendHistoryMetadata?.lastFlush ||
          getSettingsStatValue("trendHistoryFlashLastFlush")),
        detail: saving ? t("settingsStorage.metricKept") : t("settingsStorage.storagePaused"),
      };
    }
    if (page === "decision-log" && hasEntity("decisionLogHistoryEnabled")) {
      const metadata = state.decisionLogStorageMetadata ?? {};
      const retentionDays = formatNumber(metadata.retentionDays || 7);
      return {
        title: t("settingsStorage.pageLogTitle"),
        status: getDecisionStorageLabel(metadata),
        lastStored: state.decisionLogStorageMetadataSignature ? formatStorageTimestamp(metadata.lastFlushEpochS) : "—",
        retentionDays,
        detail: isEntityActive("decisionLogHistoryEnabled")
          ? t("settingsStorage.metricLogMax", { days: retentionDays })
          : t("settingsStorage.storagePaused"),
      };
    }
    if (page === "energy" && hasEntity("lifetimeEnergyHistoryEnabled")) {
      const metadata = parseEnergyHistoryMetadata(state.energyHistoryRaw);
      const lastStored = Math.max(metadata.dayLastWriteTimestampS, metadata.hourLastWriteTimestampS);
      return {
        title: t("settingsStorage.pageEnergyTitle"),
        status: getEnergyStorageLabel(metadata),
        lastStored: lastStored ? formatStorageTimestamp(lastStored)
          : formatLegacyStorageTimestamp(getSettingsStatValue("lifetimeEnergyHistoryLastWrite")),
        detail: isEntityActive("lifetimeEnergyHistoryEnabled") ? t("settingsStorage.metricKept") : t("settingsStorage.dailyStoragePaused"),
      };
    }
    if (page === "learning-data") return getLearningStorageSummary();
    if (page === "measurement-archive") return getMeasurementArchiveStorageSummary();
    return null;
  }

  function renderStorageRowContent({ title, status, detail }) {
    return `<strong>${escapeHtml(title)}</strong>
      <span class="oq-settings-storage-status">
        <strong>${escapeHtml(status)}</strong>${detail ? `<span>${escapeHtml(detail)}</span>` : ""}
      </span>`;
  }

  function getLearningStorageSummary() {
    if (!hasEntity("houseLearningEnabled")) return null;
    const enabled = getEntityValue("houseLearningEnabled");
    const status = enabled === true ? t("settingsStorage.learningOn")
      : enabled === false ? t("settingsStorage.learningOff") : t("settingsStorage.loadingBusy");
    return {
      title: t("houseLearning.export.label"),
      status,
      detail: t("settingsStorage.learningDataDetail"),
    };
  }

  function renderStorageRows({ includeLearning = false } = {}) {
    const pages = ["diagnosis", "decision-log", "energy"];
    if (includeLearning) pages.push("learning-data", "measurement-archive");
    const items = pages.map((page) => {
      const section = getStorageSection(page);
      if (!section) return "";
      return `<li><button class="oq-settings-storage-link" type="button" aria-haspopup="dialog" data-oq-action="open-storage-${page}">
        ${renderStorageRowContent(section)}
      </button></li>`;
    });
    return items.some(Boolean) ? `<ul class="oq-settings-storage-list">${items.join("")}</ul>` : "";
  }

  export function renderSettingsTrendSection() {
    const rows = renderStorageRows({ includeLearning: true });
    if (!rows) return "";
    return renderSettingsSection(
      t("settingsStorage.sectionGroup"),
      t("settingsStorage.sectionTitle"),
      t("settingsStorage.sectionCopy"),
      rows,
    );
  }

  export function renderSettingsEnergyHistoryImportPanel() {
    const title = `<h4 id="oq-energy-history-import-title" tabindex="-1">${escapeHtml(t("settingsStorage.importTitle"))}</h4>`;
    if (!hasEntity("lifetimeEnergyHistoryEnabled")) {
      return state.settingsStorageImportLink && !state.loadingEntities
        ? `<div class="oq-settings-storage-import">${title}<p>${escapeHtml(t("settingsStorage.importUnavailable"))}</p></div>`
        : "";
    }

    const dailyCount = state.energyHistoryImportRecords.length;
    const hourDayCount = new Set(state.energyHistoryImportHourRecords.map((record) => record.dateKey)).size;
    const recordParts = [];
    if (dailyCount > 0) {
      recordParts.push(t("settingsStorage.importDayRecords", { count: formatNumber(dailyCount, { maximumFractionDigits: 0 }) }));
    }
    if (hourDayCount > 0) {
      recordParts.push(t("settingsStorage.importHourDays", { count: formatNumber(hourDayCount, { maximumFractionDigits: 0 }) }));
    }
    if (state.energyHistoryImportRange) {
      recordParts.push(state.energyHistoryImportRange);
    }
    if (state.energyHistoryImportSource) {
      recordParts.push(state.energyHistoryImportSource);
    }
    if (state.energyHistoryImportInvalidCount > 0) {
      recordParts.push(t("settingsStorage.importInvalidLines", { count: formatNumber(state.energyHistoryImportInvalidCount, { maximumFractionDigits: 0 }) }));
    }

    const hasFile = Boolean(state.energyHistoryImportFileName);
    const hasRecords = dailyCount > 0 || hourDayCount > 0;
    const clearPending = state.busyAction === "lifetimeEnergyHistoryClear";
    const progress = Number(state.energyHistoryImportProgressPercent || 0);
    const importLabel = state.energyHistoryImportBusy
      ? progress > 0 ? t("settingsStorage.importBusyProgress", { progress }) : t("settingsStorage.importBusy")
      : t("settingsStorage.importAction");

    return `
      <div class="oq-settings-storage-import">
        <div class="oq-settings-storage-import-head">
          <div>
            ${title}
            <p>${escapeHtml(t("settingsStorage.importCopy"))}</p>
            <p><a href="https://github.com/OpenQuatt/cic-insights-exporter" target="_blank" rel="noopener noreferrer">${escapeHtml(t("settingsStorage.importExporterLink"))}</a></p>
          </div>
          ${!hasFile ? `
            <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-energy-history-import-file">
              ${escapeHtml(t("settingsStorage.importChoose"))}
            </button>
          ` : ""}
        </div>
        ${hasFile ? `
          <div class="oq-settings-storage-import-card">
            <div class="oq-settings-storage-import-file">
              <strong>${escapeHtml(state.energyHistoryImportFileName)}</strong>
              ${recordParts.length ? `<p>${escapeHtml(recordParts.join(" · "))}</p>` : ""}
              ${state.energyHistoryImportNotice ? `<p class="oq-settings-storage-import-notice" role="status">${escapeHtml(state.energyHistoryImportNotice)}</p>` : ""}
              ${state.energyHistoryImportError ? `<p class="oq-settings-storage-import-error" role="alert">${escapeHtml(state.energyHistoryImportError)}</p>` : ""}
            </div>
            <div class="oq-settings-storage-import-actions">
              <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="clear-energy-history-import-file" ${state.energyHistoryImportBusy ? "disabled" : ""}>
                ${escapeHtml(t("settingsStorage.importClear"))}
              </button>
              <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="import-energy-history-file" ${state.energyHistoryImportBusy || clearPending || !hasRecords ? "disabled" : ""}>
                ${escapeHtml(importLabel)}
              </button>
            </div>
          </div>
        ` : `
          ${state.energyHistoryImportNotice ? `<p class="oq-settings-storage-import-notice" role="status">${escapeHtml(state.energyHistoryImportNotice)}</p>` : ""}
          ${state.energyHistoryImportError ? `<p class="oq-settings-storage-import-error" role="alert">${escapeHtml(state.energyHistoryImportError)}</p>` : ""}
        `}
      </div>
    `;
  }

  export function renderSettingsEnergyHistoryExportPanel() {
    if (!hasEntity("lifetimeEnergyHistoryEnabled")) {
      return "";
    }

    const mode = normalizeEnergyHistoryExportMode(state.energyHistoryExportMode);
    const options = ENERGY_HISTORY_EXPORT_MODES.map((option) => `
      <option value="${escapeHtml(option.id)}" ${option.id === mode ? "selected" : ""}>
        ${escapeHtml(option.labelKey ? t(option.labelKey) : option.label)}
      </option>
    `).join("");
    const exportDisabled = state.energyHistoryExportBusy || state.busyAction === "lifetimeEnergyHistoryClear";
    const exportLabel = state.energyHistoryExportBusy ? t("settingsStorage.exportBusy") : t("settingsStorage.exportAction");

    return `
      <div class="oq-settings-storage-import oq-settings-storage-export">
        <div class="oq-settings-storage-import-head">
          <div>
            <h4>${escapeHtml(t("settingsStorage.exportTitle"))}</h4>
            <p>${escapeHtml(t("settingsStorage.exportCopy"))}</p>
          </div>
          <div class="oq-settings-storage-export-controls">
            <select class="oq-helper-select oq-settings-storage-export-select" aria-label="${escapeHtml(t("settingsStorage.exportScope"))}" data-oq-energy-history-export-mode="true" ${exportDisabled ? "disabled" : ""}>
              ${options}
            </select>
            <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="export-energy-history" ${exportDisabled ? "disabled" : ""}>
              ${escapeHtml(exportLabel)}
            </button>
          </div>
        </div>
        ${state.energyHistoryExportNotice ? `<p class="oq-settings-storage-import-notice" role="status">${escapeHtml(state.energyHistoryExportNotice)}</p>` : ""}
        ${state.energyHistoryExportError ? `<p class="oq-settings-storage-import-error" role="alert">${escapeHtml(state.energyHistoryExportError)}</p>` : ""}
      </div>
    `;
  }

  function renderStorageGroup(title, contents) {
    return contents ? `<section class="oq-settings-storage-group"><h3>${escapeHtml(title)}</h3>${contents}</section>` : "";
  }

  function renderStorageFileActions() {
    const importer = renderSettingsEnergyHistoryImportPanel();
    if (!importer) return "";
    return `<details class="oq-settings-storage-files"${state.settingsStorageFilesOpen ? " open" : ""}>
      <summary data-oq-action="toggle-storage-files">${escapeHtml(t("settingsStorage.transferTitle"))}</summary>
      <div class="oq-settings-storage-file-body">${importer}${renderSettingsEnergyHistoryExportPanel()}</div>
    </details>`;
  }

  function renderStorageSaveAction(key, action, enabled, copy = t("settingsStorage.extraSaveCopy"), label = t("settingsStorage.flushNowAction")) {
    return renderStorageRow(t("settingsStorage.extraSave"), copy,
      renderSettingsStorageActionButton(key, label, action, {
        disabled: !enabled,
        busyLabel: t("settingsStorage.flushingBusy"),
      }));
  }

  function renderStorageClearAction(key, action, enabled, copy, ariaLabel) {
    if (!hasEntity(key)) return "";
    return renderStorageRow(t("settingsStorage.clearHistoryAction"), copy,
      renderSettingsStorageActionButton(key, t("settingsStorage.clearButton"), action, {
        disabled: !enabled,
        buttonClass: "oq-helper-button oq-helper-button--ghost oq-settings-storage-clear",
        ariaLabel,
        busyLabel: t("settingsStorage.clearingBusy"),
      }));
  }

  function renderStorageDetailsAction(target, title, copy) {
    const link = `<a class="oq-helper-button oq-helper-button--ghost oq-settings-storage-details-link"
      href="${escapeHtml(getLearningPanelHref("diagnostics"))}" data-oq-action="select-learning-panel"
      data-learning-panel="diagnostics" data-learning-target="${target}">${escapeHtml(t("settingsStorage.openLearningDetails"))}</a>`;
    return renderStorageRow(title, copy, link);
  }

  function renderStorageStatistics(section, page) {
    if (!section) return "";
    let rows = [[t("settingsStorage.savedArchive"), section.status], [t("settingsStorage.lastStored"), section.lastStored]];
    if (page === "learning-data") {
      rows = [[t("settingsStorage.storageStatus"), section.status], [t("settingsStorage.learningContents"), section.detail]];
    } else if (page === "measurement-archive") {
      rows = section.period
        ? [[t("settingsStorage.savedArchive"), section.status], [t("measurementArchive.periodLabel"), section.period]]
        : [[t(section.detail ? "settingsStorage.savedArchive" : "settingsStorage.storageStatus"), section.status],
          [t("settingsStorage.storageStatus"), section.detail]];
    }
    const metrics = rows.filter(([, value]) => value);
    return `<dl class="oq-settings-storage-current${metrics.length === 1 ? " oq-settings-storage-current--single" : ""}">
      ${metrics.map(([label, value]) => `<div><dt>${escapeHtml(label)}</dt><dd>${escapeHtml(value)}</dd></div>`).join("")}
    </dl>`;
  }

  export function renderSettingsHistoryStorageModal() {
    const currentPage = state.settingsStoragePage;
    const page = ["diagnosis", "decision-log", "energy", "learning-data", "measurement-archive"].includes(currentPage)
      ? currentPage : "overview";
    const section = getStorageSection(page);
    const overview = page === "overview";
    const back = !overview && (state.settingsStorageHasOverview || state.settingsStorageImportLink)
      ? `<button class="oq-settings-storage-back" type="button" data-oq-action="back-storage-overview"><span aria-hidden="true">←</span> ${escapeHtml(t("settingsStorage.backOverview"))}</button>`
      : "";
    const status = renderStorageStatistics(section, page);
    let settings = "";
    let actions = "";

    if (section && page === "diagnosis") {
      settings = [
        renderSettingsStorageSwitchRow("trendHistoryEnabled", t("settingsStorage.rowRecentData"), t("settingsStorage.rowRecentDataCopy")),
        renderSettingsStorageSwitchRow("trendHistoryFlashEnabled", t("settingsStorage.rowFlashData"), t("settingsStorage.rowFlashDataCopy")),
      ].join("");
      const saving = isEntityActive("trendHistoryEnabled") && isEntityActive("trendHistoryFlashEnabled");
      actions = renderStorageSaveAction("trendHistoryFlush", "flush-trend-history", saving);
    } else if (section && page === "decision-log") {
      settings = renderSettingsStorageSwitchRow("decisionLogHistoryEnabled", t("settingsStorage.rowLogKeep"),
        t("settingsStorage.rowLogKeepCopy", { days: section.retentionDays }));
      actions = [
        renderStorageSaveAction("decisionLogHistoryFlush", "flush-decision-log-history", isEntityActive("decisionLogHistoryEnabled")),
        renderStorageClearAction("decisionLogHistoryClear", "clear-decision-log-history", canClearDecisionLogHistory(),
          t("settingsStorage.clearLogCopy"), t("settingsStorage.clearLogButtonLabel")),
      ].join("");
    } else if (page === "energy") {
      const files = renderStorageFileActions();
      if (section) {
        settings = [
          renderSettingsStorageSwitchRow("lifetimeEnergyHistoryEnabled", t("settingsStorage.rowDayKeep"), t("settingsStorage.rowDayKeepCopy")),
          renderSettingsStorageSelectRow("lifetimeEnergyHourRetention", t("settingsStorage.rowHourKeep"), t("settingsStorage.rowHourKeepCopy")),
        ].join("");
        actions = [
          renderStorageSaveAction("lifetimeEnergyHistoryCapture", "save-lifetime-energy-history", isEntityActive("lifetimeEnergyHistoryEnabled"),
            t("settingsStorage.extraSaveEnergyCopy"), t("settingsStorage.captureTodayAction")),
          files,
          renderStorageClearAction("lifetimeEnergyHistoryClear", "clear-lifetime-energy-history", canClearLifetimeEnergyHistory(),
            t("settingsStorage.clearEnergyCopy"), t("settingsStorage.clearEnergyButtonLabel")),
        ].join("");
      } else {
        actions = files;
      }
    } else if (section && page === "learning-data") {
      settings = renderSettingsStorageSwitchRow("houseLearningEnabled", t("houseLearning.switch.label"),
        t("settingsStorage.learningSwitchCopy"), { waiting: Boolean(state.busyAction) || state.houseLearningReset === "pending" });
      actions = [
        renderStorageDetailsAction("learning-data",
          t("settingsStorage.learningDetailsTitle"), t("settingsStorage.learningDetailsCopy")),
        renderStorageClearAction("houseLearningReset", "clear-house-learning-data",
          !state.busyAction && !state.settingsBackupBusy && state.houseLearningReset !== "pending",
          t("houseLearning.reset.confirmCopy"), t("houseLearning.reset.button")),
        state.houseLearningReset ? renderHouseLearningStatusMarkup() : "",
      ].join("");
    } else if (section && page === "measurement-archive") {
      settings = renderSettingsStorageSwitchRow("measurementArchiveEnabled", t("measurementArchive.enable"),
        section.message || (section.locked ? section.status : t("measurementArchive.settingsCopy")), {
          waiting: Boolean(state.busyAction) || section.statusPending,
          blocked: section.locked,
          offLabel: section.locked ? t("measurementArchive.blocked") : null,
        });
      actions = [
        renderStorageDetailsAction("measurement-archive-data",
          t("settingsStorage.archiveDetailsTitle"), section.locked ? "" : t("settingsStorage.archiveDetailsCopy")),
        renderStorageClearAction("measurementArchiveClear", "clear-measurement-archive", canClearMeasurementArchive(),
          t("measurementArchive.clearCopy"), t("measurementArchive.clearButtonLabel")),
      ].join("");
    }

    return renderModalShell({
      id: "system",
      titleId: `oq-history-storage-${page}-title`,
      kicker: overview ? t("settingsStorage.sectionGroup") : t("settingsStorage.sectionTitle"),
      title: section?.title || (page === "energy" ? t("settingsStorage.pageEnergyTitle") : t("settingsStorage.sectionTitle")),
      copy: overview ? t("settingsStorage.sectionCopy") : "",
      className: "oq-helper-modal--scrollable oq-settings-storage-modal",
      sectionAttributes: `data-oq-history-storage-scroller data-oq-storage-page="${escapeHtml(page)}"`,
      closeAction: "close-system-modal",
      closeLabel: t("common.close"),
      body: overview ? renderStorageRows() : `${back}${status}
        ${renderStorageGroup(t("settingsStorage.settingsTitle"), settings)}
        ${renderStorageGroup(t("settingsStorage.actionsTitle"), actions)}`,
    });
  }

  export function renderSettingsBackupSection() {
    const busy = state.settingsBackupBusy;
    const labels = getBackupSectionLabels();
    const progress = state.installationBackupProgress;

    return renderSettingsSection(
      t("settingsStorage.backupGroup"),
      t("settingsStorage.backupTitle"),
      t("settingsStorage.backupCopy"),
      `
        <div class="oq-settings-backup-shell">
          <div class="oq-settings-backup-actions">
            <button
              class="oq-helper-button oq-helper-button--primary"
              type="button"
              data-oq-action="download-installation-backup"
              ${busy ? "disabled" : ""}
            >
              ${escapeHtml(t(state.settingsBackupExportSection === "all" ? "settingsStorage.backupDownloading" : "settingsStorage.backupDownload"))}
            </button>
            <button
              class="oq-helper-button oq-helper-button--ghost"
              type="button"
              data-oq-action="open-settings-backup-import"
              ${busy ? "disabled" : ""}
            >
              ${escapeHtml(t("settingsStorage.backupRestore"))}
            </button>
          </div>
          ${state.settingsBackupExportSection ? `<div class="oq-settings-backup-progress">
            <p role="status">${escapeHtml(progress
              ? progress.section === "energy" ? t("installationBackup.energyProgress")
                : t("installationBackup.progress", { done: formatNumber(progress.done), total: formatNumber(progress.total) })
              : t("settingsStorage.backupDownloading"))}</p>
            <button type="button" class="oq-helper-button oq-helper-button--ghost" data-oq-action="cancel-installation-backup">${escapeHtml(t("installationBackup.cancel"))}</button>
          </div>` : ""}
          <p class="oq-settings-action-note">${escapeHtml(t("settingsStorage.backupNote"))}</p>
          ${state.settingsBackupError ? `<p class="oq-settings-backup-error">${escapeHtml(state.settingsBackupError)}</p>` : ""}
          <div class="oq-settings-backup-parts">
            <h4>${escapeHtml(t("installationBackup.separateDownloads"))}</h4>
            <div class="oq-settings-backup-part-actions">
              ${Object.entries(labels).map(([key, label]) => `
                <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="download-${key}-backup"
                  aria-label="${escapeHtml(t("installationBackup.downloadSection", { section: label }))}" ${busy ? "disabled" : ""}>${escapeHtml(state.settingsBackupExportSection === key ? t("settingsStorage.backupDownloading") : label)}</button>
              `).join("")}
            </div>
          </div>
        </div>
      `,
    );
  }

  export function renderSettingsBackupImportModal() {
    const busy = state.settingsBackupBusy;
    return renderModalShell({
      id: "system",
      titleId: "oq-backup-import-modal-title",
      kicker: t("settingsStorage.restoreImportKicker"),
      title: t("settingsStorage.restoreImportTitle"),
      copy: t("settingsStorage.restoreImportCopy"),
      className: "oq-helper-modal--wide",
      sectionAttributes: "data-oq-settings-backup-file-dialog",
      closeAction: busy ? "" : "close-system-modal",
      closeLabel: t("settingsStorage.restoreImportClose"),
      body: `
          <div class="oq-helper-modal-row">
            <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreImportFileLabel"))}</span>
            <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="select-settings-backup-file" ${busy ? "disabled" : ""}>
              ${escapeHtml(t("settingsStorage.importChoose"))}
            </button>
            <span class="oq-helper-modal-subvalue">${escapeHtml(t("settingsStorage.restoreImportFileHint"))}</span>
          </div>
          ${state.settingsBackupError ? `<p class="oq-settings-backup-error">${escapeHtml(state.settingsBackupError)}</p>` : ""}`,
      actions: `<button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="close-system-modal" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsStorage.restoreCancel"))}</button>`,
    });
  }

  function getBackupRestoreSectionDetail(key, draft) {
    const history = draft.history;
    if (key === "settings" && draft.settingsIncluded !== false)
      return t(draft.tariffs ? "installationBackup.settingsWithTariffs" : "installationBackup.settingsContents");
    if (key === "energy" && history?.energy) {
      const { records, hourRecords } = history.energy;
      return t("installationBackup.restoreEnergy", { days: formatNumber(records.length), hours: formatNumber(hourRecords.length) });
    }
    if (key === "learning" && (history?.learningJournal || history?.learning)) {
      return t(history.learningJournal ? "installationBackup.recordsAvailable" : "installationBackup.recordsExportOnly",
        { count: formatNumber(history.learning ?? 0) });
    }
    if (key === "measurements") {
      if (history?.archiveOmitted) return t("installationBackup.archiveOmitted");
      if (history?.measurements) return t(history.measurementArchive ? "installationBackup.recordsAvailable" : "installationBackup.recordsExportOnly",
        { count: formatNumber(history.measurements) });
    }
    return t("installationBackup.noRecords");
  }

  export function renderSettingsBackupRestoreModal() {
    const draft = state.settingsBackupDraft;
    if (!draft) {
      return "";
    }

    const summary = draft.summary || getSettingsBackupSelectionSummary(draft);
    const history = draft.history;
    const available = getSettingsBackupRestoreSections(draft);
    const selection = getSettingsBackupRestoreSelection(draft);
    const anySelected = Object.values(selection).some(Boolean);
    const busy = state.settingsBackupBusy;
    const progress = state.installationBackupRestoreProgress;
    const progressLabel = progress && (progress.section === "refresh"
      ? t("installationBackup.restoreRefresh")
      : t("installationBackup.restoreStage", { section: getBackupSectionLabels()[progress.section] }));
    const progressCount = progress?.total > 0 ? t(
      progress.section === "measurements" ? "installationBackup.restoreArchiveProgress" : "installationBackup.restoreEnergyProgress",
      { done: formatNumber(progress.done), total: formatNumber(progress.total) },
    ) : "";
    const sourceInstallation = String(draft.source?.installation || draft.source?.device || t("common.unknown"));
    const currentInstallation = getInstallationLabel();
    const sourceVersion = String(draft.source?.firmware_version || t("common.unknown"));
    const sourceChannel = String(draft.source?.firmware_channel || "").trim() || t("common.unknown");
    const sourceTopology = String(draft.source?.topology || "").trim() || t("common.unknown");
    const currentVersion = getFirmwareCurrentVersion();
    const currentTopology = typeof getInstallationTopology === "function"
      ? getInstallationTopology()
      : "";
    const topologyMismatch = sourceTopology !== t("common.unknown") && currentTopology && sourceTopology !== currentTopology;
    const installationMismatch = sourceInstallation !== t("common.unknown") && sourceInstallation !== currentInstallation;
    const mqtt = draft.mqtt;
    const mqttNeedsPassword = selection.settings && settingsBackupMqttNeedsPassword(mqtt);
    const mqttPasswordMissing = mqttNeedsPassword && !String(state.settingsBackupMqttPassword || "");
    const mqttValue = mqtt ? (mqtt.enabled ? t("settingsStorage.restoreMqttOn") : t("settingsStorage.restoreMqttOff")) : t("settingsStorage.restoreMqttMissing");
    const mqttMeta = mqtt
      ? t("settingsStorage.restoreMqttMeta", { broker: mqtt.broker || t("settingsStorage.restoreMqttNoBroker"), port: mqtt.port, pass: mqtt.password_was_set ? t("settingsStorage.restoreMqttPassSet") : t("settingsStorage.restoreMqttPassUnset") })
      : t("settingsStorage.restoreMqttMetaMissing");
    const warningText = topologyMismatch || installationMismatch
      ? t("settingsStorage.restoreWarnMismatch")
      : selection.settings && summary.requiredMissing
        ? t("settingsStorage.restoreWarnMissing")
        : selection.settings ? t("settingsStorage.restoreWarnSkip") : "";
    const electricalRestoreWarning = selection.settings && hasEntity("electricalCurrentLimit")
      ? getElectricalLimitBackupRestoreWarning(draft.settings)
      : "";

    return renderModalShell({
      id: "system",
      titleId: "oq-backup-modal-title",
      kicker: t("settingsStorage.restoreKicker"),
      title: t("settingsStorage.restoreTitle"),
      copy: t(history ? "installationBackup.restoreCopy" : "settingsStorage.restoreCopy"),
      className: "oq-helper-modal--wide oq-helper-modal--scrollable",
      sectionAttributes: "data-oq-settings-backup-restore-scroller",
      closeAction: busy ? "" : "close-system-modal",
      closeLabel: t("settingsStorage.restoreClose"),
      body: `
          <fieldset class="oq-settings-backup-choices">
            <legend>${escapeHtml(t("installationBackup.restoreSelection"))}</legend>
            <div class="oq-helper-modal-grid oq-settings-backup-modal-grid">
              ${Object.entries(getBackupSectionLabels()).filter(([key]) => history || key === "settings").map(([key, label]) => {
                const detail = getBackupRestoreSectionDetail(key, draft);
                return `<div class="oq-helper-modal-row">
                  <label class="oq-settings-backup-choice">
                    <input type="checkbox" data-oq-backup-section="${key}" ${selection[key] ? "checked" : ""}
                      ${busy || !available[key] ? "disabled" : ""} aria-describedby="oq-backup-${key}-detail">
                    <span>${escapeHtml(label)}</span>
                  </label>
                  <span class="oq-helper-modal-subvalue" id="oq-backup-${key}-detail">${escapeHtml(detail)}</span>
                </div>`;
              }).join("")}
            </div>
          </fieldset>
          <div class="oq-helper-modal-grid oq-settings-backup-modal-grid">
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreFrom"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(sourceInstallation)}</strong>
              <span class="oq-helper-modal-subvalue">${escapeHtml(t("settingsStorage.restoreTopo", { topo: sourceTopology, version: sourceVersion }))}</span>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreCurrent"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(currentInstallation)}</strong>
              <span class="oq-helper-modal-subvalue">${escapeHtml(t("settingsStorage.restoreCurrentSub", { topo: currentTopology, version: currentVersion || t("common.unknown") }))}</span>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreChannel"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(sourceChannel)}</strong>
              <span class="oq-helper-modal-subvalue">${escapeHtml(t("settingsStorage.restoreSchema", { version: String(draft.schema_version || 1) }))}</span>
            </div>
            ${selection.settings && Object.hasOwn(draft, "flow_calibration") ? `<div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("storageHistory.flowCurve"))}</span>
              <span class="oq-helper-modal-subvalue">${escapeHtml(t("storageHistory.flowCurveRestoreCondition"))}</span>
            </div>` : ""}
            ${selection.settings ? `<div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreSettings"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(t("settingsStorage.restoreSettingsValue", { total: formatNumber(summary.requiredPresent + summary.optionalPresent) }))}</strong>
              <span class="oq-helper-modal-subvalue">${escapeHtml(summary.differenceCount ? t("settingsStorage.restoreSettingsDiff", { diff: formatNumber(summary.differenceCount, { maximumFractionDigits: 0 }), unit: summary.differenceCount === 1 ? t("settingsStorage.restoreDiffOne") : t("settingsStorage.restoreDiffOther"), present: formatNumber(summary.currentPresent, { maximumFractionDigits: 0 }), unknown: formatNumber(summary.unknown, { maximumFractionDigits: 0 }) }) : t("settingsStorage.restoreSettingsMatch", { present: formatNumber(summary.currentPresent, { maximumFractionDigits: 0 }), unknown: formatNumber(summary.unknown, { maximumFractionDigits: 0 }) }))}</span>
            </div>
            <div class="oq-helper-modal-row">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreMqtt"))}</span>
              <strong class="oq-helper-modal-value">${escapeHtml(mqttValue)}</strong>
              <span class="oq-helper-modal-subvalue">${escapeHtml(mqttMeta)}</span>
            </div>` : ""}
          </div>
          ${mqttNeedsPassword ? `
            <label class="oq-settings-backup-mqtt-password">
              <span class="oq-helper-modal-label">${escapeHtml(t("settingsStorage.restoreMqttPassLabel"))}</span>
              <input
                class="oq-helper-input"
                type="password"
                autocomplete="current-password"
                data-oq-backup-mqtt-password="true"
                placeholder="${escapeHtml(t("settingsStorage.restoreMqttPassPlaceholder"))}"
                ${state.settingsBackupBusy ? "disabled" : ""}
              >
              <span class="oq-helper-modal-subvalue">${escapeHtml(t("settingsStorage.restoreMqttPassHint"))}</span>
            </label>
          ` : ""}
          ${selection.settings ? `<div class="oq-settings-backup-modal-sections">
            ${summary.sectionSummaries.map((section) => `
              <details class="oq-settings-backup-modal-section">
                <summary class="oq-settings-backup-modal-section-head">
                  <span class="oq-settings-backup-modal-section-head-copy">
                    <strong>${escapeHtml(section.label)}</strong>
                    <em>${escapeHtml(t("settingsStorage.restoreSectionSettings", { total: formatNumber(section.total, { maximumFractionDigits: 0 }), unit: section.total === 1 ? t("settingsStorage.restoreSectionOne") : t("settingsStorage.restoreSectionOther"), diff: section.differenceCount ? t("settingsStorage.restoreSectionDiff", { diff: formatNumber(section.differenceCount, { maximumFractionDigits: 0 }), unit: section.differenceCount === 1 ? t("settingsStorage.restoreDiffOne") : t("settingsStorage.restoreDiffOther") }) : t("settingsStorage.restoreSectionMatch") }))}</em>
                  </span>
                </summary>
                <div class="oq-settings-backup-modal-section-body">
                  <p>${escapeHtml(section.differenceCount ? (section.differenceCount === 1 ? t("settingsStorage.restoreSectionDiffOneCopy", { count: formatNumber(section.differenceCount, { maximumFractionDigits: 0 }) }) : t("settingsStorage.restoreSectionDiffOtherCopy", { count: formatNumber(section.differenceCount, { maximumFractionDigits: 0 }) })) : t("settingsStorage.restoreSectionMatchCopy"))}</p>
                  <div class="oq-settings-backup-compare-list">
                    ${section.rows.map((row) => `
                      <div class="oq-settings-backup-compare oq-settings-backup-compare--${escapeHtml(row.status)}">
                        <div class="oq-settings-backup-compare-head">
                          <strong>${escapeHtml(row.label)}</strong>
                          <span>${escapeHtml(row.statusLabel)}</span>
                        </div>
                        <div class="oq-settings-backup-compare-values">
                          <div class="oq-settings-backup-compare-value" data-change="${escapeHtml(row.status)}">
                            <span>${escapeHtml(t("settingsStorage.restoreCompareBackup"))}</span>
                            <strong>${escapeHtml(row.backupDisplay)}</strong>
                          </div>
                          <div class="oq-settings-backup-compare-value" data-change="${escapeHtml(row.status)}">
                            <span>${escapeHtml(t("settingsStorage.restoreCompareNow"))}</span>
                            <strong>${escapeHtml(row.currentDisplay)}</strong>
                          </div>
                        </div>
                      </div>
                    `).join("")}
                  </div>
                </div>
              </details>
            `).join("")}
          </div>` : ""}
          ${warningText ? `<p class="oq-settings-action-note${selection.settings && (summary.unknown || summary.requiredMissing) || installationMismatch || topologyMismatch ? " oq-settings-action-note--warning" : ""}">${escapeHtml(warningText)}</p>` : ""}
          ${electricalRestoreWarning ? `<p class="oq-settings-action-note oq-settings-action-note--warning" role="alert">${escapeHtml(electricalRestoreWarning)}</p>` : ""}
          ${state.settingsBackupError ? `<p class="oq-settings-backup-error">${escapeHtml(state.settingsBackupError)}</p>` : ""}
          ${progress ? `<div class="oq-settings-backup-progress">
            <p class="oq-settings-action-note" role="status">${escapeHtml(progressLabel)}${progressCount ? ` ${escapeHtml(progressCount)}` : ""}</p>
            <progress aria-label="${escapeHtml(progressLabel)}"${progress.total > 0
              ? ` value="${progress.done}" max="${progress.total}"`
              : ""}></progress>
          </div>` : ""}`,
      actions: `
        <button class="oq-helper-button oq-helper-button--ghost" type="button" data-oq-action="close-system-modal" ${state.settingsBackupBusy ? "disabled" : ""}>${escapeHtml(t("settingsStorage.restoreCancel"))}</button>
        <button class="oq-helper-button oq-helper-button--primary" type="button" data-oq-action="confirm-settings-backup-restore" ${busy || mqttPasswordMissing || !anySelected ? "disabled" : ""}>${escapeHtml(t(busy ? "settingsStorage.restoreBusy" : mqttPasswordMissing ? "settingsStorage.restoreNeedPass" : "installationBackup.restoreSelected"))}</button>
      `,
    });
  }
