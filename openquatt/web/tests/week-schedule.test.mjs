import assert from "node:assert/strict";
import test from "node:test";

import {
  addSecondWeekSchedule,
  getNextWeekWindow,
  hasAnyWeekWindow,
  normalizeWeekDayMask,
  readWeekSchedule,
  removeSecondWeekSchedule,
  resolveWeekWindow,
  toggleWeekDay,
  WEEK_SCHEDULE_KEYS,
} from "../js/src/core/week-schedule.js";

const MON = 0;
const TUE = 1;
const SAT = 5;
const SUN = 6;
const evening = { start: 19 * 60, end: 7 * 60 };
const weekend = { start: 23 * 60, end: 9 * 60 };

function schedule(maskA, maskB, a = evening, b = weekend) {
  return { maskA, maskB, a, b };
}

function legacyActive(minute, { start, end }) {
  if (start === end) return false;
  return start < end ? minute >= start && minute < end : minute >= start || minute < end;
}

test("standaardmaskers geven het oude dagelijkse venster", () => {
  for (let day = 0; day < 7; day += 1) {
    for (let minute = 0; minute < 1440; minute += 15) {
      assert.equal(resolveWeekWindow(day, minute, schedule(127, 0)).active, legacyActive(minute, evening));
    }
  }
  const sameDay = { start: 8 * 60, end: 17 * 60 };
  assert.deepEqual(resolveWeekWindow(TUE, 12 * 60, schedule(127, 0, sameDay)), { active: true, start: 8 * 60, end: 17 * 60 });
  assert.equal(resolveWeekWindow(TUE, 17 * 60, schedule(127, 0, sameDay)).active, false);
});

