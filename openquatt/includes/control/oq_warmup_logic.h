#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oq_warmup {

enum class Status : uint8_t {
  // Stable diagnostic codes used by the web status API.
  IDLE = 0,
  DISABLED = 1,
  WARMING = 2,
  COMFORT_REACHED = 3,
  SETPOINT_LOWERED = 4,
  TIME_LIMIT = 5,
  INPUT_UNAVAILABLE = 6,
  SOURCE_CHANGED = 7,
  MODE_CHANGED = 8,
  SETTINGS_CHANGED = 9,
};

inline constexpr float MAX_OFFSET_C = 0.5f;
inline constexpr uint8_t DEFAULT_MAX_HOURS = 8U;
inline constexpr uint8_t MAX_HOURS = 24U;
inline constexpr uint32_t MAX_DURATION_MS = DEFAULT_MAX_HOURS * 3600000UL;
inline constexpr uint32_t MAX_SUPPORTED_DURATION_MS = MAX_HOURS * 3600000UL;

struct Settings {
  float trigger_c = 1.5f;
  float step_c = 0.1f;
  uint32_t step_ms = 45UL * 60000UL;
  uint8_t max_hours = DEFAULT_MAX_HOURS;
};

struct Input {
  uint32_t now_ms = 0;
  bool enabled = false;
  bool automatic_heating = false;
  bool fresh = false;
  uint32_t room_source = 0;
  uint32_t setpoint_source = 0;
  float room_c = NAN;
  float requested_c = NAN;
  float comfort_below_c = NAN;
  bool normal_heat_demand = false;
  bool extension_heat_demand = false;  // Existing run-extension release, never a start permission.
  // CH permission, not the normal heat-demand qualification.
  bool heating_permitted = true;
};

struct State {
  bool initialized = false;
  bool active = false;
  uint32_t room_source = 0;
  uint32_t setpoint_source = 0;
  float last_requested_c = NAN;
  float target_c = NAN;
  float offset_c = 0.0f;  // Temporary boost; the fixed step target is separate.
  uint32_t started_ms = 0;
  uint32_t step_started_ms = 0;
  Status status = Status::IDLE;
  bool timeout_lockout = false;
  bool timeout_extension_lockout = false;
  bool extension_session = false;
  bool above_goal = false;
  bool step_blocked = false;
  float timeout_reference_c = NAN;
};

static_assert(sizeof(State) <= 48U, "Warmup session must remain small and allocation-free");
static_assert(sizeof(float) == 4U, "Persisted warmup layout requires 32-bit floats");

inline bool valid_trigger(float trigger_c) {
  return std::isfinite(trigger_c) &&
         (trigger_c == 0.0f || (trigger_c >= 0.5f && trigger_c <= 5.0f &&
                                std::fabs(trigger_c * 10.0f - std::round(trigger_c * 10.0f)) < 0.0001f));
}

inline bool valid_settings(const Settings& s) {
  return valid_trigger(s.trigger_c) && s.max_hours >= 1U && s.max_hours <= MAX_HOURS && std::isfinite(s.step_c) &&
         s.step_c >= 0.1f && s.step_c <= 0.5f && s.step_ms >= 5UL * 60000UL && s.step_ms <= 120UL * 60000UL;
}

inline uint32_t duration_ms(float value, float scale, float low, float high) {
  return std::isfinite(value) && value >= low && value <= high ? static_cast<uint32_t>(value * scale) : 0;
}

inline uint8_t duration_hours(float value) {
  return std::isfinite(value) && value >= 1.0f && value <= MAX_HOURS && std::floor(value) == value
             ? static_cast<uint8_t>(value)
             : 0U;
}

// Persisted layout: enabled, trigger, step, step minutes, maximum offset,
// maximum hours. Invalid storage resets the entire block with permission off.
inline void normalize_stored_settings(float (&saved)[6]) {
  const Settings settings{saved[1], saved[2], duration_ms(saved[3], 60000.0f, 5.0f, 120.0f)};
  const bool legacy_limits_valid =
      std::isfinite(saved[4]) && saved[4] >= 0.1f && saved[4] <= 2.0f && duration_hours(saved[5]) != 0U;
  if ((saved[0] == 0.0f || saved[0] == 1.0f) && valid_settings(settings) && legacy_limits_valid) {
    // Preserve valid settings from the draft layout and fix the v1 boost limit.
    saved[4] = MAX_OFFSET_C;
    return;
  }
  const float defaults[6] = {0.0f, 1.5f, 0.1f, 45.0f, 0.5f, 8.0f};
  for (int i = 0; i < 6; ++i) saved[i] = defaults[i];
}

