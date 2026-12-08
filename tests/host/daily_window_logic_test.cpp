#include <assert.h>
#include <string.h>

#include "../../openquatt/includes/control/oq_daily_window_logic.h"

static void test_week() {
  using namespace oq_daily_window;
  constexpr int kMon = 0, kTue = 1, kFri = 4, kSat = 5, kSun = 6;
  const MinuteWindow day{12 * 60, 18 * 60};
  const MinuteWindow off{0, 0};
  Profile profiles[7];

  // Defaults (127 / 0) reproduce evaluate() for every day and minute, including the 00:00-00:00 default.
  profiles_from_masks(127, 0, profiles);
  const MinuteWindow legacy_windows[] = {day, {20 * 60, 7 * 60}, off};
  for (const auto& window : legacy_windows) {
    for (int weekday = 0; weekday < 7; weekday++) {
      for (int minute = 0; minute < 1440; minute += 15) {
        const auto legacy = evaluate(true, true, true, minute, window.start, window.end);
        const auto week = evaluate_week(true, weekday, minute, profiles, window, off);
        assert(week.active == legacy.active && week.valid == legacy.valid && week.status == legacy.status);
      }
    }
  }

  // Weekend-only cooling: schedule 1 on Saturday and Sunday, nothing on weekdays.
  profiles_from_masks(0x60, 0, profiles);
  auto output = evaluate_week(true, kSat, 13 * 60, profiles, day, off);
  assert(output.valid && output.active && output.status == Status::IN_WINDOW);
  assert(output.window_start == 12 * 60 && output.window_end == 18 * 60);
  output = evaluate_week(true, kSun, 18 * 60, profiles, day, off);
  assert(output.valid && !output.active && output.status == Status::OUT_OF_WINDOW);
  output = evaluate_week(true, kFri, 13 * 60, profiles, day, off);
  assert(output.valid && !output.active && output.status == Status::WINDOW_DISABLED);
  assert(output.window_start == -1 && output.window_end == -1);

  // A window crossing midnight belongs to the day it starts and runs into a day without schedule.
  const MinuteWindow evening{21 * 60, 2 * 60};
  profiles_from_masks(0x20, 0, profiles);
  output = evaluate_week(true, kSun, 60, profiles, evening, off);
  assert(output.valid && output.active && output.status == Status::IN_WINDOW);
  assert(output.window_start == 21 * 60 && output.window_end == 2 * 60);
  output = evaluate_week(true, kSun, 2 * 60, profiles, evening, off);
  assert(output.valid && !output.active && output.status == Status::WINDOW_DISABLED);
  output = evaluate_week(true, kSun, 22 * 60, profiles, evening, off);
  assert(!output.active && "Sunday has no window of its own");
  output = evaluate_week(true, kSat, 60, profiles, evening, off);
  assert(!output.active && "Friday has no window, so Saturday has no tail");

  // Week wrap: Monday early morning uses Sunday's tail.
  profiles_from_masks(0x40, 0, profiles);
  output = evaluate_week(true, kMon, 90, profiles, evening, off);
  assert(output.active && output.window_end == 2 * 60);

  // A day in both masks uses both windows.
  const MinuteWindow morning{8 * 60, 11 * 60};
  profiles_from_masks(0x03, 0x06, profiles);
  assert(profiles[kMon] == Profile::WINDOW_A && profiles[kTue] == Profile::BOTH);
  assert(profiles[2] == Profile::WINDOW_B && profiles[3] == Profile::NONE);
  output = evaluate_week(true, kTue, 13 * 60, profiles, day, morning);
  assert(output.active && output.window_start == 12 * 60);
  output = evaluate_week(true, kTue, 9 * 60, profiles, day, morning);
  assert(output.active && output.window_start == 8 * 60 && output.window_end == 11 * 60);
  output = evaluate_week(true, kTue, 11 * 60 + 30, profiles, day, morning);
  assert(!output.active && output.status == Status::OUT_OF_WINDOW && output.window_start == 12 * 60);
  output = evaluate_week(true, kTue, 19 * 60, profiles, day, morning);
  assert(!output.active && output.status == Status::OUT_OF_WINDOW && output.window_start == 12 * 60);
  output = evaluate_week(true, kTue, 7 * 60, profiles, day, morning);
  assert(!output.active && output.window_start == 8 * 60);
  output = evaluate_week(true, 2, 9 * 60, profiles, day, morning);
  assert(output.active && output.window_start == 8 * 60 && output.window_end == 11 * 60);
  // Schedule 2's tail from a shared day runs on after schedule 1's tail has ended.
  profiles_from_masks(0x20, 0x20, profiles);
  output = evaluate_week(true, kSun, 3 * 60, profiles, evening, {23 * 60, 4 * 60});
  assert(output.active && output.window_start == 23 * 60 && output.window_end == 4 * 60);
  output = evaluate_week(true, kSun, 60, profiles, evening, {23 * 60, 4 * 60});
  assert(output.active && output.window_start == 21 * 60);

  // Invalid time and invalid configuration.
  output = evaluate_week(false, kTue, 13 * 60, profiles, day, morning);
  assert(!output.valid && !output.active && output.status == Status::TIME_INVALID);
  output = evaluate_week(true, 7, 13 * 60, profiles, day, morning);
  assert(!output.valid && !output.active && output.status == Status::CONFIG_INVALID);
  output = evaluate_week(true, kTue, 13 * 60, profiles, day, {-1, 60});
  assert(!output.valid && !output.active && output.status == Status::CONFIG_INVALID);

  // Day-mask entity states: NaN falls back to the default, out-of-range values clamp.
  assert(day_mask(NAN, 127) == 127 && day_mask(NAN, 0) == 0);
  assert(day_mask(-3.0f, 127) == 0 && day_mask(300.0f, 0) == 127 && day_mask(96.0f, 0) == 96);
}

