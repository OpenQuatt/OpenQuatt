import { hasEntity } from "../core/app-shared.js";
import { getInputDraftValue } from "../core/control-drafts.js";
import { escapeHtml } from "../core/html.js";
import { state } from "../core/state.js";
import { WEEK_ALL_DAYS_MASK, formatWeekMinute, getWeekDayIndexes, getWeekScheduleKeys, readWeekSchedule } from "../core/week-schedule.js";
import { t } from "../i18n/index.js";
import { renderSettingsFieldCard, renderSettingsTimeField } from "./controls.js";

// Shared weekly schedule fields (efficient hours, cooling schedule): per schedule a start, an
// end and a row of seven day buttons with a summary; a second schedule can be added and removed.
// Domain copy (time field labels, the free-days note) is passed in by the caller.

  const DAY_SHORT_KEYS = ["weekSchedule.dayShortMon", "weekSchedule.dayShortTue", "weekSchedule.dayShortWed", "weekSchedule.dayShortThu", "weekSchedule.dayShortFri", "weekSchedule.dayShortSat", "weekSchedule.dayShortSun"];
  const DAY_LIST_KEYS = ["weekSchedule.dayListMon", "weekSchedule.dayListTue", "weekSchedule.dayListWed", "weekSchedule.dayListThu", "weekSchedule.dayListFri", "weekSchedule.dayListSat", "weekSchedule.dayListSun"];
  const DAY_LONG_KEYS = ["weekSchedule.dayLongMon", "weekSchedule.dayLongTue", "weekSchedule.dayLongWed", "weekSchedule.dayLongThu", "weekSchedule.dayLongFri", "weekSchedule.dayLongSat", "weekSchedule.dayLongSun"];
  const SLOTS = {
    a: { number: 1, startKey: "startA", endKey: "endA", daysKey: "daysA", maskKey: "maskA", windowKey: "a" },
    b: { number: 2, startKey: "startB", endKey: "endB", daysKey: "daysB", maskKey: "maskB", windowKey: "b" },
  };

  // Firmware without the schedule 2 and day-mask entities keeps the single daily window.
  export function hasWeekScheduleEntities(id) {
    const keys = getWeekScheduleKeys(id);
    return Boolean(keys) && [keys.daysA, keys.daysB, keys.startB, keys.endB].every((key) => hasEntity(key));
  }

  export function getWeekDayLongName(day) {
    return t(DAY_LONG_KEYS[day]);
  }

  // Consecutive days collapse into a range: "ma t/m vr", "za en zo", "ma, wo en vr".
  export function formatWeekDayList(days, capitalize = true) {
    const runs = [];
    days.forEach((day) => {
      const run = runs[runs.length - 1];
      if (run && day === run[1] + 1) run[1] = day;
      else runs.push([day, day]);
    });
    const text = runs.map(([from, to]) => {
      if (from === to) return t(DAY_LIST_KEYS[from]);
      if (to === from + 1) return t("weekSchedule.dayPair", { first: t(DAY_LIST_KEYS[from]), second: t(DAY_LIST_KEYS[to]) });
      return t("weekSchedule.dayRange", { from: t(DAY_LIST_KEYS[from]), to: t(DAY_LIST_KEYS[to]) });
    }).join(", ");
    return capitalize ? text.charAt(0).toUpperCase() + text.slice(1) : text;
  }

  function renderScheduleSummary(days, window) {
    if (!days.length) return escapeHtml(t("weekSchedule.summaryNoDays"));
    if (window.start === null || window.end === null) return "";
    if (window.start === window.end) return escapeHtml(t("weekSchedule.summarySameTime"));
    const who = days.length === 7 ? t("weekSchedule.everyDay") : formatWeekDayList(days);
    const times = t(window.end < window.start ? "weekSchedule.summaryTimesNextMorning" : "weekSchedule.summaryTimes", {
      start: formatWeekMinute(window.start),
      end: formatWeekMinute(window.end),
    });
    return `<strong>${escapeHtml(who)}</strong> ${escapeHtml(times)}`;
  }

  function renderDaysField(id, slot, keys, schedule, busy) {
    const { number, daysKey, maskKey, windowKey } = SLOTS[slot];
    const mask = schedule[maskKey];
    // Schedule 1 wins on overlap, so schedule 2 only owns the days schedule 1 does not have.
    const owned = slot === "a" ? mask : mask & ~schedule.maskA;
    const buttons = DAY_SHORT_KEYS.map((key, day) => {
      const pressed = (owned & (1 << day)) !== 0;
      return `<button class="oq-week-day" type="button" data-oq-action="toggle-week-day" data-oq-week="${escapeHtml(id)}" data-oq-week-schedule="${slot}" data-oq-week-day="${day}" aria-pressed="${pressed ? "true" : "false"}" aria-label="${escapeHtml(t(DAY_LONG_KEYS[day]))}" ${busy ? "disabled" : ""}>${escapeHtml(t(key))}</button>`;
    }).join("");
    const control = `<div class="oq-week-days" role="group" aria-label="${escapeHtml(t("weekSchedule.daysAria", { number }))}">${buttons}</div>`;
    const summary = `<p class="oq-week-summary" aria-live="polite">${renderScheduleSummary(getWeekDayIndexes(owned), schedule[windowKey])}</p>`;
    return renderSettingsFieldCard(keys[daysKey], t("weekSchedule.daysTitle"), "", control, "oq-settings-field--span-2", summary);
  }

  function renderScheduleHead(id, slot, busy) {
    const remove = slot === "b"
      ? `<button class="oq-helper-button oq-week-schedule-remove" type="button" data-oq-action="remove-week-schedule" data-oq-week="${escapeHtml(id)}" aria-label="${escapeHtml(t("weekSchedule.removeScheduleAria"))}" ${busy ? "disabled" : ""}>${escapeHtml(t("weekSchedule.removeSchedule"))}</button>`
      : "";
    return `<div class="oq-week-schedule-head oq-settings-field--span-2"><p>${escapeHtml(t("weekSchedule.scheduleTitle", { number: SLOTS[slot].number }))}</p>${remove}</div>`;
  }

  function renderSchedule(id, slot, keys, schedule, labels, { showHead, busy }) {
    const { startKey, endKey } = SLOTS[slot];
    return [
      slot === "b" ? '<hr class="oq-week-divider oq-settings-field--span-2">' : "",
      showHead ? renderScheduleHead(id, slot, busy) : "",
      renderSettingsTimeField(keys[startKey], labels.startTitle, labels.startCopy),
      renderSettingsTimeField(keys[endKey], labels.endTitle, labels.endCopy),
      renderDaysField(id, slot, keys, schedule, busy),
    ].join("");
  }

  // `labels`: { startTitle, startCopy, endTitle, endCopy, freeDays(daysText) } — already translated.
  export function renderWeekScheduleFields(id, labels) {
    const keys = getWeekScheduleKeys(id);
    if (!keys) return "";
    const schedule = readWeekSchedule(getInputDraftValue, keys);
    const busy = state.loadingEntities || state.weekDaysSaving;
    // Schedule 1 wins on overlap, so schedule 2 only counts when it owns at least one day.
    const twoSchedules = (schedule.maskB & ~schedule.maskA) !== 0;
    const freeDays = getWeekDayIndexes(WEEK_ALL_DAYS_MASK & ~(schedule.maskA | schedule.maskB));
    const add = twoSchedules
      ? ""
      : `<button class="oq-helper-button" type="button" data-oq-action="add-week-schedule" data-oq-week="${escapeHtml(id)}" ${busy ? "disabled" : ""}>${escapeHtml(t("weekSchedule.addSchedule"))}</button>`;
    const free = freeDays.length
      ? `<p class="oq-week-free">${escapeHtml(labels.freeDays(formatWeekDayList(freeDays, false)))}</p>`
      : "";
    return `<div class="oq-settings-grid oq-week-schedules oq-settings-field--span-2">
      ${renderSchedule(id, "a", keys, schedule, labels, { showHead: twoSchedules, busy })}
      ${twoSchedules ? renderSchedule(id, "b", keys, schedule, labels, { showHead: true, busy }) : ""}
      ${add || free ? `<div class="oq-week-actions oq-settings-field--span-2">${add}${free}</div>` : ""}
    </div>`;
  }
