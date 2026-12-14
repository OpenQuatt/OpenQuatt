#include <cmath>
#include <initializer_list>
#include <assert.h>
#include <math.h>
#include <string.h>

#include "../../openquatt/includes/control/oq_flow_control_logic.h"

namespace {

using namespace oq_flow_control;

void test_stale_zero_should_not_cause_dip() {
  // Repro for #464: PV 0 during 20s hold (2 ticks dt=10), then 824 at first PI.
  // Old logic seeded sp_f=0 -> ramp to 250 -> e=-574 -> iPWM 400->452.
  // Fixed logic keeps sp_f=NAN during hold -> seeds to 824 -> small error.
  State s;
  s.startup_hold = 2;
  s.sp_f = NAN;
  s.integral = 0;
  s.last_e = 0;

  PiInputs in{};
  in.sp_target = 800.0f;
  in.kp = 0.09f;
  in.ki = 0.0012f;
  in.dt = 10.0f;
  in.pwm_seed = 400;

  // Two hold ticks with pv 0 (stale)
  in.pv = 0.0f;
  auto r1 = update_pi(s, in);
  assert(r1.in_startup_hold);
  assert(isnan(s.sp_f));  // fix: remains NAN
  assert(r1.pwm == 400);
  assert(s.startup_hold == 1);

  auto r2 = update_pi(s, in);
  assert(r2.in_startup_hold);
  assert(isnan(s.sp_f));
  assert(r2.pwm == 400);
  assert(s.startup_hold == 0);

  // First real PI with actual flow ~824
  in.pv = 824.0f;
  auto r3 = update_pi(s, in);
  assert(!r3.in_startup_hold);
  assert(!r3.failsafe);
  // sp_f should have been seeded to pv (824) then ramped towards 800 -> 800? or 824->800 ramp limited but close
  // With pv 824, sp_target 800, sp_f seeded to 824, then ramp down by 15*10=150 towards 800 => sp_f=800? Actually
  // d=800-824=-24, max_step=150, so sp_f=800 Then e = 800-824 = -24 -> deadband? 24 outside deadband 10 -> e=-24 u =
  // kp*e = -2.16 plus small integral, limited to -80 (u_down 80) -> pwm = 400 - (-2) = ~402 (slightly softer) Crucially
  // NOT 452.
  assert(r3.pwm < 430);  // no large 452 jump
  assert(r3.pwm > 380 && r3.pwm < 430);
  // Extra tick should stay stable around 400-420, not drift to 477
  in.pwm_seed = r3.pwm;
  in.pv = 816.0f;
  auto r4 = update_pi(s, in);
  assert(r4.pwm < 430);
}

void test_low_flow_should_pump_harder() {
  // Countercase 1: truly low flow at end of hold should pump harder (lower iPWM)
  State s;
  s.startup_hold = 2;
  s.sp_f = NAN;
  PiInputs in{};
  in.sp_target = 800;
  in.kp = 0.09f;
  in.ki = 0.0012f;
  in.dt = 10;
  in.pwm_seed = 400;
  in.pv = 0;
  update_pi(s, in);
  update_pi(s, in);
  // Now pv 350 (low)
  in.pv = 350.0f;
  auto r = update_pi(s, in);
  assert(!r.failsafe);
  // e = sp_f - pv, sp_f seeded to 350 then ramp to 600 (250 step) => e ~250 -> positive -> u positive -> pwm = 400 -
  // positive = <400 (harder)
  assert(r.pwm < 400);
  assert(r.pwm >= 50);
}

void test_pv_around_target_no_big_step() {
  State s;
  s.startup_hold = 0;
  s.sp_f = 800;  // already at target
  s.integral = 0;
  PiInputs in{};
  in.sp_target = 800;
  in.pv = 805;
  in.kp = 0.09f;
  in.ki = 0.0012f;
  in.dt = 10;
  in.pwm_seed = 410;
  auto r = update_pi(s, in);
  // e = 800-805 = -5 -> deadband -> 0 -> u ~0 -> pwm unchanged
  assert(r.pwm == 410 || r.pwm == 409 || r.pwm == 411);
}

void test_nan_flow_failsafe() {
  State s;
  s.startup_hold = 0;
  s.sp_f = 400;
  PiInputs in{};
  in.sp_target = 800;
  in.pv = NAN;
  in.kp = 0.09f;
  in.ki = 0.0012f;
  in.dt = 10;
  in.pwm_seed = 400;
  auto r = update_pi(s, in);
  assert(r.failsafe);
  assert(r.pwm == 850);
  assert(isnan(s.sp_f));
}

void test_compute_start_pwm() {
  // CM100 commissioning always uses commissioning PWM (400), not last_good
  int start = compute_start_pwm(true, 400, 440, false, 460);
  assert(start == 400);
  int start_cooling = compute_start_pwm(true, 400, 440, true, 460);
  assert(start_cooling == 400);
  // Outside CM100 uses last_good per bank
  int start_auto = compute_start_pwm(false, 400, 440, false, 460);
  assert(start_auto == 440);
  int start_auto_cooling = compute_start_pwm(false, 400, 440, true, 460);
  assert(start_auto_cooling == 460);
  // Invalid last_good falls back to the fixed C++ default.
  int start_fallback = compute_start_pwm(false, 400, 0, false, 460);
  assert(start_fallback == kAutoStartFallbackIpwm);
  int start_fallback_cooling = compute_start_pwm(false, 400, 440, true, 900);
  assert(start_fallback_cooling == kAutoStartFallbackIpwm);
  int start_fallback_comm = compute_start_pwm(true, 400, 0, false, 460);
  assert(start_fallback_comm == 400);
}

void test_auto_start_ignores_a_saved_frost_command_after_frost() {
  assert(compute_start_pwm(false, 400, 800, false, 0) == 800);
  assert(compute_start_pwm(false, 400, 800, false, 0, 800) == 440);
  assert(compute_start_pwm(false, 400, 409, false, 0, 800) == 409);
  assert(compute_start_pwm(false, 400, 409, true, 800, 800) == 440);
}

void test_confirmed_common_pump_pwm() {
  oq_sources::RawFloatReceipt primary, peer;
  constexpr uint64_t now_ms = 50'000;
  constexpr uint64_t max_age_ms = 45'000;
  constexpr int frost_pwm = 800;
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);

