#include <assert.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <string>

#include "openquatt/includes/control/oq_boiler_dispatch_logic.h"
#include "openquatt/includes/control/oq_power_house_demand_logic.h"
#include "openquatt/includes/control/oq_power_house_dispatch_logic.h"
#include "openquatt/includes/control/oq_power_house_hydronic_correction_logic.h"
#include "openquatt/includes/control/oq_power_house_run_extension_logic.h"
#include "openquatt/includes/control/oq_thermal_request_logic.h"
#include "openquatt/includes/diagnostics/oq_pump_ipwm_feedback.h"

#include "openquatt/includes/control/oq_compressor_frequency_runtime.h"
#include "tests/fixtures/hp_generation_select.h"

#define id(value) value
#include "openquatt/includes/performance/hp_perf_frequency.h"
#include "openquatt/includes/performance/oq_water_performance.h"
#undef id

namespace {
using namespace oq_power_house_dispatch;
static_assert(sizeof(DispatchState) <= 40);
HpInput hp(int previous = 0, bool available = true) {
  HpInput result;
  result.candidate = {previous, available, false, false};
  for (int level = 0; level <= 10; ++level)
    result.levels[level] = {true, true, true, 1000.0f * level, 100.0f * level, static_cast<uint8_t>(level * 9)};
  return result;
}
DispatchInput input(bool duo = false) { return {60000, 3000.0f, duo, true, true, hp(), hp()}; }
DispatchTuning tuning() { return {9000.0f, 10000.0f, 5.0f, 150.0f, 450.0f, 1930.5f, 1}; }
void test_cold_weather_request_reaches_dispatch_and_deficit() {
  const oq_power_house::DemandInput demand_input{60000U, -15, -10, 16, 7020, 20, 20, NAN, 1, false};
  const oq_power_house::DemandTuning demand_tuning{0.5f, 3000, 0.1f, 0.3f, 10, 5, NAN};
  const auto demand = oq_power_house::decide_demand(demand_input, demand_tuning, {});
  for (bool duo : {false, true}) {
    auto in = input(duo);
    in.requested_w = demand.requested_w;
    assert(fabsf(in.requested_w - 8370.0f) < 0.01f);
    auto out = decide_dispatch(in, tuning(), {});
    assert(out.output_valid && out.expected_w > 7020.0f && out.deficit_w == 0.0f);
    // An actual electrical constraint still limits the available candidates.
    auto limits = tuning();
    limits.soft_limit_w = limits.peak_limit_w = 700.0f;
    out = decide_dispatch(in, limits, {});
    assert(out.output_valid && out.capacity_w == 7000.0f && fabsf(out.deficit_w - 1370.0f) < 0.01f);
    const float deficit = oq_power_house_run_extension::compute_house_deficit_w(in.requested_w, out.capacity_w,
                                                                                out.output_valid, out.deficit_w);
    assert(fabsf(deficit - 1370.0f) < 0.01f);
  }
}
void test_hydronic_correction_can_select_a_better_compressor_level() {
  assert(thermal_correction_scale(1980.0f, 2000.0f) == 1.0f);
  assert(thermal_correction_scale(1750.0f, 2000.0f) == 1.0f);
  assert(thermal_correction_scale(2250.0f, 2000.0f) == 1.0f);
  assert(thermal_correction_scale(1749.0f, 2000.0f) < 1.0f);
  assert(thermal_correction_scale(2251.0f, 2000.0f) > 1.0f);
  assert(thermal_correction_scale(1600.0f, 2000.0f) == 0.8f);
  assert(thermal_correction_scale(2400.0f, 2000.0f) == 1.2f);
  assert(thermal_correction_scale(1700.0f, 2000.0f) == 0.85f);
  assert(thermal_correction_scale(2300.0f, 2000.0f) == 1.15f);
  assert(thermal_correction_scale(1000.0f, 2000.0f) == 0.8f);
  assert(thermal_correction_scale(NAN, 2000.0f) == 1.0f);
  assert(thermal_correction_scale(2000.0f, 0.0f) == 1.0f);

  auto in = input();
  in.requested_w = 2400.0f;
  const auto dispatch_tuning = tuning();
  const auto uncorrected = decide_dispatch(in, dispatch_tuning, {});
  assert(uncorrected.output_valid && uncorrected.hp1_level == 2);

  const auto neutral = decide_dispatch(in, dispatch_tuning, {}, nullptr, {}, nullptr, 1.0f);
  assert(neutral.hp1_level == uncorrected.hp1_level && neutral.expected_w == uncorrected.expected_w &&
         neutral.capacity_w == uncorrected.capacity_w && neutral.deficit_w == uncorrected.deficit_w &&
         neutral.saturated == uncorrected.saturated);
  const auto corrected =
      decide_dispatch(in, dispatch_tuning, {}, nullptr, {}, nullptr, thermal_correction_scale(1600.0f, 2000.0f));
  assert(corrected.output_valid && corrected.hp1_level == 3 && corrected.expected_w == 2400.0f);
  assert(in.hp1.levels[corrected.hp1_level].electrical_w == 300.0f);
  assert(corrected.capacity_w == 8000.0f && corrected.deficit_w == 0.0f);

  in.requested_w = 9000.0f;
  const auto corrected_saturated = decide_dispatch(in, dispatch_tuning, {}, nullptr, {}, nullptr, 0.8f);
  assert(corrected_saturated.capacity_w == 8000.0f && corrected_saturated.deficit_w == 1000.0f &&
         corrected_saturated.expected_w == 8000.0f && corrected_saturated.saturated);
  auto constrained = dispatch_tuning;
  constrained.soft_limit_w = constrained.peak_limit_w = 250.0f;
  in.requested_w = 2400.0f;
  const auto electrical_limited = decide_dispatch(in, constrained, {}, nullptr, {}, nullptr, 0.8f);
  assert(electrical_limited.hp1_level == 2 && electrical_limited.expected_w == 1600.0f &&
         electrical_limited.capacity_w == 1600.0f);
}
oq_power_house_hydronic_correction::Sample hydronic_sample(uint64_t now_ms, float measured_w = 1600.0f,
                                                           float modelled_w = 2000.0f) {
  using namespace oq_power_house_hydronic_correction;
  Sample sample;
  sample.now_ms = now_ms;
  sample.receipt_count = 3;
  sample.temperature_receipt_count = 2;
  sample.flow_receipt_count = 1;
  sample.receipt_ms[0] = sample.receipt_ms[1] = sample.receipt_ms[2] = now_ms - 1000;
  sample.context_valid = true;
  sample.eligible = true;
  sample.compressor_stable = true;
  sample.topology_key = 1;
  sample.compressor_level_key = 2;
  sample.flow_generation = 1;
  sample.flow_route = 1;
  sample.temperature_offsets_c[0] = sample.temperature_offsets_c[1] = 0.0f;
  sample.offset_count = 2;
  sample.flow_lph = 1000.0f;
  sample.measured_w = measured_w;
  sample.modelled_w = modelled_w;
  return sample;
}
void test_hydronic_correction_requires_independent_confirmation() {
  namespace correction = oq_power_house_hydronic_correction;
  correction::State state;
  auto sample = hydronic_sample(10000);
  assert(correction::update(state, sample) == 1.0f);
  sample.now_ms = 11000;
  assert(correction::update(state, sample) == 1.0f);
  assert(state.candidate_count == 1);
  for (uint64_t now_ms : {20000U, 30000U, 40000U}) {
    sample = hydronic_sample(now_ms);
    correction::update(state, sample);
  }
  assert(fabsf(correction::scale(state, 40000) - 0.8f) < 0.001f);

  correction::State aggregate_flow;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U}) {
    sample = hydronic_sample(now_ms);
    sample.receipt_count = 6;
    sample.temperature_receipt_count = 4;
    sample.flow_receipt_count = 2;
    sample.offset_count = 4;
    sample.temperature_offsets_c[2] = sample.temperature_offsets_c[3] = 0.0f;
    sample.receipt_ms.fill(now_ms - 1000);
    correction::update(aggregate_flow, sample);
  }
  assert(fabsf(correction::scale(aggregate_flow, 40000) - 0.8f) < 0.001f);

  correction::State out_of_order;
  correction::update(out_of_order, hydronic_sample(10000));
  sample = hydronic_sample(9500);
  sample.receipt_ms.fill(9200);
  assert(correction::update(out_of_order, sample) == 1.0f);
  assert(out_of_order.candidate_count == 0);

  correction::State one_outlier;
  correction::update(one_outlier, hydronic_sample(10000));
  for (uint64_t now_ms : {20000U, 30000U, 40000U}) correction::update(one_outlier, hydronic_sample(now_ms, 2000.0f));
  assert(correction::scale(one_outlier, 40000) == 1.0f);
}
void test_hydronic_correction_keeps_cm2_cm3_capacity_and_assist_consistent() {
  namespace correction = oq_power_house_hydronic_correction;
  correction::State state;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U}) correction::update(state, hydronic_sample(now_ms));

  auto dispatch_input = input();
  dispatch_input.requested_w = 9000.0f;
  const float cm2_scale = correction::scale(state, 40000U);
  const auto cm2_dispatch = decide_dispatch(dispatch_input, tuning(), {}, nullptr, {}, nullptr, cm2_scale);
  const float cm2_deficit = oq_power_house_run_extension::compute_house_deficit_w(
      dispatch_input.requested_w, cm2_dispatch.capacity_w, cm2_dispatch.output_valid, cm2_dispatch.deficit_w);
  const auto cm2_assist = oq_boiler::power_house_assist(cm2_deficit, 800.0f, 300.0f);
  assert(cm2_dispatch.output_valid && cm2_dispatch.capacity_w == 8000.0f && cm2_deficit == 1000.0f);
  assert(cm2_assist.need_on && !cm2_assist.okay_off);

  auto cm3_sample = hydronic_sample(50000U);
  cm3_sample.eligible = false;
  const float cm3_scale = correction::update(state, cm3_sample);
  const auto cm3_dispatch = decide_dispatch(dispatch_input, tuning(), {}, nullptr, {}, nullptr, cm3_scale);
  const float cm3_deficit = oq_power_house_run_extension::compute_house_deficit_w(
      dispatch_input.requested_w, cm3_dispatch.capacity_w, cm3_dispatch.output_valid, cm3_dispatch.deficit_w);
  const auto cm3_assist = oq_boiler::power_house_assist(cm3_deficit, 800.0f, 300.0f);
  assert(cm3_scale == cm2_scale && cm3_dispatch.capacity_w == cm2_dispatch.capacity_w && cm3_deficit == cm2_deficit);
  assert(cm3_assist.need_on == cm2_assist.need_on && cm3_assist.okay_off == cm2_assist.okay_off);
}
void test_hydronic_correction_rejects_bad_receipts_and_context_changes() {
  namespace correction = oq_power_house_hydronic_correction;
  correction::State state;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U}) correction::update(state, hydronic_sample(now_ms));
  assert(fabsf(correction::scale(state, 40000) - 0.8f) < 0.001f);

  auto invalid = hydronic_sample(50000);
  invalid.receipt_ms[1] += correction::kMaximumTemperatureSkewMs + 1;
  correction::update(state, invalid);
  invalid = hydronic_sample(50000);
  invalid.receipt_ms[2] = invalid.now_ms - correction::kMaximumMeasurementAgeMs - 1;
  correction::update(state, invalid);
  invalid = hydronic_sample(50000);
  invalid.receipt_ms[0] = invalid.receipt_ms[1] = invalid.receipt_ms[2] = 1000;
  correction::update(state, invalid);
  assert(fabsf(correction::scale(state, 50000) - 0.8f) < 0.001f);
  assert(state.last_confirmation_ms == 40000);

  auto changed_flow = hydronic_sample(50000);
  ++changed_flow.flow_generation;
  assert(correction::update(state, changed_flow) == 1.0f);
  assert(!state.correction_confirmed && state.candidate_count == 1);

  auto changed_offset = hydronic_sample(60000);
  changed_offset.temperature_offsets_c[0] += 0.1f;
  assert(correction::update(state, changed_offset) == 1.0f);
  assert(state.candidate_count == 1);
  auto changed_topology = hydronic_sample(70000);
  changed_topology.topology_key = 2;
  assert(correction::update(state, changed_topology) == 1.0f);
  assert(state.candidate_count == 1);
  auto changed_route = hydronic_sample(80000);
  changed_route.topology_key = 2;
  changed_route.flow_route = 2;
  assert(correction::update(state, changed_route) == 1.0f);
  assert(state.candidate_count == 1);
  auto changed_level = hydronic_sample(90000);
  changed_level.topology_key = 2;
  changed_level.flow_route = 2;
  changed_level.compressor_level_key = 3;
  assert(correction::update(state, changed_level) == 1.0f);
  assert(state.candidate_count == 1);
  changed_level = hydronic_sample(100000);
  changed_level.topology_key = 2;
  changed_level.flow_route = 2;
  changed_level.compressor_level_key = 3;
  changed_level.compressor_stable = false;
  correction::update(state, changed_level);
  assert(state.candidate_count == 0);
}
void test_hydronic_correction_requires_contiguous_samples_and_expires() {
  namespace correction = oq_power_house_hydronic_correction;
  correction::State state;
  for (uint64_t now_ms : {10000U, 50000U, 90000U, 130000U})
    assert(correction::update(state, hydronic_sample(now_ms)) == 1.0f);
  assert(correction::scale(state, 130000) == 1.0f);

  correction::State confirmed;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U}) correction::update(confirmed, hydronic_sample(now_ms));
  assert(fabsf(correction::scale(confirmed, 40000) - 0.8f) < 0.001f);
  assert(fabsf(correction::scale(confirmed, 160000) - 0.8f) < 0.001f);
  assert(fabsf(correction::scale(confirmed, 175000) - 0.9f) < 0.001f);
  assert(correction::scale(confirmed, 190000) == 1.0f);
}
void test_hydronic_correction_uses_hysteresis_and_existing_clamps() {
  namespace correction = oq_power_house_hydronic_correction;
  correction::State state;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U}) correction::update(state, hydronic_sample(now_ms));
  assert(fabsf(correction::scale(state, 40000) - 0.8f) < 0.001f);
  assert(correction::update(state, hydronic_sample(50000, 2000.0f)) == 0.8f);
  correction::update(state, hydronic_sample(60000, 2000.0f));
  correction::update(state, hydronic_sample(70000, 2000.0f));
  assert(fabsf(correction::update(state, hydronic_sample(80000, 2000.0f)) - 0.9f) < 0.001f);

  correction::State high;
  for (uint64_t now_ms : {10000U, 20000U, 30000U, 40000U})
    correction::update(high, hydronic_sample(now_ms, 4000.0f, 2000.0f));
  assert(fabsf(correction::scale(high, 40000) - 1.2f) < 0.001f);
}
void test_single_selection_retains_incumbent_for_marginal_heat_improvements() {
  struct OperatingPoint {
    float requested_w;
    float thermal_scale;
    float expected_gap_w;
  };
  const OperatingPoint near_boundary[] = {
      {5100.0f, 0.92f, 80.0f},
      {6040.0f, 1.09f, 90.0f},
      {5820.0f, 1.05f, 90.0f},
  };
  for (const auto& point : near_boundary) {
    auto in = input();
    in.requested_w = point.requested_w;
    in.hp1.candidate.previous_applied_level = 5;
    const auto out = decide_dispatch(in, tuning(), {}, nullptr, {}, nullptr, point.thermal_scale);
    assert(out.output_valid && out.hp1_level == 5);
    assert(fabsf(out.expected_w - 5000.0f * point.thermal_scale) < 0.01f);
    assert(fabsf(out.level_selection_error_gap_w - point.expected_gap_w) < 0.01f);
    assert(out.level_selection_incumbent_retained);
  }

  auto negative_gap_input = input();
  negative_gap_input.requested_w = 5000.0f;
  negative_gap_input.hp1.candidate.previous_applied_level = 5;
  negative_gap_input.hp1.levels[4].thermal_w = 4000.0f;
  negative_gap_input.hp1.levels[4].electrical_w = 100.0f;
  negative_gap_input.hp1.levels[5].thermal_w = 5000.0f;
  negative_gap_input.hp1.levels[5].electrical_w = 1000.0f;
  auto negative_gap_tuning = tuning();
  negative_gap_tuning.soft_limit_w = 500.0f;
  negative_gap_tuning.peak_limit_w = 2000.0f;
  const auto negative_gap = decide_dispatch(negative_gap_input, negative_gap_tuning, {}, nullptr, {}, nullptr, 1.01f);
  assert(negative_gap.output_valid && negative_gap.hp1_level == 4 && negative_gap.expected_w == 4040.0f);
  assert(fabsf(negative_gap.level_selection_error_gap_w + 910.0f) < 0.01f);
  assert(!negative_gap.level_selection_incumbent_retained);

  auto downshift = input();
  downshift.requested_w = 5960.0f;
  const auto lower_level = decide_dispatch(downshift, tuning(), {}, nullptr, {}, nullptr, 1.09f);
  assert(lower_level.output_valid && lower_level.hp1_level == 5);
  assert(fabsf(lower_level.expected_w - 5450.0f) < 0.01f);
  assert(!lower_level.level_selection_incumbent_retained);
  downshift.hp1.candidate.previous_applied_level = 6;
  const auto retained = decide_dispatch(downshift, tuning(), {}, nullptr, {}, nullptr, 1.09f);
  assert(retained.output_valid && retained.hp1_level == 6);
  assert(fabsf(retained.expected_w - 6540.0f) < 0.01f);
  assert(retained.level_selection_incumbent_retained);

  auto idle = input();
  idle.requested_w = 5100.0f;
  const auto started = decide_dispatch(idle, tuning(), {}, nullptr, {}, nullptr, 0.92f);
  assert(started.output_valid && started.hp1_level == 6 && started.expected_w == 5520.0f);
  assert(isnan(started.level_selection_error_gap_w));
  assert(!started.level_selection_incumbent_retained);

  auto in = input();
  in.hp1.candidate.previous_applied_level = 5;
  in.requested_w = 5220.0f;
  const auto material = decide_dispatch(in, tuning(), {}, nullptr, {}, nullptr, 0.92f);
  assert(material.output_valid && material.hp1_level == 6 && material.expected_w == 5520.0f);
  assert(!material.level_selection_incumbent_retained);

  // Neutral selection does not apply the hydronic-correction hysteresis.
  in.requested_w = 5540.0f;
  const auto neutral = decide_dispatch(in, tuning(), {}, nullptr, {}, nullptr, 1.0f);
  assert(neutral.output_valid && neutral.hp1_level == 6 && neutral.expected_w == 6000.0f);
  assert(fabsf(neutral.level_selection_error_gap_w - 80.0f) < 0.01f);
  assert(!neutral.level_selection_incumbent_retained);

  // An incumbent that violates the raw peak limit is not retained.
  in.requested_w = 5100.0f;
  in.hp1.levels[5].electrical_w = tuning().peak_limit_w + 1.0f;
  const auto invalid_incumbent = decide_dispatch(in, tuning(), {}, nullptr, {}, nullptr, 0.92f);
  assert(invalid_incumbent.output_valid && invalid_incumbent.hp1_level == 6 && invalid_incumbent.expected_w == 5520.0f);
  assert(isnan(invalid_incumbent.level_selection_error_gap_w));
  assert(!invalid_incumbent.level_selection_incumbent_retained);

  // Existing mandatory-stop behavior overrides any incumbent preference.
  in.hp1.candidate.must_stop = true;
  const auto forced_stop = decide_dispatch(in, tuning(), {}, nullptr, {}, nullptr, 0.92f);
  assert(forced_stop.hp1_level == 0 && !forced_stop.level_selection_incumbent_retained);
}
void test_single_selection_uses_the_measured_six_seven_boundary_without_neutral_hysteresis() {
  auto in = input();
  in.hp1.candidate.previous_applied_level = 6;
  in.hp1.levels[6].thermal_w = 4372.4f;
  in.hp1.levels[7].thermal_w = 4424.8f;

  for (const float requested_w : {4450.0f, 4400.0f, 4450.0f}) {
    in.requested_w = requested_w;
    const auto out = decide_dispatch(in, tuning(), {});
    assert(out.output_valid && out.hp1_level == 7);
    if (in.hp1.candidate.previous_applied_level == 6) {
      assert(requested_w == 4450.0f);
      assert(fabsf(out.level_selection_error_gap_w - 52.4f) < 0.01f);
      assert(!out.level_selection_incumbent_retained);
    } else {
      assert(fabsf(out.level_selection_error_gap_w) < 0.01f);
      assert(!out.level_selection_incumbent_retained);
    }
    in.hp1.candidate.previous_applied_level = out.hp1_level;
  }

  auto material = input();
  material.hp1.candidate.previous_applied_level = 5;
  material.requested_w = 5610.0f;
  const auto followed = decide_dispatch(material, tuning(), {});
  assert(followed.output_valid && followed.hp1_level == 6);
  assert(followed.level_selection_error_gap_w > 100.0f);
  assert(!followed.level_selection_incumbent_retained);
}
void expect_safe(const DispatchDecision& out, const DispatchInput& in, const DispatchTuning& cfg) {
  assert(out.hp1_level >= 0 && out.hp1_level <= kMaxLevel && out.hp2_level >= 0 && out.hp2_level <= kMaxLevel);
  assert((in.duo || out.hp2_level == 0) && out.owner_hp == owner(out.hp1_level, out.hp2_level));
  if (in.requested_w == 0.0f) assert(out.hp1_level == 0 && out.hp2_level == 0);
  if (in.hp1.candidate.must_stop) assert(out.hp1_level == 0);
  if (in.hp2.candidate.must_stop) assert(out.hp2_level == 0);
  if (!in.hp1.candidate.minimum_off_ready && in.hp1.candidate.previous_applied_level <= 0) assert(out.hp1_level == 0);
  if (!in.hp2.candidate.minimum_off_ready && in.hp2.candidate.previous_applied_level <= 0) assert(out.hp2_level == 0);
  if (out.output_valid) assert(isfinite(out.expected_w));
  if (!out.output_valid || out.hp1_level + out.hp2_level == 0) return;
  float electrical_w = 0.0f;
  for (const auto* selected : {&in.hp1, &in.hp2}) {
    const int level = selected == &in.hp1 ? out.hp1_level : out.hp2_level;
    if (level <= 0) continue;
    const auto& estimate = selected->levels[level];
    assert(estimate.allowed && estimate.thermal_valid && estimate.electrical_valid);
    assert(isfinite(estimate.thermal_w) && estimate.thermal_w >= 0.0f && isfinite(estimate.electrical_w) &&
           estimate.electrical_w >= 0.0f);
    electrical_w += estimate.electrical_w;
  }
  assert(isfinite(cfg.peak_limit_w) && electrical_w <= cfg.peak_limit_w);
}
void test_actuator_hold_constrains_owner_swap() {
  for (bool hp1_running : {false, true}) {
    auto in = input(true);
    in.requested_w = 2000.0f;
    in.hp1.levels = in.hp2.levels = {};
    auto& running = hp1_running ? in.hp1 : in.hp2;
    auto& idle = hp1_running ? in.hp2 : in.hp1;
    running.candidate.previous_applied_level = 1;
    running.levels[1] = {true, true, true, 2500.0f, 400.0f, 30};
    idle.levels[1] = {true, true, true, 2000.0f, 200.0f, 30};
    const int running_owner = hp1_running ? 1 : 2;

    // Reproduce the restart report: the apparently better idle HP replaces
    // a running owner that the downstream actuator will refuse to stop.
    assert(decide_dispatch(in, tuning(), {}).owner_hp != running_owner);
    running.stop_inhibited = true;
    auto out = decide_dispatch(in, tuning(), {});
    assert(out.owner_hp == running_owner && out.expected_w == 2500.0f);
    assert(topology(out.hp1_level, out.hp2_level) == 1);
    expect_safe(out, in, tuning());

    // A real capacity deficit can still start the peer while the owner runs.
    in.requested_w = 4500.0f;
    out = decide_dispatch(in, tuning(), {});
    assert(out.hp1_level == 1 && out.hp2_level == 1 && out.expected_w == 4500.0f);
    expect_safe(out, in, tuning());

    // A safety stop overrides the hold; removing demand never starts a unit.
    in.requested_w = 2000.0f;
    running.candidate.must_stop = true;
    out = decide_dispatch(in, tuning(), {});
    assert(out.owner_hp != running_owner && topology(out.hp1_level, out.hp2_level) == 1);
    expect_safe(out, in, tuning());
    running.candidate.must_stop = false;
    in.requested_w = 0.0f;
    out = decide_dispatch(in, tuning(), {});
    assert(out.hp1_level == 0 && out.hp2_level == 0);

    // Expiry restores the existing optimizer without a new timer or latch.
    in.requested_w = 2000.0f;
    running.stop_inhibited = false;
    assert(decide_dispatch(in, tuning(), {}).owner_hp != running_owner);

    // A stale hold flag cannot turn a stopped HP into a mandatory start.
    running.candidate.previous_applied_level = 0;
    running.stop_inhibited = true;
    out = decide_dispatch(in, tuning(), {});
    assert(out.owner_hp != running_owner && topology(out.hp1_level, out.hp2_level) == 1);
  }
}
void test_feedback_hold_prefers_upshift_before_starting_peer() {
  for (bool hp1_running : {false, true}) {
    auto in = input(true);
    auto& running = hp1_running ? in.hp1 : in.hp2;
    auto& idle = hp1_running ? in.hp2 : in.hp1;
    auto limits = tuning();
    PendingSinglePower pending_single;
    const auto check = [&](int running_level, int idle_level, const DispatchState& state = {}) {
      const auto out = decide_dispatch(in, limits, state, nullptr, pending_single);
      assert(out.output_valid);
      assert(out.hp1_level == (hp1_running ? running_level : idle_level));
      assert(out.hp2_level == (hp1_running ? idle_level : running_level));
      expect_safe(out, in, limits);
      return out;
    };
    in.hp1.levels = in.hp2.levels = {};
    running.candidate.previous_applied_level = 2;
    running.stop_inhibited = true;
    running.feedback_hold_level = 2;
    running.levels[2] = {true, true, true, 2000.0f, 250.0f, 26};
    running.levels[4] = {true, true, true, 3000.0f, 450.0f, 48};
    idle.levels[1] = {true, true, true, 1000.0f, 250.0f, 20};

    in.requested_w = 2000.0f;
    check(2, 0);
    const auto corrected_feedback_hold = decide_dispatch(in, limits, {}, nullptr, pending_single, nullptr, 0.8f);
    assert(corrected_feedback_hold.hp1_level == (hp1_running ? 2 : 0) &&
           corrected_feedback_hold.hp2_level == (hp1_running ? 0 : 2) && corrected_feedback_hold.expected_w == 1600.0f);
    assert(in.requested_w == 2000.0f);
    in.requested_w = 3000.0f;
    check(4, 0);
    idle.levels[1].thermal_w = 500.0f;
    const auto raised = check(4, 0);
    assert(raised.capacity_w == 3000.0f && raised.deficit_w == 0.0f && !raised.saturated);
    idle.levels[1].thermal_w = 1000.0f;

    // The current hold caps the modelled Duo output at 3 kW. A 3.6 kW
    // request still needs the peer; compare against the full request.
    in.requested_w = 3600.0f;
    const auto shortfall = check(2, 1);
    assert(shortfall.saturated && shortfall.deficit_w == 600.0f);

    in.requested_w = 3000.0f;
    running.levels[4].thermal_w = 6000.0f;
    check(2, 1);
    running.levels[4].thermal_w = 3000.0f;
    running.levels[4].allowed = false;
    check(2, 1);
    running.levels[4].allowed = true;
    running.levels[4].electrical_w = 10500.0f;
    check(2, 1);
    limits.soft_limit_w = 500.0f;
    running.levels[4].electrical_w = 600.0f;
    check(2, 1);
    limits = tuning();
    running.levels[4].electrical_w = 450.0f;
    check(4, 0);  // Ordinary feedback still permits the more efficient single-unit upshift.
    running.candidate.available_for_start = false;
    check(2, 1);
    running.candidate.available_for_start = true;

    const auto oil_return = observe_protection({}, {in.now_ms, false, false, true, 2, 0});
    check(2, 1, oil_return);

    // A fresh receipt can still report the old frequency just after an upshift.
    running.candidate.previous_applied_level = running.feedback_hold_level = 4;
    running.levels[4].thermal_w = 2000.0f;
    running.levels[5] = {true, true, true, 3100.0f, 475.0f, 55};
    pending_single = {3000.0f, 450.0f};
    const auto waiting = check(4, 0);
    assert(waiting.expected_w == 2000.0f);
    // A pending Single and an allowed upshift still use their raw watts.
    running.levels[4].electrical_w = 250.0f;
    limits.soft_limit_w = limits.peak_limit_w = 500.0f;
    check(4, 0);
    pending_single = {3000.0f, 501.0f};
    check(5, 0);
    pending_single = {3000.0f, 450.0f};
    running.levels[4].electrical_w = 450.0f;
    limits = tuning();
    in.requested_w = 2500.0f;
    idle.levels[1].thermal_w = 500.0f;
    check(4, 1);
    idle.levels[1].thermal_w = 1000.0f;
    in.requested_w = 3600.0f;
    check(4, 1);
    in.requested_w = 3000.0f;
    pending_single = {};
    check(5, 0);

    // A requested owner swap also starts the idle peer. The actuator may
    // keep the first HP running, so try the upshift on the incumbent first.
    running.candidate.previous_applied_level = running.feedback_hold_level = 2;
    running.stop_inhibited = false;
    running.levels[4] = {true, true, true, 3000.0f, 450.0f, 48};
    idle.levels[1] = {true, true, true, 3000.0f, 200.0f, 20};
    check(4, 0);
    in.requested_w = 2100.0f;
    idle.levels[1].thermal_w = 2100.0f;
    check(2, 0);
    in.requested_w = 100.0f;
    idle.levels[1].thermal_w = 1000.0f;
    check(0, 1);
  }
}

