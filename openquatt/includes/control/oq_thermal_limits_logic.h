#pragma once

#include <math.h>
#include <stdint.h>

namespace oq_thermal_limits {

constexpr uint64_t kPostDhwMaxAgeMs = 90000;
constexpr float kPostDhwSystemCeilingC = 70.0f;
constexpr float kPostDhwHeatPumpCeilingC = 55.0f;

class SupplyPulse {
 public:
  uint64_t observe(uint64_t now, uint64_t sample, uint32_t source_fingerprint, float supply, float guarded_supply,
                   float max_c) {
    if (started_ != 0 && guarded_supply <= max_c - 3.0f) *this = {};
    if (started_ != 0) {
      if (now - started_ >= kPostDhwMaxAgeMs) cancelled_ = true;
      // Keep cooling already measured without counting the step between probes.
      if (source_fingerprint != source_fingerprint_) {
        reference_c_ += supply - last_supply_c_;
        source_fingerprint_ = source_fingerprint;
      }
      last_supply_c_ = supply;
      if (checkpoint_ == started_) reference_c_ = fmaxf(reference_c_, supply);
      if (!cancelled_ && now - checkpoint_ >= 30000) {
        cancelled_ = reference_c_ - supply < 5.0f;
        reference_c_ = supply;
        checkpoint_ = now;
      }
      return cancelled_ ? 0 : started_;
    }
    if (source_fingerprint != source_fingerprint_ || last_sample_ == 0 || sample < last_sample_ ||
        sample - last_sample_ > 15000) {
      source_fingerprint_ = source_fingerprint;
      last_sample_ = sample;
      baseline_c_ = supply;
      return 0;
    }
    if (sample == last_sample_) return 0;
    const float rise = supply - baseline_c_;
    const float weight = static_cast<float>(sample - last_sample_) / 15000.0f;
    last_sample_ = sample;
    baseline_c_ += weight * rise;
    if (rise < 15.0f || supply < max_c) return 0;
    started_ = checkpoint_ = sample;
    reference_c_ = last_supply_c_ = supply;
    return started_;
  }

