#include <assert.h>
#include <math.h>

#include "../../openquatt/includes/control/oq_thermal_limits_logic.h"

namespace {

using namespace oq_thermal_limits;

void test_soft_limit_and_boiler_hysteresis() {
  State state;
  const auto result = update(state, {1000, 58.5f, 60.0f, 2});
  assert(result.soft_start_c == 57.0f);
  assert(fabsf(state.limit_factor - 0.625f) < 0.001f);
  assert(!state.boiler_inhibit);

  update(state, {2000, 60.0f, 60.0f, 2});
  assert(state.boiler_inhibit);
  assert(fabsf(state.limit_factor - 0.25f) < 0.001f);
  update(state, {3000, 58.0f, 60.0f, 2});
  assert(state.boiler_inhibit);
  update(state, {4000, 57.0f, 60.0f, 2});
  assert(!state.boiler_inhibit);
}

void test_non_cm3_trip_is_immediate_and_latched() {
  State state;
  update(state, {1000, 65.0f, 60.0f, 2});
  assert(state.trip);
  assert(state.hard_trip);
  assert(state.limit_factor == 0.0f);

  update(state, {2000, 62.0f, 60.0f, 2});
  assert(state.trip);
  assert(state.hard_trip);
  update(state, {3000, 60.0f, 60.0f, 2});
  assert(!state.trip);
  assert(!state.hard_trip);
}

void test_cm3_trip_requires_hold_and_survives_rollover() {
  State state;
  Config config;
  config.cm3_trip_hold_ms = 1000;
  update(state, {0xFFFFFF00UL, 65.0f, 60.0f, 3}, config);
  assert(state.trip);
  assert(!state.hard_trip);
  update(state, {0x000002E7UL, 65.0f, 60.0f, 3}, config);
  assert(!state.hard_trip);
  update(state, {0x000002E8UL, 65.0f, 60.0f, 3}, config);
  assert(state.hard_trip);
}

void test_leaving_cm3_escalates_an_armed_trip_immediately() {
  State state;
  update(state, {1000, 65.0f, 60.0f, 3});
  assert(state.trip);
  assert(state.trip_timer_running);
  assert(!state.hard_trip);

  update(state, {2000, 65.0f, 60.0f, 2});
  assert(state.hard_trip);
  assert(state.limit_factor == 0.0f);
}

void test_missing_supply_fails_closed_only_after_trip() {
  State state;
  update(state, {1000, NAN, 60.0f, 2});
  assert(state.limit_factor == 1.0f);
  assert(!state.trip);
  state.trip = true;
  state.hard_trip = true;
  state.limit_factor = 0.5f;
  update(state, {2000, NAN, 60.0f, 2});
  assert(state.limit_factor == 0.0f);
  assert(state.trip);
  assert(state.hard_trip);
}

void test_invalid_max_uses_bounded_default() {
  State state;
  auto result = update(state, {0, 50.0f, NAN, 0});
  assert(result.max_c == 60.0f);
  result = update(state, {0, 50.0f, 100.0f, 0});
  assert(result.max_c == 75.0f);
}

void test_pulse_requires_a_quick_supply_rise_and_cooling() {
  SupplyPulse slow;
  for (uint64_t time = 5000; time <= 45000; time += 5000) {
    const float supply = 35.0f + static_cast<float>(time / 5000) * 3.0f;
    assert(slow.observe(time, time, 1, supply, supply, 46.0f) == 0);
  }

  SupplyPulse short_pulse;
  assert(short_pulse.observe(5000, 5000, 1, 35.0f, 35.0f, 46.0f) == 0);
  assert(short_pulse.observe(10000, 10000, 1, 45.0f, 45.0f, 46.0f) == 0);
  assert(short_pulse.observe(16000, 15000, 1, 56.0f, 56.0f, 46.0f) == 15000);
  assert(short_pulse.observe(25000, 25000, 2, 65.0f, 65.0f, 46.0f) == 15000);
  assert(short_pulse.observe(45000, 45000, 2, 52.0f, 52.0f, 46.0f) == 15000);
  assert(short_pulse.observe(55000, 55000, 2, 42.0f, 42.0f, 46.0f) == 0);

  SupplyPulse plateau;
  assert(plateau.observe(5000, 5000, 1, 35.0f, 35.0f, 46.0f) == 0);
  assert(plateau.observe(10000, 10000, 1, 65.0f, 65.0f, 46.0f) == 10000);
  assert(plateau.observe(40000, 40000, 1, 65.0f, 65.0f, 46.0f) == 0);
  assert(plateau.observe(45000, 45000, 1, 68.0f, 68.0f, 46.0f) == 0);
}

void test_pulse_does_not_join_samples_from_different_sources_or_across_gaps() {
  SupplyPulse pulse;
  assert(pulse.observe(1000, 1000, 1, 35.0f, 35.0f, 46.0f) == 0);
  assert(pulse.observe(2000, 2000, 2, 65.0f, 65.0f, 46.0f) == 0);
  assert(pulse.observe(3000, 3000, 3, 35.0f, 35.0f, 46.0f) == 0);
  assert(pulse.observe(23000, 23000, 3, 65.0f, 65.0f, 46.0f) == 0);
}

void test_pulse_counts_only_measured_cooling_across_source_changes() {
  SupplyPulse flat;
  assert(flat.observe(5000, 5000, 1, 35.0f, 35.0f, 46.0f) == 0);
  assert(flat.observe(10000, 10000, 1, 65.0f, 65.0f, 46.0f) == 10000);
  assert(flat.observe(20000, 20000, 2, 59.0f, 65.0f, 46.0f) == 10000);
  assert(flat.observe(40000, 40000, 2, 59.0f, 59.0f, 46.0f) == 0);

  SupplyPulse cooling;
  assert(cooling.observe(5000, 5000, 1, 35.0f, 35.0f, 46.0f) == 0);
  assert(cooling.observe(10000, 10000, 1, 65.0f, 65.0f, 46.0f) == 10000);
  assert(cooling.observe(20000, 20000, 1, 59.0f, 59.0f, 46.0f) == 10000);
  assert(cooling.observe(30000, 30000, 2, 68.0f, 68.0f, 46.0f) == 10000);
  assert(cooling.observe(40000, 40000, 2, 68.0f, 68.0f, 46.0f) == 10000);
  assert(cooling.observe(70000, 70000, 2, 68.0f, 68.0f, 46.0f) == 0);
}

void test_post_dhw_pulse_keeps_the_running_heat_pump_and_inhibits_the_boiler() {
  State state;
  update(state, {1000, 69.65f, 46.0f, 3, 200, {{34.0f, true}}, 1, true, true});
  assert(state.post_dhw_active);
  assert(state.boiler_inhibit);
  assert(!state.trip && !state.hard_trip);
  assert(state.limit_factor == 1.0f);

  update(state, {2000, 55.0f, 46.0f, 2, 200, {{35.0f, true}}, 1, true, true});
  assert(state.post_dhw_active);
  assert(state.boiler_inhibit);
  update(state, {3000, 43.0f, 46.0f, 2, 200, {{35.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && !state.boiler_inhibit);

  update(state, {4000, 65.6f, 46.0f, 2, 200, {{35.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && state.trip && state.hard_trip);
}

void test_post_dhw_window_never_clears_an_existing_trip() {
  State state;
  update(state, {1000, 65.0f, 46.0f, 2});
  update(state, {2000, 60.0f, 46.0f, 2, 1500, {{32.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && state.trip && state.hard_trip);
  assert(state.limit_factor == 0.0f);
}

void test_post_dhw_reverts_to_hard_stop_when_the_handover_is_no_longer_safe() {
  const Inputs guards[] = {{3000, 65.6f, 46.0f, 3, 0, {{34.0f, true}}, 1, true, true},
                           {3000, 65.6f, 46.0f, 3, 200, {{52.0f, true}}, 1, true, true},
                           {3000, 65.6f, 46.0f, 3, 200, {{NAN, true}}, 1, true, true},
                           {3000, 70.0f, 46.0f, 3, 200, {{34.0f, true}}, 1, true, true},
                           {3000, 65.6f, 46.0f, 3, 2500, {{34.0f, true}}, 1, true, true}};
  for (const Inputs& next : guards) {
    State state;
    update(state, {1000, 65.6f, 46.0f, 3, 200, {{34.0f, true}}, 1, true, true});
    update(state, next);
    assert(!state.post_dhw_active && state.trip && state.hard_trip);
    assert(state.limit_factor == 0.0f);
  }
}

void test_post_dhw_requires_an_observed_cool_supply_to_clear_after_pt1000_loss() {
  State state;
  update(state, {1000, 65.6f, 46.0f, 3, 200, {{34.0f, true}}, 1, true, true});
  update(state, {2000, 34.0f, 46.0f, 3, 0, {{NAN, true}}, 1, false, true});
  assert(state.awaiting_supply && state.hard_trip && state.boiler_inhibit);
  update(state, {3000, 34.0f, 46.0f, 2, 0, {{NAN, true}}, 1, false, true});
  assert(state.awaiting_supply && state.hard_trip && state.boiler_inhibit);
  update(state, {4000, 55.0f, 46.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(state.awaiting_supply && state.hard_trip && state.boiler_inhibit);
  update(state, {5000, 40.0f, 46.0f, 2});
  assert(!state.hard_trip && !state.boiler_inhibit);
}

void test_post_dhw_odu_overheating_stops_even_when_the_pt1000_is_cool() {
  State state;
  update(state, {1000, 65.6f, 46.0f, 3, 200, {{34.0f, true}}, 1, true, true});
  update(state, {2000, 42.0f, 46.0f, 3, 0, {{53.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && state.odu_water_stop_mask == 1);
  assert(!state.hard_trip && !state.boiler_inhibit);

  update(state, {3000, 41.0f, 46.0f, 1, 0, {{NAN, false}}, 1, true, false});
  assert(state.odu_water_stop_mask == 1);
  update(state, {4000, 41.0f, 46.0f, 1, 0, {{48.0f, true}}, 1, true, false});
  assert(state.odu_water_stop_mask == 1);
  update(state, {5000, 41.0f, 46.0f, 1, 0, {{46.0f, true}}, 1, true, false});
  assert(state.odu_water_stop_mask == 0);
}

void test_post_dhw_derates_against_the_odu_at_a_35_degree_maximum() {
  State state;
  update(state, {1000, 35.2f, 35.0f, 3, 200, {{34.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active);
  update(state, {2000, 65.6f, 35.0f, 3, 200, {{34.0f, true}}, 1, true, true});
  assert(state.post_dhw_active && state.boiler_inhibit && !state.hard_trip && state.odu_water_stop_mask == 0);
  assert(fabsf(state.limit_factor - 0.5f) < 0.001f);
  update(state, {3000, 65.6f, 35.0f, 3, 200, {{35.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && state.hard_trip);
}

void test_post_dhw_odu_lockout_only_follows_the_unit_without_safe_water() {
  State state;
  update(state, {1000, 65.6f, 46.0f, 2, 200, {{34.0f, true}, {33.0f, true}}, 3, true, true});
  assert(state.post_dhw_active);
  update(state, {2000, 65.6f, 46.0f, 2, 200, {{}, {33.0f, true}}, 3, true, false});
  assert(state.hard_trip && state.odu_water_stop_mask == 1);
  update(state, {3000, 40.0f, 46.0f, 2, 0, {{}, {33.0f, true}}, 0, false});
  assert(state.awaiting_supply && state.hard_trip && state.odu_water_stop_mask == 1);
  update(state, {4000, 40.0f, 46.0f, 2, 0, {{}, {33.0f, true}}, 0, true});
  assert(!state.hard_trip && state.odu_water_stop_mask == 1);
  update(state, {4500, 40.0f, 46.0f, 2, 0, {{}, {33.0f, true}}, 0, false});
  assert(!state.awaiting_supply && !state.hard_trip && state.odu_water_stop_mask == 1);
  update(state, {5000, 65.6f, 46.0f, 2, 4500, {{}, {33.0f, true}}, 2, true, true});
  assert(state.post_dhw_active && state.odu_water_stop_mask == 1);
  update(state, {6000, 40.0f, 46.0f, 2, 0, {{46.0f, true}, {33.0f, true}}, 2, true, true});
  assert(!state.post_dhw_active && !state.hard_trip && state.odu_water_stop_mask == 0);
}

void test_post_dhw_ceiling_uses_the_normal_limit_without_rearming_the_same_pulse() {
  State normal;
  update(normal, {2000, 71.0f, 68.0f, 2});
  State state;
  update(state, {1000, 69.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(state.post_dhw_active);
  update(state, {2000, 71.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active && !state.awaiting_supply && !state.hard_trip);
  assert(state.limit_factor == normal.limit_factor && state.boiler_inhibit == normal.boiler_inhibit);
  update(state, {2500, 69.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(!state.post_dhw_active);
  update(state, {3000, 73.0f, 68.0f, 2});
  assert(state.hard_trip);

  State raw_ceiling;
  update(raw_ceiling, {1000, 69.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true, true});
  assert(!raw_ceiling.post_dhw_active && !raw_ceiling.hard_trip);
  update(raw_ceiling, {2000, 69.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(!raw_ceiling.post_dhw_active && !raw_ceiling.hard_trip);

  State flow_not_ready;
  update(flow_not_ready, {1000, 71.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, false});
  update(flow_not_ready, {2000, 69.0f, 68.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(!flow_not_ready.post_dhw_active && !flow_not_ready.hard_trip);
}

void test_post_dhw_ceiling_trip_requires_a_fresh_safe_system_receipt_to_recover() {
  State state;
  update(state, {1000, 69.0f, 46.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(state.post_dhw_active);
  update(state, {2000, 71.0f, 46.0f, 2, 200, {{34.0f, true}}, 1, true, true});
  assert(state.awaiting_supply && state.hard_trip);
  update(state, {3000, 33.0f, 46.0f, 2, 0, {}, 0, false});
  assert(state.awaiting_supply && state.hard_trip && state.boiler_inhibit);
  update(state, {4000, 33.0f, 46.0f, 2});
  assert(!state.awaiting_supply && !state.hard_trip && !state.boiler_inhibit);
}

}  // namespace

int main() {
  test_soft_limit_and_boiler_hysteresis();
  test_non_cm3_trip_is_immediate_and_latched();
  test_cm3_trip_requires_hold_and_survives_rollover();
  test_leaving_cm3_escalates_an_armed_trip_immediately();
  test_missing_supply_fails_closed_only_after_trip();
  test_invalid_max_uses_bounded_default();
  test_pulse_requires_a_quick_supply_rise_and_cooling();
  test_pulse_does_not_join_samples_from_different_sources_or_across_gaps();
  test_pulse_counts_only_measured_cooling_across_source_changes();
  test_post_dhw_pulse_keeps_the_running_heat_pump_and_inhibits_the_boiler();
  test_post_dhw_window_never_clears_an_existing_trip();
  test_post_dhw_reverts_to_hard_stop_when_the_handover_is_no_longer_safe();
  test_post_dhw_requires_an_observed_cool_supply_to_clear_after_pt1000_loss();
  test_post_dhw_odu_overheating_stops_even_when_the_pt1000_is_cool();
  test_post_dhw_derates_against_the_odu_at_a_35_degree_maximum();
  test_post_dhw_odu_lockout_only_follows_the_unit_without_safe_water();
  test_post_dhw_ceiling_uses_the_normal_limit_without_rearming_the_same_pulse();
  test_post_dhw_ceiling_trip_requires_a_fresh_safe_system_receipt_to_recover();
  return 0;
}
