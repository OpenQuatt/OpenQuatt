#include "openquatt/includes/control/oq_power_house_defrost_recovery_logic.h"
#include "openquatt/includes/control/oq_power_house_dispatch_logic.h"

#include <cassert>
#include <cmath>

namespace recovery = oq_power_house_defrost_recovery;
namespace dispatch = oq_power_house_dispatch;

namespace {

struct Plant {
  recovery::State state;
  recovery::Sample sample{0, true, false, true, 5000.0f, 5000.0f, 19.5f, 20.0f};

  float tick() {
    sample.now_ms += 10000;
    return recovery::update(state, sample);
  }

  float run(unsigned ticks) {
    float extra_w = 0.0f;
    for (unsigned i = 0; i < ticks; ++i) extra_w = tick();
    return extra_w;
  }

  void defrost(unsigned ticks, float measured_w) {
    sample.defrost = true;
    sample.measured_w = measured_w;
    assert(run(ticks) == 0.0f);
  }

  float finish_defrost(float measured_w) {
    sample.defrost = false;
    sample.measured_w = measured_w;
    return run(4);
  }
};

oq_sources::RawFloatReceipt receipt(float value, uint64_t at_ms) {
  oq_sources::RawFloatReceipt sample;
  sample.observe(value, at_ms, true);
  return sample;
}

void uses_the_selected_circuit_flow_and_fresh_water_temperatures() {
  const auto inlet = receipt(30, 29000);
  const auto outlet = receipt(26, 30000);
  const auto measured = [&](float flow_lph) {
    return recovery::measured_heat_w(inlet, outlet, flow_lph, 30000, 10000, 0, 4186, 400);
  };
  assert(std::fabs(measured(800) - (-4.0f * 800.0f * 4186.0f / 3600.0f)) < 0.01f);
  assert(std::isfinite(measured(400)));
  assert(std::isnan(measured(399)));
  assert(std::isnan(measured(NAN)));
  assert(std::isnan(recovery::measured_heat_w(inlet, receipt(26, 9999), 800, 30000, 10000, 0, 4186, 400)));
  assert(std::isnan(recovery::measured_heat_w(inlet, receipt(26, 18000), 800, 30000, 10000, 0, 4186, 400)));
}

void missing_circuit_flow_clears_active_recovery() {
  Plant plant;
  plant.tick();
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == recovery::kMaximumExtraW);
  assert(plant.state.balance_wh > 20.0f);

  plant.sample.measured_w =
      recovery::measured_heat_w(receipt(30, 150000), receipt(35, 150000), 0, 150000, 10000, 0, 4186, 400);
  assert(plant.tick() == 0.0f && plant.state.balance_wh == 0.0f);
  plant.sample.measured_w = 4600.0f;
  assert(plant.run(4) == 0.0f && plant.state.balance_wh == 0.0f);
}

void measures_net_defrost_and_pays_from_delivered_surplus() {
  Plant plant;
  plant.sample.measured_w = 4000.0f;
  assert(plant.run(6) == 0.0f);
  assert(plant.state.balance_wh == 0.0f);

  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 1000.0f);
  assert(std::fabs(plant.state.balance_wh - 200.0f) < 0.02f);

  plant.sample.measured_w = 4500.0f;
  assert(plant.run(12) == 1000.0f);
  assert(std::fabs(plant.state.balance_wh - 200.0f) < 0.02f);

  plant.sample.measured_w = 6000.0f;
  assert(plant.run(37) == 1000.0f);
  assert(std::fabs(plant.state.balance_wh - 100.0f) < 0.02f);
  assert(plant.run(36) == 0.0f);
  assert(plant.state.phase == recovery::Phase::READY && plant.state.balance_wh == 0.0f);
}

void measures_through_setpoint_crossings_during_defrost() {
  Plant plant;
  plant.sample.room_c = 20.0f;
  assert(plant.tick() == 0.0f);
  plant.defrost(6, -1000.0f);
  plant.sample.room_c = 20.1f;
  plant.defrost(3, -1000.0f);
  plant.sample.room_c = 19.9f;
  plant.defrost(3, -1000.0f);

  assert(plant.finish_defrost(5000.0f) == recovery::kMaximumExtraW);
  assert(std::fabs(plant.state.balance_wh - 200.0f) < 0.02f);
}