void test_duo_handoff_waits_for_measured_successor() {
  struct FieldOrder {
    int incumbent, incumbent_level, starting_level, solo_level;
    float request_w;
  };
  // Applied command orders from 08:12:13, 08:19:18 and 08:24:28. Explicit
  // performance estimates isolate the decision from unavailable field inputs.
  for (const auto& sample :
       {FieldOrder{1, 1, 4, 9, 4536}, FieldOrder{2, 1, 4, 9, 4536}, FieldOrder{1, 2, 4, 10, 4779}}) {
    auto in = input(true);
    in.requested_w = sample.request_w;
    HandoffEvidence handoff;
    handoff.request_w = sample.request_w;
    const HandoffEvidence* evidence = &handoff;
    const auto earlier = in.now_ms - 10000U;
    const unsigned incumbent_index = sample.incumbent - 1;
    const unsigned successor_index = 1 - incumbent_index;
    const int successor = successor_index + 1;
    auto& incumbent = sample.incumbent == 1 ? in.hp1 : in.hp2;
    auto& incoming = sample.incumbent == 1 ? in.hp2 : in.hp1;
    incumbent.levels = incoming.levels = {};
    incumbent.candidate.previous_applied_level = sample.incumbent_level;
    incoming.candidate.previous_applied_level = sample.starting_level;
    incumbent.levels[sample.incumbent_level] = {true, true, true, sample.request_w / 2 + 32, 650, 30};
    incoming.levels[sample.starting_level] = {true, true, true, sample.request_w / 2 + 32, 690, 55};
    incoming.levels[sample.solo_level] = {true, true, true, sample.request_w, 1120, 85};
    const auto limits = tuning();
    const auto state_before_add = observe_protection(
        {}, {earlier - 10000U, false, false, false, sample.incumbent == 1 ? sample.incumbent_level : 0,
             sample.incumbent == 2 ? sample.incumbent_level : 0});
    const ProtectionObservation applied_duo{earlier, false, false, false, applied_level(in.hp1), applied_level(in.hp2)};
    const auto state = observe_protection(state_before_add, applied_duo);
    assert(state.handoff_incumbent == sample.incumbent);
    assert(observe_protection({}, applied_duo).handoff_incumbent == 0);

    const auto decide = [&](const DispatchState& observed, const DispatchTuning& limit) {
      const auto out = decide_dispatch(in, limit, observed, nullptr, {}, evidence);
      expect_safe(out, in, limit);
      return out;
    };
    handoff.heat_w[incumbent_index] = sample.request_w;
    assert(decide({}, limits).owner_hp == successor);
    for (const float unproven : {NAN, 0.0f, sample.request_w - 250.0f}) {
      handoff.heat_w[successor_index] = unproven;
      const auto held = decide(state, limits);
      assert(held.hp1_level == applied_level(in.hp1) && held.hp2_level == applied_level(in.hp2));
    }
    const auto expect_verified_level = [&](const DispatchState& observed) {
      auto& applied = incoming.levels[sample.starting_level];
      const auto original = applied;
      applied.thermal_w = sample.request_w;
      applied.electrical_w = 1250;
      handoff.heat_w[successor_index] = sample.request_w - 200;
      const auto stock = decide({}, limits);
      assert((successor == 1 ? stock.hp1_level : stock.hp2_level) == sample.solo_level);
      const auto verified = decide(observed, limits);
      assert(verified.owner_hp == successor);
      assert((successor == 1 ? verified.hp1_level : verified.hp2_level) == sample.starting_level);
      applied = original;
    };
    // A measured response proves the currently applied F4 only. The cheaper
    // counterfactual F9/F10 may have a different response after an upshift.
    handoff.heat_w[successor_index] = sample.request_w - 200;
    assert(decide(state, limits).owner_hp == 0);  // F4 still lacks valid model capacity
    expect_verified_level(state);

    handoff.heat_w[successor_index] = NAN;
    in.requested_w = sample.request_w - 100;
    assert(decide(state, limits).owner_hp == 0);
    in.requested_w = sample.request_w - 400;
    assert(decide(state, limits).owner_hp == successor);
    in.requested_w = sample.request_w;
    handoff.request_w = NAN;
    assert(decide(state, limits).owner_hp == successor);
    handoff.request_w = sample.request_w;

    // Capacity may clip the planning target. Use the full request for the
    // handoff proof, so a feasible forecast is no substitute for delivered heat.
    in.requested_w = sample.request_w + 400;
    handoff.heat_w[successor_index] = sample.request_w;
    auto constrained = limits;
    constrained.soft_limit_w = constrained.peak_limit_w = 1500;
    assert(decide({}, constrained).owner_hp == successor);
    const auto shortfall = decide(state, constrained);
    assert(shortfall.owner_hp == 0 && shortfall.saturated && shortfall.deficit_w > 0);
    in.requested_w = sample.request_w;
    handoff.heat_w[successor_index] = NAN;

    handoff.heat_w[incumbent_index] = NAN;
    assert(decide(state, limits).owner_hp == successor);
    handoff.heat_w[incumbent_index] = 0;
    assert(decide(state, limits).owner_hp == successor);
    handoff.heat_w[incumbent_index] = sample.request_w;
    evidence = nullptr;
    assert(decide(state, limits).owner_hp == successor);
    evidence = &handoff;

    // A safer/emergency result remains available regardless of the handoff.
    incumbent.candidate.must_stop = true;
    assert(decide(state, limits).owner_hp == successor);
    incumbent.candidate.must_stop = false;
    incumbent.defrost = true;
    assert(decide(state, limits).owner_hp == decide({}, limits).owner_hp);
    incumbent.defrost = false;
    constrained.peak_limit_w = 1500;
    constrained.soft_limit_w = 1300;
    assert(decide(state, constrained).owner_hp == successor);
    constrained.peak_limit_w = 1300;
    assert(decide(state, constrained).owner_hp == successor);

    in.requested_w = 0;
    const auto stopped = decide(state, limits);
    assert(stopped.hp1_level == 0 && stopped.hp2_level == 0);
    in.requested_w = sample.request_w;

    in.now_ms = earlier + kTopologyHoldMs - 1;
    assert(decide(state, limits).owner_hp == 0);
    in.now_ms += 1U;
    auto cleared = applied_duo;
    cleared.now_ms = in.now_ms;
    const auto expired = observe_protection(state, cleared);
    assert(decide(expired, limits).owner_hp == successor);
    incoming.stop_inhibited = true;
    auto extended = expired;
    uint32_t first_start = 0;
    expire_handoff(extended, first_start, in.now_ms, earlier, earlier + 15000U, incoming.stop_inhibited);
    assert(first_start == earlier + 15000U && decide(extended, limits).owner_hp == 0);
    expect_verified_level(extended);
    incoming.stop_inhibited = false;

    handoff.heat_w[successor_index] = NAN;
    incumbent.levels[5] = {true, true, true, sample.request_w, 1180, 61};
    in.now_ms = earlier + 10000U;
    const auto original_owner = decide(state, limits);
    assert(original_owner.owner_hp == sample.incumbent);
    cleared.hp1_applied_level = sample.incumbent == 1 ? sample.incumbent_level : 0;
    cleared.hp2_applied_level = sample.incumbent == 2 ? sample.incumbent_level : 0;
    assert(observe_protection(state, cleared).handoff_incumbent == 0);
  }
}

