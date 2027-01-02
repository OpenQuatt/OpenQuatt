#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "oq_hp_candidate_logic.h"
#include "oq_compressor_movement_logic.h"
#include "oq_supervisory_power_limiter_logic.h"

namespace oq_power_house_dispatch {
constexpr int kMaxLevel = 20;
constexpr uint32_t kTopologyHoldMs = 180000, kDefrostHoldMs = 180000, kOilReturnHoldMs = 120000;
constexpr float kThermalCorrectionMinimumScale = 0.80f, kThermalCorrectionMaximumScale = 1.20f;
constexpr float kThermalCorrectionMinimumDeviationW = 250.0f, kThermalCorrectionMinimumPowerW = 500.0f;
constexpr float kLevelSelectionHysteresisW = 100.0f;
// clang-format off
enum class Reason : uint8_t {
  IDLE = 0, FALLBACK_IDLE = 1, FALLBACK_HP1 = 2, FALLBACK_HP2 = 3,
  FALLBACK_DUO = 4, KEEP_CURRENT = 5, HOLD_ACTIVE = 6, DEFROST_HOLD = 7,
  BETTER_HEAT = 8, SOFT_GUARD = 9, LESS_POWER = 10, NO_CANDIDATE = 11,
  DEFROST_BOOST = 12, RUNTIME_LEAD = 13, SINGLE_TOPOLOGY = 14, OIL_RETURN_HOLD = 15,
  DEFROST_RECOVERY = 16,
};
// clang-format on
inline const char* request_reason_name(int code) {
  // clang-format off
  static constexpr const char* names[] = {
      "ph_idle", "ph_fallback_idle", "ph_fallback_single_hp1", "ph_fallback_single_hp2",
      "ph_fallback_duo", "keep_current", "hold_active", "defrost_hold", "better_heat", "soft_guard",
      "less_power", "no_candidate", "defrost_boost", "runtime_lead", "ph_single_topology", "oil_return_hold",
      "defrost_recovery",
  };
  // clang-format on
  return code >= 0 && code < static_cast<int>(sizeof(names) / sizeof(names[0])) ? names[code] : names[0];
}
struct LevelEstimate {
  bool allowed = false, thermal_valid = false, electrical_valid = false;
  uint8_t frequency_hz = 0;
  float thermal_w = 0.0f, electrical_w = 0.0f;
  LevelEstimate() = default;
  LevelEstimate(bool allowed, bool thermal_valid, bool electrical_valid, float thermal_w, float electrical_w,
                uint8_t frequency_hz = 0)
      : allowed(allowed),
        thermal_valid(thermal_valid),
        electrical_valid(electrical_valid),
        frequency_hz(frequency_hz),
        thermal_w(thermal_w),
        electrical_w(electrical_w) {}
};
struct HpInput {
  oq_hp_candidate::HpCandidateState candidate;
  // Keep feedback metadata inside the existing dispatch stack budget.
  bool defrost : 1;
  bool valve_defrost : 1;
  bool stop_inhibited : 1;
  uint8_t feedback_hold_level = 0;
  std::array<LevelEstimate, kMaxLevel + 1> levels{};
  HpInput() : defrost(false), valve_defrost(false), stop_inhibited(false) {}
};
struct TimedTail {
  bool previous_active = false, armed = false;
  uint32_t started_ms = 0;
};
struct DispatchState {
  TimedTail hp1_defrost;
  TimedTail hp2_defrost;
  TimedTail oil_return;
  bool topology_initialized = false, topology_hold_armed = false;
  uint8_t applied_solo_owner = 0, handoff_incumbent = 0;
  int applied_topology = 0;
  uint32_t topology_hold_started_ms = 0;
};
struct ProtectionObservation {
  uint32_t now_ms = 0;
  bool hp1_valve_defrost = false, hp2_valve_defrost = false, oil_return = false;
  int hp1_applied_level = 0, hp2_applied_level = 0;
  bool observe_handoff = true;
};
using PairPower = std::array<float, 2> (*)(const void*, int, int);
struct DispatchInput {
  uint32_t now_ms = 0;
  float requested_w = NAN;
  bool duo = false, performance_valid = false, lead_hp1 = true;
  HpInput hp1, hp2;
  PairPower pair_power = nullptr;
  const void* pair_context = nullptr;
};
struct LevelSelectionInput {
  const DispatchInput& candidates;
  float requested_w = NAN;
  float thermal_scale = 1.0f;
};
struct HandoffEvidence {
  std::array<float, 2> heat_w{NAN, NAN};
  float request_w = NAN;
};
using ConfirmedPower = float (*)(const void*, int, int, float);
struct PendingSinglePower {
  float thermal_w = 0.0f, electrical_w = 0.0f;
};

enum class PerformanceSupplyRoute : uint8_t { NONE = 0, SYSTEM, HP1_OUTLET, HP2_OUTLET };

struct PerformanceSupplyInputs {
  float system_supply_c = NAN;
  float hp1_outlet_c = NAN;
  float hp2_outlet_c = NAN;
  bool hp1_servable = false;
  bool hp2_servable = false;
};

struct PerformanceSupplySelection {
  float supply_c = NAN;
  PerformanceSupplyRoute route = PerformanceSupplyRoute::NONE;
  bool valid = false;
};

// Power House may estimate the one remaining HP from that HP's own fresh
// outlet temperature when the shared system-supply signal is unavailable.
// Never substitute one outlet while two HPs are serveable: the shared supply
// remains authoritative for normal Duo optimization and all safety consumers.
inline PerformanceSupplySelection select_performance_supply(const PerformanceSupplyInputs& input) {
  if (std::isfinite(input.system_supply_c)) return {input.system_supply_c, PerformanceSupplyRoute::SYSTEM, true};
  if (input.hp1_servable && !input.hp2_servable && std::isfinite(input.hp1_outlet_c))
    return {input.hp1_outlet_c, PerformanceSupplyRoute::HP1_OUTLET, true};
  if (input.hp2_servable && !input.hp1_servable && std::isfinite(input.hp2_outlet_c))
    return {input.hp2_outlet_c, PerformanceSupplyRoute::HP2_OUTLET, true};
  return {};
}
struct DispatchTuning {
  float soft_limit_w = NAN, peak_limit_w = NAN;
  float over_soft_penalty_per_w = 5.0f;
  float topology_power_margin_w = 150.0f, topology_heat_advantage_w = 450.0f;
  float defrost_boost_min_w = 0.0f;
  int defrost_boost_steps = 1;
  bool defrost_boost_min_exclusive = false;
};

inline bool defrost_boost_demand_allowed(float requested_w, const DispatchTuning& tuning) {
  if (!std::isfinite(requested_w) || requested_w <= 0.0f || !std::isfinite(tuning.defrost_boost_min_w) ||
      tuning.defrost_boost_min_w < 0.0f)
    return false;
  return tuning.defrost_boost_min_exclusive ? requested_w > tuning.defrost_boost_min_w
                                            : requested_w >= tuning.defrost_boost_min_w;
}
struct DispatchDecision {
  int hp1_level = 0, hp2_level = 0, owner_hp = 0;
  Reason reason = Reason::IDLE;
  float capacity_w = 0.0f, deficit_w = 0.0f;
  float expected_w = NAN;
  bool output_valid = false, saturated = false;
  float level_selection_error_gap_w = NAN;
  bool level_selection_incumbent_retained = false;
};
struct Candidate {
  bool valid = false, model_valid = false;
  int hp1_level = 0, hp2_level = 0;
  float thermal_w = 0.0f, electrical_w = 0.0f, error_w = 0.0f, over_soft_w = 0.0f;
  int level_moves = 0, active_count = 0, balance_gap = 0;
  int modulation_hz = -1, starts = 0, stops = 0;
  bool single_on_lead = false;
};
inline int topology(int hp1_level, int hp2_level) { return (hp1_level > 0 ? 1 : 0) + (hp2_level > 0 ? 1 : 0); }
inline int owner(int hp1_level, int hp2_level) {
  return hp1_level > 0 && hp2_level <= 0 ? 1 : hp2_level > 0 && hp1_level <= 0 ? 2 : 0;
}
inline int applied_level(const HpInput& hp) {
  const int level = hp.candidate.previous_applied_level;
  return level >= 0 && level <= kMaxLevel ? level : 0;
}
inline oq_hp_candidate::HpCandidateState sanitized_candidate(const HpInput& hp) {
  auto candidate = hp.candidate;
  candidate.previous_applied_level = applied_level(hp);
  return candidate;
}
inline bool hp_may_serve(const HpInput& hp) { return oq_hp_candidate::may_serve_candidate(sanitized_candidate(hp)); }
inline void observe_tail(TimedTail& tail, bool active, uint32_t now_ms, uint32_t duration_ms) {
  if (active || tail.previous_active) {
    tail.armed = true;
    tail.started_ms = now_ms;
  } else if (tail.armed && static_cast<uint32_t>(now_ms - tail.started_ms) >= duration_ms)
    tail.armed = false;
  tail.previous_active = active;
}
inline bool tail_active(const TimedTail& tail, uint32_t now_ms, uint32_t duration_ms) {
  return tail.previous_active ||
         (tail.armed && duration_ms > 0 && static_cast<uint32_t>(now_ms - tail.started_ms) < duration_ms);
}
inline DispatchState observe_protection(DispatchState state, const ProtectionObservation& observation) {
  observe_tail(state.hp1_defrost, observation.hp1_valve_defrost, observation.now_ms, kDefrostHoldMs);
  observe_tail(state.hp2_defrost, observation.hp2_valve_defrost, observation.now_ms, kDefrostHoldMs);
  observe_tail(state.oil_return, observation.oil_return, observation.now_ms, kOilReturnHoldMs);
  if (state.topology_hold_armed &&
      static_cast<uint32_t>(observation.now_ms - state.topology_hold_started_ms) >= kTopologyHoldMs)
    state.topology_hold_armed = false;
  const int applied_topology = topology(observation.hp1_applied_level, observation.hp2_applied_level);
  if (state.topology_initialized && state.applied_topology > 0 && applied_topology > 0 &&
      state.applied_topology != applied_topology) {
    state.topology_hold_armed = true;
    state.topology_hold_started_ms = observation.now_ms;
  }
  if (!observation.observe_handoff || applied_topology != 2)
    state.handoff_incumbent = 0;
  else if (state.applied_topology == 1)
    state.handoff_incumbent = state.applied_solo_owner;
  state.applied_solo_owner =
      observation.observe_handoff ? owner(observation.hp1_applied_level, observation.hp2_applied_level) : 0;
  state.topology_initialized = true;
  state.applied_topology = applied_topology;
  return state;
}
inline bool topology_hold_active(const DispatchState& state, uint32_t now_ms, uint32_t duration_ms) {
  return state.topology_hold_armed && duration_ms > 0 &&
         static_cast<uint32_t>(now_ms - state.topology_hold_started_ms) < duration_ms;
}
// Keep the original physical run as the only one that can extend this handoff's window.
inline void expire_handoff(DispatchState& state, uint32_t& first_real_start, uint32_t now_ms, uint32_t command_start,
                           uint32_t real_start, bool stop_inhibited) {
  if (state.handoff_incumbent == 0) {
    first_real_start = 0;
    return;
  }
  if (command_start != 0 && real_start != 0 &&
      static_cast<uint32_t>(now_ms - real_start) <= static_cast<uint32_t>(now_ms - command_start)) {
    if (first_real_start != 0 && first_real_start != real_start) {
      state.handoff_incumbent = 0;
      return;
    }
    first_real_start = real_start;
  }
  if (!topology_hold_active(state, now_ms, kTopologyHoldMs) && (first_real_start == 0 || !stop_inhibited))
    state.handoff_incumbent = 0;
}
inline bool electrical_limits_valid(const DispatchTuning& tuning) {
  return std::isfinite(tuning.soft_limit_w) && std::isfinite(tuning.peak_limit_w) && tuning.soft_limit_w >= 0.0f &&
         tuning.peak_limit_w >= tuning.soft_limit_w;
}
inline float thermal_correction_scale(float measured_w, float modelled_w) {
  if (!std::isfinite(measured_w) || !std::isfinite(modelled_w) || measured_w < kThermalCorrectionMinimumPowerW ||
      modelled_w < kThermalCorrectionMinimumPowerW)
    return 1.0f;
  const float ratio = measured_w / modelled_w;
  if (!std::isfinite(ratio) || std::fabs(measured_w - modelled_w) <= kThermalCorrectionMinimumDeviationW) return 1.0f;
  return std::max(kThermalCorrectionMinimumScale, std::min(kThermalCorrectionMaximumScale, ratio));
}
inline float eligible_thermal_selection_scale(float correction_scale, bool oil_return_hold_active) {
  return !oil_return_hold_active ? correction_scale : 1.0f;
}
inline DispatchDecision limit_run_extension_correction_upshift(const DispatchDecision& corrected,
                                                               const DispatchDecision& baseline, float scale) {
  if (!baseline.output_valid || (corrected.output_valid && corrected.hp1_level <= baseline.hp1_level &&
                                 corrected.hp2_level <= baseline.hp2_level))
    return corrected;

  const float bounded_scale =
      std::isfinite(scale) ? std::max(kThermalCorrectionMinimumScale, std::min(kThermalCorrectionMaximumScale, scale))
                           : 1.0f;
  DispatchDecision result = corrected;
  result.hp1_level = baseline.hp1_level;
  result.hp2_level = baseline.hp2_level;
  result.owner_hp = baseline.owner_hp;
  result.reason = baseline.reason;
  result.expected_w = baseline.expected_w * bounded_scale;
  result.output_valid = baseline.output_valid;
  result.level_selection_error_gap_w = baseline.level_selection_error_gap_w;
  result.level_selection_incumbent_retained = baseline.level_selection_incumbent_retained;
  return result;
}
inline Candidate make_candidate(const DispatchInput& in, const DispatchTuning& tuning, int hp1_level, int hp2_level,
                                float target_w, bool allow_feedback_upshift = false,
                                PairPower reference_f1_power = nullptr) {
  Candidate result;
  result.hp1_level = hp1_level;
  result.hp2_level = in.duo ? hp2_level : 0;
  result.active_count = topology(result.hp1_level, result.hp2_level);
  result.single_on_lead =
      result.active_count == 1 && owner(result.hp1_level, result.hp2_level) == (in.lead_hp1 ? 1 : 2);
  if (!electrical_limits_valid(tuning) || !std::isfinite(target_w) || target_w < 0.0f || result.hp1_level < 0 ||
      result.hp2_level < 0 || result.hp1_level > kMaxLevel || result.hp2_level > kMaxLevel)
    return result;
  const auto pair_power = reference_f1_power != nullptr ? reference_f1_power : in.pair_power;
  auto add_hp = [&](const HpInput& hp, int level) {
    // Let the ODU respond before another modulation change; this never forbids
    // a stop allowed by the existing runtime and safety gates below.
    if (reference_f1_power == nullptr && level > 0 && hp.feedback_hold_level > 0 && applied_level(hp) > 0 &&
        !hp.candidate.must_stop && level != hp.feedback_hold_level &&
        !(allow_feedback_upshift && level > hp.feedback_hold_level))
      return false;
    if (level <= 0) return !hp.stop_inhibited || applied_level(hp) <= 0 || hp.candidate.must_stop;
    if (!hp_may_serve(hp)) return false;
    const auto& estimate = hp.levels[level];
    if (pair_power != nullptr) return estimate.allowed;
    if (!estimate.allowed || !estimate.thermal_valid || !estimate.electrical_valid ||
        !std::isfinite(estimate.thermal_w) || !std::isfinite(estimate.electrical_w) || estimate.thermal_w < 0.0f ||
        estimate.electrical_w < 0.0f)
      return false;
    result.thermal_w += estimate.thermal_w;
    result.electrical_w += estimate.electrical_w;
    return true;
  };
  if (!add_hp(in.hp1, result.hp1_level) || !add_hp(in.hp2, result.hp2_level)) return result;
  if (pair_power != nullptr) {
    const auto power = pair_power(in.pair_context, result.hp1_level, result.hp2_level);
    result.thermal_w = power[0];
    result.electrical_w = power[1];
  }
  if (!std::isfinite(result.thermal_w) || result.thermal_w < 0 || !std::isfinite(result.electrical_w) ||
      result.electrical_w < 0)
    return result;
  result.model_valid = true;
  if (result.electrical_w > tuning.peak_limit_w) return result;
  result.valid = true;
  result.error_w = std::fabs(result.thermal_w - target_w);
  result.over_soft_w = std::max(0.0f, result.electrical_w - tuning.soft_limit_w);
  result.level_moves =
      std::abs(result.hp1_level - applied_level(in.hp1)) + std::abs(result.hp2_level - applied_level(in.hp2));
  const int previous_hp1 = applied_level(in.hp1), previous_hp2 = applied_level(in.hp2);
  result.starts = (previous_hp1 == 0 && result.hp1_level > 0) + (previous_hp2 == 0 && result.hp2_level > 0);
  result.stops = (previous_hp1 > 0 && result.hp1_level == 0) + (previous_hp2 > 0 && result.hp2_level == 0);
  result.modulation_hz = oq_compressor_movement::modulation_hz(
      {oq_compressor_movement::frequency(previous_hp1, in.hp1.levels[previous_hp1].frequency_hz),
       oq_compressor_movement::frequency(previous_hp2, in.hp2.levels[previous_hp2].frequency_hz)},
      {oq_compressor_movement::frequency(result.hp1_level, in.hp1.levels[result.hp1_level].frequency_hz),
       oq_compressor_movement::frequency(result.hp2_level, in.hp2.levels[result.hp2_level].frequency_hz)});
  result.balance_gap = std::abs(static_cast<int>(in.hp1.levels[result.hp1_level].frequency_hz) -
                                static_cast<int>(in.hp2.levels[result.hp2_level].frequency_hz));
  return result;
}
inline Candidate selection_candidate(const LevelSelectionInput& selection, const DispatchTuning& tuning, int hp1_level,
                                     int hp2_level, bool allow_feedback_upshift = false,
                                     PairPower reference_f1_power = nullptr) {
  const auto& in = selection.candidates;
  auto candidate = make_candidate(in, tuning, hp1_level, hp2_level, selection.requested_w, allow_feedback_upshift,
                                  reference_f1_power);
  if (candidate.model_valid) {
    const float thermal_scale = std::isfinite(selection.thermal_scale)
                                    ? std::max(kThermalCorrectionMinimumScale,
                                               std::min(kThermalCorrectionMaximumScale, selection.thermal_scale))
                                    : 1.0f;
    candidate.thermal_w *= thermal_scale;
    candidate.error_w = std::fabs(candidate.thermal_w - selection.requested_w);
    if (!std::isfinite(candidate.thermal_w) || candidate.thermal_w < 0.0f) candidate.valid = false;
  }
  return candidate;
}
inline bool better_candidate(const Candidate& a, const Candidate& b) {
  if (std::fabs(a.over_soft_w - b.over_soft_w) > 1.0f) return a.over_soft_w < b.over_soft_w;
  if (std::fabs(a.electrical_w - b.electrical_w) > 1.0f) return a.electrical_w < b.electrical_w;
  if (std::fabs(a.error_w - b.error_w) > 1.0f) return a.error_w < b.error_w;
  if (a.starts != b.starts) return a.starts < b.starts;
  if (a.stops != b.stops) return a.stops < b.stops;
  if (a.modulation_hz >= 0 && b.modulation_hz >= 0 && a.modulation_hz != b.modulation_hz)
    return a.modulation_hz < b.modulation_hz;
  const int a_balance = a.balance_gap;
  const int b_balance = b.balance_gap;
  if (a.active_count == 2 && b.active_count == 2 && a_balance != b_balance) return a_balance < b_balance;
  if (a.active_count == 1 && b.active_count == 1 && a_balance == b_balance && a.single_on_lead != b.single_on_lead)
    return a.single_on_lead;
  return a.hp1_level != b.hp1_level ? a.hp1_level < b.hp1_level : a.hp2_level < b.hp2_level;
}
inline bool fits_single_request(float output_w, float request_w, float tie_band_w, float maximum_error_w) {
  return output_w + tie_band_w >= request_w && output_w <= request_w + maximum_error_w;
}
inline Candidate upshift_held_single(const LevelSelectionInput& selection, const DispatchTuning& tuning,
                                     const Candidate& alternative, float tie_band_w, float maximum_error_w) {
  const auto& in = selection.candidates;
  const bool hp1_running = applied_level(in.hp1) > 0;
  const auto& running = hp1_running ? in.hp1 : in.hp2;
  const int previous = applied_level(running);

  Candidate best;
  for (int level = previous + 1; level <= kMaxLevel; ++level) {
    const LevelSelectionInput target{in, in.requested_w, selection.thermal_scale};
    const auto candidate = selection_candidate(target, tuning, hp1_running ? level : 0, hp1_running ? 0 : level, true);
    if (!candidate.valid || !fits_single_request(candidate.thermal_w, in.requested_w, tie_band_w, maximum_error_w) ||
        candidate.over_soft_w > alternative.over_soft_w + 1.0f)
      continue;
    if (!best.valid || candidate.error_w < best.error_w ||
        (candidate.error_w == best.error_w && better_candidate(candidate, best)))
      best = candidate;
  }
  return best;
}
inline bool preserves_active_topology(const DispatchInput& in, int first, int second) {
  if (!in.duo) return true;
  const auto retained = oq_hp_candidate::preserve_active_topology_during_suspect(
      {first, second, sanitized_candidate(in.hp1), sanitized_candidate(in.hp2), true});
  return retained.hp1_level == first && retained.hp2_level == second;
}

inline Candidate minimum_active_candidate(const DispatchInput& in, const DispatchTuning& tuning) {
  Candidate minimum;
  const int hp1_max = applied_level(in.hp1) > 0 ? kMaxLevel : 0;
  const int hp2_max = in.duo && applied_level(in.hp2) > 0 ? kMaxLevel : 0;
  for (int first = 0; first <= hp1_max; ++first) {
    for (int second = 0; second <= hp2_max; ++second) {
      // Extension may retain active units, never borrow the minimum of an idle peer.
      if (!preserves_active_topology(in, first, second)) continue;
      const auto candidate = make_candidate(in, tuning, first, second, 0.0f);
      if (!candidate.valid || candidate.active_count == 0 || candidate.thermal_w <= 0.0f) continue;
      const int highest_level = std::max(first, second);
      if (!minimum.valid || candidate.thermal_w < minimum.thermal_w ||
          (candidate.thermal_w == minimum.thermal_w && highest_level < std::max(minimum.hp1_level, minimum.hp2_level)))
        minimum = candidate;
    }
  }
  return minimum;
}

struct RunExtensionMinimum {
  float thermal_w = NAN;
  int comfort_level = 0;
};

inline RunExtensionMinimum run_extension_minimum(const DispatchInput& in, const DispatchTuning& tuning,
                                                 float base_requested_w, PairPower reference_f1_power) {
  const auto minimum = minimum_active_candidate(in, tuning);
  if (!minimum.valid) return {};
  const int level = std::max(minimum.hp1_level, minimum.hp2_level);
  if (level <= 1 || !(base_requested_w < minimum.thermal_w)) return {minimum.thermal_w, level};

  // The floor follows live dispatch. Only keep the comfort margin when F1 would
  // be feasible at no more heat without an unconfirmed override, modulation hold
  // or restart hold.
  const int hp1_max = applied_level(in.hp1) > 0 ? 1 : 0;
  const int hp2_max = in.duo && applied_level(in.hp2) > 0 ? 1 : 0;
  for (int first = 0; first <= hp1_max; ++first) {
    for (int second = 0; second <= hp2_max; ++second) {
      if (first + second == 0 || !preserves_active_topology(in, first, second)) continue;
      const auto f1 = make_candidate(in, tuning, first, second, 0.0f, false, reference_f1_power);
      if (f1.valid && f1.thermal_w > 0.0f && f1.thermal_w <= minimum.thermal_w) return {minimum.thermal_w, 1};
    }
  }
  return {minimum.thermal_w, level};
}

inline Candidate pick_topology(const LevelSelectionInput& selection, const DispatchTuning& tuning, int active_count,
                               float tie_band_w, bool require_confirmed = false,
                               ConfirmedPower confirmed_power = nullptr, int protected_incumbent = 0,
                               bool successor_current_level_ready = false) {
  const auto& in = selection.candidates;
  const float target_w = selection.requested_w;
  Candidate chosen;
  float best_error_w = INFINITY;
  const auto sufficient = [&](const Candidate& candidate) {
    if (protected_incumbent != 0 && owner(candidate.hp1_level, candidate.hp2_level) != protected_incumbent) {
      const bool keeping_verified_level = protected_incumbent == 1 ? candidate.hp2_level == applied_level(in.hp2)
                                                                   : candidate.hp1_level == applied_level(in.hp1);
      if (!successor_current_level_ready || !keeping_verified_level) return false;
    }
    if (!require_confirmed || confirmed_power == nullptr) return true;
    const int first = candidate.hp1_level, second = candidate.hp2_level;
    const bool removing = (first == 0 && applied_level(in.hp1) > 0 && !in.hp1.candidate.must_stop) ||
                          (second == 0 && applied_level(in.hp2) > 0 && !in.hp2.candidate.must_stop);
    if (!removing) return true;
    if (in.hp1.defrost || in.hp1.valve_defrost || in.hp2.defrost || in.hp2.valve_defrost) return false;
    const float confirmed = confirmed_power(in.pair_context, first, second, candidate.thermal_w);
    return std::isfinite(confirmed) && confirmed >= 0 && confirmed + tie_band_w >= target_w;
  };
  for (int hp1 = 0; hp1 <= kMaxLevel; ++hp1)
    for (int hp2 = 0; hp2 <= (in.duo ? kMaxLevel : 0); ++hp2) {
      if (topology(hp1, hp2) != active_count) continue;
      const auto candidate = selection_candidate(selection, tuning, hp1, hp2);
      if (candidate.valid && candidate.active_count == active_count && sufficient(candidate))
        best_error_w = std::min(best_error_w, candidate.error_w);
    }
  for (int hp1 = 0; hp1 <= kMaxLevel; ++hp1)
    for (int hp2 = 0; hp2 <= (in.duo ? kMaxLevel : 0); ++hp2) {
      if (topology(hp1, hp2) != active_count) continue;
      const auto candidate = selection_candidate(selection, tuning, hp1, hp2);
      if (candidate.valid && candidate.active_count == active_count && candidate.error_w <= best_error_w + tie_band_w &&
          sufficient(candidate) && (!chosen.valid || better_candidate(candidate, chosen)))
        chosen = candidate;
    }
  return chosen;
}
inline Candidate select_candidate_level(const LevelSelectionInput& selection, const DispatchTuning& tuning,
                                        int active_count, float tie_band_w, bool* active_candidate = nullptr,
                                        bool require_confirmed = false, ConfirmedPower confirmed_power = nullptr,
                                        int protected_incumbent = 0, bool successor_current_level_ready = false,
                                        float* incumbent_error_gap_w = nullptr, bool* incumbent_retained = nullptr) {
  const auto& in = selection.candidates;
  if (active_candidate) *active_candidate = false;
  if (incumbent_error_gap_w) *incumbent_error_gap_w = NAN;
  if (incumbent_retained) *incumbent_retained = false;
  if (in.duo)
    return pick_topology(selection, tuning, active_count, tie_band_w, require_confirmed, confirmed_power,
                         protected_incumbent, successor_current_level_ready);

  Candidate best;
  float best_cost = INFINITY;
  for (int level = 0; level <= kMaxLevel; ++level) {
    const auto candidate = selection_candidate(selection, tuning, level, 0);
    if (!candidate.valid) continue;
    if (level > 0 && active_candidate) *active_candidate = true;
    const float penalty = std::isfinite(tuning.over_soft_penalty_per_w) && tuning.over_soft_penalty_per_w >= 0.0f
                              ? tuning.over_soft_penalty_per_w
                              : 0.0f;
    const float cost = candidate.error_w + 50.0f * candidate.level_moves + penalty * candidate.over_soft_w;
    if (cost < best_cost) {
      best = candidate;
      best_cost = cost;
    }
  }
  const int incumbent_level = applied_level(in.hp1);
  if (incumbent_level > 0) {
    const auto incumbent = selection_candidate(selection, tuning, incumbent_level, 0);
    if (incumbent.valid && best.valid) {
      const float effective_thermal_scale =
          std::isfinite(selection.thermal_scale)
              ? std::max(kThermalCorrectionMinimumScale,
                         std::min(kThermalCorrectionMaximumScale, selection.thermal_scale))
              : 1.0f;
      if (incumbent_error_gap_w) *incumbent_error_gap_w = incumbent.error_w - best.error_w;
      if (incumbent.over_soft_w <= best.over_soft_w + 1.0f &&
          (effective_thermal_scale != 1.0f && best.error_w + kLevelSelectionHysteresisW >= incumbent.error_w)) {
        if (incumbent_retained) *incumbent_retained = best.hp1_level != incumbent_level;
        return incumbent;
      }
    }
  }
  return best;
}
// Gate only voluntary changes in the number of running compressors. Compare
// compressor and common pump energy per delivered unit of heat.
inline DispatchDecision retain_running_topology(const DispatchInput& in, const DispatchTuning& tuning,
                                                DispatchDecision proposed, float pump_w, ConfirmedPower confirmed_power,
                                                std::array<uint32_t, 2> comparison_levels = {UINT32_MAX, UINT32_MAX},
                                                float selection_thermal_scale = 1.0f) {
  const int hp1 = applied_level(in.hp1), hp2 = applied_level(in.hp2);
  const int current_count = topology(hp1, hp2), next_count = topology(proposed.hp1_level, proposed.hp2_level);
  if (!in.duo || !in.performance_valid || !in.pair_power || !proposed.output_valid || proposed.saturated ||
      !in.hp1.candidate.available_for_start || !in.hp2.candidate.available_for_start || current_count == 0 ||
      next_count == 0 || current_count == next_count || !std::isfinite(pump_w) || pump_w < 0.0f ||
      !std::isfinite(in.requested_w) || in.requested_w <= 0.0f ||
      (proposed.reason != Reason::BETTER_HEAT && proposed.reason != Reason::LESS_POWER))
    return proposed;

  constexpr float minimum_switch_saving = 0.02f;
  constexpr float heat_reserve_w = 50.0f;
  const float heat_band_w = std::max(150.0f, 0.05f * in.requested_w);
  const LevelSelectionInput selection{in, in.requested_w, selection_thermal_scale};
  const auto comparable = [&](const Candidate& candidate, float max_error_w) {
    return candidate.valid && candidate.over_soft_w <= 0.0f && candidate.thermal_w > 0.0f &&
           candidate.electrical_w > 0.0f && candidate.error_w <= max_error_w &&
           (comparison_levels[0] & (1U << candidate.hp1_level)) != 0U &&
           (comparison_levels[1] & (1U << candidate.hp2_level)) != 0U;
  };
  const auto score = [&](const Candidate& candidate) {
    return (candidate.electrical_w + pump_w) * in.requested_w / candidate.thermal_w;
  };
  const auto next = selection_candidate(selection, tuning, proposed.hp1_level, proposed.hp2_level);
  if (!comparable(next, heat_band_w)) return proposed;
  if (next_count == 1) {
    if (!confirmed_power) return proposed;
    const float confirmed = confirmed_power(in.pair_context, next.hp1_level, next.hp2_level, next.thermal_w);
    if (!std::isfinite(confirmed) || confirmed < 0.0f || confirmed + heat_band_w < in.requested_w) return proposed;
  }

  Candidate keep;
  float keep_power = INFINITY;
  const float incumbent_band_w = heat_band_w - heat_reserve_w;
  for (int a = hp1 > 0 ? 1 : 0; a <= (hp1 > 0 ? kMaxLevel : 0); ++a) {
    for (int b = hp2 > 0 ? 1 : 0; b <= (hp2 > 0 ? kMaxLevel : 0); ++b) {
      const auto candidate = selection_candidate(selection, tuning, a, b);
      if (!comparable(candidate, incumbent_band_w)) continue;
      const float power = score(candidate);
      if (power < keep_power || (power == keep_power && candidate.error_w < keep.error_w)) {
        keep = candidate;
        keep_power = power;
      }
    }
  }
  const float next_power = score(next);
  const auto justifies_switch = [&](float power) { return power - next_power >= minimum_switch_saving * power; };
  if (!keep.valid || !std::isfinite(next_power) || justifies_switch(keep_power)) return proposed;

  // Prefer the current levels if their scores are within the comparison precision.
  const auto current = selection_candidate(selection, tuning, hp1, hp2);
  if (comparable(current, std::min(incumbent_band_w, keep.error_w + heat_reserve_w)) &&
      score(current) <= keep_power + 5.0f && !justifies_switch(score(current)))
    keep = current;
  proposed.hp1_level = keep.hp1_level;
  proposed.hp2_level = keep.hp2_level;
  proposed.owner_hp = owner(keep.hp1_level, keep.hp2_level);
  proposed.reason = Reason::HOLD_ACTIVE;
  proposed.expected_w = keep.thermal_w;
  return proposed;
}

inline float dispatch_capacity(const DispatchInput& in, const DispatchTuning& tuning, bool* model_available = nullptr,
                               float selection_thermal_scale = 1.0f) {
  if (!in.performance_valid || !electrical_limits_valid(tuning)) return 0.0f;
  const LevelSelectionInput selection{in, 0.0f, selection_thermal_scale};
  float capacity_w = 0.0f;
  for (int hp1 = 0; hp1 <= kMaxLevel; ++hp1)
    for (int hp2 = 0; hp2 <= (in.duo ? kMaxLevel : 0); ++hp2) {
      const auto candidate = selection_candidate(selection, tuning, hp1, hp2);
      if (model_available && candidate.active_count > 0 && candidate.model_valid) *model_available = true;
      if (candidate.valid && candidate.thermal_w > capacity_w) capacity_w = candidate.thermal_w;
    }
  return capacity_w;
}
inline DispatchDecision decide_dispatch(const DispatchInput& in, const DispatchTuning& tuning,
                                        const DispatchState& state, ConfirmedPower confirmed_power = nullptr,
                                        PendingSinglePower pending_single = {},
                                        const HandoffEvidence* handoff = nullptr,
                                        float selection_thermal_scale = 1.0f) {
  DispatchDecision out;
  const bool request_valid = std::isfinite(in.requested_w) && in.requested_w >= 0.0f;
  bool model_available = false;
  out.capacity_w =
      in.performance_valid ? dispatch_capacity(in, tuning, &model_available, selection_thermal_scale) : NAN;
  out.deficit_w = request_valid && in.performance_valid ? std::max(0.0f, in.requested_w - out.capacity_w) : NAN;
  out.saturated = request_valid && in.requested_w > 0.0f && std::isfinite(out.deficit_w) && out.deficit_w > 0.0f;
  if (request_valid && in.requested_w == 0.0f) {
    out.output_valid = request_valid && in.performance_valid;
    if (out.output_valid) out.expected_w = 0.0f;
    return out;
  }
  auto finish = [&](const Candidate& candidate, Reason reason) {
    if (!candidate.valid) {
      out.reason = Reason::NO_CANDIDATE;
      return;
    }
    out.hp1_level = candidate.hp1_level;
    out.hp2_level = candidate.hp2_level;
    out.owner_hp = owner(out.hp1_level, out.hp2_level);
    out.reason = reason;
    out.expected_w = candidate.thermal_w;
    out.output_valid = request_valid;
  };
  if (!request_valid) {
    out.reason = Reason::FALLBACK_IDLE;
    return out;
  }
  if (!electrical_limits_valid(tuning)) {
    out.reason = Reason::NO_CANDIDATE;
    return out;
  }
  if (!in.performance_valid || (in.pair_power != nullptr && !model_available)) {
    auto retained = [&](const HpInput& hp) {
      const int level = applied_level(hp);
      return level > 0 && level <= kMaxLevel && !hp.candidate.must_stop && hp.levels[level].allowed ? level : 0;
    };
    out.hp1_level = retained(in.hp1);
    out.hp2_level = in.duo ? retained(in.hp2) : 0;
    out.owner_hp = owner(out.hp1_level, out.hp2_level);
    out.reason = topology(out.hp1_level, out.hp2_level) == 0 ? Reason::FALLBACK_IDLE
                 : out.owner_hp == 1                         ? Reason::FALLBACK_HP1
                 : out.owner_hp == 2                         ? Reason::FALLBACK_HP2
                                                             : Reason::FALLBACK_DUO;
    return out;
  }
  const float target_w = std::max(0.0f, std::min(in.requested_w, out.capacity_w));
  const LevelSelectionInput selection{in, target_w, selection_thermal_scale};
  if (!in.duo) {
    bool active_candidate = false;
    const Candidate best =
        select_candidate_level(selection, tuning, 1, 0.0f, &active_candidate, false, nullptr, 0, false,
                               &out.level_selection_error_gap_w, &out.level_selection_incumbent_retained);
    if (!active_candidate)
      out.reason = Reason::NO_CANDIDATE;
    else
      finish(best, best.hp1_level > 0 ? Reason::SINGLE_TOPOLOGY : Reason::IDLE);
  } else {
    const float tie_band_w = std::max(150.0f, 0.05f * std::max(target_w, 1000.0f));
    const float keep_margin_w = std::min(90.0f, tie_band_w * 0.5f);
    const float power_margin_w = std::isfinite(tuning.topology_power_margin_w) && tuning.topology_power_margin_w >= 0.0f
                                     ? tuning.topology_power_margin_w
                                     : 150.0f;
    const float heat_advantage_w =
        std::isfinite(tuning.topology_heat_advantage_w) && tuning.topology_heat_advantage_w >= 0.0f
            ? tuning.topology_heat_advantage_w
            : 450.0f;
    const Candidate duo = select_candidate_level(selection, tuning, 2, tie_band_w);
    // Do not shed a running peer on temporary startup/oil-return power. When
    // Duo cannot safely run (including a forced stop or peak limit), Single
    // remains available even if it cannot cover the complete heat request.
    const int incumbent = state.handoff_incumbent;
    int protected_incumbent = 0;
    bool successor_current_level_ready = false;
    if ((incumbent == 1 || incumbent == 2) && handoff != nullptr && duo.valid && duo.over_soft_w <= 0.0f &&
        handoff->request_w > 0.0f && in.requested_w + tie_band_w >= handoff->request_w &&
        topology(applied_level(in.hp1), applied_level(in.hp2)) == 2 && !in.hp1.defrost && !in.hp2.defrost &&
        !in.hp1.valve_defrost && !in.hp2.valve_defrost && !in.hp1.candidate.must_stop && !in.hp2.candidate.must_stop &&
        !in.hp1.candidate.link_suspect && !in.hp2.candidate.link_suspect) {
      const bool successor_stop_inhibited = (incumbent == 1 ? in.hp2 : in.hp1).stop_inhibited;
      const float incumbent_heat = handoff->heat_w[incumbent - 1];
      const float successor_heat = handoff->heat_w[2 - incumbent];
      // A newly started peer cannot take over on nominal capacity alone.
      // Leave an incumbent-only choice available when the new peer may stop.
      const bool may_keep_incumbent = std::isfinite(incumbent_heat) && incumbent_heat > 0.0f;
      if ((topology_hold_active(state, in.now_ms, kTopologyHoldMs) || successor_stop_inhibited) && may_keep_incumbent) {
        protected_incumbent = incumbent;
        successor_current_level_ready =
            std::isfinite(successor_heat) && successor_heat > 0.0f && successor_heat + tie_band_w >= in.requested_w;
      }
    }
    const Candidate single =
        select_candidate_level(selection, tuning, 1, tie_band_w, nullptr, duo.valid, confirmed_power,
                               protected_incumbent, successor_current_level_ready);
    Candidate best;
    const bool have_best = single.valid || duo.valid;
    if (single.valid && duo.valid) {
      const Candidate* preferred = duo.electrical_w < single.electrical_w ? &duo : &single;
      const Candidate* alternate = preferred == &duo ? &single : &duo;
      best = alternate->error_w + heat_advantage_w < preferred->error_w ? *alternate : *preferred;
    } else if (single.valid)
      best = single;
    else if (duo.valid)
      best = duo;
    const Candidate current = selection_candidate(selection, tuning, applied_level(in.hp1), applied_level(in.hp2));
    const bool valve_defrost = in.hp1.valve_defrost || in.hp2.valve_defrost;
    if (valve_defrost && topology(current.hp1_level, current.hp2_level) == 1 && single.valid && have_best &&
        best.active_count == 2)
      best = single;
    bool keep_current = false;
    Reason reason = Reason::BETTER_HEAT;
    if (have_best && current.valid) {
      const bool heat_ok = current.error_w <= best.error_w + keep_margin_w;
      const bool topology_change =
          current.active_count > 0 && best.active_count > 0 && current.active_count != best.active_count;
      const bool owner_swap =
          current.active_count == 1 && best.active_count == 1 && ((current.hp1_level > 0) != (best.hp1_level > 0));
      const bool change_allowed = !topology_change || best.error_w + heat_advantage_w < current.error_w ||
                                  best.electrical_w + power_margin_w < current.electrical_w;
      const bool defrost_hold = owner_swap && (tail_active(state.hp1_defrost, in.now_ms, kDefrostHoldMs) ||
                                               tail_active(state.hp2_defrost, in.now_ms, kDefrostHoldMs));
      const bool oil_hold =
          heat_ok && (topology_change || owner_swap) && tail_active(state.oil_return, in.now_ms, kOilReturnHoldMs);
      const bool ordinary_hold =
          topology_change && heat_ok && !change_allowed && topology_hold_active(state, in.now_ms, kTopologyHoldMs);
      if (defrost_hold)
        keep_current = true, reason = Reason::DEFROST_HOLD;
      else if (oil_hold)
        keep_current = true, reason = Reason::OIL_RETURN_HOLD;
      else if (ordinary_hold || (topology_change && !change_allowed && heat_ok))
        keep_current = true, reason = ordinary_hold && valve_defrost ? Reason::DEFROST_HOLD : Reason::HOLD_ACTIVE;
      else if (!heat_ok)
        reason = Reason::BETTER_HEAT;
      else if (current.over_soft_w > best.over_soft_w + 40.0f)
        reason = Reason::SOFT_GUARD;
      else if (current.electrical_w > best.electrical_w + (topology_change ? power_margin_w : 150.0f))
        reason = Reason::LESS_POWER;
      else
        keep_current = true, reason = Reason::KEEP_CURRENT;
    } else if (!have_best) {
      keep_current = current.valid && current.active_count > 0;
      reason = keep_current ? Reason::KEEP_CURRENT : Reason::NO_CANDIDATE;
    }
    Candidate chosen = keep_current && current.valid ? current : best;
    // Before starting the other HP, give the held Single a chance to cover
    // the full request on its current command or a safe higher command.
    const auto& running = current.hp1_level > 0 ? in.hp1 : in.hp2;
    if (chosen.valid && chosen.starts > 0 && current.valid && current.active_count == 1 &&
        running.feedback_hold_level > 0 && running.feedback_hold_level == applied_level(running) &&
        running.candidate.available_for_start && !running.candidate.link_suspect && !in.hp1.defrost &&
        !in.hp2.defrost && !valve_defrost && !tail_active(state.hp1_defrost, in.now_ms, kDefrostHoldMs) &&
        !tail_active(state.hp2_defrost, in.now_ms, kDefrostHoldMs) &&
        !tail_active(state.oil_return, in.now_ms, kOilReturnHoldMs)) {
      const float maximum_error_w = std::max(tie_band_w, heat_advantage_w);
      const float electrical_limit_w = std::min(tuning.peak_limit_w, tuning.soft_limit_w + chosen.over_soft_w + 1.0f);
      const bool current_suffices =
          fits_single_request(current.thermal_w, in.requested_w, tie_band_w, maximum_error_w) &&
          current.electrical_w <= electrical_limit_w;
      const bool pending_suffices =
          pending_single.thermal_w > 0.0f &&
          fits_single_request(pending_single.thermal_w, in.requested_w, tie_band_w, maximum_error_w) &&
          pending_single.electrical_w <= electrical_limit_w;
      if (current_suffices || pending_suffices) {
        chosen = current;
        reason = Reason::HOLD_ACTIVE;
      } else {
        const LevelSelectionInput request_selection{in, in.requested_w, selection_thermal_scale};
        const auto upshift = upshift_held_single(request_selection, tuning, chosen, tie_band_w, maximum_error_w);
        if (upshift.valid) {
          chosen = upshift;
          reason = Reason::BETTER_HEAT;
          out.capacity_w = std::max(out.capacity_w, upshift.thermal_w);
          out.deficit_w = std::max(0.0f, in.requested_w - out.capacity_w);
          out.saturated = out.deficit_w > 0.0f;
        }
      }
    }
    const int boost_steps = std::max(0, std::min(3, tuning.defrost_boost_steps));
    if (chosen.valid && chosen.active_count == 2 && boost_steps > 0 &&
        defrost_boost_demand_allowed(in.requested_w, tuning) && chosen.thermal_w + tie_band_w < target_w &&
        (in.hp1.valve_defrost != in.hp2.valve_defrost)) {
      for (int step = boost_steps; step > 0; --step) {
        const int hp1 = in.hp2.valve_defrost ? std::min(kMaxLevel, chosen.hp1_level + step) : chosen.hp1_level;
        const int hp2 = in.hp1.valve_defrost ? std::min(kMaxLevel, chosen.hp2_level + step) : chosen.hp2_level;
        const auto boosted = selection_candidate(selection, tuning, hp1, hp2);
        if (boosted.valid && (hp1 > chosen.hp1_level || hp2 > chosen.hp2_level)) {
          chosen = boosted;
          reason = Reason::DEFROST_BOOST;
          break;
        }
      }
    }
    if (chosen.valid && chosen.active_count == 1 && applied_level(in.hp1) <= 0 && applied_level(in.hp2) <= 0 &&
        !in.hp1.defrost && !in.hp2.defrost && !valve_defrost) {
      // Stand numbers are local to each HP. Re-evaluate the lead's own
      // entries rather than copying the other HP's numeric stand.
      Candidate lead;
      for (int level = 1; level <= kMaxLevel; ++level) {
        const auto candidate = selection_candidate(selection, tuning, in.lead_hp1 ? level : 0, in.lead_hp1 ? 0 : level);
        if (candidate.valid && candidate.error_w <= chosen.error_w + keep_margin_w &&
            candidate.electrical_w <= chosen.electrical_w + power_margin_w &&
            candidate.over_soft_w <= chosen.over_soft_w + 1.0f &&
            (!lead.valid || candidate.error_w < lead.error_w ||
             (candidate.error_w == lead.error_w && better_candidate(candidate, lead))))
          lead = candidate;
      }
      if (lead.valid) chosen = lead, reason = Reason::RUNTIME_LEAD;
    }
    if (chosen.valid) {
      const auto suspect = oq_hp_candidate::preserve_active_topology_during_suspect(
          {chosen.hp1_level, chosen.hp2_level, sanitized_candidate(in.hp1), sanitized_candidate(in.hp2), true});
      if (suspect.active) {
        auto retained_level = [](const HpInput& hp, int proposed) {
          const int previous = applied_level(hp);
          if (hp.candidate.must_stop || previous <= 0) return 0;
          return proposed > 0 ? proposed : previous;
        };
        const auto retained = selection_candidate(selection, tuning, retained_level(in.hp1, chosen.hp1_level),
                                                  retained_level(in.hp2, chosen.hp2_level));
        if (retained.valid) chosen = retained, reason = Reason::KEEP_CURRENT;
      }
    }
    finish(chosen, reason);
  }
  return out;
}
// Raise modulation on the already selected, running units. Preserve the
// ordinary capacity, deficit and expected power used by boiler dispatch.
inline float apply_defrost_recovery(const DispatchInput& in, const DispatchTuning& tuning, float extra_w,
                                    float request_limit_w, DispatchDecision& normal) {
  if (!normal.output_valid || !std::isfinite(normal.expected_w) || !std::isfinite(extra_w) || extra_w <= 0.0f ||
      in.hp1.defrost || in.hp1.valve_defrost || in.hp1.candidate.link_suspect ||
      (in.duo && (in.hp2.defrost || in.hp2.valve_defrost || in.hp2.candidate.link_suspect)))
    return 0.0f;

  const int hp1 = normal.hp1_level, hp2 = normal.hp2_level;
  if (topology(hp1, hp2) == 0 || (hp1 > 0) != (applied_level(in.hp1) > 0) || (hp2 > 0) != (applied_level(in.hp2) > 0))
    return 0.0f;

  const float target_w = oq_supervisory_power::limit_request_w(in.requested_w + extra_w, request_limit_w);
  const float reference_w = std::max(in.requested_w, normal.expected_w);
  if (!(target_w > reference_w)) return 0.0f;

  Candidate best;
  // Reuse the checked per-unit levels and the coupled water model. Limit the
  // additional movement to two levels per running unit beyond normal dispatch.
  const int max_hp1 = hp1 > 0 ? std::min(hp1 + 2, kMaxLevel) : 0;
  const int max_hp2 = hp2 > 0 ? std::min(hp2 + 2, kMaxLevel) : 0;
  for (int first = hp1; first <= max_hp1; ++first)
    for (int second = hp2; second <= max_hp2; ++second) {
      if (first == hp1 && second == hp2) continue;
      const auto candidate = make_candidate(in, tuning, first, second, target_w);
      if (candidate.valid && candidate.over_soft_w <= 0.0f && candidate.thermal_w > reference_w &&
          candidate.thermal_w <= target_w &&
          (!best.valid || candidate.error_w < best.error_w ||
           (candidate.error_w == best.error_w && better_candidate(candidate, best))))
        best = candidate;
    }

  if (!best.valid) return 0.0f;
  normal.hp1_level = best.hp1_level;
  normal.hp2_level = best.hp2_level;
  normal.reason = Reason::DEFROST_RECOVERY;
  return best.thermal_w - reference_w;
}

}  // namespace oq_power_house_dispatch
