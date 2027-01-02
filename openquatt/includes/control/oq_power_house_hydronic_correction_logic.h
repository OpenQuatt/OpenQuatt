#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace oq_power_house_hydronic_correction {

constexpr uint8_t kMaximumReceiptCount = 6;
constexpr uint64_t kMaximumMeasurementAgeMs = 20000;
constexpr uint64_t kMaximumTemperatureSkewMs = 5000;
constexpr uint64_t kMaximumHydraulicSkewMs = 10000;
constexpr uint64_t kMaximumSampleGapMs = 30000;
constexpr uint64_t kConfirmationDurationMs = 30000;
constexpr uint64_t kMaximumHoldMs = 120000;
constexpr uint64_t kFadeDurationMs = 30000;
constexpr uint8_t kConfirmationSampleCount = 4;
constexpr float kMinimumScale = 0.80f;
constexpr float kMaximumScale = 1.20f;
constexpr float kMinimumDeviationW = 250.0f;
constexpr float kMinimumPowerW = 500.0f;

struct Sample {
  uint64_t now_ms = 0;
  std::array<uint64_t, kMaximumReceiptCount> receipt_ms{};
  uint8_t receipt_count = 0;
  uint8_t temperature_receipt_count = 0;
  uint8_t flow_receipt_count = 0;
  bool context_valid = false;
  bool eligible = false;
  bool compressor_stable = false;
  uint8_t topology_key = 0;
  uint16_t compressor_level_key = 0;
  uint32_t flow_generation = 0;
  uint8_t flow_route = 0;
  std::array<float, 4> temperature_offsets_c{NAN, NAN, NAN, NAN};
  uint8_t offset_count = 0;
  float flow_lph = NAN;
  float measured_w = NAN;
  float modelled_w = NAN;
};

struct State {
  bool context_initialized = false;
  uint8_t topology_key = 0;
  uint32_t flow_generation = 0;
  uint8_t flow_route = 0;
  uint16_t compressor_level_key = 0;
  std::array<float, 4> temperature_offsets_c{NAN, NAN, NAN, NAN};
  uint8_t offset_count = 0;
  bool previous_receipts_valid = false;
  std::array<uint64_t, kMaximumReceiptCount> previous_receipt_ms{};
  uint8_t previous_receipt_count = 0;
  uint64_t previous_sample_ms = 0;
  int8_t candidate_direction = 0;
  uint8_t candidate_count = 0;
  uint64_t candidate_since_ms = 0;
  float candidate_scale_sum = 0.0f;
  bool correction_confirmed = false;
  float confirmed_scale = 1.0f;
  uint64_t last_confirmation_ms = 0;
};

inline void reset_candidate(State& state) {
  state.candidate_direction = 0;
  state.candidate_count = 0;
  state.candidate_since_ms = 0;
  state.candidate_scale_sum = 0.0f;
}

inline void reset(State& state) { state = {}; }

inline bool context_matches(const State& state, const Sample& sample) {
  if (state.topology_key != sample.topology_key || state.flow_generation != sample.flow_generation ||
      state.flow_route != sample.flow_route || state.offset_count != sample.offset_count)
    return false;
  for (uint8_t i = 0; i < sample.offset_count; ++i)
    if (state.temperature_offsets_c[i] != sample.temperature_offsets_c[i]) return false;
  return true;
}

inline void set_context(State& state, const Sample& sample) {
  state.context_initialized = true;
  state.topology_key = sample.topology_key;
  state.flow_generation = sample.flow_generation;
  state.flow_route = sample.flow_route;
  state.temperature_offsets_c = sample.temperature_offsets_c;
  state.offset_count = sample.offset_count;
  state.compressor_level_key = sample.compressor_level_key;
}

inline bool sample_valid(const Sample& sample) {
  if (!sample.context_valid || !sample.eligible || !sample.compressor_stable || sample.topology_key == 0 ||
      sample.compressor_level_key == 0 || sample.temperature_receipt_count < 2 ||
      sample.temperature_receipt_count > 4 || (sample.temperature_receipt_count % 2) != 0 ||
      sample.offset_count != sample.temperature_receipt_count || sample.flow_receipt_count == 0 ||
      sample.flow_receipt_count > 2 ||
      sample.receipt_count != sample.temperature_receipt_count + sample.flow_receipt_count ||
      sample.receipt_count > kMaximumReceiptCount || !std::isfinite(sample.flow_lph) || sample.flow_lph <= 0.0f ||
      sample.flow_lph > 3000.0f || !std::isfinite(sample.measured_w) || !std::isfinite(sample.modelled_w) ||
      sample.measured_w < kMinimumPowerW || sample.modelled_w < kMinimumPowerW)
    return false;

  for (uint8_t i = 0; i < sample.offset_count; ++i)
    if (!std::isfinite(sample.temperature_offsets_c[i])) return false;

  uint64_t oldest = sample.receipt_ms[0];
  uint64_t newest = sample.receipt_ms[0];
  for (uint8_t i = 0; i < sample.receipt_count; ++i) {
    const uint64_t received_ms = sample.receipt_ms[i];
    if (received_ms > sample.now_ms || sample.now_ms - received_ms > kMaximumMeasurementAgeMs) return false;
    oldest = std::min(oldest, received_ms);
    newest = std::max(newest, received_ms);
  }
  if (newest - oldest > kMaximumHydraulicSkewMs) return false;

  for (uint8_t pair = 0; pair < sample.temperature_receipt_count; pair += 2) {
    const uint64_t first_ms = sample.receipt_ms[pair];
    const uint64_t second_ms = sample.receipt_ms[pair + 1];
    if (std::max(first_ms, second_ms) - std::min(first_ms, second_ms) > kMaximumTemperatureSkewMs) return false;
  }
  return true;
}