void test_duo_handoff_expires_with_the_first_physical_run() {
  constexpr uint32_t command = 20000U, physical_start = command + 15000U;
  const ProtectionObservation solo{command - 10000U, false, false, false, 1, 0};
  const ProtectionObservation duo{command, false, false, false, 1, 4};
  auto observed = observe_protection(observe_protection({}, solo), duo);
  assert(observed.handoff_incumbent == 1);

  uint32_t first = 0;
  auto no_new_start = observed;
  const auto deadline = command + kTopologyHoldMs;
  expire_handoff(no_new_start, first, deadline - 1, command, command - 1000U, true);
  assert(no_new_start.handoff_incumbent == 1 && first == 0);
  expire_handoff(no_new_start, first, deadline, command, command - 1000U, true);
  assert(no_new_start.handoff_incumbent == 0);

  expire_handoff(observed, first, physical_start, command, physical_start, true);
  assert(observed.handoff_incumbent == 1 && first == physical_start);
  expire_handoff(observed, first, deadline, command, physical_start, true);
  assert(observed.handoff_incumbent == 1 && first == physical_start);

  auto min_runtime_ended = observed;
  expire_handoff(min_runtime_ended, first, deadline + 1000U, command, physical_start, false);
  assert(min_runtime_ended.handoff_incumbent == 0);
  expire_handoff(min_runtime_ended, first, deadline + 2000U, command, physical_start, true);
  assert(min_runtime_ended.handoff_incumbent == 0 && first == 0);

  // A new physical-start watermark after a mode flap cannot renew the old
  // transfer, even while the original topology timer is still running.
  auto mode_flap = observe_protection(observe_protection({}, solo), duo);
  expire_handoff(mode_flap, first, physical_start, command, physical_start, true);
  expire_handoff(mode_flap, first, physical_start + 10000U, command, physical_start + 10000U, true);
  assert(mode_flap.handoff_incumbent == 0);
  auto still_duo = duo;
  still_duo.now_ms = physical_start + 20000U;
  mode_flap = observe_protection(mode_flap, still_duo);
  expire_handoff(mode_flap, first, still_duo.now_ms, command, physical_start + 10000U, true);
  assert(mode_flap.handoff_incumbent == 0 && first == 0);
}

