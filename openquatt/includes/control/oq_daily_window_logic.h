#pragma once

#include <math.h>
#include <stdint.h>

namespace oq_daily_window {

enum class Status : uint8_t { TIME_INVALID = 0, CONFIG_INVALID, WINDOW_DISABLED, OUT_OF_WINDOW, IN_WINDOW };

struct Output {
  bool active = false;
  bool valid = false;
  Status status = Status::TIME_INVALID;
};

inline Output evaluate(bool time_valid, bool start_valid, bool end_valid, int current_minute, int start_minute,
                       int end_minute) {
  if (!time_valid) return {};
  if (!start_valid || !end_valid || current_minute < 0 || current_minute > 1439 || start_minute < 0 ||
      start_minute > 1439 || end_minute < 0 || end_minute > 1439) {
    return {false, false, Status::CONFIG_INVALID};
  }
  if (start_minute == end_minute) return {false, true, Status::WINDOW_DISABLED};
  const bool active = start_minute < end_minute ? current_minute >= start_minute && current_minute < end_minute
                                                : current_minute >= start_minute || current_minute < end_minute;
  return {active, true, active ? Status::IN_WINDOW : Status::OUT_OF_WINDOW};
}

inline const char* status_name(Status status) {
  switch (status) {
    case Status::CONFIG_INVALID:
      return "configuration_invalid";
    case Status::WINDOW_DISABLED:
      return "window_disabled";
    case Status::OUT_OF_WINDOW:
      return "out_of_window";
    case Status::IN_WINDOW:
      return "in_window";
    default:
      return "time_invalid";
  }
}

// Bit flags per day: a day can use schedule 1, schedule 2 or both.
enum class Profile : uint8_t { NONE = 0, WINDOW_A = 1, WINDOW_B = 2, BOTH = 3 };

// Day masks use bit 0 = Monday ... bit 6 = Sunday; a day set in both masks uses both windows.
inline void profiles_from_masks(uint8_t mask_a, uint8_t mask_b, Profile (&out)[7]) {
  for (int day = 0; day < 7; day++) {
    const uint8_t bit = static_cast<uint8_t>(1u << day);
    out[day] = static_cast<Profile>(((mask_a & bit) ? 1u : 0u) | ((mask_b & bit) ? 2u : 0u));
  }
}

// Converts a day-mask entity state; a missing (NaN) state falls back to its default.
inline uint8_t day_mask(float value, uint8_t fallback) {
  if (isnan(value)) return fallback;
  if (value <= 0.0f) return 0;
  if (value >= 127.0f) return 127;
  return static_cast<uint8_t>(value);
}

struct MinuteWindow {
  int start;
  int end;
};

struct WeekOutput {
  bool active = false;
  bool valid = false;
  Status status = Status::TIME_INVALID;
  int window_start = -1;
  int window_end = -1;
};

// day_index: 0 = Monday ... 6 = Sunday. A window with start > end crosses midnight and belongs to the
// day it starts: its tail after midnight stays active until its end, regardless of the next day's
// profile. A day with both schedules is active when either window is. window_start/window_end name
// the window that applies now (today's, or yesterday's tail); otherwise today's next window, or its
// first one once both have started.
inline WeekOutput evaluate_week(bool time_valid, int day_index, int current_minute, const Profile (&profiles)[7],
                                MinuteWindow window_a, MinuteWindow window_b) {
  WeekOutput output;
  if (!time_valid) return output;
  // evaluate() validates the current minute and both windows; its own active flag is not used here.
  const auto check_a = evaluate(true, true, true, current_minute, window_a.start, window_a.end);
  const auto check_b = evaluate(true, true, true, current_minute, window_b.start, window_b.end);
  if (day_index < 0 || day_index > 6 || !check_a.valid || !check_b.valid) {
    output.status = Status::CONFIG_INVALID;
    return output;
  }
  output.valid = true;

  // Enabled windows for a day, schedule 1 first.
  auto windows_for = [&](Profile profile, MinuteWindow(&out)[2]) {
    int count = 0;
    const auto bits = static_cast<uint8_t>(profile);
    if ((bits & 1u) && window_a.start != window_a.end) out[count++] = window_a;
    if ((bits & 2u) && window_b.start != window_b.end) out[count++] = window_b;
    return count;
  };

  MinuteWindow today[2];
  MinuteWindow yesterday[2];
  const int today_count = windows_for(profiles[day_index], today);
  const int yesterday_count = windows_for(profiles[(day_index + 6) % 7], yesterday);

  MinuteWindow shown{-1, -1};
  for (int i = 0; i < today_count && !output.active; i++) {
    const auto& window = today[i];
    if (window.start < window.end ? current_minute >= window.start && current_minute < window.end
                                  : current_minute >= window.start) {
      output.active = true;
      shown = window;
    }
  }
  for (int i = 0; i < yesterday_count && !output.active; i++) {
    const auto& window = yesterday[i];
    if (window.start > window.end && current_minute < window.end) {
      output.active = true;
      shown = window;
    }
  }
  if (!output.active && today_count > 0) {
    shown = today[0];
    for (int i = 0; i < today_count; i++) {
      if (today[i].start > current_minute && (shown.start <= current_minute || today[i].start < shown.start)) {
        shown = today[i];
      }
    }
  }

  output.window_start = shown.start;
  output.window_end = shown.end;
  if (output.active) {
    output.status = Status::IN_WINDOW;
  } else if (today_count == 0) {
    output.status = Status::WINDOW_DISABLED;
  } else {
    output.status = Status::OUT_OF_WINDOW;
  }
  return output;
}

}  // namespace oq_daily_window
