#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "oq_daily_window_logic.h"
#include "../sources/oq_raw_receipt.h"

namespace oq_supervisory_state {

inline uint32_t seconds_to_ms(uint32_t seconds) {
  constexpr uint32_t maximum_seconds = std::numeric_limits<uint32_t>::max() / 1000UL;
  return std::min(seconds, maximum_seconds) * 1000UL;
}

inline bool elapsed(uint32_t now_ms, uint32_t since_ms, uint32_t duration_ms) {
  return static_cast<uint32_t>(now_ms - since_ms) >= duration_ms;
}

inline bool window_active(uint32_t now_ms, uint32_t until_ms) {
  return until_ms != 0 && static_cast<uint32_t>(until_ms - now_ms) < 0x80000000UL;
}

inline float finite_clamp(float value, float fallback, float minimum, float maximum) {
  return std::clamp(std::isfinite(value) ? value : fallback, minimum, maximum);
}

// A normal compressor rest must not expire the last valid low-load estimate.
// Keep the extension bounded and restore the normal deadline when the rest ends.
inline uint32_t low_load_cache_duration_ms(uint32_t cache_ms, uint32_t minimum_off_ms, bool minimum_off_active,
                                           bool any_compressor_active) {
  if (!minimum_off_active || any_compressor_active) return cache_ms;
  return cache_ms + std::min(minimum_off_ms, std::numeric_limits<uint32_t>::max() - cache_ms);
}

template <typename IncidentOutputs>
inline bool low_load_minimum_off_active(const IncidentOutputs& outputs, int applied_level, uint32_t remaining_ms) {
  using LinkState = decltype(outputs.link_state);
  using ProtectionState = decltype(outputs.protection_state);
  using RunState = decltype(outputs.run_state);
  // An invalidated restart guard also reports a full wait while running or
  // offline. Only a healthy, confirmed stop may extend the low-load cache.
  return applied_level <= 0 && remaining_ms > 0 && outputs.run_state == RunState::STOPPED && outputs.stop_confirmed &&
         !outputs.running_confirmed && !outputs.stop_confirmation_pending && !outputs.stop_unconfirmed &&
         !outputs.must_stop && !outputs.fault_active && outputs.link_state == LinkState::HEALTHY &&
         (outputs.protection_state == ProtectionState::CLEAR || outputs.protection_state == ProtectionState::LIMITED);
}

struct LowLoadState {
  bool heat_latched = false;
  float cached_minimum_power_w = NAN;
  uint32_t cached_minimum_power_updated_ms = 0;
  uint32_t reentry_block_until_ms = 0;
};

struct LowLoadInput {
  uint32_t now_ms = 0;
  bool active = false;
  bool raw_heating_request = false;
  bool openquatt_enabled = false;
  float requested_power_w = NAN;
  float live_minimum_power_w = NAN;
  float off_factor = NAN;
  float on_factor = NAN;
  float minimum_hysteresis_w = NAN;
  float fallback_off_w = NAN;
  float fallback_on_w = NAN;
  uint32_t cache_max_ms = 0;
};

struct LowLoadOutput {
  LowLoadState state;
  bool heating_request = false;
  bool reentry_block_active = false;
  float effective_minimum_power_w = NAN;
  float off_threshold_w = NAN;
  float on_threshold_w = NAN;
  int source_code = 0;
};

inline LowLoadOutput update_low_load(const LowLoadInput& input, LowLoadState state) {
  if (!input.active) {
    state.heat_latched = input.raw_heating_request;
    state.reentry_block_until_ms = 0;
    return {state, input.raw_heating_request && input.openquatt_enabled, false, NAN, NAN, NAN, 0};
  }

  const float off_factor = finite_clamp(input.off_factor > 0.0f ? input.off_factor : NAN, 0.75f, 0.60f, 0.90f);
  const float on_factor = finite_clamp(input.on_factor > 0.0f ? input.on_factor : NAN, 1.00f, 0.85f, 1.10f);
  const float minimum_hysteresis_w =
      finite_clamp(input.minimum_hysteresis_w > 0.0f ? input.minimum_hysteresis_w : NAN, 200.0f, 100.0f, 400.0f);
  float off_w = std::isfinite(input.fallback_off_w) && input.fallback_off_w >= 0.0f ? input.fallback_off_w : 900.0f;
  float on_w = std::isfinite(input.fallback_on_w) && input.fallback_on_w >= 0.0f ? input.fallback_on_w : 1300.0f;
  float effective_minimum_power_w = NAN;
  int source_code = 3;

  if (std::isfinite(input.live_minimum_power_w) && input.live_minimum_power_w > 0.0f) {
    effective_minimum_power_w = input.live_minimum_power_w;
    state.cached_minimum_power_w = input.live_minimum_power_w;
    state.cached_minimum_power_updated_ms = input.now_ms;
    source_code = 1;
  } else if (std::isfinite(state.cached_minimum_power_w) && state.cached_minimum_power_w > 0.0f &&
             state.cached_minimum_power_updated_ms != 0 &&
             static_cast<uint32_t>(input.now_ms - state.cached_minimum_power_updated_ms) <= input.cache_max_ms) {
    effective_minimum_power_w = state.cached_minimum_power_w;
    source_code = 2;
  }

  if (std::isfinite(effective_minimum_power_w)) {
    off_w = std::clamp(off_factor * effective_minimum_power_w, 500.0f, 1600.0f);
    on_w = std::clamp(on_factor * effective_minimum_power_w, 600.0f, 2200.0f);
  }
  if (on_w < off_w + minimum_hysteresis_w) on_w = off_w + minimum_hysteresis_w;
  if (on_w > 2200.0f) on_w = 2200.0f;
  if (off_w > on_w - minimum_hysteresis_w) off_w = std::max(500.0f, on_w - minimum_hysteresis_w);

  if (std::isfinite(input.requested_power_w)) {
    if (!state.heat_latched && input.requested_power_w >= on_w) state.heat_latched = true;
    if (state.heat_latched && input.requested_power_w <= off_w) state.heat_latched = false;
  } else {
    state.heat_latched = input.raw_heating_request;
  }

  bool reentry_block_active = window_active(input.now_ms, state.reentry_block_until_ms);
  if (reentry_block_active && std::isfinite(input.requested_power_w) && input.requested_power_w >= on_w) {
    state.reentry_block_until_ms = 0;
    reentry_block_active = false;
  }
  const bool heating_request = input.raw_heating_request && state.heat_latched && input.openquatt_enabled;
  return {state, heating_request, reentry_block_active, effective_minimum_power_w, off_w, on_w, source_code};
}

// Only defer the low-load veto. Ordinary heat withdrawal and safety exits
// keep their own path, and a stopped compressor must never enter this hold.
inline bool defer_power_house_low_load_stop(const LowLoadOutput& low_load, float requested_w, bool heat_allowed,
                                            bool running, bool minimum_runtime_active) {
  return heat_allowed && running && minimum_runtime_active && !low_load.state.heat_latched &&
         std::isfinite(requested_w) && requested_w > 0.0f;
}

inline uint8_t select_power_house_low_load_hold_hp(uint8_t previous_hp, bool hp1_can_hold, bool hp2_can_hold,
                                                   bool hp1_stopped, bool hp2_stopped) {
  if (hp1_can_hold && !hp2_can_hold && hp2_stopped && previous_hp != 2) return 1;
  if (hp2_can_hold && !hp1_can_hold && hp1_stopped && previous_hp != 1) return 2;
  return 0;
}

struct ConfirmationState {
  bool timing = false;
  uint32_t since_ms = 0;
};

struct ConfirmationOutput {
  ConfirmationState state;
  bool confirmed = false;
};

inline ConfirmationOutput confirm_request(uint32_t now_ms, bool request, bool confirmation_scope,
                                          uint32_t confirmation_ms, ConfirmationState state) {
  if (!request || !confirmation_scope || confirmation_ms == 0) {
    state.timing = false;
    return {state, request};
  }
  if (!state.timing) {
    state.timing = true;
    state.since_ms = now_ms;
  }
  return {state, elapsed(now_ms, state.since_ms, confirmation_ms)};
}

struct PowerHouseStartOutput {
  ConfirmationState state;
  bool heating_request = false;
  bool preflow_request = false;
};

inline bool start_heating_preflow(bool request, bool cooling, bool hp_active, int current_mode, uint32_t timer_until_ms,
                                  int base_target) {
  return request && !cooling && !hp_active && (current_mode == 0 || current_mode == 1) && timer_until_ms == 0 &&
         (base_target == 1 || base_target == 2);
}

inline bool hold_expired_heating_preflow(int next_after, bool request, int base_target) {
  return next_after == 2 && request && base_target == 1;
}

inline PowerHouseStartOutput power_house_start(uint32_t now_ms, bool request, bool confirmation_scope, bool fast_intent,
                                               uint32_t confirmation_ms, ConfirmationState state) {
  const auto confirmation =
      confirm_request(now_ms, request, confirmation_scope, fast_intent ? 0 : confirmation_ms, state);
  return {confirmation.state, confirmation.confirmed, confirmation_scope && request && !confirmation.confirmed};
}

enum class IdleExitReason : uint8_t {
  NOT_IN_CM2,
  NO_HEAT_REQUEST,
  CURVE_MODE,
  LEVELS_ON,
  UNITS_NOT_IDLE,
  STARTUP_GRACE,
  HIGH_LOAD,
  TIMING,
  TRIP,
};

struct IdleExitState {
  bool timing = false;
  uint32_t since_ms = 0;
};

struct IdleExitInput {
  uint32_t now_ms = 0;
  uint32_t timeout_ms = 0;
  bool in_cm2 = false;
  bool heating_request = false;
  bool curve_mode = false;
  bool both_levels_off = false;
  bool both_units_idle = false;
  bool startup_grace_active = false;
  bool high_load_block = false;
};

struct IdleExitOutput {
  IdleExitState state;
  bool trip = false;
  IdleExitReason reason = IdleExitReason::NOT_IN_CM2;
};

inline IdleExitOutput update_idle_exit(const IdleExitInput& input, IdleExitState state) {
  IdleExitReason reason = IdleExitReason::NOT_IN_CM2;
  if (input.in_cm2) {
    if (!input.heating_request)
      reason = IdleExitReason::NO_HEAT_REQUEST;
    else if (input.curve_mode)
      reason = IdleExitReason::CURVE_MODE;
    else if (!input.both_levels_off)
      reason = IdleExitReason::LEVELS_ON;
    else if (!input.both_units_idle)
      reason = IdleExitReason::UNITS_NOT_IDLE;
    else if (input.startup_grace_active)
      reason = IdleExitReason::STARTUP_GRACE;
    else if (input.high_load_block)
      reason = IdleExitReason::HIGH_LOAD;
    else
      reason = IdleExitReason::TIMING;
  }
  const bool eligible = reason == IdleExitReason::TIMING;
  if (!eligible) {
    state.timing = false;
    return {state, false, reason};
  }
  if (!state.timing) {
    state.timing = true;
    state.since_ms = input.now_ms;
  }
  if (elapsed(input.now_ms, state.since_ms, input.timeout_ms)) return {state, true, IdleExitReason::TRIP};
  return {state, false, reason};
}

inline const char* idle_exit_reason_name(IdleExitReason reason) {
  switch (reason) {
    case IdleExitReason::NO_HEAT_REQUEST:
      return "no_heat_req";
    case IdleExitReason::CURVE_MODE:
      return "blocked_curve_mode";
    case IdleExitReason::LEVELS_ON:
      return "levels_on";
    case IdleExitReason::UNITS_NOT_IDLE:
      return "units_not_idle";
    case IdleExitReason::STARTUP_GRACE:
      return "blocked_startup_grace";
    case IdleExitReason::HIGH_LOAD:
      return "blocked_high_load";
    case IdleExitReason::TIMING:
      return "timing";
    case IdleExitReason::TRIP:
      return "trip";
    default:
      return "not_in_cm2";
  }
}

struct ControlModeOverride {
  int mode = 0;  // 0=Auto, 1=CM0, 2=CM1, 3=CM98
  uint32_t duration_s = 0;
  bool until_auto = false;
  bool frost_priority = false;