int main() {
  using namespace oq_daily_window;

  auto output = evaluate(true, true, true, 9 * 60, 9 * 60, 22 * 60);
  assert(output.valid && output.active && output.status == Status::IN_WINDOW);
  output = evaluate(true, true, true, 22 * 60, 9 * 60, 22 * 60);
  assert(output.valid && !output.active && output.status == Status::OUT_OF_WINDOW);
  output = evaluate(true, true, true, 23 * 60, 22 * 60, 7 * 60);
  assert(output.valid && output.active);
  output = evaluate(true, true, true, 7 * 60, 22 * 60, 7 * 60);
  assert(output.valid && !output.active);
  output = evaluate(true, true, true, 12 * 60, 12 * 60, 12 * 60);
  assert(output.valid && !output.active && output.status == Status::WINDOW_DISABLED);

  output = evaluate(false, true, true, 12 * 60, 9 * 60, 22 * 60);
  assert(!output.valid && !output.active && output.status == Status::TIME_INVALID);
  output = evaluate(true, false, true, 12 * 60, 9 * 60, 22 * 60);
  assert(!output.valid && !output.active && output.status == Status::CONFIG_INVALID);
  output = evaluate(true, true, true, 1440, 9 * 60, 22 * 60);
  assert(!output.valid && !output.active && output.status == Status::CONFIG_INVALID);

  assert(strcmp(status_name(Status::TIME_INVALID), "time_invalid") == 0);
  assert(strcmp(status_name(Status::CONFIG_INVALID), "configuration_invalid") == 0);
  assert(strcmp(status_name(Status::WINDOW_DISABLED), "window_disabled") == 0);
  assert(strcmp(status_name(Status::OUT_OF_WINDOW), "out_of_window") == 0);
  assert(strcmp(status_name(Status::IN_WINDOW), "in_window") == 0);

  test_week();
  return 0;
}
