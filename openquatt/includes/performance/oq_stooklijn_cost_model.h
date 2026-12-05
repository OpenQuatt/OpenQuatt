#pragma once

#include "hp_perf_frequency.h"
#include "oq_stooklijn_cost_logic.h"

namespace oq_stooklijn_cost {

struct Unit {
  oq_odu::Variant variant{oq_odu::Variant::UNKNOWN};
  // Zero entries are excluded by the current frequency policy.
  std::array<int, oq_odu::EXTENDED_PHYSICAL_LEVEL_MAX> hz{};
  bool available{false};
};

struct Power {
  float heat_w{0}, electric_w{0};
};

inline bool v2_variant(oq_odu::Variant variant) {
  return variant == oq_odu::Variant::V2_OLD_MODEL || variant == oq_odu::Variant::V2_NEW_MODEL;
}

inline Power model_point(oq_odu::Variant variant, int hz, float outside_c, float outlet_c) {
  if (v2_variant(variant)) {
    const auto p = oq_v2_model::predict_heating(hz, outside_c, outlet_c);
    return p.valid_running_point() ? Power{p.pth_w, p.pel_w} : Power{};
  }
  using namespace oq_perf_v1;
  // The legacy model clamps temperatures and uses extrapolated cold/low-supply cells.
  if (!std::isfinite(outside_c) || !std::isfinite(outlet_c) || outside_c < T_amb_bp[0] ||
      outside_c > T_amb_bp[N_AMB - 1] || outlet_c < T_sup_bp[0] || outlet_c > T_sup_bp[N_SUP - 1] ||
      (outlet_c < 35.0f && outside_c < 2.0f))
    return {};
  const auto p = oq_perf::predict_heating_hz(variant, hz, outside_c, outlet_c);
  return p.available && positive(p.pth_w) && positive(p.cop) ? Power{p.pth_w, p.pth_w / p.cop} : Power{};
}

struct UnitPower {
  float electric_w{0};
  bool above_range{false};
};

inline UnitPower at_load(const Unit& unit, float outside_c, float outlet_c, float load_w) {
  if (!unit.available || !positive(load_w)) return {};
  Power previous;
  int previous_hz = 0;
  float max_heat_w = 0;
  bool complete = true;
  for (const int hz : unit.hz) {
    if (hz <= 0) {
      previous = {};
      continue;
    }
    const Power point = model_point(unit.variant, hz, outside_c, outlet_c);
    if (!positive(point.heat_w)) complete = false;
    if (point.heat_w == load_w) return {point.electric_w, false};
    if (previous.heat_w > 0 && previous.heat_w < load_w && load_w < point.heat_w && hz > previous_hz) {
      // Runtime EEPROM steps can be wider than V2 model steps.
      bool covered = true;
      if (v2_variant(unit.variant)) {
        for (const double node : oq_v2_model::data::FREQUENCY_HZ)
          if (previous_hz < node && node < hz &&
              !oq_v2_model::predict_heating(node, outside_c, outlet_c).valid_running_point())
            covered = false;
      }
      if (covered) {
        const float fraction = (load_w - previous.heat_w) / (point.heat_w - previous.heat_w);
        return {previous.electric_w + fraction * (point.electric_w - previous.electric_w), false};
      }
    }
    max_heat_w = std::max(max_heat_w, point.heat_w);
    previous = point;
    previous_hz = hz;
  }
  return {0, complete && max_heat_w > 0 && load_w > max_heat_w};
}

struct ModelPower {
  float electric_w{0};
  float alternate_electric_w{0};
  uint8_t active_units{0};
};

inline ModelPower model_at_load(const Unit& first, const Unit& second, float outside_c, float target_c, float load_w,
                                float flow_lph, float cp) {
  const auto first_solo = at_load(first, outside_c, target_c, load_w);
  const auto second_solo = at_load(second, outside_c, target_c, load_w);
  if (first_solo.electric_w > 0) return {first_solo.electric_w, second_solo.electric_w, 1};
  if (second_solo.electric_w > 0) return {second_solo.electric_w, 0, 1};
  if (!first_solo.above_range || !second_solo.above_range || !positive(cp) ||
      !(flow_lph >= 300.0f && flow_lph <= 3000.0f))
    return {};
  const float half_w = 0.5f * load_w;
  const float upstream_outlet_c = target_c - half_w / (flow_lph * cp / 3600.0f);
  const auto upstream = at_load(first, outside_c, upstream_outlet_c, half_w);
  const auto downstream = at_load(second, outside_c, target_c, half_w);
  if (upstream.electric_w <= 0 || downstream.electric_w <= 0) return {};
  return {upstream.electric_w + downstream.electric_w, 0, 2};
}

}  // namespace oq_stooklijn_cost
