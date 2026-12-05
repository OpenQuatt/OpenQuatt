import { renderSettingsSection, renderSettingsSelectField, renderSettingsSliderField, renderSettingsTimeField } from "./controls.js";
import { getEntityValue } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { getFrequencyLimitWarning, renderFrequencyLimitLevels } from "../features/frequency-limits.js";
import { t } from "../i18n/index.js";
import { hasWeekScheduleEntities, renderWeekScheduleFields } from "./week-schedule.js";

  function renderFrequencyLimitWarning(key) {
    const warning = getFrequencyLimitWarning(key);
    return `<p class="oq-settings-action-note${warning.warning ? " oq-settings-action-note--warning" : ""}" data-oq-frequency-limit-warning="${escapeHtml(key)}" role="status" aria-live="polite" ${warning.text ? "" : "hidden"}>${escapeHtml(warning.text)}</p>`;
  }

  function renderWeeklySchedule() {
    return renderWeekScheduleFields("silent", {
      startTitle: t("settingsSilent.startTitle"),
      startCopy: t("settingsSilent.startCopy"),
      endTitle: t("settingsSilent.endTitle"),
      endCopy: t("settingsSilent.endCopy"),
      freeDays: (days) => t("settingsSilent.freeDays", { days }),
    });
  }

  function renderModeNote(mode) {
    const key = mode === "On" ? "settingsSilent.modeOnNote" : mode === "Off" ? "settingsSilent.modeOffNote" : "";
    return key ? `<p class="oq-settings-action-note oq-silent-mode-note oq-settings-field--span-2">${escapeHtml(t(key))}</p>` : "";
  }

  export function renderSilentSettingsGrid(className = "oq-settings-grid", { showMode = false } = {}) {
    const weekly = hasWeekScheduleEntities("silent");
    const mode = String(getEntityValue("silentModeOverride") || "Schedule");
    const paused = weekly && mode !== "Schedule";
    return `
      <div class="${escapeHtml(className)}${paused ? " oq-silent-grid--paused" : ""}">
        ${showMode ? renderSettingsSelectField("silentModeOverride", t("overview.silentCardTitle"), "", "oq-settings-field--span-2") : ""}
        ${paused ? renderModeNote(mode) : ""}
        ${weekly ? renderWeeklySchedule() : `
        ${renderSettingsTimeField("silentStartTime", t("settingsSilent.startTitle"), t("settingsSilent.startCopy"))}
        ${renderSettingsTimeField("silentEndTime", t("settingsSilent.endTitle"), t("settingsSilent.endCopy"))}`}
        ${weekly ? '<hr class="oq-week-divider oq-settings-field--span-2">' : ""}
        ${renderSettingsSliderField("silentMaxHz", t("settingsSilent.maxHzNightTitle"), t("settingsSilent.maxHzNightCopy"), "", { footerMarkup: renderFrequencyLimitLevels("silentMaxHz") + renderFrequencyLimitWarning("silentMaxHz") })}
        ${renderSettingsSliderField("dayMaxHz", t("settingsSilent.maxHzDayTitle"), t("settingsSilent.maxHzDayCopy"), "", { footerMarkup: renderFrequencyLimitLevels("dayMaxHz") + renderFrequencyLimitWarning("dayMaxHz") })}
      </div>
    `;
  }

  export function renderSettingsSilentSection() {
    return renderSettingsSection(
      t("settingsSilent.sectionGroup"),
      t("settingsSilent.sectionTitle"),
      t("settingsSilent.sectionCopy"),
      renderSilentSettingsGrid("oq-settings-grid", { showMode: true }),
    );
  }

  export function renderSilentSettingsFields() {
    return renderSilentSettingsGrid("oq-settings-grid oq-settings-grid--modal");
  }
