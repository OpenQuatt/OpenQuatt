#pragma once

#include <math.h>
#include <stdint.h>

#include "../odu/oq_odu_generation.h"

namespace oq_energy {

struct HpElectricalInputs {
  float voltage_v;
  float current_a;
  float fan_speed;
  bool pump_relay_known;
  bool pump_relay_running;
  float pump_power_w;
  bool bottom_plate_heater;
  bool crankcase_heater;
};

struct HpElectricalFreshness {
  bool online;
  uint32_t now_ms;
  uint32_t stale_ms;
  uint32_t voltage_updated_ms;
  uint32_t current_updated_ms;
  uint32_t fan_updated_ms;
  uint32_t status_updated_ms;
  uint32_t pump_updated_ms;
};

enum class HpInputPowerStatus : uint8_t {
  LEGACY_ESTIMATED = 0,
  V2_ESTIMATED = 1,
  INVALID_OR_STALE = 2,
  UNKNOWN_VARIANT = 3,
};

inline const char* hp_input_power_status_name(HpInputPowerStatus status) {
  switch (status) {
    case HpInputPowerStatus::LEGACY_ESTIMATED:
      return "legacy_estimated";
    case HpInputPowerStatus::V2_ESTIMATED:
      return "v2_estimated";
    case HpInputPowerStatus::INVALID_OR_STALE:
      return "invalid_or_stale";
    case HpInputPowerStatus::UNKNOWN_VARIANT:
      return "unknown_variant";
    default:
      return "invalid_status";
  }
}

struct HpInputPowerEstimate {
  float watts{0.0f};
  HpInputPowerStatus status{HpInputPowerStatus::INVALID_OR_STALE};

