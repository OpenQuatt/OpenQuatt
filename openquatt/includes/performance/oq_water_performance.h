#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include "hp_perf_frequency.h"
#include "../control/oq_compressor_feedback_logic.h"

// Water-side performance model; fixed flow order HP1 -> HP2.
namespace oq_water_performance {
struct Prediction {
  float thermal_w = NAN, electrical_w = NAN, outlet_c = NAN;
  bool valid() const {
    return std::isfinite(thermal_w) && thermal_w >= 0 && std::isfinite(electrical_w) && electrical_w >= 0 &&
           std::isfinite(outlet_c);
  }
};
inline Prediction observed(oq_odu::Variant variant, float hz, float outside_c, float outlet_c, bool boundary = false) {
  // V1 remains limited by its performance map; V2-new extends to 110 Hz.
  if (!std::isfinite(hz) || hz < 0 || !std::isfinite(outside_c) || !std::isfinite(outlet_c)) return {};
  if (hz == 0) return {0, 0, outlet_c};
  const auto p = oq_perf::predict_heating_hz(variant, hz, outside_c, outlet_c, boundary);
  return p.available ? Prediction{p.pth_w, p.pel_w, outlet_c} : Prediction{};
}

// Solve Q = map(hz, outside, Tin + Q/K). Unsupported map points stay unavailable.
inline Prediction solve(oq_odu::Variant variant, float hz, float outside_c, float inlet_c, float flow_lph,
                        bool boundary = false) {
  if (!std::isfinite(flow_lph) || flow_lph < 300 || flow_lph > 3000) return {};
  if (hz == 0) return observed(variant, hz, outside_c, inlet_c, boundary);
  const bool v2 = variant == oq_odu::Variant::V2_OLD_MODEL || variant == oq_odu::Variant::V2_NEW_MODEL;
  float low = v2 && !boundary ? std::max(inlet_c, static_cast<float>(oq_v2_model::data::SUPPLY_C[0])) : inlet_c;
  const auto initial = observed(variant, hz, outside_c, low, boundary);
  if (!initial.valid()) return {};
  const float capacity = flow_lph * 4186.0f / 3600.0f;
  float low_residual = capacity * (low - inlet_c) - initial.thermal_w;
  if (std::fabs(low_residual) <= 1) return initial;
  if (low_residual > 0) return {};  // The root would lie below the supported outlet domain.
  const float maximum_outlet =
      v2 ? static_cast<float>(oq_v2_model::data::SUPPLY_C[oq_v2_model::data::N_SUPPLY - 1]) : INFINITY;
  const auto upper_prediction = [&](float target) {
    auto result = observed(variant, hz, outside_c, target, boundary);
    if (result.valid() || !v2) return result;
    // A first guess may cross a frequency-specific water boundary while the
    // energy-balance root still lies below it. Try the valid side of each edge.
    for (size_t index = oq_v2_model::data::N_SUPPLY; index > 0; --index) {
      const float edge = std::nextafter(static_cast<float>(oq_v2_model::data::SUPPLY_C[index - 1]), -INFINITY);
      if (edge <= low || edge >= target) continue;
      result = observed(variant, hz, outside_c, edge, boundary);
      if (result.valid()) return result;
    }
    return Prediction{};
  };
  float high = std::min(maximum_outlet, inlet_c + initial.thermal_w / capacity);
  auto p = upper_prediction(high);
  if (!p.valid()) return {};
  high = p.outlet_c;
  float high_residual = capacity * (high - inlet_c) - p.thermal_w;
  // V1 capacity can rise with Tout; extend the bracket within supported map points.
  for (unsigned step = 0; high_residual < -1.0f && step < 4; ++step) {
    high = std::min(maximum_outlet, inlet_c + 2 * (high - inlet_c));
    p = upper_prediction(high);
    if (!p.valid()) return {};
    high = p.outlet_c;
    high_residual = capacity * (high - inlet_c) - p.thermal_w;
  }
  if (high_residual < -1.0f) return {};
  for (unsigned step = 0; step < 8; ++step) {
    const float residual = capacity * (p.outlet_c - inlet_c) - p.thermal_w;
    if (std::fabs(residual) <= 1.0f) return p;
    if (residual > 0)
      high = p.outlet_c, high_residual = residual;
    else
      low = p.outlet_c, low_residual = residual;
    p = observed(variant, hz, outside_c, low - low_residual * (high - low) / (high_residual - low_residual), boundary);
    if (!p.valid()) return {};
  }
  return {};
}
inline std::array<Prediction, 2> series(const std::array<oq_odu::Variant, 2>& variants, const std::array<float, 2>& hz,
                                        float outside_c, float inlet_c, float flow_lph) {
  const auto first = solve(variants[0], hz[0], outside_c, inlet_c, flow_lph);
  return {first, first.valid() ? solve(variants[1], hz[1], outside_c, first.outlet_c, flow_lph) : Prediction{}};
}

inline bool series_water_available(bool defrost, bool inlet_fresh, bool flow_fresh, float inlet_c, float flow_lph) {
  return !defrost && inlet_fresh && flow_fresh && std::isfinite(inlet_c) && flow_lph >= 300 && flow_lph <= 3000;
}

// A V1 stand on the map's lowest anchor may read back 1-2 Hz below it (F1 = 30 Hz
// reported as 29 Hz). Keep that stand modelled; larger deviations stay unmodelled.
inline int on_map(oq_odu::Variant variant, int measured_hz, int nominal_hz) {
  if (variant != oq_odu::Variant::V1 && variant != oq_odu::Variant::V1_5) return measured_hz;
  const int minimum = static_cast<int>(oq_perf::V1_HEATING_FREQUENCIES_HZ.front());
  return measured_hz > 0 && measured_hz < minimum && measured_hz >= minimum - 2 && nominal_hz >= minimum ? minimum
                                                                                                         : measured_hz;
}

// One control-tick snapshot. Only HP1 rows are reused; no pair matrix or heap allocation.
struct CandidateModel {
  std::array<oq_odu::Variant, 2> variants;
  std::array<float, 2> outlet;
  float outside_c, inlet_c, flow_lph;
  bool coupled, boundary;
  std::array<int, 2> reference_f1_hz{};
  std::array<std::array<int, 21>, 2> hz{};
  std::array<std::array<uint8_t, 21>, 2> confirmed_hz{};
  std::array<Prediction, 21> upstream{};
  template <typename Frequency>
  CandidateModel(const Frequency& frequency, float outside, float inlet, float flow, std::array<float, 2> own_outlet,
                 bool use_series, bool cold_start, const std::array<oq_compressor_feedback::Snapshot, 2>& feedback = {})
      : variants{frequency.performance_variant(true), frequency.performance_variant(false)},
        outlet(own_outlet),
        outside_c(outside),
        inlet_c(inlet),
        flow_lph(flow),
        coupled(use_series),
        boundary(cold_start) {
    for (unsigned hp = 0; hp < 2; ++hp) {
      const auto& response = feedback[hp];
      const bool confirmed_f1 = !response.missing && (response.confirmed_mask & (1U << 1)) != 0 && response.hz[1] > 0;
      // A settled F1 response is evidence for the minimum. A live override alone is not.
      reference_f1_hz[hp] = confirmed_f1 ? response.hz[1] : frequency.automatic_frequency_hz(hp == 0, 2, 1);
    }
    for (int level = 0; level <= 20; ++level) {
      for (unsigned hp = 0; hp < 2; ++hp) {
        const int nominal = level == 0 ? 0 : frequency.automatic_frequency_hz(hp == 0, 2, level);
        hz[hp][level] = level == 0 ? 0 : on_map(variants[hp], feedback[hp].frequency(level, nominal), nominal);
        confirmed_hz[hp][level] =
            nominal > 0
                ? static_cast<uint8_t>(on_map(variants[hp], feedback[hp].confirmed_frequency(level, nominal), nominal))
                : 0;
      }
      if (coupled) upstream[level] = solve(variants[0], hz[0][level], outside_c, inlet_c, flow_lph, boundary);
    }
  }
  Prediction single_at_frequency(bool hp1, int frequency_hz) const {
    const unsigned hp = hp1 ? 0 : 1;
    if (coupled) return solve(variants[hp], frequency_hz, outside_c, inlet_c, flow_lph, boundary);
    return observed(variants[hp], frequency_hz, outside_c, outlet[hp], boundary);
  }
  Prediction unit(bool hp1, int level) const {
    if (level < 0 || level > 20) return {};
    if (coupled && hp1) return upstream[level];
    return single_at_frequency(hp1, hz[hp1 ? 0 : 1][level]);
  }
  Prediction pair(int first, int second) const {
    if (first < 0 || first > 20 || second < 0 || second > 20) return {};
    // An idle unit needs no outlet measurement in the independent model.
    // In series its inlet/outlet is still needed by the downstream solve.
    if (!coupled && first == 0 && second > 0) return unit(false, second);
    if (!coupled && second == 0 && first > 0) return unit(true, first);
    const auto a = unit(true, first);
    const auto b = coupled && a.valid() ? solve(variants[1], hz[1][second], outside_c, a.outlet_c, flow_lph, boundary)
                                        : unit(false, second);
    return a.valid() && b.valid() ? Prediction{a.thermal_w + b.thermal_w, a.electrical_w + b.electrical_w, b.outlet_c}
                                  : Prediction{};
  }
  static std::array<float, 2> dispatch(const void* context, int first, int second) {
    const auto p = static_cast<const CandidateModel*>(context)->pair(first, second);
    return {p.thermal_w, p.electrical_w};
  }
  static std::array<float, 2> reference_f1_dispatch(const void* context, int first, int second) {
    if (first < 0 || first > 1 || second < 0 || second > 1) return {NAN, NAN};
    const auto& model = *static_cast<const CandidateModel*>(context);
    const int first_hz = first == 1 ? model.reference_f1_hz[0] : 0;
    const int second_hz = second == 1 ? model.reference_f1_hz[1] : 0;
    if (first_hz == model.hz[0][first] && second_hz == model.hz[1][second]) return dispatch(context, first, second);
    if (!model.coupled && first == 0) {
      const auto b = model.single_at_frequency(false, second_hz);
      return {b.thermal_w, b.electrical_w};
    }
    const auto a = model.single_at_frequency(true, first_hz);
    if (!a.valid() || second == 0) return {a.thermal_w, a.electrical_w};
    const auto b =
        model.coupled ? solve(model.variants[1], second_hz, model.outside_c, a.outlet_c, model.flow_lph, model.boundary)
                      : model.single_at_frequency(false, second_hz);
    return {a.thermal_w + b.thermal_w, a.electrical_w + b.electrical_w};
  }
  static float confirmed_power(const void* context, int first, int second, float live_w = NAN) {
    if (first < 0 || first > 20 || second < 0 || second > 20) return NAN;
    const auto& model = *static_cast<const CandidateModel*>(context);
    // Reuse the already evaluated candidate whenever its frequencies agree.
    // Extra map solves are only needed for an unconfirmed live override.
    if (std::isfinite(live_w) && model.confirmed_hz[0][first] == model.hz[0][first] &&
        model.confirmed_hz[1][second] == model.hz[1][second])
      return live_w;
    if (!model.coupled && (first == 0 || second == 0)) {
      if (first == 0 && second == 0) return 0;
      const unsigned hp = first > 0 ? 0 : 1;
      const int level = first > 0 ? first : second;
      const auto single = observed(model.variants[hp], model.confirmed_hz[hp][level], model.outside_c, model.outlet[hp],
                                   model.boundary);
      return single.valid() ? single.thermal_w : NAN;
    }
    const auto a = model.coupled ? solve(model.variants[0], model.confirmed_hz[0][first], model.outside_c,
                                         model.inlet_c, model.flow_lph, model.boundary)
                                 : observed(model.variants[0], model.confirmed_hz[0][first], model.outside_c,
                                            model.outlet[0], model.boundary);
    const auto b = model.coupled && a.valid() ? solve(model.variants[1], model.confirmed_hz[1][second], model.outside_c,
                                                      a.outlet_c, model.flow_lph, model.boundary)
                                              : observed(model.variants[1], model.confirmed_hz[1][second],
                                                         model.outside_c, model.outlet[1], model.boundary);
    return a.valid() && b.valid() ? a.thermal_w + b.thermal_w : NAN;
  }
};
static_assert(sizeof(CandidateModel) <= 560, "Keep the control-tick model bounded and allocation-free");
}  // namespace oq_water_performance
