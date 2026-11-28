import { renderSettingsFieldCard, renderSettingsSection, renderSettingsSelectField, renderSettingsSliderField, renderSettingsTimeField } from "./controls.js";
import { hasEntity } from "../core/app-shared.js";
import { getInputDraftValue } from "../core/control-drafts.js";
import { getEntityValue } from "../core/entity-store.js";
import { escapeHtml } from "../core/html.js";
import { SILENT_ALL_DAYS_MASK, getSilentDayIndexes, readSilentSchedule } from "../core/silent-schedule.js";
import { state } from "../core/state.js";
import { getFrequencyLimitWarning, renderFrequencyLimitLevels } from "../features/frequency-limits.js";
import { t } from "../i18n/index.js";

  const DAY_SHORT_KEYS = ["settingsSilent.dayShortMon", "settingsSilent.dayShortTue", "settingsSilent.dayShortWed", "settingsSilent.dayShortThu", "settingsSilent.dayShortFri", "settingsSilent.dayShortSat", "settingsSilent.dayShortSun"];
  const DAY_LIST_KEYS = ["settingsSilent.dayListMon", "settingsSilent.dayListTue", "settingsSilent.dayListWed", "settingsSilent.dayListThu", "settingsSilent.dayListFri", "settingsSilent.dayListSat", "settingsSilent.dayListSun"];
  const DAY_LONG_KEYS = ["settingsSilent.dayLongMon", "settingsSilent.dayLongTue", "settingsSilent.dayLongWed", "settingsSilent.dayLongThu", "settingsSilent.dayLongFri", "settingsSilent.dayLongSat", "settingsSilent.dayLongSun"];
  const SCHEDULES = {
    a: { number: 1, startKey: "silentStartTime", endKey: "silentEndTime", daysKey: "silentDaysA", maskKey: "maskA", windowKey: "a" },
    b: { number: 2, startKey: "silentStartTimeB", endKey: "silentEndTimeB", daysKey: "silentDaysB", maskKey: "maskB", windowKey: "b" },
  };

  function renderFrequencyLimitWarning(key) {
    const warning = getFrequencyLimitWarning(key);
    return `<p class="oq-settings-action-note${warning.warning ? " oq-settings-action-note--warning" : ""}" data-oq-frequency-limit-warning="${escapeHtml(key)}" role="status" aria-live="polite" ${warning.text ? "" : "hidden"}>${escapeHtml(warning.text)}</p>`;
  }

  function hasWeeklySchedule() {
    return ["silentDaysA", "silentDaysB", "silentStartTimeB", "silentEndTimeB"].every((key) => hasEntity(key));
  }

  // Consecutive days collapse into a range: "ma t/m vr", "za en zo", "ma, wo en vr".
  function formatDayList(days, capitalize = true) {
    const runs = [];
    days.forEach((day) => {
      const run = runs[runs.length - 1];
      if (run && day === run[1] + 1) run[1] = day;
      else runs.push([day, day]);
    });
    const text = runs.map(([from, to]) => {
      if (from === to) return t(DAY_LIST_KEYS[from]);
      if (to === from + 1) return t("settingsSilent.dayPair", { first: t(DAY_LIST_KEYS[from]), second: t(DAY_LIST_KEYS[to]) });
      return t("settingsSilent.dayRange", { from: t(DAY_LIST_KEYS[from]), to: t(DAY_LIST_KEYS[to]) });
    }).join(", ");
    return capitalize ? text.charAt(0).toUpperCase() + text.slice(1) : text;
  }

  function formatMinute(minute) {
    return `${String(Math.floor(minute / 60)).padStart(2, "0")}:${String(minute % 60).padStart(2, "0")}`;
  }

  function renderScheduleSummary(days, window) {
    if (!days.length) return escapeHtml(t("settingsSilent.summaryNoDays"));
    if (window.start === null || window.end === null) return "";
    if (window.start === window.end) return escapeHtml(t("settingsSilent.summarySameTime"));
    const who = days.length === 7 ? t("settingsSilent.everyDay") : formatDayList(days);
    const times = t(window.end < window.start ? "settingsSilent.summaryTimesNextMorning" : "settingsSilent.summaryTimes", {
      start: formatMinute(window.start),
      end: formatMinute(window.end),
    });
    return `<strong>${escapeHtml(who)}</strong> ${escapeHtml(times)}`;
  }

  function renderDaysField(id, schedule, busy) {
    const { number, daysKey, maskKey, windowKey } = SCHEDULES[id];
    const mask = schedule[maskKey];
    // Schedule 1 wins on overlap, so schedule 2 only owns the days schedule 1 does not have.
    const owned = id === "a" ? mask : mask & ~schedule.maskA;
    const buttons = DAY_SHORT_KEYS.map((key, day) => {
      const pressed = (owned & (1 << day)) !== 0;
      return `<button class="oq-silent-day" type="button" data-oq-action="toggle-silent-day" data-oq-silent-schedule="${id}" data-oq-silent-day="${day}" aria-pressed="${pressed ? "true" : "false"}" aria-label="${escapeHtml(t(DAY_LONG_KEYS[day]))}" ${busy ? "disabled" : ""}>${escapeHtml(t(key))}</button>`;
    }).join("");
    const control = `<div class="oq-silent-days" role="group" aria-label="${escapeHtml(t("settingsSilent.daysAria", { number }))}">${buttons}</div>`;
    const summary = `<p class="oq-silent-summary" aria-live="polite">${renderScheduleSummary(getSilentDayIndexes(owned), schedule[windowKey])}</p>`;
    return renderSettingsFieldCard(daysKey, t("settingsSilent.daysTitle"), "", control, "oq-settings-field--span-2", summary);
  }

  function renderScheduleHead(id, busy) {
    const remove = id === "b"
      ? `<button class="oq-helper-button oq-silent-schedule-remove" type="button" data-oq-action="remove-silent-schedule" aria-label="${escapeHtml(t("settingsSilent.removeScheduleAria"))}" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsSilent.removeSchedule"))}</button>`
      : "";
    return `<div class="oq-silent-schedule-head oq-settings-field--span-2"><p>${escapeHtml(t("settingsSilent.scheduleTitle", { number: SCHEDULES[id].number }))}</p>${remove}</div>`;
  }

  function renderSchedule(id, schedule, { showHead, busy }) {
    const { startKey, endKey } = SCHEDULES[id];
    return [
      id === "b" ? '<hr class="oq-silent-divider oq-settings-field--span-2">' : "",
      showHead ? renderScheduleHead(id, busy) : "",
      renderSettingsTimeField(startKey, t("settingsSilent.startTitle"), t("settingsSilent.startCopy")),
      renderSettingsTimeField(endKey, t("settingsSilent.endTitle"), t("settingsSilent.endCopy")),
      renderDaysField(id, schedule, busy),
    ].join("");
  }

  function renderWeeklySchedule() {
    const schedule = readSilentSchedule(getInputDraftValue);
    const busy = state.loadingEntities || state.silentDaysSaving;
    const twoSchedules = schedule.maskB !== 0;
    const freeDays = getSilentDayIndexes(SILENT_ALL_DAYS_MASK & ~(schedule.maskA | schedule.maskB));
    const add = twoSchedules
      ? ""
      : `<button class="oq-helper-button" type="button" data-oq-action="add-silent-schedule" ${busy ? "disabled" : ""}>${escapeHtml(t("settingsSilent.addSchedule"))}</button>`;
    const free = freeDays.length
      ? `<p class="oq-silent-free">${escapeHtml(t("settingsSilent.freeDays", { days: formatDayList(freeDays, false) }))}</p>`
      : "";
    return `<div class="oq-settings-grid oq-silent-schedules oq-settings-field--span-2">
      ${renderSchedule("a", schedule, { showHead: twoSchedules, busy })}
      ${twoSchedules ? renderSchedule("b", schedule, { showHead: true, busy }) : ""}
      ${add || free ? `<div class="oq-silent-actions oq-settings-field--span-2">${add}${free}</div>` : ""}
    </div>`;
  }

  function renderModeNote(mode) {
    const key = mode === "On" ? "settingsSilent.modeOnNote" : mode === "Off" ? "settingsSilent.modeOffNote" : "";
    return key ? `<p class="oq-settings-action-note oq-silent-mode-note oq-settings-field--span-2">${escapeHtml(t(key))}</p>` : "";
  }

  export function renderSilentSettingsGrid(className = "oq-settings-grid", { showMode = false } = {}) {
    const weekly = hasWeeklySchedule();
    const mode = String(getEntityValue("silentModeOverride") || "Schedule");
    const paused = weekly && mode !== "Schedule";
    return `
      <div class="${escapeHtml(className)}${paused ? " oq-silent-grid--paused" : ""}">
        ${showMode ? renderSettingsSelectField("silentModeOverride", t("overview.silentCardTitle"), "", "oq-settings-field--span-2") : ""}
        ${paused ? renderModeNote(mode) : ""}
        ${weekly ? renderWeeklySchedule() : `
        ${renderSettingsTimeField("silentStartTime", t("settingsSilent.startTitle"), t("settingsSilent.startCopy"))}
        ${renderSettingsTimeField("silentEndTime", t("settingsSilent.endTitle"), t("settingsSilent.endCopy"))}`}
        ${weekly ? '<hr class="oq-silent-divider oq-settings-field--span-2">' : ""}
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