  bool expired(uint32_t now_ms, uint32_t since_ms) const {
    return mode != 0 && !until_auto && elapsed(now_ms, since_ms, seconds_to_ms(duration_s));
  }

  int target_mode(bool frost) const {
    if (frost && frost_priority) return 98;
    return mode == 3 ? 98 : mode - 1;  // Only used while forced.
  }
};

inline ControlModeOverride control_mode_override(int option, uint32_t default_s) {
  if (option < 1 || option > 12) return {};
  const int mode = (option - 1) % 3 + 1;
  switch ((option - 1) / 3) {
    case 0:
      return {mode, default_s};
    case 1:
      return {mode, 10 * 60};
    case 2:
      return {mode, 2 * 60 * 60, false, true};
    default:
      return {mode, 0, true, true};
  }
}

inline bool flow_guard_required(bool thermal_request, bool compressor_active, bool actuator_request_active) {
  return thermal_request || compressor_active || actuator_request_active;
}

inline bool hold_cm1_until_hp_idle(bool in_cm1, int desired_mode, bool hp_active) {
  return in_cm1 && (desired_mode == 0 || desired_mode == 98) && hp_active;
}

constexpr uint64_t kPostflowFrequencyMaxAgeMs = 30000;
constexpr uint64_t kPostflowLinkLossHoldMs = 60000;

// A software restart briefly leaves the pump commands in the ODUs alone.
constexpr uint64_t kBootPumpReadbackMs = 20000U;
constexpr uint64_t kBootStandbyConfirmationMs = 30000U;

struct BootCirculation {
  bool preserve_pump{false};
  bool require_postflow{false};
  bool standby_pending{false};
};

class BootCirculationGuard {
 public:
  bool pending(uint64_t uptime_ms) const { return pending_ && uptime_ms < kPostflowLinkLossHoldMs; }
  bool activity_seen() const { return activity_seen_; }

