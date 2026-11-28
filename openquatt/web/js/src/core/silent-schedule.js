// Weekly efficient-hours schedule helpers. Mirrors oq_supervisory_state::silent_week_window():
// day masks use bit 0 = Monday ... bit 6 = Sunday, schedule 1 (mask A) wins on overlap, and a
// window that crosses midnight belongs to the day it starts.

export const SILENT_ALL_DAYS_MASK = 0x7f;
export const SILENT_WEEKEND_MASK = 0x60;

export function normalizeSilentDayMask(value, fallback) {
  const number = Number(value);
  if (value === null || value === undefined || value === "" || !Number.isFinite(number)) return fallback;
  return Math.max(0, Math.min(SILENT_ALL_DAYS_MASK, Math.trunc(number)));
}

export function getSilentDayIndexes(mask) {
  return [0, 1, 2, 3, 4, 5, 6].filter((day) => (mask & (1 << day)) !== 0);
}

export function getSilentDayIndex(date) {
  return (date.getDay() + 6) % 7;
}

export function parseSilentMinute(value) {
  const match = /^(\d{1,2}):(\d{2})/.exec(String(value ?? ""));
  if (!match) return null;
  const hours = Number(match[1]);
  const minutes = Number(match[2]);
  return hours < 24 && minutes < 60 ? hours * 60 + minutes : null;
}

// `read` returns the (draft-aware) raw entity value for a web key.
export function readSilentSchedule(read) {
  return {
    maskA: normalizeSilentDayMask(read("silentDaysA"), SILENT_ALL_DAYS_MASK),
    maskB: normalizeSilentDayMask(read("silentDaysB"), 0),
    a: { start: parseSilentMinute(read("silentStartTime")), end: parseSilentMinute(read("silentEndTime")) },
    b: { start: parseSilentMinute(read("silentStartTimeB")), end: parseSilentMinute(read("silentEndTimeB")) },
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

export function resolveSilentWindow(dayIndex, minute, schedule) {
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

// Toggling a day in one schedule also removes it from the other schedule. Schedule 2 only
// owns a day when schedule 1 does not have it, matching the firmware precedence.
export function toggleSilentDay({ maskA, maskB }, schedule, dayIndex) {
  const bit = 1 << dayIndex;
  if (schedule === "b") {
    const ownedByB = (maskB & bit) !== 0 && (maskA & bit) === 0;
    return ownedByB ? { maskA, maskB: maskB & ~bit } : { maskA: maskA & ~bit, maskB: maskB | bit };
  }
  return { maskA: maskA ^ bit, maskB: maskB & ~bit };
}

export function addSecondSilentSchedule({ maskA }) {
  return { maskA: maskA & ~SILENT_WEEKEND_MASK, maskB: SILENT_WEEKEND_MASK };
}

export function removeSecondSilentSchedule({ maskA, maskB }) {
  return { maskA: (maskA | maskB) & SILENT_ALL_DAYS_MASK, maskB: 0 };
}