void test_duo_handoff_with_boiler_assist() {
  constexpr int heat_pump_only = 2, boiler_assist = 3;
  for (const int solo_cm : {heat_pump_only, boiler_assist}) {
    const auto solo =
        observe_protection({}, {10000U, false, false, false, 1, 0, oq_request::heating_cm_allows_hp(solo_cm)});
    const auto assisted_duo =
        observe_protection(solo, {20000U, false, false, false, 1, 4, oq_request::heating_cm_allows_hp(boiler_assist)});
    assert(assisted_duo.handoff_incumbent == 1);
    const auto unassisted_duo = observe_protection(
        assisted_duo, {30000U, false, false, false, 1, 4, oq_request::heating_cm_allows_hp(heat_pump_only)});
    assert(unassisted_duo.handoff_incumbent == 1);
    assert(unassisted_duo.topology_hold_started_ms == assisted_duo.topology_hold_started_ms);
  }
}

void test_duo_handoff_excludes_manual_and_inactive_transitions() {
  ProtectionObservation first_solo{10000U, false, false, false, 1, 0};
  ProtectionObservation still_duo{20000U, false, false, false, 1, 4};
  const auto observing = observe_protection(observe_protection({}, first_solo), still_duo);
  assert(observing.handoff_incumbent == 1);
  still_duo.observe_handoff = false;
  const auto left_mode = observe_protection(observing, still_duo);
  assert(left_mode.handoff_incumbent == 0);
  assert(observe_protection(observe_protection({}, first_solo), still_duo).handoff_incumbent == 0);

  first_solo.observe_handoff = false;
  const auto in_manual = observe_protection({}, first_solo);
  assert(in_manual.applied_solo_owner == 0);
  const auto manual_duo = observe_protection(in_manual, still_duo);
  assert(manual_duo.handoff_incumbent == 0);
  still_duo.observe_handoff = true;
  assert(observe_protection(manual_duo, still_duo).handoff_incumbent == 0);
  assert(observe_protection(in_manual, still_duo).handoff_incumbent == 0);
  assert(observe_protection(left_mode, still_duo).handoff_incumbent == 0);
}

void test_timing_and_matrix() {
  auto state = observe_protection({}, {UINT32_MAX - 4U, true, false, false, 3, 0});
  state = observe_protection(state, {UINT32_MAX - 2U, false, false, false, 3, 0});
  assert(tail_active(state.hp1_defrost, 6U, 10U) && !tail_active(state.hp1_defrost, 7U, 10U));
  const uint32_t expired_ms = UINT32_MAX - 2U + kDefrostHoldMs;
  state = observe_protection(state, {expired_ms, false, false, false, 3, 0});
  assert(!state.hp1_defrost.armed);
  state = observe_protection(state, {expired_ms - 1U, false, false, false, 3, 0});
  assert(!tail_active(state.hp1_defrost, expired_ms - 1U, kDefrostHoldMs));
  state = observe_protection({}, {10U, false, false, false, 3, 0});
  state = observe_protection(state, {20U, false, false, true, 3, 3});
  assert(topology_hold_active(state, 20U + kTopologyHoldMs - 1U, kTopologyHoldMs));
  state = observe_protection(state, {20U + kTopologyHoldMs, false, false, false, 3, 3});
  assert(!state.topology_hold_armed);
  state = observe_protection(state, {19U + kTopologyHoldMs, false, false, false, 3, 3});
  assert(!topology_hold_active(state, 19U + kTopologyHoldMs, kTopologyHoldMs));
  state = observe_protection({}, {20U, false, false, true, 3, 3});
  state = observe_protection(state, {21U, false, false, false, 3, 3});
  assert(tail_active(state.oil_return, 25U, 5U));
  for (bool duo : {false, true})
    for (float demand_w : {0.0f, 0.1f, 2162.7f, 2187.0f, 7000.0f})
      for (int previous : {-1, 0, 3, 11})
        for (int stops = 0; stops < 4; ++stops)
          for (float cap : {0.0f, 299.0f, 300.0f, 10000.0f}) {
            auto in = input(duo);
            in.requested_w = demand_w;
            in.hp1.candidate = {previous, true, (stops & 1) != 0, true};
            in.hp2.candidate = {previous, true, (stops & 2) != 0, true};
            auto cfg = tuning();
            cfg.soft_limit_w = cfg.peak_limit_w = cap;
            expect_safe(decide_dispatch(in, cfg, {}), in, cfg);
          }
}
void test_extension_uses_only_active_units() {
  for (bool first_running : {false, true}) {
    auto in = input(true);
    auto& running = first_running ? in.hp1 : in.hp2;
    auto& idle = first_running ? in.hp2 : in.hp1;
    running.candidate.previous_applied_level = 3;
    running.stop_inhibited = true;
    running.levels[1].allowed = running.levels[2].allowed = false;
    auto minimum = minimum_active_candidate(in, tuning());
    assert(minimum.valid && minimum.thermal_w == 3000);
    assert((first_running ? minimum.hp1_level : minimum.hp2_level) == 3);
    assert((first_running ? minimum.hp2_level : minimum.hp1_level) == 0);
    idle.candidate.minimum_off_ready = false;
    assert(minimum_active_candidate(in, tuning()).thermal_w == 3000);
    running.stop_inhibited = false;
    assert(minimum_active_candidate(in, tuning()).thermal_w == 3000);
    running.levels[3].allowed = false;
    assert(minimum_active_candidate(in, tuning()).thermal_w == 4000);
    running.candidate.must_stop = true;
    assert(!minimum_active_candidate(in, tuning()).valid);
  }
  auto in = input(true);
  assert(!minimum_active_candidate(in, tuning()).valid);
  in.hp1.candidate.previous_applied_level = in.hp2.candidate.previous_applied_level = 3;
  in.hp1.levels[1].allowed = in.hp1.levels[2].allowed = false;
  in.hp1.stop_inhibited = in.hp2.stop_inhibited = true;
  assert(minimum_active_candidate(in, tuning()).thermal_w == 4000);
  in.hp1.stop_inhibited = false;
  assert(minimum_active_candidate(in, tuning()).thermal_w == 1000);
  in.hp2.stop_inhibited = false;
  in.hp1.candidate.link_suspect = true;
  assert(minimum_active_candidate(in, tuning()).thermal_w == 4000);
  in.hp1.candidate.must_stop = true;
  assert(minimum_active_candidate(in, tuning()).thermal_w == 1000);
  in.hp1.candidate.must_stop = in.hp1.candidate.link_suspect = false;
  in.hp2.stop_inhibited = true;
  in.hp1.stop_inhibited = true;
  in.pair_power = [](const void*, int first, int second) -> std::array<float, 2> {
    return {1000.0f * first + 800.0f * second, 100.0f * (first + second)};
  };
  assert(minimum_active_candidate(in, tuning()).thermal_w == 3800);
  assert(!minimum_active_candidate(in, {200, 300}).valid);
}
void test_performance_supply_fallback() {
  using oq_power_house_dispatch::PerformanceSupplyRoute;
  using oq_power_house_dispatch::select_performance_supply;

  // The shared system supply stays authoritative whenever it is valid.
  auto selected = select_performance_supply({30.0f, 31.0f, 32.0f, true, false});
  assert(selected.valid && selected.route == PerformanceSupplyRoute::SYSTEM && selected.supply_c == 30.0f);

  // Issue #713: if only HP1 can serve, its own fresh outlet may be used for
  // Power House performance estimation without changing the shared safety signal.
  selected = select_performance_supply({NAN, 31.0f, NAN, true, false});
  assert(selected.valid && selected.route == PerformanceSupplyRoute::HP1_OUTLET && selected.supply_c == 31.0f);

  // Mirror path for the one remaining HP2 candidate.
  selected = select_performance_supply({NAN, NAN, 32.0f, false, true});
  assert(selected.valid && selected.route == PerformanceSupplyRoute::HP2_OUTLET && selected.supply_c == 32.0f);

  // Never substitute an outlet when both HPs are serveable; normal Duo
  // optimization requires the shared system-supply measurement.
  selected = select_performance_supply({NAN, 31.0f, 32.0f, true, true});
  assert(!selected.valid && selected.route == PerformanceSupplyRoute::NONE && isnan(selected.supply_c));

  // Missing/stale/non-finite outlet data remains fail-closed for the model.
  assert(!select_performance_supply({NAN, NAN, NAN, true, false}).valid);
  assert(!select_performance_supply({NAN, 31.0f, 32.0f, false, false}).valid);
}