  float validated_watts() const {
    return status == HpInputPowerStatus::LEGACY_ESTIMATED || status == HpInputPowerStatus::V2_ESTIMATED ? watts : NAN;
  }
};

inline float value_or_zero(float value) { return isnan(value) ? 0.0f : value; }

inline float nonnegative(float value) { return value < 0.0f ? 0.0f : value; }

struct HpElectricalCoefficients {
  float standby_w;
  float compressor_factor;
  float fan_factor;
  float bottom_plate_w;
  float crankcase_w;
};

inline constexpr HpElectricalCoefficients kV1ElectricalCoefficients{5.150232354845286f, 1.1240096401010435f,
                                                                    -0.04858859969715763f, 150.06430841218332f, 40.0f};

// On V2, R2108 bit 2 switches the 140 W bottom plate and 140 W drain pan heaters together.
inline constexpr HpElectricalCoefficients kV2ElectricalCoefficients{5.93f, 1.02579f, -0.0133119f, 280.0f, 33.62f};

inline float hp_input_power(const HpElectricalInputs& in, const HpElectricalCoefficients& coefficients) {
  return coefficients.standby_w +
         (value_or_zero(in.voltage_v) * value_or_zero(in.current_a) * coefficients.compressor_factor) +
         (value_or_zero(in.fan_speed) * coefficients.fan_factor) +
         (in.pump_relay_known && in.pump_relay_running ? value_or_zero(in.pump_power_w) : 0.0f) +
         (in.bottom_plate_heater ? coefficients.bottom_plate_w : 0.0f) +
         (in.crankcase_heater ? coefficients.crankcase_w : 0.0f);
}

inline bool measurement_fresh(uint32_t now_ms, uint32_t updated_ms, uint32_t stale_ms) {
  return updated_ms != 0U && static_cast<uint32_t>(now_ms - updated_ms) <= stale_ms;
}

inline bool v2_input_telemetry_fresh(const HpElectricalFreshness& freshness, bool pump_running) {
  return freshness.online && measurement_fresh(freshness.now_ms, freshness.voltage_updated_ms, freshness.stale_ms) &&
         measurement_fresh(freshness.now_ms, freshness.current_updated_ms, freshness.stale_ms) &&
         measurement_fresh(freshness.now_ms, freshness.fan_updated_ms, freshness.stale_ms) &&
         measurement_fresh(freshness.now_ms, freshness.status_updated_ms, freshness.stale_ms) &&
         (!pump_running || measurement_fresh(freshness.now_ms, freshness.pump_updated_ms, freshness.stale_ms));
}

inline HpInputPowerEstimate hp_input_power_for_variant(oq_odu::Variant variant, const HpElectricalInputs& in,
                                                       bool v2_telemetry_fresh) {
  if (variant == oq_odu::Variant::V1 || variant == oq_odu::Variant::V1_5) {
    const float power_w = hp_input_power(in, kV1ElectricalCoefficients);
    if (!isfinite(power_w)) return {};
    return {nonnegative(power_w), HpInputPowerStatus::LEGACY_ESTIMATED};
  }
  if (variant != oq_odu::Variant::V2_OLD_MODEL && variant != oq_odu::Variant::V2_NEW_MODEL) {
    return {0.0f, HpInputPowerStatus::UNKNOWN_VARIANT};
  }
  const float power_w = hp_input_power(in, kV2ElectricalCoefficients);
  if (!isfinite(power_w)) return {};

  // Report power like V1.x and retain the V2 validity check for consumers that need it.
  const bool valid = v2_telemetry_fresh && in.pump_relay_known && isfinite(in.voltage_v) && in.voltage_v > 0.0f &&
                     isfinite(in.current_a) && in.current_a >= 0.0f && isfinite(in.fan_speed) && in.fan_speed >= 0.0f &&
                     (!in.pump_relay_running || (isfinite(in.pump_power_w) && in.pump_power_w >= 0.0f));
  return {nonnegative(power_w), valid ? HpInputPowerStatus::V2_ESTIMATED : HpInputPowerStatus::INVALID_OR_STALE};
}

// The same estimate for this unit standing by with its pump at the given reported power: no
// compressor, fan or heater load. NAN when the pump power or the variant is unknown.
inline float standby_input_power(oq_odu::Variant variant, float voltage_v, float pump_power_w) {
  if (!isfinite(pump_power_w) || pump_power_w < 0.0f) return NAN;
  const auto estimate =
      hp_input_power_for_variant(variant, {voltage_v, 0.0f, 0.0f, true, true, pump_power_w, false, false}, true);
  return estimate.validated_watts();
}

// Signed thermal transfer to water. Callers decide whether operating mode and
// measurement provenance make this value suitable for their purpose.
inline float hydronic_heat_power(float inlet_c, float outlet_c, float flow_lph, float cp_j_per_kgk) {
  if (isnan(inlet_c) || isnan(outlet_c) || isnan(flow_lph) || isnan(cp_j_per_kgk)) return NAN;
  return (flow_lph / 3600.0f) * cp_j_per_kgk * (outlet_c - inlet_c);
}

inline float hp_heating_power(float mode, float inlet_c, float outlet_c, float flow_lph, float cp_j_per_kgk) {
  if (mode != 2.0f || isnan(inlet_c) || isnan(outlet_c) || isnan(flow_lph)) return 0.0f;
  return hydronic_heat_power(inlet_c, outlet_c, flow_lph, cp_j_per_kgk);
}

inline float hp_cooling_power(float mode, float inlet_c, float outlet_c, float flow_lph, float cp_j_per_kgk) {
  if (mode != 1.0f || isnan(inlet_c) || isnan(outlet_c) || isnan(flow_lph)) return 0.0f;
  return nonnegative(-hydronic_heat_power(inlet_c, outlet_c, flow_lph, cp_j_per_kgk));
}

inline float sum_or_zero(float first, float second = NAN) { return value_or_zero(first) + value_or_zero(second); }

inline float nonnegative_sum(float first, float second = NAN) { return nonnegative(sum_or_zero(first, second)); }

inline float nonnegative_sum_required(float first, float second = NAN, bool second_required = false) {
  if (!isfinite(first) || (second_required && !isfinite(second))) return NAN;
  return nonnegative(first + (second_required ? second : 0.0f));
}

inline float sum_available(float first, float second = NAN) {
  return isnan(first) && isnan(second) ? NAN : sum_or_zero(first, second);
}

inline float attributed_input_power(float total, bool cooling_purpose, bool for_cooling) {
  if (cooling_purpose != for_cooling) return 0.0f;
  return isfinite(total) && total >= 0.0f ? total : NAN;
}

// Only a new thermal purpose changes the owner; postflow, standby and idle
// service retain it. An unresolved request must not invent a new owner.
inline bool cooling_energy_purpose(bool previous, int desired_mode, int next_mode, bool heating_request,
                                   bool cooling_request, int manual_hp1_mode = 0, int manual_hp2_mode = 0) {
  if (desired_mode == 100) {
    const bool heating = manual_hp1_mode == 2 || manual_hp2_mode == 2;
    const bool cooling = manual_hp1_mode == 1 || manual_hp2_mode == 1;
    return heating != cooling ? cooling : previous;
  }
  if (desired_mode == 5) return true;
  if (desired_mode == 2 || desired_mode == 3 || desired_mode == 4 || desired_mode == 98) return false;
  if (desired_mode == 1) {
    if (next_mode == 5) return true;
    if (next_mode == 2 || next_mode == 3 || next_mode == 4 || next_mode == 98) return false;
    if (next_mode != 0) return previous;
    if (heating_request != cooling_request) return cooling_request;
  }
  return previous;
}

inline float ratio_or_nan(float output, float input, float minimum_input) {
  if (isnan(output) || isnan(input) || input < minimum_input) return NAN;
  return output / input;
}

struct HeatingCopState {
  float working_mode{NAN};
  float compressor_hz{NAN};
  float defrost{NAN};
  bool fresh{false};
  bool valve_reversed{false};
};

inline bool heating_cop_state_valid(const HeatingCopState& state) {
  return state.fresh &&
         (state.working_mode == 0.0f || state.working_mode == 1.0f || state.working_mode == 2.0f ||
          state.working_mode == 4.0f) &&
         isfinite(state.compressor_hz) && state.compressor_hz >= 0.0f && state.compressor_hz <= 120.0f &&
         (state.defrost == 0.0f || state.defrost == 1.0f);
}

inline bool heating_cop_compressor_running(const HeatingCopState& state) {
  return (state.working_mode == 2.0f || state.working_mode == 4.0f) && state.compressor_hz > 0.0f;
}

inline float heating_cop_or_nan(float output, float input, float minimum_input, const HeatingCopState& first,
                                const HeatingCopState& second = {}, bool second_required = false) {
  if (!heating_cop_state_valid(first) || (second_required && !heating_cop_state_valid(second))) return NAN;
  if (first.valve_reversed || (second_required && second.valve_reversed)) return NAN;
  // Heating mode can precede compressor start. Positive heat alone may also be
  // residual heat or a sensor offset while only the circulation pump is running.
  if (!heating_cop_compressor_running(first) && !(second_required && heating_cop_compressor_running(second)))
    return NAN;
  if (!isfinite(output) || output <= 0.0f || !isfinite(input) || input <= 0.0f || input < minimum_input) return NAN;
  return output / input;
}

inline float instant_ratio_or_nan(float output, float input, float minimum_abs_input) {
  if (isnan(output) || isnan(input) || fabsf(input) < minimum_abs_input) return NAN;
  return output / input;
}

}  // namespace oq_energy
