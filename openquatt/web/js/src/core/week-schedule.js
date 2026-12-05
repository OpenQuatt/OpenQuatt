// Weekly schedule helpers shared by efficient hours and the cooling schedule. Mirrors
// oq_daily_window::evaluate_week(): day masks use bit 0 = Monday ... bit 6 = Sunday, schedule 1
// (mask A) wins on overlap, and a window that crosses midnight belongs to the day it starts.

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

function getDayWindow(day, { maskA, maskB, a, b }) {
  const bit = 1 << day;
  const window = (maskA & bit) ? a : (maskB & bit) ? b : null;
  if (!window || !isValidMinute(window.start) || !isValidMinute(window.end) || window.start === window.end) return null;
  return window;
}

export function hasAnyWeekWindow(schedule) {
  return [0, 1, 2, 3, 4, 5, 6].some((day) => getDayWindow(day, schedule) !== null);
}

export function resolveWeekWindow(dayIndex, minute, schedule) {
  if (!Number.isInteger(dayIndex) || dayIndex < 0 || dayIndex > 6 || !isValidMinute(minute)) {
    return { active: false, start: null, end: null };
  }
  const today = getDayWindow(dayIndex, schedule);
  const yesterday = getDayWindow((dayIndex + 6) % 7, schedule);
  if (today) {
    const active = today.start < today.end ? minute >= today.start && minute < today.end : minute >= today.start;
    if (active) return { active: true, start: today.start, end: today.end };
  }
  if (yesterday && yesterday.start > yesterday.end && minute < yesterday.end) {
    return { active: true, start: yesterday.start, end: yesterday.end };
  }
  return today ? { active: false, start: today.start, end: today.end } : { active: false, start: null, end: null };
}

// The next window that starts after `minute` on `dayIndex`, looking at most one week ahead.
// `daysAhead` is 0 for later today, 1 for tomorrow and so on.
export function getNextWeekWindow(dayIndex, minute, schedule) {
  if (!Number.isInteger(dayIndex) || dayIndex < 0 || dayIndex > 6 || !isValidMinute(minute)) return null;
  for (let daysAhead = 0; daysAhead <= 7; daysAhead += 1) {
    const day = (dayIndex + daysAhead) % 7;
    const window = getDayWindow(day, schedule);
    if (window && (daysAhead > 0 || window.start > minute)) {
      return { dayIndex: day, daysAhead, start: window.start, end: window.end };
    }
  }
  return null;
}

// Toggling a day in one schedule also removes it from the other schedule. Schedule 2 only
// owns a day when schedule 1 does not have it, matching the firmware precedence.
export function toggleWeekDay({ maskA, maskB }, schedule, dayIndex) {
  const bit = 1 << dayIndex;
  if (schedule === "b") {
    const ownedByB = (maskB & bit) !== 0 && (maskA & bit) === 0;
    return ownedByB ? { maskA, maskB: maskB & ~bit } : { maskA: maskA & ~bit, maskB: maskB | bit };
  }
  return { maskA: maskA ^ bit, maskB: maskB & ~bit };
}

export function addSecondWeekSchedule({ maskA }) {
  return { maskA: maskA & ~WEEK_WEEKEND_MASK, maskB: WEEK_WEEKEND_MASK };
}

export function removeSecondWeekSchedule({ maskA, maskB }) {
  return { maskA: (maskA | maskB) & WEEK_ALL_DAYS_MASK, maskB: 0 };
}