inline bool receipts_are_new(const State& state, const Sample& sample) {
  if (!state.previous_receipts_valid) return true;
  if (state.previous_receipt_count != sample.receipt_count) return false;
  for (uint8_t i = 0; i < sample.receipt_count; ++i)
    if (sample.receipt_ms[i] <= state.previous_receipt_ms[i]) return false;
  return true;
}

inline void remember_receipts(State& state, const Sample& sample) {
  state.previous_receipts_valid = true;
  state.previous_receipt_ms = sample.receipt_ms;
  state.previous_receipt_count = sample.receipt_count;
  state.previous_sample_ms = sample.now_ms;
}

inline float scale(const State& state, uint64_t now_ms) {
  if (!state.correction_confirmed || now_ms < state.last_confirmation_ms) return 1.0f;
  const uint64_t age_ms = now_ms - state.last_confirmation_ms;
  if (age_ms <= kMaximumHoldMs) return state.confirmed_scale;
  if (age_ms >= kMaximumHoldMs + kFadeDurationMs) return 1.0f;
  const float fade = static_cast<float>(age_ms - kMaximumHoldMs) / static_cast<float>(kFadeDurationMs);
  return state.confirmed_scale + (1.0f - state.confirmed_scale) * fade;
}

inline void expire(State& state, uint64_t now_ms) {
  if (state.correction_confirmed && now_ms >= state.last_confirmation_ms &&
      now_ms - state.last_confirmation_ms >= kMaximumHoldMs + kFadeDurationMs) {
    state.correction_confirmed = false;
    state.confirmed_scale = 1.0f;
  }
}

inline void confirm_candidate(State& state, uint64_t now_ms) {
  if (state.candidate_direction == 0) {
    state.confirmed_scale = 1.0f + (state.confirmed_scale - 1.0f) * 0.5f;
    if (std::fabs(state.confirmed_scale - 1.0f) <= 0.01f) {
      state.confirmed_scale = 1.0f;
      state.correction_confirmed = false;
    }
  } else {
    state.confirmed_scale = std::clamp(state.candidate_scale_sum / state.candidate_count, kMinimumScale, kMaximumScale);
    state.correction_confirmed = true;
  }
  state.last_confirmation_ms = now_ms;
  reset_candidate(state);
}

inline float update(State& state, const Sample& sample) {
  expire(state, sample.now_ms);
  if (sample.context_valid && state.context_initialized && !context_matches(state, sample)) reset(state);
  if (!sample_valid(sample)) {
    reset_candidate(state);
    return scale(state, sample.now_ms);
  }
  if (!state.context_initialized) set_context(state, sample);

  if (state.compressor_level_key != sample.compressor_level_key ||
      (state.previous_receipts_valid && state.previous_receipt_count != sample.receipt_count)) {
    reset_candidate(state);
    state.previous_receipts_valid = false;
    state.compressor_level_key = sample.compressor_level_key;
  }
  if (state.previous_receipts_valid && sample.now_ms < state.previous_sample_ms) {
    reset_candidate(state);
    return scale(state, sample.now_ms);
  }
  if (!receipts_are_new(state, sample)) return scale(state, sample.now_ms);
  if (state.previous_receipts_valid && sample.now_ms >= state.previous_sample_ms &&
      sample.now_ms - state.previous_sample_ms > kMaximumSampleGapMs)
    reset_candidate(state);

  const float deviation_w = sample.measured_w - sample.modelled_w;
  const int8_t direction = std::fabs(deviation_w) <= kMinimumDeviationW ? 0 : (deviation_w < 0.0f ? -1 : 1);
  const float observed_scale =
      direction == 0 ? 1.0f : std::clamp(sample.measured_w / sample.modelled_w, kMinimumScale, kMaximumScale);
  if (direction != state.candidate_direction) {
    reset_candidate(state);
    state.candidate_direction = direction;
    state.candidate_since_ms = sample.now_ms;
  }
  ++state.candidate_count;
  state.candidate_scale_sum += observed_scale;
  remember_receipts(state, sample);

  if (state.candidate_count >= kConfirmationSampleCount && sample.now_ms >= state.candidate_since_ms &&
      sample.now_ms - state.candidate_since_ms >= kConfirmationDurationMs)
    confirm_candidate(state, sample.now_ms);
  return scale(state, sample.now_ms);
}

}  // namespace oq_power_house_hydronic_correction