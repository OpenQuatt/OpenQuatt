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

enum class Profile : uint8_t { WINDOW_A, WINDOW_B, NONE };

// Day masks use bit 0 = Monday ... bit 6 = Sunday; mask_a wins when a day is set in both.
inline void profiles_from_masks(uint8_t mask_a, uint8_t mask_b, Profile (&out)[7]) {
  for (int day = 0; day < 7; day++) {
    const uint8_t bit = static_cast<uint8_t>(1u << day);
    if (mask_a & bit) {
      out[day] = Profile::WINDOW_A;
    } else if (mask_b & bit) {
      out[day] = Profile::WINDOW_B;
    } else {
      out[day] = Profile::NONE;
    }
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
// profile. window_start/window_end name the window that applies now (today's, or yesterday's tail).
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

  auto window_for = [&](Profile profile, MinuteWindow& window) {
    if (profile == Profile::WINDOW_A) {
      window = window_a;
    } else if (profile == Profile::WINDOW_B) {
      window = window_b;
    } else {
      return false;
    }
    return window.start != window.end;
  };

  MinuteWindow today{-1, -1};
  MinuteWindow yesterday{-1, -1};
  const bool has_today = window_for(profiles[day_index], today);
  const bool has_yesterday = window_for(profiles[(day_index + 6) % 7], yesterday);

  MinuteWindow shown{-1, -1};
  if (has_today) {
    shown = today;
    output.active = today.start < today.end ? current_minute >= today.start && current_minute < today.end
                                            : current_minute >= today.start;
  }
  if (!output.active && has_yesterday && yesterday.start > yesterday.end && current_minute < yesterday.end) {
    output.active = true;
    shown = yesterday;
  }

  output.window_start = shown.start;
  output.window_end = shown.end;
  if (output.active) {
    output.status = Status::IN_WINDOW;
  } else if (!has_today) {
    output.status = Status::WINDOW_DISABLED;
  } else {
    output.status = Status::OUT_OF_WINDOW;
  }
  return output;
}

}  // namespace oq_daily_window