  BootCirculation update(uint64_t uptime_ms, bool stopped, bool postflow_ready, bool unsafe, bool activity = false,
                         bool idle_observed = false) {
    activity_seen_ |= activity;
    if (!pending(uptime_ms) || stopped || postflow_ready) {
      pending_ = false;
      return {};
    }
    // Both ODUs can already report standby/0 Hz before the second poll
    // confirms compressor stop. Permit that poll without starting the pumps.
    const uint64_t deadline = !activity_seen_ && idle_observed ? kBootStandbyConfirmationMs : kBootPumpReadbackMs;
    if (unsafe || uptime_ms >= deadline) preserve_pump_ = false;
    return {preserve_pump_, !preserve_pump_, preserve_pump_ && !activity_seen_};
  }

 private:
  bool pending_{true};
  bool preserve_pump_{true};
  bool activity_seen_{false};
};

inline bool boot_standby_observed(const oq_sources::RawFloatReceipt& mode, const oq_sources::RawFloatReceipt& frequency,
                                  uint64_t now_ms) {
  constexpr uint64_t max_age_ms = 15000U;
  return mode.fresh(now_ms, max_age_ms) && mode.value == 0.0f && frequency.fresh(now_ms, max_age_ms) &&
         frequency.value >= 0.0f && frequency.value <= 0.5f;
}

template <typename IncidentOutputs>
bool boot_compressor_activity(const IncidentOutputs& incidents, const oq_sources::RawFloatReceipt& mode,
                              const oq_sources::RawFloatReceipt& frequency, uint64_t now_ms) {
  using RunState = decltype(incidents.run_state);
  // The startup mapping gate can set must_stop before the first bus read.
  // That blocks compressor starts but says nothing about actual motion.
  return incidents.running_confirmed || incidents.stop_confirmation_pending || incidents.stop_unconfirmed ||
         incidents.run_state == RunState::START_REQUESTED || incidents.run_state == RunState::WAIT_MODE ||
         incidents.run_state == RunState::WAIT_COMPRESSOR ||
         (mode.fresh(now_ms, kPostflowFrequencyMaxAgeMs) && mode.value != 0.0f) ||
         (frequency.fresh(now_ms, kPostflowFrequencyMaxAgeMs) && frequency.value > 0.5f);
}

// Single handoff state for the shared hydraulic circuit. The supervisor decides
// when to leave outputs alone; AUTO consumes one fresh readback at release.
class BootPumpHandoff {
 public:
  void update(bool hold) {
    if (hold)
      phase_ = Phase::HOLD;
    else if (phase_ == Phase::HOLD)
      phase_ = Phase::SEED;
  }
  bool holding() const { return phase_ == Phase::HOLD; }
  bool needs_seed() const { return phase_ == Phase::SEED; }
  void seeded() {
    if (needs_seed()) phase_ = Phase::NORMAL;
  }

