#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "../performance/hp_perf_frequency.h"
#include "../performance/oq_water_performance.h"
#include "oq_compressor_feedback_logic.h"
#include "oq_compressor_frequency_runtime.h"
#include "oq_power_house_dispatch_logic.h"
#include "oq_thermal_request_logic.h"

namespace oq_power_house_dispatch_runtime {

struct BuildInput {
  uint32_t now_ms = 0, minimum_runtime_ms = 0;
  float requested_w = NAN, outside_c = NAN, supply_c = NAN, defrost_factor = 0.55f;
  bool duo = false, performance_valid = false, lead_hp1 = true;
  bool allow_low_supply_boundary_estimate = false, may_settle = false, water_guard_clear = false;
  const oq_frequency_runtime::Context* frequency = nullptr;
  const oq_water_performance::CandidateModel* model = nullptr;
  std::array<oq_hp_candidate::HpCandidateState, 2> candidates{};
  std::array<oq_compressor_feedback::Snapshot, 2> feedback{};
  std::array<uint32_t, 2> last_start_ms{};
  std::array<bool, 2> pending{}, boot_hold{}, defrost{}, valve_defrost{};
};

struct BuildResult {
  oq_power_house_dispatch::DispatchInput dispatch_input;
  std::array<bool, 2> model_available{}, runnable_candidate{};
  float minimum_viable_w = NAN;
  int minimum_viable_level = 0;
};

inline BuildResult build(const BuildInput& input) {
  BuildResult result;
  if (input.frequency == nullptr || input.model == nullptr) return result;
  const auto& frequency = *input.frequency;
  const auto& model = *input.model;
  result.dispatch_input.now_ms = input.now_ms;
  result.dispatch_input.requested_w = input.requested_w;
  result.dispatch_input.duo = input.duo;
  result.dispatch_input.performance_valid = input.performance_valid;
  result.dispatch_input.lead_hp1 = input.lead_hp1;

  const size_t hp_count = input.duo ? 2U : 1U;
  for (size_t index = 0; index < hp_count; ++index) {
    const bool hp1 = index == 0;
    auto& hp = hp1 ? result.dispatch_input.hp1 : result.dispatch_input.hp2;
    const auto& candidate = input.candidates[index];
    hp.candidate = candidate;
    hp.fixed_level = input.pending[index] || input.boot_hold[index] ? candidate.previous_applied_level : 0;
    const bool peer_valve_defrost = input.duo && input.valve_defrost[1U - index];
    hp.feedback_hold_level = input.feedback[index].hold_level(
        candidate.previous_applied_level, frequency.frequency_allowed(hp1, 2, candidate.previous_applied_level),
        input.may_settle, input.water_guard_clear && !peer_valve_defrost);
    hp.stop_inhibited =
        candidate.previous_applied_level > 0 && !candidate.must_stop &&
        (input.pending[index] || input.boot_hold[index] ||
         oq_request::min_runtime_window_active(input.now_ms, input.last_start_ms[index], input.minimum_runtime_ms));
    hp.defrost = input.defrost[index];
    hp.valve_defrost = input.valve_defrost[index];
    hp.levels[0] = {true, true, true, 0.0f, 0.0f};
    for (int level = 1; level <= frequency.automatic_level_limit(hp1, 2); ++level) {
      const auto prediction =
          oq_perf::predict_candidate(frequency, frequency.performance_variant(hp1), hp1, level, input.outside_c,
                                     input.supply_c, input.allow_low_supply_boundary_estimate);
      const auto power = model.unit(hp1, level);
      float thermal_w = input.performance_valid ? power.thermal_w : NAN;
      const float electrical_w = input.performance_valid ? power.electrical_w : NAN;
      if (input.valve_defrost[index] && std::isfinite(thermal_w)) thermal_w *= input.defrost_factor;
      const bool thermal_valid = std::isfinite(thermal_w) && thermal_w >= 0.0f;
      const bool electrical_valid = std::isfinite(electrical_w) && electrical_w >= 0.0f;
      hp.levels[level] = {prediction.frequency_policy_allowed,
                          thermal_valid,
                          electrical_valid,
                          thermal_w,
                          electrical_w,
                          static_cast<uint8_t>(std::max(0, model.hz[index][level]))};
      result.model_available[index] |= prediction.runtime_frequency_known && power.valid();
      result.runnable_candidate[index] |= prediction.frequency_policy_allowed && thermal_valid && electrical_valid;
    }
  }

  const auto retained_level = [&](size_t index) {
    return input.candidates[index].must_stop ? 0 : input.candidates[index].previous_applied_level;
  };
  const bool active_model_missing = (retained_level(0) > 0 && !result.model_available[0]) ||
                                    (input.duo && retained_level(1) > 0 && !result.model_available[1]);
  const bool any_servable_candidate =
      (oq_hp_candidate::may_serve_candidate(input.candidates[0]) && result.runnable_candidate[0]) ||
      (input.duo && oq_hp_candidate::may_serve_candidate(input.candidates[1]) && result.runnable_candidate[1]);
  result.dispatch_input.performance_valid =
      input.performance_valid && !active_model_missing && (model.coupled || any_servable_candidate);
  result.dispatch_input.pair_context = &model;
  if (model.coupled) {
    result.dispatch_input.pair_power = &oq_water_performance::CandidateModel::dispatch;
    result.dispatch_input.pair_context = &model;
  }

  const auto include_minimum = [&](const oq_power_house_dispatch::HpInput& hp) {
    if (!oq_hp_candidate::may_serve_candidate(hp.candidate)) return;
    for (int level = 1; level <= oq_power_house_dispatch::kMaxLevel; ++level) {
      const auto& estimate = hp.levels[level];
      if (!estimate.allowed || !estimate.thermal_valid || !std::isfinite(estimate.thermal_w) ||
          estimate.thermal_w <= 0.0f)
        continue;
      if (!std::isfinite(result.minimum_viable_w) || estimate.thermal_w < result.minimum_viable_w ||
          (estimate.thermal_w == result.minimum_viable_w && level < result.minimum_viable_level)) {
        result.minimum_viable_w = estimate.thermal_w;
        result.minimum_viable_level = level;
      }
    }
  };
  include_minimum(result.dispatch_input.hp1);
  if (input.duo) include_minimum(result.dispatch_input.hp2);
  return result;
}

}  // namespace oq_power_house_dispatch_runtime
