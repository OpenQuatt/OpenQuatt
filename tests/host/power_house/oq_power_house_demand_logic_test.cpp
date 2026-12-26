#include <assert.h>
#include <math.h>
#include <stdint.h>

#include "openquatt/includes/control/oq_power_house_demand_logic.h"

namespace {
using namespace oq_power_house;
bool near(float actual, float expected) { return fabsf(actual - expected) < 0.01f; }
DemandInput input() { return {60001U, 3.0f, -10.0f, 16.0f, 6000.0f, 20.0f, 20.0f, NAN, 1.0f, false}; }
DemandTuning tuning() { return {0.5f, 3000.0f, 0.1f, 0.3f, 10.0f, 5.0f, NAN}; }
void test_model_and_feedforward() {
  struct ModelCase {
    float outside_c, expected_w;
  };
  const ModelCase models[] = {{21.0f, 0.0f}, {16.0f, 0.0f}, {3.0f, 3000.0f}, {-10.0f, 6000.0f}, {-20.0f, 8307.692f}};
  for (const auto& test : models)
    assert(near(modelled_house_power_w(16.0f, -10.0f, test.outside_c, 6000.0f), test.expected_w));
  assert(isnan(modelled_house_power_w(16.0f, -10.0f, NAN, 6000.0f)));
  assert(isnan(modelled_house_power_w(16.0f, -10.0f, 3.0f, 0.0f)));
  assert(isnan(modelled_house_power_w(16.0f, 16.0f, 3.0f, 6000.0f)));
  assert(isnan(modelled_house_power_w(-10.0f, 16.0f, 3.0f, 6000.0f)));
  assert(isnan(modelled_house_power_w(16.0f, -10.0f, -FLT_MAX, 7020.0f)));
  struct FeedCase {
    float external_w, rated_w, expected_w;
    bool present, external;
  };
  const FeedCase cases[] = {{3000, 6000, 3000, true, true}, {0, 6000, 0, true, true},
                            {-500, 6000, 0, true, true},    {6000, 6000, 6000, true, true},
                            {9000, 6000, 6000, true, true}, {3000, 6000, 2500, false, false},
                            {NAN, 6000, 2500, true, false}, {INFINITY, 6000, 2500, true, false},
                            {3000, 0, 2500, true, false},   {3000, NAN, 2500, true, false}};
  for (const auto& test : cases) {
    const auto result = select_feedforward(2500.0f, test.external_w, test.present, test.rated_w);
    assert(result.external == test.external && near(result.house_power_w, test.expected_w));
  }
}
void test_cold_weather_exceeds_reference_power() {
  auto in = input();
  in.rated_w = 7020.0f;
  in.outside_c = -15.0f;
  assert(near(modelled_house_power_w(16.0f, -10.0f, -15.0f, 7020.0f), 8370.0f));
  const auto cold = decide_demand(in, tuning(), {});
  assert(cold.valid && near(cold.requested_w, 8370.0f));
  // Preserve demand above Pr and the existing rise rate on subsequent ticks.
  in.now_ms += 60000U;
  assert(near(decide_demand(in, tuning(), cold.next).requested_w, 8370.0f));
  assert(near(decide_demand(in, tuning(), {7020, cold.next.last_ms, 0}).requested_w, 7722.0f));
  in.water_limit_factor = 0.5f;
  const auto water = decide_demand(in, tuning(), {});
  assert(water.valid && near(water.requested_w, 4185.0f));
}
void test_cache_and_cadence_rollover() {
  constexpr uint32_t hold_ms = 300000U;
  struct CacheCase {
    uint8_t cached, current;
    float watts;
    uint32_t cached_ms, now_ms, window_ms;
    bool expected;
  };
  const CacheCase cache[] = {
      {kDemandSourceHaInput, kDemandSourceHaInput, 3000, UINT32_MAX - 1000U, 1000U, hold_ms, true},
      {kDemandSourceApiInput, kDemandSourceHaInput, 3000, 1000U, 2000U, hold_ms, false},
      {kDemandSourceHaInput, kDemandSourceApiInput, 3000, 1000U, 2000U, hold_ms, false},
      {kDemandSourceNone, kDemandSourceHaInput, 3000, 1000U, 2000U, hold_ms, false},
      {kDemandSourceHaInput, kDemandSourceNone, 3000, 1000U, 2000U, hold_ms, false},
      {kDemandSourceHaInput, kDemandSourceHaInput, 3000, 0, 2000U, hold_ms, false},
      {kDemandSourceHaInput, kDemandSourceHaInput, 3000, 1000U, 1000U + hold_ms, hold_ms, false},
      {kDemandSourceHaInput, kDemandSourceHaInput, 3000, 1000U, 2000U, 0, false},
      {kDemandSourceHaInput, kDemandSourceHaInput, NAN, 1000U, 2000U, hold_ms, false}};
  for (const auto& test : cache)
    assert(hold_cached_demand(test.cached, test.current, test.watts, test.cached_ms, test.now_ms, test.window_ms) ==
           test.expected);
  struct Case {
    uint32_t now_ms, last_ms, target_ms;
    bool due;
    float dt_s;
  };
  const Case cases[] = {{4000, 0, 60000, true, 60},
                        {59999, 1, 60000, false, 0},
                        {60001, 1, 60000, true, 60},
                        {1000, UINT32_MAX - 1000U, 3000, false, 0},
                        {29999, UINT32_MAX - 30000U, 60000, true, 60},
                        {5000, UINT32_MAX, 60000, false, 0},
                        {60000, 1, 0, false, 0}};
  for (const auto& test : cases) {
    const auto result = decide_cadence(test.now_ms, test.last_ms, test.target_ms);
    assert(result.due == test.due && near(result.dt_s, test.dt_s));
  }
}
void test_demand_finite_contract() {
  const float bad[] = {NAN, INFINITY, -INFINITY};
  float DemandInput::* input_fields[] = {
      &DemandInput::outside_c, &DemandInput::cold_c,     &DemandInput::zero_power_c,      &DemandInput::rated_w,
      &DemandInput::room_c,    &DemandInput::setpoint_c, &DemandInput::water_limit_factor};
  float DemandTuning::* tuning_fields[] = {&DemandTuning::temperature_guard_c, &DemandTuning::reaction_w_per_k,
                                           &DemandTuning::comfort_below_c,     &DemandTuning::comfort_above_c,
                                           &DemandTuning::rise_time_min,       &DemandTuning::fall_time_min};
  for (float value : bad) {
    for (auto field : input_fields) {
      auto in = input();
      in.*field = value;
      const auto out = decide_demand(in, tuning(), {1000, 1000, 0.1f});
      assert(!out.valid && out.requested_w == 0 && out.next.last_w == 0);
      assert(out.next.last_ms == in.now_ms && out.next.comfort_memory_c == 0);
    }
    for (auto field : tuning_fields) {
      auto cfg = tuning();
      cfg.*field = value;
      assert(!decide_demand(input(), cfg, {}).valid);
    }
  }
  for (float value : bad) {
    auto in = input();
    in.external_valid = true;
    in.external_w = value;
    const auto out = decide_demand(in, tuning(), {});
    assert(out.valid && !out.external && near(out.requested_w, 3000));
  }
  auto invalid = input();
  invalid.room_c = NAN;
  const auto stopped = decide_demand(invalid, tuning(), {3000, 1U, 0.1f});
  assert(stopped.next.last_w == 0 && stopped.next.comfort_memory_c == 0 && stopped.next.last_ms == invalid.now_ms);
  auto recovered = input();
  recovered.now_ms = stopped.next.last_ms + 60000U;
  assert(near(decide_demand(recovered, tuning(), stopped.next).requested_w, 600.0f));
  assert(!decide_demand({60001U, 3, 10, 9, 6000, 20, 20, NAN, 1, false}, {-2, 3000, 0.1f, 0.3f, 10, 5, 0.2}, {}).valid);
  assert(!decide_demand({60001U, 3, -10, 16, 6000, -0x1.fffffep+127f, 0x1.fffffep+127f, NAN, 1, false},
                        {0.5f, 0, 0.1f, 0.3f, 10, 5, 0.2}, {})
              .valid);
}
void test_demand_slew_and_limits() {
  auto rise = input();
  rise.room_c = 18.0f;
  assert(near(decide_demand(rise, tuning(), {0, 1U, 0}).requested_w, 600.0f));
  auto fall = input();
  fall.room_c = 22.0f;
  assert(near(decide_demand(fall, tuning(), {6000, 1U, 0}).requested_w, 4800.0f));
  rise.now_ms = 29999U;
  assert(near(decide_demand(rise, tuning(), {0, UINT32_MAX - 30000U, 0}).requested_w, 600.0f));
  auto limited = input();
  limited.water_limit_factor = 0.5f;
  const auto out = decide_demand(limited, tuning(), {});
  assert(out.valid && near(out.requested_w, 1500.0f));
  const auto colder = decide_demand(rise, tuning(), {3000, 1U, 0});
  assert(colder.next.comfort_memory_c > 0.0f);
  auto warm = input();
  warm.room_c = 22.0f;
  assert(decide_demand(warm, tuning(), {3000, 1U, 0.1f}).next.comfort_memory_c < 0.1f);
}
void test_demand_adjustments_reconcile_with_requested_power() {
  const auto assert_reconciles = [](const DemandDecision& out) {
    assert(out.valid);
    const float composed_w =
        out.contributions.selected_feedforward_w + out.contributions.adaptive_w + out.contributions.room_feedback_w;
    const float adjustments_w =
        out.adjustments.warmup_w + out.adjustments.envelope_w + out.adjustments.slew_w + out.adjustments.water_limit_w;
    assert(near(out.requested_w, composed_w + adjustments_w));
  };

  assert_reconciles(decide_demand(input(), tuning(), {}));

  auto rising = input();
  rising.room_c = 18.0f;
  const auto ramped =
      decide_demand_with_power(rising, tuning(), {0.0f, 1U, 0.0f}, 3000.0f, {6000.0f, 6000.0f, 6000.0f});
  assert(ramped.adjustments.envelope_w < -100.0f);
  assert(ramped.adjustments.slew_w < 0.0f);
  assert_reconciles(ramped);

  auto water_limited = input();
  water_limited.water_limit_factor = 0.5f;
  const auto water = decide_demand(water_limited, tuning(), {});
  assert(near(water.adjustments.water_limit_w, -1500.0f));
  assert_reconciles(water);

  auto warming = input();
  warming.room_c = 19.5f;
  const auto warmup = decide_demand(warming, tuning(), {}, {19.0f, 3500.0f});
  assert(warmup.adjustments.warmup_w >= 100.0f);
  assert_reconciles(warmup);
}
void test_demand_slew_supports_240_minute_ramps() {
  auto rise = input();
  rise.room_c = 18.0f;
  auto rise_cfg = tuning();
  rise_cfg.rise_time_min = 240.0f;
  assert(near(decide_demand(rise, rise_cfg, {0, 1U, 0}).requested_w, 25.0f));

  auto fall = input();
  fall.room_c = 22.0f;
  auto fall_cfg = tuning();
  fall_cfg.fall_time_min = 240.0f;
  assert(near(decide_demand(fall, fall_cfg, {6000, 1U, 0}).requested_w, 5975.0f));
}
void test_room_feedback_decomposes_against_unshifted_comfort_band() {
  auto in = input();
  auto cfg = tuning();
  cfg.comfort_below_c = 0.5f;
  cfg.memory_max_c = 0.3f;
  in.room_c = 19.65f;
  const auto partially_applied = decide_demand(in, cfg, {3000, 0, 0.3f});
  assert(partially_applied.valid);
  assert(near(partially_applied.contributions.room_proportional_w, 0.0f));
  assert(near(partially_applied.contributions.room_integrating_w, 450.0f));
  const float partial_sum =
      partially_applied.contributions.room_proportional_w + partially_applied.contributions.room_integrating_w;
  assert(near(partially_applied.contributions.room_feedback_w, partial_sum));

  in.room_c = 19.0f;
  const auto fully_applied = decide_demand(in, cfg, {3000, 0, 0.3f});
  assert(near(fully_applied.contributions.room_proportional_w, 1500.0f));
  assert(near(fully_applied.contributions.room_integrating_w, 900.0f));
  const float full_sum =
      fully_applied.contributions.room_proportional_w + fully_applied.contributions.room_integrating_w;
  assert(near(fully_applied.contributions.room_feedback_w, full_sum));

  in.room_c = 20.6f;
  const auto above_band = decide_demand(in, cfg, {3000, 0, 0.3f});
  assert(near(above_band.contributions.room_proportional_w, -900.0f));
  assert(near(above_band.contributions.room_integrating_w, 0.0f));
}
void test_comfort_warm_edge_and_recovery_boundary() {
  // No prior tick: inspect the requested watts before slew delays the change.
  // At 20 C desired, 3000 W house need and 3000 W/K room reaction.
  struct Case {
    float above_c, room_c, memory_c, expected_w;
  };
  const Case cases[] = {
      {0.3f, 19.8f, 0.0f, 3300.0f},  {0.3f, 20.0f, 0.0f, 3000.0f},   {0.3f, 20.3f, 0.0f, 3000.0f},
      {0.3f, 20.4f, 0.0f, 2700.0f},  {0.3f, 21.3f, 0.0f, 0.0f},      {1.0f, 20.3f, 0.0f, 3000.0f},
      {1.0f, 21.0f, 0.0f, 3000.0f},  {1.0f, 21.1f, 0.0f, 2700.0f},   {0.0f, 20.0f, 0.2f, 3000.0f},
      {0.0f, 20.05f, 0.2f, 2850.0f}, {0.05f, 20.05f, 0.2f, 3000.0f}, {0.05f, 20.1f, 0.2f, 2850.0f},
      {0.3f, 20.05f, 0.2f, 3150.0f}, {0.3f, 20.4f, 0.2f, 2700.0f},
  };
  for (const auto& test : cases) {
    auto in = input();
    in.room_c = test.room_c;
    auto cfg = tuning();
    cfg.comfort_above_c = test.above_c;
    const auto out = decide_demand(in, cfg, {3000, 0, test.memory_c});
    assert(out.valid && near(out.requested_w, test.expected_w));
  }
  // Zero below-margin lets recovery reach past the warm edge unless bounded.
  const float narrow_above[] = {0.0f, 0.05f};
  for (float above : narrow_above) {
    auto in = input();
    auto cfg = tuning();
    cfg.comfort_below_c = 0.0f;
    cfg.comfort_above_c = above;
    in.room_c = in.setpoint_c + above;
    const auto out = decide_demand(in, cfg, {3000, 0, 0.08f});
    assert(out.valid && near(out.contributions.room_feedback_w, 0.0f));
    assert(near(out.requested_w, 3000.0f));
  }
  // A live change moves the braking edge without rewriting the room setpoint.
  auto in = input();
  in.room_c = 20.6f;
  auto cfg = tuning();
  const auto braking = decide_demand(in, cfg, {});
  assert(near(braking.requested_w, 2100.0f));
  cfg.comfort_above_c = 1.0f;
  assert(near(decide_demand(in, cfg, {}).requested_w, 3000.0f));
  assert(in.setpoint_c == 20.0f);
  in.water_limit_factor = 0.5f;
  assert(near(decide_demand(in, cfg, {}).requested_w, 1500.0f));
}
void test_memory_max_is_independent_and_finite() {
  auto in = input();
  auto cfg = tuning();
  in.room_c = in.setpoint_c - cfg.comfort_below_c;
  // Missing or non-finite tuning falls back to the finite default ceiling.
  const float invalid[] = {NAN, INFINITY, -INFINITY};
  for (float value : invalid) {
    cfg.memory_max_c = value;
    cfg.comfort_above_c = 0.0f;
    assert(near(decide_demand(in, cfg, {3000, 1U, 1.0f}).next.comfort_memory_c, kDefaultMemoryMaxC));
    cfg.comfort_above_c = 1.0f;
    assert(near(decide_demand(in, cfg, {3000, 1U, 1.0f}).next.comfort_memory_c, kDefaultMemoryMaxC));
  }
  // The warm comfort margin no longer limits the memory ceiling.
  cfg.memory_max_c = 1.0f;
  cfg.comfort_above_c = 0.0f;
  assert(near(decide_demand(in, cfg, {3000, 1U, 1.0f}).next.comfort_memory_c, 1.0f));
  // An explicit value is used directly instead of being derived from comfort_above.
  cfg.memory_max_c = 0.10f;
  assert(near(decide_demand(in, cfg, {3000, 1U, 0.15f}).next.comfort_memory_c, 0.10f));
  cfg.memory_max_c = 0.12f;
  assert(near(decide_demand(in, cfg, {3000, 1U, 0.15f}).next.comfort_memory_c, 0.12f));
  // The tuning value is bounded to the finite memory range.
  cfg.memory_max_c = 0.01f;
  assert(near(decide_demand(in, cfg, {3000, 1U, 0.15f}).next.comfort_memory_c, 0.08f));
  cfg.memory_max_c = 2.0f;
  assert(near(decide_demand(in, cfg, {3000, 1U, 1.5f}).next.comfort_memory_c, 1.0f));
}
}  // namespace
int main() {
  test_model_and_feedforward();
  test_cold_weather_exceeds_reference_power();
  test_cache_and_cadence_rollover();
  test_demand_finite_contract();
  test_demand_slew_and_limits();
  test_demand_adjustments_reconcile_with_requested_power();
  test_demand_slew_supports_240_minute_ramps();
  test_room_feedback_decomposes_against_unshifted_comfort_band();
  test_comfort_warm_edge_and_recovery_boundary();
  test_memory_max_is_independent_and_finite();
  return 0;
}