 private:
  enum class Phase : uint8_t { NORMAL, HOLD, SEED };
  Phase phase_{Phase::NORMAL};
};

struct CompressorPostflowStatus {
  bool required;
  bool link_loss_hold_expired;
};

class CompressorPostflowGuard {
 public:
  template <typename IncidentOutputs>
  CompressorPostflowStatus update(const IncidentOutputs& outputs, const oq_sources::RawFloatReceipt& frequency,
                                  uint64_t now_ms, const oq_sources::RawFloatReceipt& mode = {},
                                  bool power_on = false) {
    using RunState = decltype(outputs.run_state);
    const bool moving = frequency.fresh(now_ms, kPostflowFrequencyMaxAgeMs) && frequency.value > 0.5f;
    if (power_on && initial_stop_) {
      constexpr uint64_t standby_max_age_ms = 15000U;
      const bool mode_fresh = mode.fresh(now_ms, standby_max_age_ms);
      initial_stop_ = !moving && !outputs.running_confirmed && !outputs.stop_confirmed && !outputs.stop_unconfirmed &&
                      !outputs.confirmed_link_loss_active && outputs.run_state != RunState::START_REQUESTED &&
                      outputs.run_state != RunState::WAIT_MODE && outputs.run_state != RunState::WAIT_COMPRESSOR &&
                      outputs.run_state != RunState::RUNNING && !(mode_fresh && mode.value != 0.0f);
      // A redundant startup stop request can await confirmation even though
      // the ODU has only reported standby. It does not create heat to run out.
      if (initial_stop_ && (outputs.run_state == RunState::STOPPING || outputs.stop_confirmation_pending) &&
          boot_standby_observed(mode, frequency, now_ms)) {
        return {false, false};
      }
    }
    if (outputs.confirmed_link_loss_active) {
      if (!link_loss_active_) link_loss_hold_since_ms_ = now_ms;
      if (moving) link_loss_hold_since_ms_ = std::max(link_loss_hold_since_ms_, frequency.received_ms);
    }
    link_loss_active_ = outputs.confirmed_link_loss_active;
    // A disconnected ODU cannot supply a stop read. Bound only its effect on
    // circulation, and restart the hold on fresh evidence of renewed motion.
    if (link_loss_active_ && !moving && now_ms - link_loss_hold_since_ms_ >= kPostflowLinkLossHoldMs)
      return {false, true};

    const bool required = moving || outputs.running_confirmed || outputs.stop_confirmation_pending ||
                          outputs.stop_unconfirmed ||
                          (outputs.run_state != RunState::UNKNOWN && outputs.run_state != RunState::STOPPED);
    return {required, false};
  }