inline State cancel(Status status, bool timeout_lockout = false, float timeout_reference_c = NAN,
                    bool timeout_extension_lockout = false) {
  State state;
  state.status = status;
  state.timeout_lockout = timeout_lockout;
  state.timeout_extension_lockout = timeout_lockout && timeout_extension_lockout;
  state.timeout_reference_c = timeout_lockout ? timeout_reference_c : NAN;
  return state;
}

// Shared by the lifecycle owner and the read-only start preparation.
inline bool timeout_released(const State& state, float requested_c, float room_c, float below_c, bool extension,
                             bool normal_heat_demand) {
  return std::fabs(requested_c - state.timeout_reference_c) > 0.01f ||
         (!extension && (!state.timeout_extension_lockout || !normal_heat_demand) && std::isfinite(below_c) &&
          below_c >= 0.0f && room_c > requested_c - below_c + 0.0001f);
}

// All timing uses unsigned elapsed durations (including a millis() rollover).
// A cancelled session never establishes a baseline from unavailable input.
inline State evaluate(const Input& in, const Settings& settings, State state) {
  if (!in.enabled) return cancel(Status::DISABLED);
  if (!in.automatic_heating)
    return cancel(Status::MODE_CHANGED, state.timeout_lockout, state.timeout_reference_c,
                  state.timeout_extension_lockout);
  if (!in.fresh || in.room_source == 0 || in.setpoint_source == 0 || !std::isfinite(in.room_c) ||
      !std::isfinite(in.requested_c) || in.requested_c <= 0.0f || !std::isfinite(in.comfort_below_c) ||
      in.comfort_below_c < 0.0f || !valid_settings(settings))
    return cancel(Status::INPUT_UNAVAILABLE, state.timeout_lockout, state.timeout_reference_c,
                  state.timeout_extension_lockout);

  const bool zero_blocked = settings.trigger_c == 0.0f && !in.heating_permitted;
  const bool normal_heat_demand = in.normal_heat_demand && !zero_blocked;
  const bool extension = settings.trigger_c == 0.0f && normal_heat_demand && in.extension_heat_demand;
  const bool demand_or_blocked = normal_heat_demand || !in.heating_permitted;
  if (state.timeout_lockout &&
      timeout_released(state, in.requested_c, in.room_c, in.comfort_below_c, extension, demand_or_blocked)) {
    state.timeout_lockout = false;
    state.timeout_extension_lockout = false;
    state.timeout_reference_c = NAN;
  }

  const bool source_changed =
      state.initialized && (state.room_source != in.room_source || state.setpoint_source != in.setpoint_source);
  if (!state.initialized || source_changed) {
    const Status status = source_changed ? Status::SOURCE_CHANGED : state.status;
    const bool may_start_zero = settings.trigger_c == 0.0f && normal_heat_demand && !state.timeout_lockout &&
                                (in.room_c < in.requested_c || extension);
    state = cancel(status, state.timeout_lockout, state.timeout_reference_c, state.timeout_extension_lockout);
    state.initialized = true;
    state.room_source = in.room_source;
    state.setpoint_source = in.setpoint_source;
    state.last_requested_c = in.requested_c;
    if (may_start_zero) {
      state.active = true;
      state.status = Status::WARMING;
      state.started_ms = in.now_ms;
      state.step_started_ms = in.now_ms;
      state.target_c = std::min(in.requested_c, in.room_c + settings.step_c);
      state.extension_session = extension;
      state.above_goal = in.room_c >= in.requested_c;
    }
    return state;
  }

  const float previous_requested_c = state.last_requested_c;
  const float change_c = in.requested_c - previous_requested_c;
  state.last_requested_c = in.requested_c;
  const bool comfortable = in.room_c >= in.requested_c;
  if (state.active && extension) state.extension_session = true;
  if (state.active && change_c < -0.0001f) {
    state.active = false;
    state.status = Status::SETPOINT_LOWERED;
  } else if (state.active && comfortable && !extension) {
    state.active = false;
    state.status = Status::COMFORT_REACHED;
  } else if (state.active && static_cast<uint32_t>(in.now_ms - state.started_ms) >=
                                 static_cast<uint32_t>(settings.max_hours) * 3600000UL) {
    state.active = false;
    state.status = Status::TIME_LIMIT;
    state.timeout_lockout = true;
    state.timeout_extension_lockout = state.extension_session;
    state.timeout_reference_c = in.requested_c;
  } else if (state.active && state.extension_session && !extension) {
    state.active = false;
    state.status = Status::IDLE;
  } else if (!state.active && settings.trigger_c == 0.0f && normal_heat_demand && !state.timeout_lockout &&
             (!comfortable || extension)) {
    state.active = true;
    state.status = Status::WARMING;
    state.offset_c = 0.0f;
    state.started_ms = in.now_ms;
    state.step_started_ms = in.now_ms;
    state.target_c = std::min(in.requested_c, in.room_c + settings.step_c);
    state.extension_session = extension;
    state.above_goal = comfortable;
  } else if (!state.active && settings.trigger_c >= 0.5f && change_c > 0.0001f &&
             in.requested_c - in.room_c > settings.trigger_c + 0.0001f) {
    state.active = true;
    state.status = Status::WARMING;
    state.offset_c = 0.0f;
    state.started_ms = in.now_ms;
    state.step_started_ms = in.now_ms;
    state.target_c = std::min(in.requested_c, in.room_c + settings.step_c);
  } else if (state.active) {
    // A real CH block must not earn boost in zero-trigger mode. Start a full
    // interval on release; the original session timeout remains wall-clock time.
    if (zero_blocked || state.step_blocked) state.step_started_ms = in.now_ms;
    state.step_blocked = zero_blocked;
    // Decimal measurements can round just below room_c + step_c (e.g. 18.3).
    // Apply tolerance only to intermediate progress, not the thermostat goal.
    if (state.extension_session && (comfortable || state.above_goal)) {
      // Above the real goal there is no temperature deficit to boost. Start a
      // fresh step (not a fresh session) when the room falls below it again.
      state.offset_c = 0.0f;
      state.target_c = std::min(in.requested_c, in.room_c + settings.step_c);
      state.step_started_ms = in.now_ms;
      state.above_goal = comfortable;
    } else if (in.room_c >= state.target_c - 0.0001f) {
      state.offset_c = 0.0f;
      state.target_c = std::min(in.requested_c, in.room_c + settings.step_c);
      state.step_started_ms = in.now_ms;
    } else {
      const float previous_limit_c = std::clamp(previous_requested_c - state.target_c, 0.0f, MAX_OFFSET_C);
      const float limit_c = std::clamp(in.requested_c - state.target_c, 0.0f, MAX_OFFSET_C);
      // Store only boost that fits below the thermostat goal, including for readers before the next owner tick.
      state.offset_c = std::min(state.offset_c, limit_c);
      if (limit_c > previous_limit_c && state.target_c + state.offset_c >= previous_requested_c) {
        // New headroom after saturation starts a full step interval, not an immediate boost.
        state.step_started_ms = in.now_ms;
      } else if (state.offset_c < limit_c &&
                 static_cast<uint32_t>(in.now_ms - state.step_started_ms) >= settings.step_ms) {
        state.offset_c = std::min(limit_c, state.offset_c + settings.step_c);
        // Keep the completion target fixed. Only the effective request grows.
        state.step_started_ms = in.now_ms;
      }
    }
  }
  if (!state.active) {
    state.offset_c = 0.0f;
    state.target_c = NAN;
    state.extension_session = false;
    state.above_goal = false;
    state.step_blocked = false;
  }
  return state;
}

inline float effective_target(const State& state, float requested_c) {
  return state.active ? std::min(state.target_c + state.offset_c, requested_c) : requested_c;
}

}  // namespace oq_warmup