void test_single_and_failures() {
  auto cfg = tuning();
  auto in = input(true);
  in.performance_valid = false;
  in.hp1.candidate.previous_applied_level = 4;
  in.hp2.candidate.previous_applied_level = 3;
  auto out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 4 && out.hp2_level == 3 && out.reason == Reason::FALLBACK_DUO && !out.output_valid);
  assert(isnan(out.capacity_w) && isnan(out.deficit_w) && !out.saturated);
  in.hp2.candidate.previous_applied_level = 0;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 4 && out.hp2_level == 0 && out.reason == Reason::FALLBACK_HP1);
  in.hp1.candidate.must_stop = true;
  assert(decide_dispatch(in, cfg, {}).reason == Reason::FALLBACK_IDLE);
  in.hp2.candidate = {};
  for (int previous : {-1, 21, 99}) {
    in.hp1.candidate = {previous, true, false, false};
    assert(decide_dispatch(in, cfg, {}).reason == Reason::FALLBACK_IDLE);
  }
  in.requested_w = NAN;
  in.performance_valid = true;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 0 && out.hp2_level == 0 && !out.output_valid);
  in.requested_w = 0.0f;
  in.performance_valid = false;
  assert(!decide_dispatch(in, cfg, {}).output_valid);
  in = input(true);
  in.hp1.candidate = {21, false, false, true};
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 0 && out.hp2_level > 0);
  in = input(true);
  in.hp1.candidate.minimum_off_ready = false;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 0 && out.hp2_level > 0);
  in.hp2.candidate.minimum_off_ready = false;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 0 && out.hp2_level == 0 && out.reason == Reason::NO_CANDIDATE);
  cfg = tuning();
  in = input();
  assert(decide_dispatch(in, cfg, {}).hp1_level == 3);
  in.requested_w = 2500;
  in.hp1.candidate.previous_applied_level = 3;
  assert(decide_dispatch(in, cfg, {}).hp1_level == 3);
  in = input();
  cfg.soft_limit_w = cfg.peak_limit_w = 300;
  assert(decide_dispatch(in, cfg, {}).hp1_level == 3);
  cfg.soft_limit_w = cfg.peak_limit_w = 299;
  assert(decide_dispatch(in, cfg, {}).hp1_level <= 2);
  const float bad[] = {NAN, INFINITY, -INFINITY, -1.0f};
  for (float value : bad)
    for (int fault = 0; fault < 5; ++fault) {
      in = input();
      cfg = tuning();
      if (fault == 0) in.requested_w = value;
      if (fault == 1) cfg.soft_limit_w = value;
      if (fault == 2) cfg.peak_limit_w = value;
      for (int level = 1; level <= kMaxLevel && fault >= 3; ++level)
        (fault == 3 ? in.hp1.levels[level].thermal_w : in.hp1.levels[level].electrical_w) = value;
      const auto failed = decide_dispatch(in, cfg, {});
      expect_safe(failed, in, cfg);
      assert(failed.hp1_level == 0 && failed.hp2_level == 0 && !failed.output_valid);
    }
  in = input();
  for (int level = 4; level <= kMaxLevel; ++level) in.hp1.levels[level].electrical_valid = false;
  out = decide_dispatch(in, tuning(), {});
  assert(out.hp1_level == 3 && out.capacity_w == 3000 && out.output_valid);
  in = input(true);
  cfg = tuning();
  cfg.soft_limit_w = cfg.peak_limit_w = FLT_MAX;
  in.hp1.levels[1].electrical_w = in.hp2.levels[1].electrical_w = FLT_MAX;
  assert(!make_candidate(in, cfg, 1, 1, 1000.0f).valid);
  for (auto* selected : {&in.hp1, &in.hp2})
    for (int level = 1; level <= kMaxLevel; ++level) selected->levels[level].thermal_w = FLT_MAX;
  out = decide_dispatch(in, cfg, {});
  assert(isfinite(out.capacity_w));
}
constexpr uint32_t kMinuteMs = 60000U;
constexpr oq_power_house::DemandTuning kHouseDemandTuning{0.5f, 1000.0f, 0.1f, 0.3f, 8.0f, 3.0f, NAN};

DispatchDecision apply_dispatch_tick(DispatchInput& in, const DispatchTuning& cfg, DispatchState& state) {
  state = observe_protection(state, {in.now_ms, in.hp1.valve_defrost, in.hp2.valve_defrost, false,
                                     in.hp1.candidate.previous_applied_level, in.hp2.candidate.previous_applied_level});
  const auto out = decide_dispatch(in, cfg, state);
  expect_safe(out, in, cfg);
  assert(out.output_valid);
  // Normal operation: the requested levels are applied before the next tick.
  in.hp1.candidate.previous_applied_level = out.hp1_level;
  in.hp2.candidate.previous_applied_level = out.hp2_level;
  return out;
}

DispatchDecision apply_dispatch_tick(DispatchInput& in, const DispatchTuning& cfg, DispatchState& state,
                                     int requested_w) {
  in.requested_w = static_cast<float>(requested_w);
  return apply_dispatch_tick(in, cfg, state);
}

void test_duo_daily_demand_profile() {
  struct DemandPeriod {
    int minutes;
    int requested_w;
    int active_pumps;
  };
  // One pump can deliver 10 kW in this fixture.
  const DemandPeriod day[] = {
      // Overnight standby and morning warm-up.
      {360, 0, 0},
      {30, 3000, 1},
      {30, 6000, 1},
      {20, 10000, 1},
      // Fluctuations while heating with one pump.
      {4, 10475, 1},
      {4, 10700, 1},
      {4, 10550, 1},
      // Both pumps cover the higher demand.
      {30, 11000, 2},
      {180, 14000, 2},
      {60, 11000, 2},
      // The same fluctuations while heating with two pumps.
      {4, 10475, 2},
      {4, 10700, 2},
      {4, 10550, 2},
      // One pump covers the declining demand before standby.
      {120, 9000, 1},
      {180, 4000, 1},
      {120, 2000, 1},
      {286, 0, 0},
  };
  auto in = input(true);
  in.now_ms = 0;
  const auto cfg = tuning();
  DispatchState state;
  for (const auto& period : day) {
    for (int minute = 0; minute < period.minutes; ++minute) {
      in.now_ms += kMinuteMs;
      const auto out = apply_dispatch_tick(in, cfg, state, period.requested_w);
      assert(topology(out.hp1_level, out.hp2_level) == period.active_pumps);
      assert(fabsf(out.expected_w - in.requested_w) <= 1000.0f);
    }
  }
}

void test_runtime_lead_changes_between_heating_cycles() {
  const auto cfg = tuning();
  for (bool hp1_starts_first : {true, false}) {
    auto in = input(true);
    DispatchState state;
    in.lead_hp1 = hp1_starts_first;
    const int first_owner = hp1_starts_first ? 1 : 2;
    const int next_owner = hp1_starts_first ? 2 : 1;
    const auto first_cycle = apply_dispatch_tick(in, cfg, state, 3000);
    assert(first_cycle.owner_hp == first_owner);

    // The other pump is now preferred by runtime, while this cycle is still active.
    in.now_ms += 30 * kMinuteMs;
    in.lead_hp1 = !hp1_starts_first;
    const auto running = apply_dispatch_tick(in, cfg, state, 4000);
    assert(running.owner_hp == first_owner && running.expected_w == 4000.0f);

    in.now_ms += 30 * kMinuteMs;
    const auto standby = apply_dispatch_tick(in, cfg, state, 0);
    assert(standby.expected_w == 0.0f);
    in.now_ms += 30 * kMinuteMs;
    const auto next_cycle = apply_dispatch_tick(in, cfg, state, 3000);
    assert(next_cycle.owner_hp == next_owner);
  }
}

void test_duo_waits_for_minimum_off_after_demand_rebound() {
  constexpr uint32_t minimum_off_ms = 4 * kMinuteMs;
  auto in = input(true);
  const auto cfg = tuning();
  DispatchState state;
  const auto both = apply_dispatch_tick(in, cfg, state, 14000);
  assert(both.hp1_level > 0 && both.hp2_level > 0);

  in.now_ms += 20 * kMinuteMs;
  const auto single = apply_dispatch_tick(in, cfg, state, 9000);
  assert(single.owner_hp == 1);
  const uint32_t hp2_stopped_ms = in.now_ms;

  // The demand rises again before HP2 has been off long enough to restart.
  in.now_ms = hp2_stopped_ms + kMinuteMs;
  in.hp2.candidate.minimum_off_ready = oq_hp_candidate::minimum_off_ready(in.now_ms, hp2_stopped_ms, minimum_off_ms,
                                                                          in.hp2.candidate.previous_applied_level);
  const auto waiting = apply_dispatch_tick(in, cfg, state, 14000);
  assert(waiting.owner_hp == 1 && waiting.expected_w == 10000.0f);

  in.now_ms = hp2_stopped_ms + 5 * kMinuteMs;
  in.hp2.candidate.minimum_off_ready = oq_hp_candidate::minimum_off_ready(in.now_ms, hp2_stopped_ms, minimum_off_ms,
                                                                          in.hp2.candidate.previous_applied_level);
  const auto resumed = apply_dispatch_tick(in, cfg, state, 14000);
  assert(resumed.hp1_level > 0 && resumed.hp2_level > 0 && resumed.expected_w == 14000.0f);
}

void test_duo_heat_deficit_under_electrical_limit() {
  auto in = input(true);
  auto cfg = tuning();
  DispatchState state;
  const auto unrestricted = apply_dispatch_tick(in, cfg, state, 14000);
  assert(unrestricted.expected_w == 14000.0f);
  assert(unrestricted.deficit_w == 0.0f && !unrestricted.saturated);

  in.now_ms += 30 * kMinuteMs;
  cfg.soft_limit_w = cfg.peak_limit_w = 1200.0f;
  const auto limited = apply_dispatch_tick(in, cfg, state, 14000);
  assert(limited.capacity_w == 12000.0f && limited.expected_w == 12000.0f);
  assert(limited.deficit_w == 2000.0f && limited.saturated);

  in.now_ms += 30 * kMinuteMs;
  const auto lower_demand = apply_dispatch_tick(in, cfg, state, 12000);
  assert(lower_demand.capacity_w == 12000.0f && lower_demand.expected_w == 12000.0f);
  assert(lower_demand.deficit_w == 0.0f && !lower_demand.saturated);
}