 private:
  uint64_t link_loss_hold_since_ms_{0};
  bool initial_stop_{true};
  bool link_loss_active_{false};
};

inline bool boot_pump_can_release(bool idle_observed, bool stopped, bool power_on, bool circulation_needed) {
  // When fresh standby has never needed postflow, expiry of the boot pump
  // hold must not manufacture a circulation request. Stop gates are separate.
  return idle_observed && (stopped || (power_on && !circulation_needed));
}

inline bool standby_requires_postflow(int desired_mode, bool hp_active) {
  return (desired_mode == 0 || desired_mode == 98) && hp_active;
}

enum class SilentOverride : uint8_t { SCHEDULE, ON, OFF };

struct SilentWindowOutput {
  bool active = false;
  const char* status = "time_invalid";
};

inline SilentWindowOutput silent_window(bool time_valid, int current_minute, int start_minute, int end_minute,
                                        SilentOverride override_mode) {
  SilentWindowOutput output;
  const auto window = oq_daily_window::evaluate(time_valid, true, true, current_minute, start_minute, end_minute);
  output.active = window.active;
  output.status = oq_daily_window::status_name(window.status);
  if (override_mode == SilentOverride::ON) {
    output.active = true;
    output.status = "forced_on";
  } else if (override_mode == SilentOverride::OFF) {
    output.active = false;
    output.status = "forced_off";
  }
  return output;
}

struct StickyPumpState {
  bool cm0_timing = false;
  uint32_t cm0_since_ms = 0;
  uint32_t active_until_ms = 0;
};

struct StickyPumpOutput {
  StickyPumpState state;
  bool active = false;
  bool started = false;
};

inline StickyPumpOutput update_sticky_pump(uint32_t now_ms, bool in_cm0, uint32_t wait_ms, uint32_t run_ms,
                                           StickyPumpState state) {
  if (!in_cm0) return {{}, false, false};
  if (!state.cm0_timing) {
    state.cm0_timing = true;
    state.cm0_since_ms = now_ms;
  }
  bool active = window_active(now_ms, state.active_until_ms);
  if (!active && state.active_until_ms != 0) {
    state.active_until_ms = 0;
    state.cm0_since_ms = now_ms;
  }
  bool started = false;
  if (!active && elapsed(now_ms, state.cm0_since_ms, wait_ms)) {
    state.active_until_ms = now_ms + run_ms;
    active = true;
    started = true;
  }
  return {state, active, started};
}

}  // namespace oq_supervisory_state