test("een nacht hoort bij de dag waarop hij begint", () => {
  // Mon-Fri and Sun on schedule 1, Sat on schedule 2.
  const week = schedule(0x1f | 0x40, 0x20);
  assert.deepEqual(resolveWeekWindow(SUN, 8 * 60 + 30, week), { active: true, start: 23 * 60, end: 9 * 60 });
  assert.deepEqual(resolveWeekWindow(SUN, 9 * 60 + 30, week), { active: false, start: 19 * 60, end: 7 * 60 });
  assert.equal(resolveWeekWindow(SAT, 8 * 60 + 30, week).active, false);

  // Week wrap: Monday morning uses Sunday's tail.
  assert.deepEqual(resolveWeekWindow(MON, 6 * 60, week), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.equal(resolveWeekWindow(MON, 8 * 60, week).active, false);
});

test("een dag zonder schema houdt de staart van de vorige avond", () => {
  const mondayOnly = schedule(0x01, 0);
  assert.deepEqual(resolveWeekWindow(TUE, 6 * 60, mondayOnly), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.deepEqual(resolveWeekWindow(TUE, 20 * 60, mondayOnly), { active: false, start: null, end: null });
});

test("gelijke start en einde schakelt een schema uit", () => {
  const off = { start: 10 * 60, end: 10 * 60 };
  assert.deepEqual(resolveWeekWindow(TUE, 10 * 60, schedule(0, 127, evening, off)), { active: false, start: null, end: null });
});

test("ongeldige tijd of dag is nooit actief", () => {
  assert.equal(resolveWeekWindow(TUE, 1440, schedule(127, 0)).active, false);
  assert.equal(resolveWeekWindow(7, 22 * 60, schedule(127, 0)).active, false);
  assert.equal(resolveWeekWindow(TUE, 22 * 60, schedule(127, 0, { start: null, end: 7 * 60 })).active, false);
});

test("een dag in beide schema's gebruikt beide vensters", () => {
  // Tuesday is in both schedules: evening (19:00-07:00) and weekend (23:00-09:00).
  const both = schedule(0x03, 0x06);
  assert.deepEqual(resolveWeekWindow(TUE, 23 * 60 + 30, both), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.deepEqual(resolveWeekWindow(2, 23 * 60 + 30, both), { active: true, start: 23 * 60, end: 9 * 60 });
  // Wednesday morning: schedule 1's tail has ended, schedule 2's tail from Tuesday still runs.
  assert.deepEqual(resolveWeekWindow(2, 8 * 60, both), { active: true, start: 23 * 60, end: 9 * 60 });
  // Two daytime windows on one day: the gap between them is inactive and names the next one.
  const morning = { start: 6 * 60, end: 8 * 60 };
  const afternoon = { start: 14 * 60, end: 16 * 60 };
  const split = schedule(1 << SAT, 1 << SAT, afternoon, morning);
  assert.deepEqual(resolveWeekWindow(SAT, 7 * 60, split), { active: true, start: 6 * 60, end: 8 * 60 });
  assert.deepEqual(resolveWeekWindow(SAT, 10 * 60, split), { active: false, start: 14 * 60, end: 16 * 60 });
  assert.deepEqual(resolveWeekWindow(SAT, 15 * 60, split), { active: true, start: 14 * 60, end: 16 * 60 });
  assert.deepEqual(getNextWeekWindow(SAT, 5 * 60, split), { dayIndex: SAT, daysAhead: 0, start: 6 * 60, end: 8 * 60 });
  assert.deepEqual(getNextWeekWindow(SAT, 9 * 60, split), { dayIndex: SAT, daysAhead: 0, start: 14 * 60, end: 16 * 60 });
});

test("dagen kiezen per schema laat het andere schema ongemoeid", () => {
  assert.deepEqual(toggleWeekDay({ maskA: 127, maskB: 0 }, "a", SUN), { maskA: 63, maskB: 0 });
  assert.deepEqual(toggleWeekDay({ maskA: 31, maskB: 96 }, "a", SAT), { maskA: 63, maskB: 96 });
  assert.deepEqual(toggleWeekDay({ maskA: 31, maskB: 96 }, "b", MON), { maskA: 31, maskB: 97 });
  assert.deepEqual(toggleWeekDay({ maskA: 31, maskB: 96 }, "b", SUN), { maskA: 31, maskB: 32 });
  assert.deepEqual(toggleWeekDay({ maskA: 127, maskB: 96 }, "b", SAT), { maskA: 127, maskB: 64 });
  assert.deepEqual(addSecondWeekSchedule({ maskA: 127, maskB: 0 }), { maskA: 31, maskB: 96 });
  assert.deepEqual(removeSecondWeekSchedule({ maskA: 31, maskB: 96 }), { maskA: 127, maskB: 0 });
});

test("ontbrekende maskers vallen terug op de standaard", () => {
  assert.equal(normalizeWeekDayMask(undefined, 127), 127);
  assert.equal(normalizeWeekDayMask("", 0), 0);
  assert.equal(normalizeWeekDayMask("31", 127), 31);
  assert.equal(normalizeWeekDayMask(300, 127), 127);
  const values = { silentStartTime: "19:00:00", silentEndTime: "07:00", silentStartTimeB: "23:00", silentEndTimeB: "09:00:00" };
  assert.deepEqual(readWeekSchedule((key) => values[key], WEEK_SCHEDULE_KEYS.silent), schedule(127, 0));
});

test("koelschema leest zijn eigen entities", () => {
  const values = {
    coolingScheduleStartTime: "12:00:00",
    coolingScheduleEndTime: "18:00:00",
    coolingScheduleStartTimeB: "00:00:00",
    coolingScheduleEndTimeB: "00:00:00",
    coolingScheduleDaysA: 31,
    coolingScheduleDaysB: 0,
  };
  const cooling = readWeekSchedule((key) => values[key], WEEK_SCHEDULE_KEYS.cooling);
  const midday = { start: 12 * 60, end: 18 * 60 };
  assert.deepEqual(cooling, schedule(31, 0, midday, { start: 0, end: 0 }));
  // Weekdays only: Friday afternoon is open, Saturday afternoon is not.
  assert.deepEqual(resolveWeekWindow(4, 13 * 60, cooling), { active: true, start: 12 * 60, end: 18 * 60 });
  assert.deepEqual(resolveWeekWindow(SAT, 13 * 60, cooling), { active: false, start: null, end: null });
  // Missing day masks keep the former daily behaviour.
  assert.equal(readWeekSchedule((key) => (key.includes("Days") ? undefined : values[key]), WEEK_SCHEDULE_KEYS.cooling).maskA, 127);
});

test("volgend venster ligt later vandaag of op een volgende dag", () => {
  const midday = { start: 12 * 60, end: 18 * 60 };
  const weekdays = schedule(31, 0, midday, { start: 0, end: 0 });
  assert.deepEqual(getNextWeekWindow(MON, 9 * 60, weekdays), { dayIndex: MON, daysAhead: 0, start: 12 * 60, end: 18 * 60 });
  assert.deepEqual(getNextWeekWindow(MON, 12 * 60, weekdays), { dayIndex: TUE, daysAhead: 1, start: 12 * 60, end: 18 * 60 });
  assert.deepEqual(getNextWeekWindow(4, 19 * 60, weekdays), { dayIndex: MON, daysAhead: 3, start: 12 * 60, end: 18 * 60 });
  // A single day per week comes back after seven days.
  assert.deepEqual(getNextWeekWindow(MON, 13 * 60, schedule(1, 0, midday)), { dayIndex: MON, daysAhead: 7, start: 12 * 60, end: 18 * 60 });
  assert.equal(getNextWeekWindow(MON, 9 * 60, schedule(0, 0)), null);
  assert.equal(getNextWeekWindow(MON, 1440, weekdays), null);
  assert.equal(hasAnyWeekWindow(weekdays), true);
  assert.equal(hasAnyWeekWindow(schedule(127, 0, { start: 0, end: 0 })), false);
  assert.equal(hasAnyWeekWindow(schedule(0, 127, midday, { start: 0, end: 0 })), false);
});