void test_weather_drives_single_and_duo_dispatch() {
  struct WeatherStep {
    float outside_c;
    float requested_w;
    float single_deficit_w;
    int duo_active_pumps;
  };
  const WeatherStep weather[] = {
      {15.0f, 0.0f, 0.0f, 0},   {5.0f, 6000.0f, 0.0f, 1}, {-5.0f, 12000.0f, 2000.0f, 2},
      {0.0f, 9000.0f, 0.0f, 1}, {15.0f, 0.0f, 0.0f, 0},
  };
  const auto cfg = tuning();
  for (bool duo : {false, true}) {
    auto in = input(duo);
    DispatchState dispatch_state;
    oq_power_house::DemandState demand_state;
    oq_power_house::DemandInput demand_input{0, 15.0f, -10.0f, 15.0f, 15000.0f, 20.0f, 20.0f, NAN, 1.0f, false};
    for (const auto& step : weather) {
      // Leave enough simulated time between readings for the demand to settle.
      demand_input.now_ms += 6 * 60 * kMinuteMs;
      demand_input.outside_c = step.outside_c;
      const auto demand = oq_power_house::decide_demand(demand_input, kHouseDemandTuning, demand_state);
      assert(demand.valid && fabsf(demand.requested_w - step.requested_w) < 1.0f);
      demand_state = demand.next;
      in.now_ms = demand_input.now_ms;
      in.requested_w = demand.requested_w;

      const float deficit_w = duo ? 0.0f : step.single_deficit_w;
      const auto out = apply_dispatch_tick(in, cfg, dispatch_state);
      assert(out.capacity_w == (duo ? 20000.0f : 10000.0f));
      assert(fabsf(out.deficit_w - deficit_w) < 1.0f && out.saturated == (deficit_w > 0.0f));
      assert(fabsf(out.expected_w - (step.requested_w - deficit_w)) < 1.0f);
      if (duo) assert(topology(out.hp1_level, out.hp2_level) == step.duo_active_pumps);
    }
  }
}

void test_duo_recovers_after_water_temperature_limit() {
  struct WaterLimitStep {
    int minutes;
    float water_limit_factor;
    float min_requested_w;
    float max_requested_w;
    int active_pumps;
  };
  const WaterLimitStep heating[] = {
      {1, 1.0f, 11999.0f, 12001.0f, 2},
      {1, 0.5f, 5999.0f, 6001.0f, 1},
      // Heat demand ramps back up after the limit clears.
      {1, 1.0f, 6000.0f, 10000.0f, 1},
      {10, 1.0f, 11999.0f, 12001.0f, 2},
  };
  auto in = input(true);
  const auto cfg = tuning();
  DispatchState dispatch_state;
  oq_power_house::DemandState demand_state;
  oq_power_house::DemandInput demand_input{0, -5.0f, -10.0f, 15.0f, 15000.0f, 20.0f, 20.0f, NAN, 1.0f, false};
  for (const auto& step : heating) {
    demand_input.now_ms += step.minutes * kMinuteMs;
    demand_input.water_limit_factor = step.water_limit_factor;
    const auto demand = oq_power_house::decide_demand(demand_input, kHouseDemandTuning, demand_state);
    assert(demand.valid && demand.requested_w > step.min_requested_w && demand.requested_w < step.max_requested_w);
    demand_state = demand.next;
    in.now_ms = demand_input.now_ms;
    in.requested_w = demand.requested_w;

    const auto out = apply_dispatch_tick(in, cfg, dispatch_state);
    assert(topology(out.hp1_level, out.hp2_level) == step.active_pumps);
    assert(fabsf(out.expected_w - demand.requested_w) <= 1000.0f);
  }
}

void test_duo_switches_for_meaningful_power_savings() {
  struct LoadCase {
    int applied_level;
    int active_pumps;
    float electrical_w;
    Reason reason;
  };
  const LoadCase cases[] = {
      {5, 1, 660.0f, Reason::HOLD_ACTIVE},
      {6, 2, 680.0f, Reason::LESS_POWER},
  };
  const auto cfg = tuning();
  for (const auto& load : cases) {
    auto in = input(true);
    in.hp1.candidate.previous_applied_level = load.applied_level;
    // Fixed running power plus a rising cost at higher compressor levels.
    // Splitting the same load saves 80 W at 5 kW and 200 W at 6 kW.
    for (auto* pump : {&in.hp1, &in.hp2})
      for (int level = 1; level <= kMaxLevel; ++level)
        pump->levels[level].electrical_w = 160.0f + 20.0f * level * level;

    DispatchState state;
    const auto out = apply_dispatch_tick(in, cfg, state, load.applied_level * 1000);
    assert(out.expected_w == in.requested_w && !out.saturated);
    assert(topology(out.hp1_level, out.hp2_level) == load.active_pumps && out.reason == load.reason);
    assert(in.hp1.levels[out.hp1_level].electrical_w + in.hp2.levels[out.hp2_level].electrical_w == load.electrical_w);
  }
}

void test_defrost_holds_single_owner_until_recovery_tail_ends() {
  auto in = input(true);
  const auto cfg = tuning();
  DispatchState state;
  constexpr int requested_w = 4000;
  for (int level = 1; level <= kMaxLevel; ++level) {
    in.hp1.levels[level].electrical_w = 350.0f * level;
    in.hp2.levels[level].electrical_w = 300.0f * level;
  }
  // HP1 starts heating while HP2 is still in its minimum off-time.
  in.hp2.candidate.minimum_off_ready = false;
  const auto heating = apply_dispatch_tick(in, cfg, state, requested_w);
  assert(heating.owner_hp == 1 && heating.expected_w == requested_w);

  in.now_ms += 5 * kMinuteMs;
  in.hp2.candidate.minimum_off_ready = true;
  in.hp1.defrost = in.hp1.valve_defrost = true;
  const auto heating_levels = in.hp1.levels;
  for (auto& level : in.hp1.levels) level.thermal_w *= 0.55f;
  const auto defrosting = apply_dispatch_tick(in, cfg, state, requested_w);
  assert(defrosting.owner_hp == 1 && defrosting.reason == Reason::DEFROST_HOLD);

  in.now_ms += 5 * kMinuteMs;
  in.hp1.defrost = in.hp1.valve_defrost = false;
  in.hp1.levels = heating_levels;
  const auto defrost_ended = apply_dispatch_tick(in, cfg, state, requested_w);
  assert(defrost_ended.owner_hp == 1 && defrost_ended.reason == Reason::DEFROST_HOLD);

  in.now_ms += kMinuteMs;
  const auto recovering = apply_dispatch_tick(in, cfg, state, requested_w);
  assert(recovering.owner_hp == 1 && recovering.reason == Reason::DEFROST_HOLD);

  in.now_ms += 4 * kMinuteMs;
  const auto released = apply_dispatch_tick(in, cfg, state, requested_w);
  assert(released.owner_hp == 2 && released.reason == Reason::LESS_POWER && released.expected_w == requested_w);
}

void test_mild_weather_run_extension_drives_compressor_requests() {
  namespace extension = oq_power_house_run_extension;
  struct Step {
    float room_c;
    float house_requested_w;
    extension::Phase phase;
    float expected_w;
  };
  const Step steps[] = {
      {20.8f, 2000.0f, extension::Phase::RUNNING, 2000.0f},
      {21.1f, 200.0f, extension::Phase::EXTENDING, 1000.0f},
      {21.6f, 500.0f, extension::Phase::COMFORT_STOP, 0.0f},
      {21.4f, 500.0f, extension::Phase::WAIT_WARM_RESTART, 0.0f},
      {21.4f, 500.0f, extension::Phase::WAIT_WARM_RESTART, 0.0f},
      {21.2f, 500.0f, extension::Phase::WARM_RESTART, 1000.0f},
  };
  auto in = input(true);
  in.hp1.candidate.previous_applied_level = 2;
  const auto cfg = tuning();
  DispatchState dispatch_state;
  extension::State extension_state;
  for (const auto& step : steps) {
    in.now_ms += 10 * kMinuteMs;
    const bool heating = in.hp1.candidate.previous_applied_level > 0;
    const extension::Input extension_input{
        heating, heating, true, true, step.room_c, 21.0f, step.house_requested_w, 1000.0f, 1, 1.0f, true,
    };
    const auto decision = extension::evaluate(extension_input, {}, extension_state);
    extension_state = decision.next;
    assert(extension_state.phase == step.phase);
    in.requested_w = extension::apply_to_request(decision, step.house_requested_w);
    const auto out = apply_dispatch_tick(in, cfg, dispatch_state);
    assert(out.expected_w == step.expected_w && out.hp2_level == 0);
    assert((out.hp1_level > 0) == (step.expected_w > 0.0f));
    assert(extension::compute_house_deficit_w(step.house_requested_w, out.capacity_w, out.output_valid,
                                              out.deficit_w) == 0.0f);
  }
}

void test_run_extension_never_upshifts_from_hydronic_correction() {
  namespace extension = oq_power_house_run_extension;
  auto in = input();
  in.hp1.candidate.previous_applied_level = 1;
  in.hp1.levels[1].allowed = false;
  in.hp1.levels[2].thermal_w = 2300.0f;
  auto cfg = tuning();
  const auto minimum = run_extension_minimum(in, cfg, 100.0f, nullptr);
  assert(minimum.thermal_w == 2300.0f && minimum.comfort_level == 2);

  extension::Input extension_input;
  extension_input.cycle_active = true;
  extension_input.actual_heating_active = true;
  extension_input.inputs_valid = true;
  extension_input.heating_allowed = true;
  extension_input.room_c = 20.0f;
  extension_input.setpoint_c = 21.0f;
  extension_input.base_requested_w = 100.0f;
  extension_input.minimum_viable_w = minimum.thermal_w;
  extension_input.minimum_viable_level = minimum.comfort_level;
  extension_input.water_limit_factor = 1.0f;
  extension::State extension_state;
  extension_state.phase = extension::Phase::RUNNING;
  extension_state.cycle_armed = true;
  extension_state.last_setpoint_c = extension_input.setpoint_c;
  const auto decision = extension::evaluate(extension_input, {}, extension_state);
  assert(decision.next.phase == extension::Phase::EXTENDING && decision.floor_active);

  in.requested_w = extension::apply_to_request(decision, extension_input.base_requested_w);
  const float corrected_scale = eligible_thermal_selection_scale(0.8f, false);
  assert(corrected_scale == 0.8f);
  const auto baseline = decide_dispatch(in, cfg, {});
  const auto corrected = decide_dispatch(in, cfg, {}, nullptr, {}, nullptr, corrected_scale);
  assert(baseline.hp1_level == 2 && corrected.hp1_level == 3);

  const auto select_during_cycle = [&](const extension::State& state) {
    auto result = decide_dispatch(in, cfg, {}, nullptr, {}, nullptr, corrected_scale);
    if (state.cycle_armed) result = limit_run_extension_correction_upshift(result, baseline, corrected_scale);
    return result;
  };
  extension::State running_state;
  running_state.phase = extension::Phase::RUNNING;
  running_state.cycle_armed = true;
  const auto running = select_during_cycle(running_state);
  assert(running.hp1_level == 2 && fabsf(running.expected_w - baseline.expected_w * corrected_scale) < 0.01f);
  assert(running.capacity_w == corrected.capacity_w && running.deficit_w == corrected.deficit_w);

  const auto extending = select_during_cycle(decision.next);
  assert(decision.next.phase == extension::Phase::EXTENDING && decision.next.cycle_armed);
  assert(extending.hp1_level == 2 && extending.capacity_w == corrected.capacity_w &&
         extending.deficit_w == corrected.deficit_w);

  extension::State normal_state;
  normal_state.phase = extension::Phase::RUNNING;
  const auto ordinary = select_during_cycle(normal_state);
  assert(ordinary.hp1_level == 3 && ordinary.expected_w == corrected.expected_w);

  extension::Input disabled_extension_input = extension_input;
  disabled_extension_input.enabled = false;
  disabled_extension_input.base_requested_w = 2400.0f;
  const auto disabled_decision = extension::evaluate(disabled_extension_input, {}, extension_state);
  assert(disabled_decision.next.phase == extension::Phase::INACTIVE && !disabled_decision.floor_active);

  auto disabled_dispatch_input = input();
  disabled_dispatch_input.requested_w =
      extension::apply_to_request(disabled_decision, disabled_extension_input.base_requested_w);
  const auto disabled_baseline = decide_dispatch(disabled_dispatch_input, cfg, {});
  const auto disabled_corrected =
      decide_dispatch(disabled_dispatch_input, cfg, {}, nullptr, {}, nullptr, corrected_scale);
  assert(disabled_baseline.hp1_level == 2 && disabled_corrected.hp1_level == 3);
}