  primary.observe(415, 10'000, true);
  assert(confirmed_common_pump_pwm(primary, nullptr, now_ms, max_age_ms, frost_pwm) == 415);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);

  peer.observe(415, 20'000, true);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 415);
  peer.invalidate();
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);
  peer.observe(409, 20'000, true);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);
  peer.observe(415, 4'999, true);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);

  primary.observe(1000, 20'000, true);
  assert(confirmed_common_pump_pwm(primary, nullptr, now_ms, max_age_ms, frost_pwm) == 0);
  primary.observe(0, 20'000, true);
  assert(confirmed_common_pump_pwm(primary, nullptr, now_ms, max_age_ms, frost_pwm) == 0);
  primary.observe(415, 20'000, false);
  assert(confirmed_common_pump_pwm(primary, nullptr, now_ms, max_age_ms, frost_pwm) == 0);
}

void test_confirmed_common_pump_pwm_rejects_frost_command() {
  oq_sources::RawFloatReceipt primary, peer;
  constexpr uint64_t now_ms = 50'000;
  constexpr uint64_t max_age_ms = 45'000;
  constexpr int frost_pwm = 800;
  primary.observe(frost_pwm, 20'000, true);
  peer.observe(frost_pwm, 20'000, true);

  assert(confirmed_common_pump_pwm(primary, nullptr, now_ms, max_age_ms, frost_pwm) == 0);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, frost_pwm) == 0);
  assert(confirmed_common_pump_pwm(primary, &peer, now_ms, max_age_ms, 625) == frost_pwm);
}

void test_local_flow_selection() {
  assert(select_local_flow(false, 720.0f, 400.0f, 150.0f) == 720.0f);
  assert(isnan(select_local_flow(false, NAN, 400.0f, 150.0f)));
  assert(select_local_flow(true, 700.0f, 720.0f, 150.0f) == 710.0f);
  assert(select_local_flow(true, 0.0f, 720.0f, 150.0f) == 720.0f);
  assert(select_local_flow(true, NAN, 720.0f, 150.0f) == 720.0f);
  assert(select_local_flow(true, 700.0f, NAN, 150.0f) == 700.0f);
  assert(isnan(select_local_flow(true, NAN, NAN, 150.0f)));
}

void test_local_flow_receipt_tracks_the_selected_contributors() {
  oq_sources::RawFloatReceipt primary, secondary;
  primary.observe(0.0f, 1000, true);
  secondary.observe(120.0f, 2000, true);
  const auto average = local_flow_selection(true, 0.0f, 120.0f, 150.0f);
  const auto sample = local_flow_receipt(average, primary, 0.0f, secondary, 120.0f);
  assert(sample.valid && sample.value == 60.0f && sample.received_ms == 1000U);
  assert(!local_flow_receipt(average, {}, 0.0f, secondary, 120.0f).valid);
  secondary.observe(600.0f, 3000, true);
  assert(!local_flow_receipt(average, primary, 0.0f, secondary, 120.0f).valid);
  const auto maximum = local_flow_selection(true, 0.0f, 600.0f, 150.0f);
  const auto recovered = local_flow_receipt(maximum, {}, 0.0f, secondary, 600.0f);
  assert(recovered.valid && recovered.value == 600.0f && recovered.received_ms == 3000U);
}

void test_circulation_aggregate_uses_only_fresh_producers() {
  oq_sources::RawFloatReceipt controller, hp2;
  constexpr uint64_t max_age_ms = 30000U;
  constexpr uint64_t now_ms = 50000U;
  controller.observe(550.0f, 49000U, true);
  hp2.observe(500.0f, 49000U, true);
  const auto selected_flow = [&] {
    return select_local_flow(true, fresh_flow_lph(controller, now_ms, max_age_ms),
                             fresh_flow_lph(hp2, now_ms, max_age_ms), 150.0f);
  };
  assert(selected_flow() == 525.0f);
  hp2.invalidate();
  assert(selected_flow() == 550.0f);
  hp2.observe(500.0f, now_ms - max_age_ms - 1U, true);
  assert(selected_flow() == 550.0f);
  controller.invalidate();
  assert(isnan(selected_flow()));
  hp2.observe(500.0f, now_ms - max_age_ms, true);
  assert(selected_flow() == 500.0f);
}

void test_normal_cooling_and_manual_flow_setpoint_selection() {
  assert(!uses_cooling_setpoint(2, false, 0, 0));
  assert(uses_cooling_setpoint(5, false, 0, 0));
  assert(uses_cooling_setpoint(100, true, 1, 0));
  assert(uses_cooling_setpoint(100, true, 0, 1));
  assert(!uses_cooling_setpoint(100, true, 2, 2));

  assert(select_flow_setpoint(false, 500.0f, false, 900.0f, 800.0f) == 800.0f);
  assert(select_flow_setpoint(false, 500.0f, true, 900.0f, 800.0f) == 900.0f);
  assert(select_flow_setpoint(true, 500.0f, true, 900.0f, 800.0f) == 500.0f);
}

void test_flow_mismatch_hold_hysteresis_and_pump_gate() {
  const oq_flow::PumpRelayState running{true, true};
  const oq_flow::PumpRelayState stopped{true, false};
  MismatchState state;
  MismatchInputs inputs{true, running, running, 500.0f, 800.0f, 150.0f, 25.0f, 1000, 30000};

  assert(!update_mismatch(state, inputs));
  inputs.now_ms = 30999;
  assert(!update_mismatch(state, inputs));
  inputs.now_ms = 31000;
  assert(update_mismatch(state, inputs));

  inputs.hp2_flow_lph = 630.0f;  // Difference 130: above off threshold 125.
  assert(update_mismatch(state, inputs));
  inputs.hp2_flow_lph = 620.0f;  // Difference 120: below off threshold.
  assert(!update_mismatch(state, inputs));

  inputs.hp1_pump = stopped;
  inputs.hp2_pump = stopped;
  inputs.hp2_flow_lph = 800.0f;
  assert(!update_mismatch(state, inputs));
  assert(!state.timer_running);
}

void test_flow_mismatch_hold_is_rollover_safe() {
  const oq_flow::PumpRelayState running{true, true};
  MismatchState state;
  MismatchInputs inputs{true, running, running, 500.0f, 800.0f, 150.0f, 25.0f, 0xFFFFFF00UL, 1000};
  assert(!update_mismatch(state, inputs));
  inputs.now_ms = 0x000002E7UL;
  assert(!update_mismatch(state, inputs));
  inputs.now_ms = 0x000002E8UL;
  assert(update_mismatch(state, inputs));
}

void test_postflow_recovery() {
  for (uint8_t pumps : {1, 2, 3}) {
    PostflowSample sample{};
    sample.route = 4;
    sample.pumps = pumps;
    PostflowRecovery recovery{};
    auto update = [&](uint64_t oldest, uint64_t newest, float flow, int applied, bool automatic = true) {
      sample.flow.observe(flow, oldest, std::isfinite(flow));
      sample.newest_ms = newest;
      sample.confirmed_pwm = applied;
      recovery.applied = applied;
      return recovery.update(sample, 400, automatic);
    };
    assert(recovery.update(sample, 400, false) == 50);
    assert(update(1000, 2000, 610, 50) == 50);
    assert(update(1000, 2000, 610, 50) == 50);  // same physical receipts
    assert(update(2000, 3000, 610, 50) == 50);  // only one ODU advanced
    assert(update(4000, 5000, 610, 50) == 0);
    assert(update(6000, 6000, 399, 50) == 50);
    assert(update(7000, 7000, 499, 50) == 50);
    assert(update(8000, 8000, 500, 50) == 50);
    assert(update(9000, 9000, 650, 50) == 50);           // unstable
    assert(update(10000, 10000, 650, 50, false) == 50);  // manual cannot release
    sample.invalid = true;
    assert(update(11000, 11000, 650, 50) == 50);
    sample = {};
    recovery = {};
    sample.route = 4;
    sample.pumps = pumps;
    assert(recovery.update(sample, 400) == 50);
    assert(recovery.update(sample, 400) == 50);  // persistent measurement gap
    sample.pumps = 0;                            // link or relay status unknown
    assert(recovery.update(sample, 400, true) == 50);
    sample.pumps = pumps;
    sample.invalid = true;
    recovery = {};
    assert(recovery.update(sample, 400, true) == 50);
  }
}

void test_pump_write_rechecks_owner_and_per_pump_intent() {
  PumpIntent intent;
  const auto flow = pump_owner(2, false, BootPump::NORMAL);
  intent.enter(flow);
  intent.pwm[0] = 300;
  intent.pwm[1] = 650;
  intent.relay = 4096;
  assert(intent.allows(flow, 1, 2015, 300));
  assert(!intent.allows(flow, 1, 2015, 650));
  intent.enter(pump_owner(2, false, BootPump::HOLD));
  assert(!intent.allows(PumpOwner::HOLD, 2, 2015, 650));
  intent.enter(flow);
  assert(!intent.allows(flow, 1, 2015, 300));  // After handoff, the old intent cannot resurrect.
  assert(!intent.allows(flow, 1, 2010, 4096));
  intent.pwm[0] = 375;
  assert(intent.allows(flow, 1, 2015, 375));  // First current normal command succeeds.
  const auto postflow = pump_owner(1, true, BootPump::NORMAL);
  intent.enter(postflow);
  assert(!intent.allows(postflow, 1, 2015, 375));
  intent.pwm[1] = 440;
  assert(intent.allows(postflow, 2, 2015, 440));
  assert(!intent.allows(postflow, 1, 2015, 440));
  assert(!intent.allows(pump_owner(98, false, BootPump::NORMAL), 2, 2015, 440));
  assert(pump_owner(98, true, BootPump::HOLD) == PumpOwner::FROST);
  assert(pump_owner(100, false, BootPump::HOLD) == PumpOwner::SERVICE);
  assert(pump_owner(0, false, BootPump::NORMAL) == PumpOwner::STANDBY);
  assert(pump_owner(0, false, BootPump::HOLD) == PumpOwner::HOLD);
  const auto boot_postflow = pump_owner(1, true, BootPump::POSTFLOW);
  assert(boot_postflow == PumpOwner::BOOT_POSTFLOW);
  intent.pwm[1] = 50;
  assert(intent.allows(postflow, 2, 2015, 50));
  intent.enter(boot_postflow);
  assert(!intent.allows(boot_postflow, 2, 2015, 50));
  intent.pwm[1] = 440;
  intent.enter(postflow);
  assert(!intent.allows(postflow, 2, 2015, 440));
}

void test_boot_postflow_preserves_good_flow_and_a_faster_pump() {
  PostflowSample sample{};
  sample.pumps = 1U;
  oq_sources::RawFloatReceipt pump{};
  const auto allows = [&](int pwm) { return boot_postflow_fallback_allowed(pwm, 400, sample, pump, 150000, 45000); };
  pump.observe(650, 149000, true);
  sample.flow.observe(600, 149000, true);
  assert(!allows(440));  // A proven working pump does not need the stored speed.
  sample.flow.observe(200, 150000, true);
  assert(allows(440));
  pump.observe(850, 150000, true);
  assert(!allows(50) && !allows(850));
  pump.observe(350, 150000, true);
  assert(!allows(440));  // A fresh readback can supersede an already queued fallback.
  pump.observe(350, 100000, true);
  assert(allows(440));  // Older readback does not establish a faster pump.
}

void test_pump_maximum_dispatch_only_restricts_boot_handoff() {
  assert(allow_maximum_pump_write(50, 1, true, false));          // Ordinary postflow retains full recovery.
  assert(!allow_maximum_pump_write(50, 2, false, false, true));  // Provisional boot hold also excludes manual.
  assert(allow_maximum_pump_write(440, 2, false, false, true));
  assert(!allow_maximum_pump_write(50, 2, true, true));   // Avoid a replay after seeding the PI.
  assert(allow_maximum_pump_write(50, 2, false, true));   // Manual ownership outside overname.
  assert(allow_maximum_pump_write(50, 98, true, true));   // Independent frost circulation.
  assert(allow_maximum_pump_write(50, 100, true, true));  // Independent commissioning.
}

void test_handoff_does_not_replay_maximum_during_pi_startup_hold() {
  constexpr int previously_requested_pwm = 440;  // Desired number differs from physical readback.
  bool retained_maximum = true;
  State pi{};
  pi.startup_hold = 2;
  for (int tick = 0; tick < 2; ++tick) {
    const auto step = update_pi(pi, {850, 850, kMinimumIpwm, 0.03f, 0.0008f, 10.0f});
    assert(step.pwm != previously_requested_pwm);  // Writer would enqueue if reached.
    assert(step.pwm == kMinimumIpwm);
    assert(!allow_pump_write_after_handoff(retained_maximum, step.pwm));
  }
  assert(allow_pump_write_after_handoff(retained_maximum, 200));
  assert(allow_pump_write_after_handoff(retained_maximum, kMinimumIpwm));  // Normal PI retains its range.
  retained_maximum = true;
  const auto calculated = update_pi(pi, {650, 850, kMinimumIpwm, 0.03f, 0.0008f, 10.0f});
  assert(!calculated.in_startup_hold && !calculated.failsafe && calculated.error > 0 && calculated.pwm == kMinimumIpwm);
  assert(allow_pump_write_after_handoff(retained_maximum, calculated.pwm, calculated.error > 0));
  assert(!retained_maximum);  // A real normal PI decision is not a replay.
}

void test_execution_mode_labels_are_stable() {
  assert(strcmp(execution_mode_text(ExecutionMode::AUTO), "AUTO") == 0);
  assert(strcmp(execution_mode_text(ExecutionMode::AUTO_FAILSAFE), "AUTO (failsafe)") == 0);
  assert(strcmp(execution_mode_text(ExecutionMode::MANUAL_FLOW), "MANUAL FLOW") == 0);
  assert(strcmp(execution_mode_text(ExecutionMode::CM100_IDLE), "CM100 idle") == 0);
}

}  // namespace

int main() {
  test_stale_zero_should_not_cause_dip();
  test_low_flow_should_pump_harder();
  test_pv_around_target_no_big_step();
  test_nan_flow_failsafe();
  test_compute_start_pwm();
  test_auto_start_ignores_a_saved_frost_command_after_frost();
  test_confirmed_common_pump_pwm();
  test_confirmed_common_pump_pwm_rejects_frost_command();
  test_local_flow_selection();
  test_local_flow_receipt_tracks_the_selected_contributors();
  test_circulation_aggregate_uses_only_fresh_producers();
  test_normal_cooling_and_manual_flow_setpoint_selection();
  test_flow_mismatch_hold_hysteresis_and_pump_gate();
  test_flow_mismatch_hold_is_rollover_safe();
  test_postflow_recovery();
  test_handoff_does_not_replay_maximum_during_pi_startup_hold();
  test_pump_maximum_dispatch_only_restricts_boot_handoff();
  test_pump_write_rechecks_owner_and_per_pump_intent();
  test_boot_postflow_preserves_good_flow_and_a_faster_pump();
  test_execution_mode_labels_are_stable();
  return 0;
}
