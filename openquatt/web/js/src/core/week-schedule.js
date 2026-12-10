// Weekly schedule helpers shared by efficient hours and the cooling schedule. Mirrors
// oq_daily_window::evaluate_week(): day masks use bit 0 = Monday ... bit 6 = Sunday, a day in both
// masks uses both windows, and a window that crosses midnight belongs to the day it starts.

export const WEEK_ALL_DAYS_MASK = 0x7f;
export const WEEK_WEEKEND_MASK = 0x60;

// Web keys per weekly schedule. Schedule 1 reuses the original daily start/end entities.
export const WEEK_SCHEDULE_KEYS = Object.freeze({
  silent: Object.freeze({
    startA: "silentStartTime",
    endA: "silentEndTime",
    startB: "silentStartTimeB",
    endB: "silentEndTimeB",
    daysA: "silentDaysA",
    daysB: "silentDaysB",
  }),
  cooling: Object.freeze({
    startA: "coolingScheduleStartTime",
    endA: "coolingScheduleEndTime",
    startB: "coolingScheduleStartTimeB",
    endB: "coolingScheduleEndTimeB",
    daysA: "coolingScheduleDaysA",
    daysB: "coolingScheduleDaysB",
  }),
});

export function getWeekScheduleKeys(id) {
  return Object.hasOwn(WEEK_SCHEDULE_KEYS, id) ? WEEK_SCHEDULE_KEYS[id] : null;
}

export function normalizeWeekDayMask(value, fallback) {
  const number = Number(value);
  if (value === null || value === undefined || value === "" || !Number.isFinite(number)) return fallback;
  return Math.max(0, Math.min(WEEK_ALL_DAYS_MASK, Math.trunc(number)));
}

export function getWeekDayIndexes(mask) {
  return [0, 1, 2, 3, 4, 5, 6].filter((day) => (mask & (1 << day)) !== 0);
}

export function getWeekDayIndex(date) {
  return (date.getDay() + 6) % 7;
}

export function parseWeekMinute(value) {
  const match = /^(\d{1,2}):(\d{2})/.exec(String(value ?? ""));
  if (!match) return null;
  const hours = Number(match[1]);
  const minutes = Number(match[2]);
  return hours < 24 && minutes < 60 ? hours * 60 + minutes : null;
}

export function formatWeekMinute(minute) {
  return `${String(Math.floor(minute / 60)).padStart(2, "0")}:${String(minute % 60).padStart(2, "0")}`;
}

// `read` returns the (draft-aware) raw entity value for a web key; `keys` is one of WEEK_SCHEDULE_KEYS.
export function readWeekSchedule(read, keys) {
  return {
    maskA: normalizeWeekDayMask(read(keys.daysA), WEEK_ALL_DAYS_MASK),
    maskB: normalizeWeekDayMask(read(keys.daysB), 0),
    a: { start: parseWeekMinute(read(keys.startA)), end: parseWeekMinute(read(keys.endA)) },
    b: { start: parseWeekMinute(read(keys.startB)), end: parseWeekMinute(read(keys.endB)) },
  };
}

function isValidMinute(value) {
  return Number.isInteger(value) && value >= 0 && value < 1440;
}

// Enabled windows of a day, schedule 1 first.
function getDayWindows(day, { maskA, maskB, a, b }) {
  const bit = 1 << day;
  return [(maskA & bit) ? a : null, (maskB & bit) ? b : null]
    .filter((window) => window && isValidMinute(window.start) && isValidMinute(window.end) && window.start !== window.end);
}

export function hasAnyWeekWindow(schedule) {
  return [0, 1, 2, 3, 4, 5, 6].some((day) => getDayWindows(day, schedule).length > 0);
}

// When no window is active, `start`/`end` name today's next window, or its first one once all have started.
export function resolveWeekWindow(dayIndex, minute, schedule) {
  if (!Number.isInteger(dayIndex) || dayIndex < 0 || dayIndex > 6 || !isValidMinute(minute)) {
    return { active: false, start: null, end: null };
  }
  const today = getDayWindows(dayIndex, schedule);
  const yesterday = getDayWindows((dayIndex + 6) % 7, schedule);
  const current = today.find((window) => (window.start < window.end ? minute >= window.start && minute < window.end : minute >= window.start))
    ?? yesterday.find((window) => window.start > window.end && minute < window.end);
  if (current) return { active: true, start: current.start, end: current.end };
  if (!today.length) return { active: false, start: null, end: null };
  const upcoming = today.filter((window) => window.start > minute).sort((left, right) => left.start - right.start)[0];
  const shown = upcoming ?? today[0];
  return { active: false, start: shown.start, end: shown.end };
}

// The next window that starts after `minute` on `dayIndex`, looking at most one week ahead.
// `daysAhead` is 0 for later today, 1 for tomorrow and so on.
export function getNextWeekWindow(dayIndex, minute, schedule) {
  if (!Number.isInteger(dayIndex) || dayIndex < 0 || dayIndex > 6 || !isValidMinute(minute)) return null;
  for (let daysAhead = 0; daysAhead <= 7; daysAhead += 1) {
    const day = (dayIndex + daysAhead) % 7;
    const window = getDayWindows(day, schedule)
      .filter((candidate) => daysAhead > 0 || candidate.start > minute)
      .sort((left, right) => left.start - right.start)[0];
    if (window) return { dayIndex: day, daysAhead, start: window.start, end: window.end };
  }
  return null;
}

// The schedules are independent: a day can be in schedule 1, schedule 2 or both.
export function toggleWeekDay({ maskA, maskB }, schedule, dayIndex) {
  const bit = 1 << dayIndex;
  return schedule === "b" ? { maskA, maskB: maskB ^ bit } : { maskA: maskA ^ bit, maskB };
}

export function addSecondWeekSchedule({ maskA }) {
  return { maskA: maskA & ~WEEK_WEEKEND_MASK, maskB: WEEK_WEEKEND_MASK };
}

export function removeSecondWeekSchedule({ maskA, maskB }) {
  return { maskA: (maskA | maskB) & WEEK_ALL_DAYS_MASK, maskB: 0 };
}