void test_oil_return_tail_disables_hydronic_selection_until_expiry() {
  auto in = input();
  in.requested_w = 2400.0f;
  const auto cfg = tuning();
  DispatchState state = observe_protection({}, {1000U, false, false, true, 0, 0});
  assert(tail_active(state.oil_return, 1000U, kOilReturnHoldMs));
  assert(eligible_thermal_selection_scale(0.8f, true) == 1.0f);

  state = observe_protection(state, {2000U, false, false, false, 0, 0});
  const uint32_t tail_expiry_ms = 2000U + kOilReturnHoldMs;
  assert(tail_active(state.oil_return, tail_expiry_ms - 1U, kOilReturnHoldMs));
  const float tail_scale =
      eligible_thermal_selection_scale(0.8f, tail_active(state.oil_return, tail_expiry_ms - 1U, kOilReturnHoldMs));
  const auto during_tail = decide_dispatch(in, cfg, state, nullptr, {}, nullptr, tail_scale);
  assert(tail_scale == 1.0f && during_tail.hp1_level == 2 && during_tail.expected_w == 2000.0f &&
         during_tail.capacity_w == 10000.0f);

  state = observe_protection(state, {tail_expiry_ms, false, false, false, 0, 0});
  assert(!tail_active(state.oil_return, tail_expiry_ms, kOilReturnHoldMs));
  const float after_tail_scale =
      eligible_thermal_selection_scale(0.8f, tail_active(state.oil_return, tail_expiry_ms, kOilReturnHoldMs));
  const auto after_tail = decide_dispatch(in, cfg, state, nullptr, {}, nullptr, after_tail_scale);
  assert(after_tail_scale == 0.8f && after_tail.hp1_level == 3 && after_tail.expected_w == 2400.0f &&
         after_tail.capacity_w == 8000.0f);
  assert(in.requested_w == 2400.0f);
}

void test_cold_weather_boiler_assist_tracks_remaining_demand() {
  auto in = input(false);
  const auto cfg = tuning();
  DispatchState state;
  oq_boiler_dispatch::Inputs boiler;
  boiler.rated_boiler_power_w = 10000.0f;
  boiler.strategy = boiler.strategy_output_source = 3;
  boiler.maximum_water_temperature_c = 60.0f;
  boiler.boiler_inlet_c = 30.0f;
  boiler.flow_lph = 720.0f;
  boiler.heat_request = true;

  for (const int requested_w : {9000, 14000, 9000}) {
    in.now_ms += 30 * kMinuteMs;
    const auto hp = apply_dispatch_tick(in, cfg, state, requested_w);
    const float house_deficit_w = oq_power_house_run_extension::compute_house_deficit_w(in.requested_w, hp.capacity_w,
                                                                                        hp.output_valid, hp.deficit_w);
    const auto assist = oq_boiler::power_house_assist(house_deficit_w, 3000.0f, 1000.0f);
    const bool needs_boiler = requested_w == 14000;
    assert(assist.need_on == needs_boiler && assist.okay_off != needs_boiler);
    boiler.now_ms = boiler.strategy_updated_ms = in.now_ms;
    boiler.strategy_output_valid = hp.output_valid;
    boiler.strategy_requested_power_w = in.requested_w;
    boiler.hp_expected_power_w = hp.expected_w;
    if (boiler.control_mode == 3 && assist.okay_off) {
      // The boiler demand ends even while the supervisor still holds CM3.
      const auto recovering = oq_boiler_dispatch::dispatch(boiler);
      assert(recovering.valid && !recovering.heat_request && recovering.requested_power_w == 0.0f);
    }
    // Observe the boiler after the supervisor has confirmed promotion or demotion.
    boiler.control_mode = assist.need_on ? 3 : 2;
    const auto command = oq_boiler_dispatch::dispatch(boiler);
    assert(command.valid && command.heat_request == needs_boiler);
    if (needs_boiler) {
      assert(command.source == oq_boiler::COMMAND_SOURCE_POWER_HOUSE);
      assert(command.requested_power_w == 4000.0f && command.target_temperature_c > boiler.boiler_inlet_c);
    }
  }
}

struct V15FieldFrequency {
  oq_odu::Variant performance_variant(bool) const { return oq_odu::Variant::V1_5; }
  int automatic_frequency_hz(bool, int, int level) const {
    const auto& reference_hz = oq_odu::V1_HEATING_DEMAND_REFERENCE_HZ;
    return level >= 0 && level < static_cast<int>(reference_hz.size()) ? reference_hz[level] : -1;
  }
};

void test_duo_replays_1203_field_vector() {
  using oq_water_performance::CandidateModel;
  const CandidateModel model{V15FieldFrequency{}, 3.9f, 31.67f, 793.512f, {36.4f, 36.4f}, true, false};
  assert(!model.unit(true, 11).valid() && !model.unit(false, 20).valid());
  auto in = input(true);
  in.now_ms = 900000;
  in.requested_w = 3993;
  in.hp1.candidate = {2, true, false, false, true};
  in.hp2.candidate = {1, true, false, false, true};
  in.pair_power = CandidateModel::dispatch;
  in.pair_context = &model;
  for (bool first : {true, false}) {
    auto& unit = first ? in.hp1 : in.hp2;
    for (int level = 1; level <= 10; ++level) {
      const auto p = model.unit(first, level);
      unit.levels[level] = {
          true,           p.valid(),
          p.valid(),      p.thermal_w,
          p.electrical_w, static_cast<uint8_t>(V15FieldFrequency{}.automatic_frequency_hz(first, 2, level))};
    }
  }

  DispatchTuning limits{3400, 3650};
  const auto initial = decide_dispatch(in, limits, {}, CandidateModel::confirmed_power);
  assert(initial.hp1_level == 6 && initial.hp2_level == 0);

  in.hp2.candidate.must_stop = true;
  const auto stopped = decide_dispatch(in, limits, {}, CandidateModel::confirmed_power);
  assert(stopped.hp1_level == 6 && stopped.hp2_level == 0);
}

void test_duo_holds_and_boost() {
  auto in = input(true);
  auto cfg = tuning();
  in.lead_hp1 = false;
  auto out = decide_dispatch(in, cfg, {});
  assert(out.hp2_level == 3 && out.reason == Reason::RUNTIME_LEAD);
  in.hp2.candidate.available_for_start = false;
  assert(decide_dispatch(in, cfg, {}).hp1_level > 0);

  // Exact #713 dispatch boundary: once performance input is valid, an HP2
  // must-stop condition must still leave HP1 as a valid single-HP candidate.
  in = input(true);
  in.hp2.candidate.must_stop = true;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level > 0 && out.hp2_level == 0 && out.owner_hp == 1);
  in = input(true);
  in.hp1.candidate.previous_applied_level = 3;
  for (int level = 1; level <= kMaxLevel; ++level) {
    in.hp1.levels[level].electrical_w = 500.0f * level;
    in.hp2.levels[level].electrical_w = 100.0f * level;
  }
  out = decide_dispatch(in, cfg, {});
  assert(out.hp2_level == 3 && out.reason == Reason::LESS_POWER);
  out = decide_dispatch(in, cfg, observe_protection({}, {10, true, false, false, 3, 0}));
  assert(out.hp1_level == 3 && out.reason == Reason::DEFROST_HOLD);
  out = decide_dispatch(in, cfg, observe_protection({}, {10, false, false, true, 3, 0}));
  assert(out.hp1_level == 3 && out.reason == Reason::OIL_RETURN_HOLD);
  in.hp1.candidate.link_suspect = true;
  out = decide_dispatch(in, cfg, {});
  assert(out.hp1_level == 3 && out.hp2_level == 0 && out.reason == Reason::KEEP_CURRENT);
  in.hp1.candidate.must_stop = true;
  expect_safe(decide_dispatch(in, cfg, {}), in, cfg);
  in = input(true);
  cfg = tuning();
  in.hp2.candidate.available_for_start = false;
  for (int level = 1; level <= kMaxLevel; ++level) in.hp1.levels[level].allowed = false;
  in.hp1.levels[1] = {true, true, true, 1000, 300};
  in.hp1.levels[2] = {true, true, true, 1140, 200};
  in.hp1.levels[3] = {true, true, true, 1280, 100};
  assert(select_candidate_level({in, 1000.0f, 1.0f}, cfg, 1, 150.0f).hp1_level == 2);
  in = input(true);
  in.hp1.defrost = true;
  assert(decide_dispatch(in, cfg, {}).owner_hp == 1);
  cfg = tuning();
  cfg.soft_limit_w = cfg.peak_limit_w = 1000;
  in = input(true);
  in.requested_w = 7000;
  in.hp1.valve_defrost = true;
  for (auto* selected : {&in.hp1, &in.hp2})
    for (int level = 1; level <= kMaxLevel; ++level)
      selected->levels[level] =
          level <= 3 ? LevelEstimate{true, true, true, 2000.0f * level, level == 3 ? 500.0f : 50.0f * (level + 1)}
                     : LevelEstimate{};
  out = decide_dispatch(in, cfg, {});
  assert(out.reason == Reason::DEFROST_BOOST && out.hp1_level + out.hp2_level == 4);
  expect_safe(out, in, cfg);
  const auto neutral_scale_boost = decide_dispatch(in, cfg, {}, nullptr, {}, nullptr, 1.0f);
  assert(neutral_scale_boost.reason == out.reason && neutral_scale_boost.hp1_level == out.hp1_level &&
         neutral_scale_boost.hp2_level == out.hp2_level);
  cfg.defrost_boost_min_w = in.requested_w;
  assert(decide_dispatch(in, cfg, {}).reason == Reason::DEFROST_BOOST);
  cfg.defrost_boost_min_w = std::nextafter(in.requested_w, INFINITY);
  assert(decide_dispatch(in, cfg, {}).reason != Reason::DEFROST_BOOST);
  cfg.defrost_boost_min_w = NAN;
  assert(decide_dispatch(in, cfg, {}).reason != Reason::DEFROST_BOOST);
  cfg.defrost_boost_min_w = tuning().defrost_boost_min_w;
  cfg.soft_limit_w = cfg.peak_limit_w = 550;
  out = decide_dispatch(in, cfg, {});
  assert(out.reason != Reason::DEFROST_BOOST && out.hp1_level + out.hp2_level == 3);
  assert(out.capacity_w == 8000.0f);
  expect_safe(out, in, cfg);
  assert(strcmp(request_reason_name(0), "ph_idle") == 0);
  assert(strcmp(request_reason_name(14), "ph_single_topology") == 0);
  assert(strcmp(request_reason_name(15), "oil_return_hold") == 0);
  assert(strcmp(request_reason_name(16), "defrost_recovery") == 0);
  assert(strcmp(request_reason_name(17), "ph_idle") == 0);
}
oq_odu::RuntimeFrequencySnapshot heating_snapshot(oq_odu::Variant variant, const std::array<float, 10>& frequencies) {
  oq_odu::RuntimeFrequencySnapshot snapshot;
  snapshot.variant = variant;
  snapshot.heating.level_count = oq_odu::LEGACY_FREQUENCY_LEVEL_COUNT;
  for (size_t i = 0; i < frequencies.size(); ++i) snapshot.heating.hz[i + 1] = static_cast<uint8_t>(frequencies[i]);
  snapshot.heating.valid = oq_odu::validate_frequency_table(snapshot.heating);
  assert(snapshot.heating.valid);
  return snapshot;
}