 private:
  uint64_t last_sample_ = 0;
  uint64_t started_ = 0;
  uint64_t checkpoint_ = 0;
  float baseline_c_ = 0.0f;
  float reference_c_ = 0.0f;
  float last_supply_c_ = 0.0f;
  uint32_t source_fingerprint_ = 0;
  bool cancelled_ = false;
};

inline float clamp(float value, float minimum, float maximum) {
  if (value < minimum) return minimum;
  if (value > maximum) return maximum;
  return value;
}

struct Config {
  float default_max_c = 60.0f;
  float soft_band_c = 3.0f;
  float trip_offset_c = 5.0f;
  float factor_at_max = 0.25f;
  uint32_t cm3_trip_hold_ms = 30000UL;
};

struct OduWater {
  float max_c = NAN;
  bool observed = false;
};

struct Inputs {
  uint32_t now_ms = 0;
  float supply_c = NAN;
  float configured_max_c = NAN;
  int control_mode = 0;
  uint64_t supply_pulse_ms = 0;
  OduWater odu_water[2]{};
  uint8_t guard_units = 0;
  bool supply_observed = true;
  bool running_heat_pumps = false;
  bool raw_supply_at_ceiling = false;
};

struct State {
  float limit_factor = 1.0f;
  bool boiler_inhibit = false;
  bool trip = false;
  bool hard_trip = false;
  bool trip_timer_running = false;
  uint32_t trip_started_ms = 0;
  uint64_t used_supply_pulse_ms = 0;
  bool post_dhw_active = false;
  bool awaiting_supply = false;
  uint8_t odu_water_stop_mask = 0;
};

struct Result {
  float max_c = 60.0f;
  float soft_start_c = 57.0f;
  float trip_c = 65.0f;
  float heat_pump_water_c = NAN;
};

inline Result update(State& state, const Inputs& inputs, const Config& config = {}) {
  Result result;
  result.max_c = isnan(inputs.configured_max_c) ? config.default_max_c : inputs.configured_max_c;
  result.max_c = clamp(result.max_c, 25.0f, 75.0f);
  result.soft_start_c = result.max_c - config.soft_band_c;
  result.trip_c = clamp(result.max_c + config.trip_offset_c, result.max_c + 1.0f, 85.0f);
  if (isnan(state.limit_factor)) state.limit_factor = 1.0f;

  const bool was_post_dhw = state.post_dhw_active;
  const bool hot_supply = inputs.supply_c > result.soft_start_c;
  const float heat_pump_trip_c = fminf(result.trip_c, kPostDhwHeatPumpCeilingC);
  const float heat_pump_release_c = fminf(result.max_c, kPostDhwHeatPumpCeilingC - config.trip_offset_c);
  uint8_t hot_units = 0;
  uint8_t unobserved_units = 0;
  uint8_t recovered_units = 0;
  for (uint8_t index = 0; index < 2; ++index) {
    const uint8_t bit = 1U << index;
    const auto& water = inputs.odu_water[index];
    const bool observed = water.observed && isfinite(water.max_c);
    if (observed && water.max_c <= heat_pump_release_c) recovered_units |= bit;
    if ((inputs.guard_units & bit) == 0) continue;
    result.heat_pump_water_c = fmaxf(result.heat_pump_water_c, water.max_c);
    if (!observed) unobserved_units |= bit;
    if (water.max_c >= heat_pump_trip_c) hot_units |= bit;
  }
  const bool new_pulse =
      inputs.supply_c >= result.max_c && inputs.supply_c - result.heat_pump_water_c >= config.trip_offset_c;
  const bool current_pulse =
      inputs.supply_pulse_ms != 0 && (was_post_dhw ? inputs.supply_pulse_ms == state.used_supply_pulse_ms
                                                   : inputs.supply_pulse_ms != state.used_supply_pulse_ms);
  const bool supply_at_ceiling = inputs.raw_supply_at_ceiling || inputs.supply_c >= kPostDhwSystemCeilingC;
  const bool post_dhw_relevant = was_post_dhw || (current_pulse && inputs.supply_observed &&
                                                  inputs.running_heat_pumps && (new_pulse || supply_at_ceiling));
  const bool ceiling_reached = post_dhw_relevant && supply_at_ceiling;

  // A fallback sensor cannot attest that the hot water at the system probe cleared.
  state.awaiting_supply =
      ((was_post_dhw || state.odu_water_stop_mask != 0) && !inputs.supply_observed) ||
      (ceiling_reached && inputs.supply_c >= result.trip_c) ||
      (state.awaiting_supply &&
       (!inputs.supply_observed || inputs.supply_c > fminf(result.max_c, kPostDhwSystemCeilingC - 1.0f)));
  state.odu_water_stop_mask &= ~recovered_units;
  if (post_dhw_relevant) state.odu_water_stop_mask |= hot_units;
  if (was_post_dhw && hot_supply) state.odu_water_stop_mask |= unobserved_units;

  state.post_dhw_active = current_pulse && hot_supply && !ceiling_reached && (was_post_dhw || new_pulse) &&
                          inputs.supply_observed && inputs.running_heat_pumps && inputs.guard_units != 0 &&
                          unobserved_units == 0 && result.heat_pump_water_c < fminf(result.max_c, heat_pump_trip_c) &&
                          !state.awaiting_supply && (state.odu_water_stop_mask & inputs.guard_units) == 0 &&
                          !state.trip && !state.hard_trip;
  if (state.post_dhw_active || (current_pulse && inputs.supply_observed && supply_at_ceiling))
    state.used_supply_pulse_ms = inputs.supply_pulse_ms;
  const bool force_stop =
      state.awaiting_supply || (was_post_dhw && !state.post_dhw_active && inputs.supply_c >= result.trip_c);
  if (force_stop) {
    state.boiler_inhibit = true;
    state.trip = true;
    state.hard_trip = true;
    state.limit_factor = 0.0f;
    return result;
  }

  if (!state.boiler_inhibit && inputs.supply_c >= result.max_c) state.boiler_inhibit = true;
  if (state.boiler_inhibit && inputs.supply_c <= result.soft_start_c) state.boiler_inhibit = false;

  const float supply_c = state.post_dhw_active ? result.heat_pump_water_c : inputs.supply_c;
  if (isnan(supply_c)) {
    state.limit_factor = (state.trip || state.hard_trip) ? 0.0f : 1.0f;
    return result;
  }

  if (!state.trip && supply_c >= result.trip_c) state.trip = true;
  if (state.trip && supply_c <= result.max_c) state.trip = false;

  if (supply_c <= result.soft_start_c) {
    state.limit_factor = 1.0f;
  } else if (supply_c < result.max_c && config.soft_band_c > 0.0f) {
    const float segment = clamp((supply_c - result.soft_start_c) / config.soft_band_c, 0.0f, 1.0f);
    state.limit_factor = 1.0f + (config.factor_at_max - 1.0f) * segment;
  } else if (supply_c < result.trip_c) {
    const float span_c = result.trip_c - result.max_c;
    const float segment = span_c > 0.0f ? clamp((supply_c - result.max_c) / span_c, 0.0f, 1.0f) : 1.0f;
    state.limit_factor = config.factor_at_max * (1.0f - segment);
  } else {
    state.limit_factor = 0.0f;
  }

  if (state.hard_trip) {
    if (supply_c <= result.max_c) {
      state.hard_trip = false;
      state.trip_timer_running = false;
    }
  } else if (supply_c >= result.trip_c) {
    if (inputs.control_mode == 3) {
      if (!state.trip_timer_running) {
        state.trip_timer_running = true;
        state.trip_started_ms = inputs.now_ms;
      }
      state.hard_trip = static_cast<uint32_t>(inputs.now_ms - state.trip_started_ms) >= config.cm3_trip_hold_ms;
    } else {
      state.trip_started_ms = inputs.now_ms;
      state.trip_timer_running = true;
      state.hard_trip = true;
    }
  } else {
    state.trip_timer_running = false;
  }

  // Power House also uses this factor for house demand, which CM4 still needs.
  // An ODU-only stop is applied to the affected unit by the incident manager.
  if (state.hard_trip) state.limit_factor = 0.0f;
  state.limit_factor = clamp(state.limit_factor, 0.0f, 1.0f);
  return result;
}

}  // namespace oq_thermal_limits
