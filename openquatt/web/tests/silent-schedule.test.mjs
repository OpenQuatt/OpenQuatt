import assert from "node:assert/strict";
import test from "node:test";

import {
  addSecondSilentSchedule,
  normalizeSilentDayMask,
  readSilentSchedule,
  removeSecondSilentSchedule,
  resolveSilentWindow,
  toggleSilentDay,
} from "../js/src/core/silent-schedule.js";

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
      assert.equal(resolveSilentWindow(day, minute, schedule(127, 0)).active, legacyActive(minute, evening));
    }
  }
  const sameDay = { start: 8 * 60, end: 17 * 60 };
  assert.deepEqual(resolveSilentWindow(TUE, 12 * 60, schedule(127, 0, sameDay)), { active: true, start: 8 * 60, end: 17 * 60 });
  assert.equal(resolveSilentWindow(TUE, 17 * 60, schedule(127, 0, sameDay)).active, false);
});

test("een nacht hoort bij de dag waarop hij begint", () => {
  // Mon-Fri and Sun on schedule 1, Sat on schedule 2.
  const week = schedule(0x1f | 0x40, 0x20);
  assert.deepEqual(resolveSilentWindow(SUN, 8 * 60 + 30, week), { active: true, start: 23 * 60, end: 9 * 60 });
  assert.deepEqual(resolveSilentWindow(SUN, 9 * 60 + 30, week), { active: false, start: 19 * 60, end: 7 * 60 });
  assert.equal(resolveSilentWindow(SAT, 8 * 60 + 30, week).active, false);

  // Week wrap: Monday morning uses Sunday's tail.
  assert.deepEqual(resolveSilentWindow(MON, 6 * 60, week), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.equal(resolveSilentWindow(MON, 8 * 60, week).active, false);
});

test("een dag zonder schema houdt de staart van de vorige avond", () => {
  const mondayOnly = schedule(0x01, 0);
  assert.deepEqual(resolveSilentWindow(TUE, 6 * 60, mondayOnly), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.deepEqual(resolveSilentWindow(TUE, 20 * 60, mondayOnly), { active: false, start: null, end: null });
});

test("gelijke start en einde schakelt een schema uit", () => {
  const off = { start: 10 * 60, end: 10 * 60 };
  assert.deepEqual(resolveSilentWindow(TUE, 10 * 60, schedule(0, 127, evening, off)), { active: false, start: null, end: null });
});

test("ongeldige tijd of dag is nooit actief", () => {
  assert.equal(resolveSilentWindow(TUE, 1440, schedule(127, 0)).active, false);
  assert.equal(resolveSilentWindow(7, 22 * 60, schedule(127, 0)).active, false);
  assert.equal(resolveSilentWindow(TUE, 22 * 60, schedule(127, 0, { start: null, end: 7 * 60 })).active, false);
});

test("bij overlap wint schema 1", () => {
  const conflict = schedule(0x03, 0x06);
  assert.deepEqual(resolveSilentWindow(TUE, 23 * 60 + 30, conflict), { active: true, start: 19 * 60, end: 7 * 60 });
  assert.deepEqual(resolveSilentWindow(2, 23 * 60 + 30, conflict), { active: true, start: 23 * 60, end: 9 * 60 });
});

test("dagen wisselen tussen schema's zonder dubbele dagen", () => {
  assert.deepEqual(toggleSilentDay({ maskA: 127, maskB: 0 }, "a", SUN), { maskA: 63, maskB: 0 });
  assert.deepEqual(toggleSilentDay({ maskA: 31, maskB: 96 }, "a", SAT), { maskA: 63, maskB: 64 });
  assert.deepEqual(toggleSilentDay({ maskA: 31, maskB: 96 }, "b", MON), { maskA: 30, maskB: 97 });
  assert.deepEqual(toggleSilentDay({ maskA: 31, maskB: 96 }, "b", SUN), { maskA: 31, maskB: 32 });
  // A day hidden in schedule 2 by schedule 1 is moved, not removed.
  assert.deepEqual(toggleSilentDay({ maskA: 3, maskB: 2 }, "b", TUE), { maskA: 1, maskB: 2 });
  assert.deepEqual(addSecondSilentSchedule({ maskA: 127, maskB: 0 }), { maskA: 31, maskB: 96 });
  assert.deepEqual(removeSecondSilentSchedule({ maskA: 31, maskB: 96 }), { maskA: 127, maskB: 0 });
});

test("ontbrekende maskers vallen terug op de standaard", () => {
  assert.equal(normalizeSilentDayMask(undefined, 127), 127);
  assert.equal(normalizeSilentDayMask("", 0), 0);
  assert.equal(normalizeSilentDayMask("31", 127), 31);
  assert.equal(normalizeSilentDayMask(300, 127), 127);
  const values = { silentStartTime: "19:00:00", silentEndTime: "07:00", silentStartTimeB: "23:00", silentEndTimeB: "09:00:00" };
  assert.deepEqual(readSilentSchedule((key) => values[key]), schedule(127, 0));
});