void waits_at_setpoint_and_stops_when_the_room_recovers() {
  Plant plant;
  plant.sample.room_c = 20.0f;
  plant.tick();
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);
  assert(std::fabs(plant.state.balance_wh - 200.0f) < 0.02f);

  plant.sample.measured_w = 6000.0f;
  assert(plant.run(37) == 0.0f);
  assert(std::fabs(plant.state.balance_wh - 100.0f) < 0.02f);

  plant.sample.room_c = 19.9f;
  assert(plant.tick() == recovery::kMaximumExtraW);
  assert(!plant.state.recovery_requested);
  plant.sample.room_c = 20.0f;
  assert(plant.tick() == 0.0f && plant.state.balance_wh > 90.0f);

  plant.sample.room_c = 19.9f;
  assert(plant.tick() == recovery::kMaximumExtraW);
  plant.state.recovery_requested = true;
  plant.sample.room_c = 20.0f;
  assert(plant.tick() == 0.0f && plant.state.balance_wh == 0.0f);
  plant.sample.room_c = 19.9f;
  assert(plant.tick() == 0.0f);
}

void reaching_setpoint_on_the_next_defrost_starts_a_new_session() {
  Plant plant;
  plant.tick();
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == recovery::kMaximumExtraW);
  plant.state.recovery_requested = true;

  plant.sample.room_c = 20.0f;
  plant.defrost(1, -4000.0f);
  assert(plant.state.balance_wh == 0.0f && plant.state.began_ms == plant.sample.now_ms);

  plant.sample.defrost = false;
  plant.sample.room_c = 19.9f;
  plant.sample.measured_w = 5000.0f;
  assert(plant.run(3) == 0.0f && plant.state.balance_wh == 25.0f);
  assert(plant.tick() == recovery::kMaximumExtraW);
}

void balance_expires_while_waiting_at_setpoint() {
  Plant plant;
  plant.sample.room_c = 20.0f;
  plant.tick();
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);
  assert(plant.state.balance_wh > recovery::kMinimumBalanceWh);

  assert(plant.run(recovery::kMaximumSessionMs / 10000) == 0.0f && plant.state.balance_wh == 0.0f);
  plant.sample.room_c = 19.9f;
  assert(plant.tick() == 0.0f);
}

void peer_surplus_offsets_cycle_deficit() {
  Plant plant;
  plant.tick();
  plant.defrost(9, 7000.0f);
  plant.defrost(6, 2000.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);
  assert(plant.state.balance_wh == 0.0f);
}

void adjacent_cycles_pause_repayment_and_share_the_cap_and_deadline() {
  Plant plant;
  plant.tick();
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 1000.0f);
  plant.state.recovery_requested = true;

  plant.defrost(24, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 1000.0f);
  assert(plant.state.balance_wh == recovery::kMaximumBalanceWh);
  assert(plant.run(181) == 0.0f);
  assert(plant.state.balance_wh == 0.0f);
}

void discards_incomplete_and_invalid_episodes() {
  Plant plant;
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);

  plant.defrost(12, -1000.0f);
  plant.sample.eligible = false;
  assert(plant.tick() == 0.0f);
  plant.sample.eligible = true;
  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);

  plant.defrost(12, -1000.0f);
  plant.sample.now_ms += recovery::kMaximumGapMs;
  assert(plant.tick() == 0.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);

  plant.defrost(12, -1000.0f);
  assert(plant.finish_defrost(5000.0f) == 1000.0f);
  plant.sample.setpoint_c = 19.5f;
  assert(plant.tick() == 0.0f && plant.state.balance_wh == 0.0f);

  plant.tick();
  plant.defrost(12, -1000.0f);
  plant.sample.flow_route = 3;
  assert(plant.tick() == 0.0f);
  assert(plant.finish_defrost(5000.0f) == 0.0f);
}

