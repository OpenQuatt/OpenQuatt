#pragma once

#include "oq_daily_window_logic.h"

namespace oq_schedule {

inline oq_daily_window::Output cooling_window() {
  const auto now = id(oq_time).now();
  if (!now.is_valid()) return oq_daily_window::evaluate(false, false, false, 0, 0, 0);
  const int now_minute = now.hour * 60 + now.minute;
  if (!id(oq_cooling_schedule_start_time).has_state() || !id(oq_cooling_schedule_end_time).has_state()) {
    return oq_daily_window::evaluate(true, false, false, now_minute, 0, 0);
  }
  // Missing or invalid day masks fall back to the defaults: every day on schedule 1.
  const uint8_t days_a = oq_daily_window::day_mask(id(oq_cooling_schedule_days_a).state, 127);
  const uint8_t days_b = oq_daily_window::day_mask(id(oq_cooling_schedule_days_b).state, 0);
  // Schedule 2 times only matter when schedule 2 governs at least one day.
  const bool uses_b = (days_b & ~days_a & 0x7F) != 0;
  const bool has_b = id(oq_cooling_schedule_b_start_time).has_state() && id(oq_cooling_schedule_b_end_time).has_state();
  if (uses_b && !has_b) return oq_daily_window::evaluate(true, false, false, now_minute, 0, 0);

  const auto start = id(oq_cooling_schedule_start_time).state_as_esptime();
  const auto end = id(oq_cooling_schedule_end_time).state_as_esptime();
  const oq_daily_window::MinuteWindow window_a{start.hour * 60 + start.minute, end.hour * 60 + end.minute};
  oq_daily_window::MinuteWindow window_b{0, 0};
  if (has_b) {
    const auto start_b = id(oq_cooling_schedule_b_start_time).state_as_esptime();
    const auto end_b = id(oq_cooling_schedule_b_end_time).state_as_esptime();
    window_b = {start_b.hour * 60 + start_b.minute, end_b.hour * 60 + end_b.minute};
  }
  oq_daily_window::Profile profiles[7];
  oq_daily_window::profiles_from_masks(days_a, days_b, profiles);
  // ESPTime day_of_week: 1 = Sunday; the schedule uses 0 = Monday.
  const int day_index = (now.day_of_week + 5) % 7;
  const auto week = oq_daily_window::evaluate_week(true, day_index, now_minute, profiles, window_a, window_b);
  return {week.active, week.valid, week.status};
}

}  // namespace oq_schedule
