#pragma once

#include <math.h>
#include <stdint.h>

#include "oq_house_model_logic.h"

namespace oq_power_house {
constexpr uint8_t kDemandSourceNone = 0;
constexpr uint8_t kDemandSourceHaInput = 1;
constexpr uint8_t kDemandSourceApiInput = 2;
struct Feedforward {
  float house_power_w = 0.0f;
  bool external = false;
};
struct CadenceDecision {
  bool due = false;
  float dt_s = 0.0f;
};
struct DemandInput {
  uint32_t now_ms = 0;
  float outside_c = NAN, cold_c = NAN, zero_power_c = NAN, rated_w = NAN;
  float room_c = NAN, setpoint_c = NAN, external_w = NAN;
  float water_limit_factor = NAN;
  bool external_valid = false;
};
struct DemandTuning {
  float temperature_guard_c = 0.0f, reaction_w_per_k = NAN;
  float comfort_below_c = NAN, comfort_above_c = NAN;
  float rise_time_min = NAN, fall_time_min = NAN;
  float memory_max_c = NAN;
};
struct ResponseProfileTimes {
  float rise_time_min;
  float fall_time_min;
};
struct DemandState {
  float last_w = 0.0f;
  uint32_t last_ms = 0;
  float comfort_memory_c = 0.0f;
};
// Tick-local only: a timed-out warmup step may add its feedback increase above
// the unboosted request/Pmin. This is not an accumulated or persisted bias.
struct WarmupBoost {
  float baseline_c = NAN;
  float minimum_w = NAN;
};
// Separate contributions keep a future temporary correction independent of the
// structural HouseLine and existing room feedback. Adaptive control is not
// implemented: adaptive_w remains zero and has no setter or persistent state.
struct DemandContributions {
  // Structural house need before room feedback and installation limits.
  float modelled_base_w = NAN;
  float selected_feedforward_w = NAN;
  float adaptive_w = 0.0f;
  float room_feedback_w = NAN;
  float room_proportional_w = NAN;
  float room_integrating_w = NAN;
  // Read-only warmup diagnostics, before envelope/slew/water. Not control state.
  float warmup_base_w = NAN, warmup_extra_w = NAN;
};
struct DemandAdjustments {
  float warmup_w = 0.0f;
  float envelope_w = 0.0f;
  float slew_w = 0.0f;
  float water_limit_w = 0.0f;
};
struct DemandDecision {
  DemandState next;
  float requested_w = 0.0f;
  bool external = false;
  bool valid = false;
  DemandContributions contributions;
  DemandAdjustments adjustments;
};
constexpr uint32_t kStartupInputWaitMs = 120000U;
constexpr float kDefaultMemoryMaxC = 0.20f;
enum class StartupPhase : uint8_t { WAITING_INPUTS, INPUT_TIMEOUT, READY };

inline StartupPhase update_startup_phase(StartupPhase phase, uint32_t now_ms, bool inputs_valid) {
  if (phase == StartupPhase::READY || inputs_valid) return StartupPhase::READY;
  if (phase == StartupPhase::INPUT_TIMEOUT || now_ms >= kStartupInputWaitMs) return StartupPhase::INPUT_TIMEOUT;
  return StartupPhase::WAITING_INPUTS;
}

inline float clamp_power(float value, float low, float high) {
  if (value < low) return low;
  if (value > high) return high;
  return value;
}
inline bool matches_response_profile(float rise_time_min, float fall_time_min, float expected_rise_min,
                                     float expected_fall_min) {
  return isfinite(rise_time_min) && isfinite(fall_time_min) && fabsf(rise_time_min - expected_rise_min) < 0.25f &&
         fabsf(fall_time_min - expected_fall_min) < 0.25f;
}
inline ResponseProfileTimes custom_response_profile_times(float rise_time_min, float fall_time_min) {
  const bool is_preset = matches_response_profile(rise_time_min, fall_time_min, 12.0f, 5.0f) ||
                         matches_response_profile(rise_time_min, fall_time_min, 8.0f, 3.0f) ||
                         matches_response_profile(rise_time_min, fall_time_min, 5.0f, 2.0f);
  if (is_preset) return {8.0f, 4.0f};
  return {rise_time_min, fall_time_min};
}
inline float modelled_house_power_w(float zero_power_temp_c, float cold_temp_c, float outside_temp_c,
                                    float rated_power_w) {
  if (!isfinite(zero_power_temp_c) || !isfinite(cold_temp_c) || !isfinite(outside_temp_c) || !isfinite(rated_power_w) ||
      rated_power_w <= 0.0f || !(zero_power_temp_c > cold_temp_c)) {
    return NAN;
  }
  const float load = (zero_power_temp_c - outside_temp_c) / (zero_power_temp_c - cold_temp_c);
  if (!isfinite(load)) return NAN;
  const float watts = rated_power_w * fmaxf(0.0f, load);
  return isfinite(watts) ? watts : NAN;
}
inline Feedforward select_feedforward(float modelled_power_w, float external_power_w, bool external_valid,
                                      float request_max_w) {
  Feedforward result{modelled_power_w, false};
  if (!external_valid || !isfinite(external_power_w) || !isfinite(request_max_w) || request_max_w <= 0.0f) {
    return result;
  }
  result.house_power_w = clamp_power(external_power_w, 0.0f, request_max_w);
  result.external = true;
  return result;
}
inline bool hold_cached_demand(uint8_t cached_source, uint8_t current_source, float cached_power_w, uint32_t cached_ms,
                               uint32_t now_ms, uint32_t hold_ms) {
  if (hold_ms == 0 || cached_ms == 0 || !isfinite(cached_power_w)) return false;
  if (cached_source == kDemandSourceNone || cached_source != current_source) return false;
  return static_cast<uint32_t>(now_ms - cached_ms) < hold_ms;
}
// Unsigned elapsed time keeps the cadence valid across one millis() rollover.
inline CadenceDecision decide_cadence(uint32_t now_ms, uint32_t last_ms, uint32_t target_ms) {
  if (target_ms == 0) return {};
  if (last_ms == 0) return {true, static_cast<float>(target_ms) / 1000.0f};
  const uint32_t elapsed_ms = static_cast<uint32_t>(now_ms - last_ms);
  if (elapsed_ms < target_ms) return {};
  return {true, static_cast<float>(elapsed_ms) / 1000.0f};
}
// Shared control path. Only the feedforward line may differ; the installation
// envelope owns clipping and slew independently of that line.
inline DemandDecision decide_demand_with_power(const DemandInput& in, const DemandTuning& tuning,
                                               const DemandState& state, float modelled_w,
                                               const PowerHouseEnvelope& envelope, const WarmupBoost& boost = {}) {
  DemandDecision out;
  out.next.last_ms = in.now_ms == 0 ? UINT32_MAX : in.now_ms;
  const bool valid =
      isfinite(modelled_w) && valid_house_envelope(envelope) && isfinite(in.room_c) && isfinite(in.setpoint_c) &&
      isfinite(in.water_limit_factor) && isfinite(tuning.temperature_guard_c) && tuning.temperature_guard_c >= 0.0f &&
      isfinite(tuning.reaction_w_per_k) && tuning.reaction_w_per_k >= 0.0f && isfinite(tuning.comfort_below_c) &&
      isfinite(tuning.comfort_above_c) && isfinite(tuning.rise_time_min) && isfinite(tuning.fall_time_min);
  if (!valid) return out;
  const Feedforward feedforward = select_feedforward(clamp_power(modelled_w, 0.0f, envelope.request_max_w),
                                                     in.external_w, in.external_valid, envelope.request_max_w);
  if (!isfinite(modelled_w) || !isfinite(feedforward.house_power_w)) return out;
  const float below_c = clamp_power(tuning.comfort_below_c, 0.0f, 2.0f);
  const float above_c = clamp_power(tuning.comfort_above_c, 0.0f, 2.0f);
  const float low_base_c = in.setpoint_c - below_c;
  const float high_base_c = in.setpoint_c + above_c;
  const float mid_base_c = low_base_c + 0.5f * (high_base_c - low_base_c);
  const bool warmup_boost = isfinite(boost.baseline_c) && boost.baseline_c < in.setpoint_c &&
                            isfinite(boost.minimum_w) && boost.minimum_w > 0.0f && in.water_limit_factor >= 0.999f;
  // The memory ceiling is only sourced from its own tuning value and stays finite.
  const float memory_max_c =
      isfinite(tuning.memory_max_c) ? clamp_power(tuning.memory_max_c, 0.08f, 1.00f) : kDefaultMemoryMaxC;
  float memory_c = isfinite(state.comfort_memory_c) ? state.comfort_memory_c : 0.0f;
  memory_c = clamp_power(memory_c, 0.0f, memory_max_c);
  // A temporary warmup correction must not build comfort memory, including in
  // this tick's feedback calculation (the runtime also clears published memory).
  if (warmup_boost) memory_c = 0.0f;
  float dt_s = 0.0f;
  float last_w = feedforward.house_power_w;
  if (state.last_ms != 0) {
    dt_s = static_cast<float>(static_cast<uint32_t>(in.now_ms - state.last_ms)) / 1000.0f;
    if (isfinite(state.last_w)) last_w = clamp_power(state.last_w, 0.0f, envelope.request_max_w);
  }
  if (in.room_c < low_base_c) {
    const float undershoot = clamp_power((low_base_c - in.room_c) / 0.45f, 0.0f, 1.0f);
    const float build_per_min = memory_max_c / 90.0f + (memory_max_c / 24.0f - memory_max_c / 90.0f) * undershoot;
    memory_c += build_per_min * dt_s / 60.0f;
  } else if (in.room_c > mid_base_c) {
    const float decay_minutes = in.room_c <= high_base_c ? 40.0f : 12.0f;
    memory_c -= (memory_max_c / decay_minutes) * dt_s / 60.0f;
  }
  memory_c = clamp_power(memory_c, 0.0f, memory_max_c);
  if (warmup_boost) memory_c = 0.0f;
  const float effective_setpoint_c = in.setpoint_c + memory_c;
  // Recovery may raise the cold edge, but never beyond the user's warm edge.
  const float low_c = fminf(effective_setpoint_c - below_c, high_base_c);
  float error_c = 0.0f;
  if (in.room_c < low_c)
    error_c = low_c - in.room_c;
  else if (in.room_c > high_base_c)
    error_c = high_base_c - in.room_c;
  // Compare with the same P logic at zero memory to isolate memory's actual contribution.
  float proportional_error_c = 0.0f;
  if (in.room_c < low_base_c)
    proportional_error_c = low_base_c - in.room_c;
  else if (in.room_c > high_base_c)
    proportional_error_c = high_base_c - in.room_c;
  const float proportional_w = tuning.reaction_w_per_k * proportional_error_c;
  const float room_feedback_w = tuning.reaction_w_per_k * error_c;
  out.contributions.modelled_base_w = modelled_w;
  out.contributions.selected_feedforward_w = feedforward.house_power_w;
  out.contributions.adaptive_w = 0.0f;
  out.contributions.room_feedback_w = room_feedback_w;
  out.contributions.room_proportional_w = proportional_w;
  out.contributions.room_integrating_w = room_feedback_w - proportional_w;
  // Future adaptive bias belongs at this composition boundary, before the
  // existing envelope, slew, water limit and dispatch. It never rewrites H/T0.
  const float base_composed_w =
      out.contributions.selected_feedforward_w + out.contributions.adaptive_w + out.contributions.room_feedback_w;
  float composed_w = base_composed_w;
  if (warmup_boost) {
    float baseline_error_c = 0.0f;
    if (in.room_c < boost.baseline_c - below_c)
      baseline_error_c = boost.baseline_c - below_c - in.room_c;
    else if (in.room_c > boost.baseline_c + above_c)
      baseline_error_c = boost.baseline_c + above_c - in.room_c;
    const float baseline_feedback_w = tuning.reaction_w_per_k * baseline_error_c;
    const float extra_w = fmaxf(0.0f, out.contributions.room_feedback_w - baseline_feedback_w);
    const float baseline_w = feedforward.house_power_w + baseline_feedback_w;
    out.contributions.warmup_base_w = baseline_w;
    out.contributions.warmup_extra_w = extra_w;
    composed_w = fmaxf(baseline_w, boost.minimum_w) + extra_w;
  }
  out.adjustments.warmup_w = composed_w - base_composed_w;
  // Apply the normal envelope, slew and water limiter AFTER composing boost.
  const float raw_w = clamp_power(composed_w, 0.0f, envelope.request_max_w);
  if (!isfinite(error_c) || !isfinite(raw_w)) return out;
  out.adjustments.envelope_w = raw_w - composed_w;
  const float rise_min = clamp_power(tuning.rise_time_min, 2.0f, 240.0f);
  const float fall_min = clamp_power(tuning.fall_time_min, 1.0f, 240.0f);
  float limited_w = raw_w;
  if (dt_s > 0.0f && raw_w > last_w)
    limited_w = fminf(raw_w, last_w + envelope.slew_scale_w * dt_s / (rise_min * 60.0f));
  else if (dt_s > 0.0f && raw_w < last_w)
    limited_w = fmaxf(raw_w, last_w - envelope.slew_scale_w * dt_s / (fall_min * 60.0f));
  out.adjustments.slew_w = limited_w - raw_w;
  out.requested_w = limited_w * clamp_power(in.water_limit_factor, 0.0f, 1.0f);
  out.adjustments.water_limit_w = out.requested_w - limited_w;
  out.external = feedforward.external;
  out.valid = true;
  out.next = {out.requested_w, out.next.last_ms, memory_c};
  return out;
}
// Retain the legacy house-line evaluation order for the continuous watt request.
inline DemandDecision decide_demand(const DemandInput& in, const DemandTuning& tuning, const DemandState& state,
                                    const WarmupBoost& boost = {}) {
  const bool valid_reference =
      isfinite(in.cold_c) && isfinite(in.zero_power_c) && in.zero_power_c > in.cold_c + tuning.temperature_guard_c;
  const float watts =
      valid_reference ? modelled_house_power_w(in.zero_power_c, in.cold_c, in.outside_c, in.rated_w) : NAN;
  return decide_demand_with_power(in, tuning, state, watts, house_envelope_from_legacy(in.rated_w), boost);
}

// Boot acquisition must not turn missing inputs into a previous 0 W demand.
// A timeout requests a safe stop; even late first inputs still start from the
// current house need. After the first valid tick, normal input-loss handling wins.
inline DemandDecision decide_startup_demand(const DemandInput& in, const DemandTuning& tuning, const DemandState& state,
                                            StartupPhase& phase) {
  auto out = decide_demand(in, tuning, state);
  phase = update_startup_phase(phase, in.now_ms, out.valid);
  if (phase != StartupPhase::READY) {
    out.next = state;
    out.requested_w = phase == StartupPhase::WAITING_INPUTS ? NAN : 0.0f;
  }
  return out;
}

// Pure entry point for evaluating a separately supplied line. Runtime activation
// and persistence are intentionally not provided by this mathematical helper.
inline DemandDecision decide_demand_with_line(const DemandInput& in, const DemandTuning& tuning,
                                              const DemandState& state, const HouseLine& line,
                                              const PowerHouseEnvelope& envelope) {
  return decide_demand_with_power(in, tuning, state, house_line_power_w(line, in.outside_c), envelope);
}
}  // namespace oq_power_house
