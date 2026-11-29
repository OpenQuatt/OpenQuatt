#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "../performance/oq_energy_logic.h"
#include "oq_flow_control_logic.h"

namespace oq_power_house_defrost_recovery {

constexpr float kMaximumBalanceWh = 400.0f;
constexpr float kMinimumBalanceWh = 20.0f;
constexpr float kMaximumExtraW = 1000.0f;
constexpr uint32_t kMaximumGapMs = 20000;
constexpr uint32_t kMaximumMeasurementAgeMs = 20000;
constexpr float kMaximumFlowLph = 3000.0f;
constexpr float kMaximumAbsoluteHeatW = 50000.0f;
constexpr uint32_t kHydraulicTailMs = 30000;
constexpr uint32_t kMaximumSessionMs = 30 * 60 * 1000;

inline float measured_heat_w(const oq_sources::RawFloatReceipt& inlet, const oq_sources::RawFloatReceipt& outlet,
                             const oq_flow_control::LocalFlowReceipts& flow, uint64_t now_ms, uint32_t max_skew_ms,
                             float offset_c, float water_cp_j_per_kgk, float minimum_flow_lph,
                             float mismatch_threshold_lph) {
  const auto valid_flow = [&](const oq_sources::RawFloatReceipt& meter) {
    return meter.fresh(now_ms, kMaximumMeasurementAgeMs) && meter.value >= minimum_flow_lph &&
           meter.value <= kMaximumFlowLph;
  };
  if (!inlet.fresh(now_ms, kMaximumMeasurementAgeMs) || !outlet.fresh(now_ms, kMaximumMeasurementAgeMs) ||
      !valid_flow(flow.primary))
    return NAN;

  uint64_t oldest = std::min({inlet.received_ms, outlet.received_ms, flow.primary.received_ms});
  uint64_t newest = std::max({inlet.received_ms, outlet.received_ms, flow.primary.received_ms});
  float flow_lph = flow.primary.value;
  if (flow.aggregate) {
    if (!valid_flow(flow.secondary) ||
        !(std::fabs(flow.primary.value - flow.secondary.value) <= mismatch_threshold_lph))
      return NAN;
    oldest = std::min(oldest, flow.secondary.received_ms);
    newest = std::max(newest, flow.secondary.received_ms);
    flow_lph = 0.5f * (flow.primary.value + flow.secondary.value);
  }
  if (newest - oldest > max_skew_ms) return NAN;

  const float heat_w =
      oq_energy::hydronic_heat_power(inlet.value, outlet.value + offset_c, flow_lph, water_cp_j_per_kgk);
  return std::fabs(heat_w) <= kMaximumAbsoluteHeatW ? heat_w : NAN;
}

enum class Phase : uint8_t { WAIT_NORMAL, READY, MEASURING, RECOVERING };

struct Sample {
  uint32_t now_ms = 0;
  bool eligible = false;
  bool defrost = false;
  bool heating = false;
  float normal_w = 0.0f;
  float measured_w = NAN;
  float setpoint_c = NAN;
  // A measurement-source change invalidates the energy comparison.
  uint32_t flow_generation = 0;
  uint8_t flow_route = 0;
  float temperature_offset_delta_c = 0.0f;
};

struct State {
  Phase phase = Phase::WAIT_NORMAL;
  float balance_wh = 0.0f;
  uint32_t began_ms = 0;
  uint32_t clear_since_ms = 0;
  bool clearing = false;
  Sample previous;
};

inline float update(State& state, const Sample& input) {
  const bool valid = input.eligible && std::isfinite(input.normal_w) && input.normal_w > 0.0f &&
                     std::isfinite(input.measured_w) && std::isfinite(input.setpoint_c) &&
                     std::isfinite(input.temperature_offset_delta_c);
  const uint32_t dt_ms = input.now_ms - state.previous.now_ms;
  if (!valid ||
      (state.phase != Phase::WAIT_NORMAL &&
       (dt_ms > kMaximumGapMs || input.setpoint_c != state.previous.setpoint_c ||
        input.flow_generation != state.previous.flow_generation || input.flow_route != state.previous.flow_route ||
        input.temperature_offset_delta_c != state.previous.temperature_offset_delta_c))) {
    state = {};
    return 0.0f;
  }

  const float previous_difference_w = state.previous.normal_w - state.previous.measured_w;
  state.previous = input;

  if (state.phase == Phase::WAIT_NORMAL) {
    if (!input.defrost && input.heating) state.phase = Phase::READY;
    return 0.0f;
  }
  if (state.phase == Phase::READY) {
    if (input.defrost) {
      state.phase = Phase::MEASURING;
      state.began_ms = input.now_ms;
    } else if (!input.heating) {
      state = {};
    }
    return 0.0f;
  }

  if (input.now_ms - state.began_ms >= kMaximumSessionMs) {
    state = {};
    return 0.0f;
  }

  constexpr float ms_per_hour = 3600000.0f;
  if (state.phase == Phase::MEASURING) {
    state.balance_wh = std::clamp(state.balance_wh + previous_difference_w * dt_ms / ms_per_hour, -kMaximumBalanceWh,
                                  kMaximumBalanceWh);
    if (input.defrost) {
      state.clearing = false;
      return 0.0f;
    }
    if (!state.clearing) {
      state.clear_since_ms = input.now_ms;
      state.clearing = true;
    }
    if (input.now_ms - state.clear_since_ms < kHydraulicTailMs) return 0.0f;
    if (!input.heating) {
      state = {};
      return 0.0f;
    }
    state.phase = Phase::RECOVERING;
  } else {
    // Credit only the measured excess; ordinary underdelivery cannot grow an old balance.
    state.balance_wh += std::min(0.0f, previous_difference_w) * dt_ms / ms_per_hour;
    if (input.defrost) {
      state.phase = Phase::MEASURING;
      state.clearing = false;
      state.balance_wh = std::max(0.0f, state.balance_wh);
      return 0.0f;
    }
    if (!input.heating) {
      state = {};
      return 0.0f;
    }
  }
  if (state.balance_wh <= kMinimumBalanceWh) {
    state.balance_wh = 0.0f;
    state.phase = Phase::READY;
    return 0.0f;
  }
  return kMaximumExtraW;
}

}  // namespace oq_power_house_defrost_recovery