void test_mixed_generations_dispatch_with_individual_frequency_limits() {
  using namespace oq_power_house_dispatch;
  const auto v1 = heating_snapshot(oq_odu::Variant::V1_5, oq_perf::V1_HEATING_FREQUENCIES_HZ);
  const auto v2 = heating_snapshot(oq_odu::Variant::V2_OLD_MODEL, oq_perf::V2_HEATING_FREQUENCIES_HZ);
  const oq_frequency_runtime::Context frequency{false, v1, v2, 72, {55, 61}, {26, 30}, v1.variant, v2.variant};
  DispatchInput in{60000U, 9000.0f, true, true, true, {}, {}};
  for (bool hp1 : {true, false}) {
    auto& pump = hp1 ? in.hp1 : in.hp2;
    pump.candidate.available_for_start = true;
    for (int level = 1; level <= kMaxLevel; ++level) {
      const auto prediction =
          oq_perf::predict_candidate(frequency, frequency.performance_variant(hp1), hp1, level, 2.0f, 35.0f);
      const auto& values = prediction.performance;
      pump.levels[level] = {prediction.frequency_policy_allowed,
                            std::isfinite(values.pth_w),
                            std::isfinite(values.pel_w),
                            values.pth_w,
                            values.pel_w,
                            static_cast<uint8_t>(prediction.runtime_frequency_hz)};
    }
  }
  assert(frequency.automatic_frequency_hz(true, 2, 1) == 30);
  assert(frequency.automatic_frequency_hz(false, 2, 1) == 20);
  assert(!in.hp1.levels[4].allowed && in.hp2.levels[4].allowed);
  assert(in.hp1.levels[2].allowed && !in.hp2.levels[2].allowed);

  const DispatchTuning tuning{4000.0f, 4000.0f};
  const auto best_single = select_candidate_level({in, in.requested_w, 1.0f}, tuning, 1, 0.0f);
  assert(best_single.valid && best_single.thermal_w + tuning.topology_heat_advantage_w < in.requested_w);
  const auto out = decide_dispatch(in, tuning, {});
  assert(out.output_valid && !out.saturated && out.hp1_level > 0 && out.hp2_level > 0);
  const auto& hp1 = in.hp1.levels[out.hp1_level];
  const auto& hp2 = in.hp2.levels[out.hp2_level];
  assert(hp1.allowed && hp2.allowed);
  assert(out.expected_w == hp1.thermal_w + hp2.thermal_w);
  assert(std::fabs(out.expected_w - in.requested_w) <= in.requested_w * 0.05f);
  assert(hp1.electrical_w + hp2.electrical_w <= tuning.peak_limit_w);
}

struct TopologyOffers {
  std::array<float, 2> applied_solo{4500.0f, 1100.0f};
  std::array<float, 2> better_solo{4000.0f, 900.0f};
  std::array<float, 2> further_solo{NAN, NAN};
  std::array<float, 2> other_solo{4000.0f, 600.0f};
  std::array<float, 2> duo{4000.0f, 881.0f};
  float confirmed_w = 4000.0f;

  static std::array<float, 2> pair(const void* context, int a, int b) {
    const auto& offers = *static_cast<const TopologyOffers*>(context);
    if (a == 2 && b == 0) return offers.applied_solo;
    if (a == 3 && b == 0) return offers.better_solo;
    if (a == 4 && b == 0) return offers.further_solo;
    if (a == 0 && b == 3) return offers.other_solo;
    if (a == 1 && b == 1) return offers.duo;
    return {NAN, NAN};
  }

  static float confirmed(const void* context, int, int, float) {
    return static_cast<const TopologyOffers*>(context)->confirmed_w;
  }
};

void test_voluntary_start_compares_heat_equivalent_power() {
  auto in = input(true);
  TopologyOffers offers;
  in.requested_w = 4000.0f;
  in.hp1.candidate.previous_applied_level = 2;
  in.pair_power = &TopologyOffers::pair;
  in.pair_context = &offers;
  DispatchDecision proposal{1, 1, 0, Reason::BETTER_HEAT, 8000.0f, 0.0f, 4000.0f, true, false};
  const auto check = [&](int a, int b, float pump_w = 100.0f,
                         std::array<uint32_t, 2> comparison_levels = {UINT32_MAX, UINT32_MAX}) {
    const auto out =
        retain_running_topology(in, tuning(), proposal, pump_w, &TopologyOffers::confirmed, comparison_levels);
    assert(out.hp1_level == a && out.hp2_level == b);
    assert(out.capacity_w == proposal.capacity_w && out.deficit_w == proposal.deficit_w && out.output_valid);
    assert(out.owner_hp == owner(a, b));
    return out;
  };

  // A 19 W saving on a 1,000 W compressor-and-pump input keeps Solo, using
  // the running compressor at a different level.
  assert(check(3, 0).reason == Reason::HOLD_ACTIVE);

  // Two 4 W pump readings make an 18.1 W saving less than 2% of total input.
  const auto low_pump = oq_pump_ipwm::decode(40U);
  assert(low_pump.power_valid);
  offers.duo[1] = 881.9f;
  check(1, 1, NAN);
  check(1, 1, 0.0f);
  assert(check(3, 0, 2.0f * low_pump.power_w).reason == Reason::HOLD_ACTIVE);
  offers.duo[1] = 881.0f;

  // Incident policy would clamp the retained HP1 upshift to F2.
  in.hp1.candidate.available_for_start = false;
  check(1, 1);
  in.hp1.candidate.available_for_start = true;
  check(1, 1, 0.0f);
  offers.duo[1] = 880.0f;
  check(1, 1);

  // The incumbent must meet the heat band with its extra reserve.
  offers.duo[1] = 940.0f;
  offers.better_solo[0] = 3850.0f;
  check(3, 0);
  offers.better_solo[0] = 3849.0f;
  check(1, 1);
  offers.better_solo[0] = 4000.0f;

  // Keep a comparable current command to avoid an unnecessary modulation.
  offers.applied_solo = {4000.0f, 904.0f};
  assert(check(2, 0).expected_w == 4000.0f);
  check(1, 1, NAN);
  offers.applied_solo[1] = offers.better_solo[1] = 0.0f;
  check(1, 1);

  // Progressively closer heat offers must not drift the power reference
  // upwards by two successive near-ties of less than one watt each.
  offers.applied_solo = {3900.0f, 875.0f};  // 1,000.0 W at 4 kW heat
  offers.better_solo = {3950.0f, 888.38875f};
  offers.further_solo = {4000.0f, 901.8f};
  offers.duo = {4000.0f, 881.5f};
  check(2, 0);

  // Both the actual proposed pair and the retained offer must pass the
  // frequency filters supplied by the runtime for their respective units.
  check(1, 1, 100.0f, {1U, UINT32_MAX});
  check(1, 1, 100.0f, {UINT32_MAX, 1U});
  constexpr uint32_t zero_and_first = (1U << 0) | (1U << 1);
  check(1, 1, 100.0f, {zero_and_first, zero_and_first});
  offers.further_solo[1] = 899.0f;
  check(4, 0, 100.0f, {zero_and_first | (1U << 4), zero_and_first});
}

void test_voluntary_stop_needs_a_comparable_proposed_owner() {
  auto in = input(true);
  TopologyOffers offers;
  in.requested_w = 4000.0f;
  in.hp1.candidate.previous_applied_level = in.hp2.candidate.previous_applied_level = 1;
  in.pair_power = &TopologyOffers::pair;
  in.pair_context = &offers;
  DispatchDecision proposal{3, 0, 1, Reason::BETTER_HEAT, 8000.0f, 0.0f, 4000.0f, true, false};
  const auto check = [&](int a, int b) {
    const auto out = retain_running_topology(in, tuning(), proposal, 100.0f, &TopologyOffers::confirmed);
    assert(out.hp1_level == a && out.hp2_level == b);
  };

  // HP2 could provide cheaper Solo heat. The proposed stop switches to HP1,
  // so only HP1's projected power can justify it.
  check(1, 1);
  offers.confirmed_w = 3750.0f;
  check(3, 0);
  offers.confirmed_w = 4000.0f;
  in.hp2.candidate.must_stop = true;
  check(3, 0);
  in.hp2.candidate.must_stop = false;
  proposal.reason = Reason::SOFT_GUARD;
  check(3, 0);
  proposal.reason = Reason::BETTER_HEAT;
  proposal.saturated = true;
  check(3, 0);
  proposal.saturated = false;
  in.hp2.candidate.previous_applied_level = 0;
  proposal.hp1_level = 0;
  proposal.hp2_level = 3;
  check(0, 3);
}

}  // namespace
int main() {
  test_cold_weather_request_reaches_dispatch_and_deficit();
  test_hydronic_correction_can_select_a_better_compressor_level();
  test_hydronic_correction_requires_independent_confirmation();
  test_hydronic_correction_keeps_cm2_cm3_capacity_and_assist_consistent();
  test_hydronic_correction_rejects_bad_receipts_and_context_changes();
  test_hydronic_correction_requires_contiguous_samples_and_expires();
  test_hydronic_correction_uses_hysteresis_and_existing_clamps();
  test_single_selection_retains_incumbent_for_marginal_heat_improvements();
  test_single_selection_uses_the_measured_six_seven_boundary_without_neutral_hysteresis();
  test_extension_uses_only_active_units();
  test_actuator_hold_constrains_owner_swap();
  test_feedback_hold_prefers_upshift_before_starting_peer();
  test_oil_return_tail_disables_hydronic_selection_until_expiry();
  test_duo_handoff_waits_for_measured_successor();
  test_duo_handoff_expires_with_the_first_physical_run();
  test_duo_handoff_with_boiler_assist();
  test_duo_handoff_excludes_manual_and_inactive_transitions();
  test_timing_and_matrix();
  test_performance_supply_fallback();
  test_single_and_failures();
  test_mixed_generations_dispatch_with_individual_frequency_limits();
  test_duo_daily_demand_profile();
  test_runtime_lead_changes_between_heating_cycles();
  test_duo_waits_for_minimum_off_after_demand_rebound();
  test_duo_heat_deficit_under_electrical_limit();
  test_weather_drives_single_and_duo_dispatch();
  test_duo_recovers_after_water_temperature_limit();
  test_duo_switches_for_meaningful_power_savings();
  test_defrost_holds_single_owner_until_recovery_tail_ends();
  test_mild_weather_run_extension_drives_compressor_requests();
  test_run_extension_never_upshifts_from_hydronic_correction();
  test_cold_weather_boiler_assist_tracks_remaining_demand();
  test_duo_holds_and_boost();
  test_duo_replays_1203_field_vector();
  test_voluntary_start_compares_heat_equivalent_power();
  test_voluntary_stop_needs_a_comparable_proposed_owner();
  return 0;
}