dispatch::DispatchInput running_duo() {
  dispatch::DispatchInput in;
  in.duo = true;
  in.performance_valid = true;
  in.requested_w = 5000.0f;
  for (auto* hp : {&in.hp1, &in.hp2}) {
    hp->candidate.previous_applied_level = 3;
    hp->candidate.available_for_start = true;
    hp->levels[3] = {true, true, true, 2500.0f, 650.0f, 43};
    hp->levels[4] = {true, true, true, 2900.0f, 780.0f, 49};
    hp->levels[5] = {true, true, true, 3250.0f, 910.0f, 55};
  }
  return in;
}

void extra_dispatch_keeps_normal_capacity_deficit_and_topology() {
  auto in = running_duo();
  dispatch::DispatchTuning tuning{2000.0f, 2100.0f};
  const dispatch::DispatchDecision normal{3, 3, 0, dispatch::Reason::KEEP_CURRENT, 6500.0f, 0.0f, 5000.0f, true, false};
  auto result = normal;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, INFINITY, result) == 800.0f);
  assert(result.hp1_level == 4 && result.hp2_level == 4 && result.owner_hp == normal.owner_hp);
  assert(result.reason == dispatch::Reason::DEFROST_RECOVERY);
  assert(result.expected_w == normal.expected_w);
  assert(result.capacity_w == normal.capacity_w && result.deficit_w == normal.deficit_w && !result.saturated);

  result = normal;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, 5500.0f, result) == 400.0f);
  result = normal;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, NAN, result) == 0.0f);
  tuning.soft_limit_w = 1400.0f;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, 8000.0f, result) == 0.0f);
  assert(result.hp1_level == 3 && result.hp2_level == 3);

  tuning.soft_limit_w = 2000.0f;
  in.hp1.feedback_hold_level = 3;
  in.hp2.feedback_hold_level = 3;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, 8000.0f, result) == 0.0f);
  in = running_duo();
  in.hp2.candidate.previous_applied_level = 0;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, 8000.0f, result) == 0.0f);
  in = running_duo();
  in.hp1.valve_defrost = true;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, 8000.0f, result) == 0.0f);
}

void extra_dispatch_can_upshift_a_single_running_unit() {
  auto in = running_duo();
  in.duo = false;
  in.hp2 = {};
  in.requested_w = 2500.0f;
  const dispatch::DispatchTuning tuning{1500.0f, 1700.0f};
  const dispatch::DispatchDecision normal{3, 0, 1, dispatch::Reason::KEEP_CURRENT, 3250.0f, 0.0f, 2500.0f, true, false};
  auto result = normal;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, INFINITY, result) == 750.0f);
  assert(result.hp1_level == 5 && result.hp2_level == 0);
  assert(result.capacity_w == normal.capacity_w && result.expected_w == normal.expected_w);

  result = normal;
  in.hp1.valve_defrost = true;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, INFINITY, result) == 0.0f);
  in.hp1.valve_defrost = false;
  in.hp1.candidate.previous_applied_level = 0;
  assert(dispatch::apply_defrost_recovery(in, tuning, 1000.0f, INFINITY, result) == 0.0f);
}

}  // namespace

int main() {
  uses_the_selected_circuit_flow_and_fresh_water_temperatures();
  missing_circuit_flow_clears_active_recovery();
  measures_net_defrost_and_pays_from_delivered_surplus();
  measures_through_setpoint_crossings_during_defrost();
  waits_at_setpoint_and_stops_when_the_room_recovers();
  reaching_setpoint_on_the_next_defrost_starts_a_new_session();
  balance_expires_while_waiting_at_setpoint();
  peer_surplus_offsets_cycle_deficit();
  adjacent_cycles_pause_repayment_and_share_the_cap_and_deadline();
  discards_incomplete_and_invalid_episodes();
  extra_dispatch_keeps_normal_capacity_deficit_and_topology();
  extra_dispatch_can_upshift_a_single_running_unit();
}
