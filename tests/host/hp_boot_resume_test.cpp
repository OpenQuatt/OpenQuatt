#include "openquatt/includes/control/oq_hp_boot_resume.h"
#include "openquatt/includes/control/oq_hp_restart_guard.h"
#include "openquatt/includes/control/oq_thermal_request_logic.h"
#include "openquatt/includes/control/oq_thermal_actuator_logic.h"
#include "openquatt/includes/control/oq_compressor_command_guard.h"
#include "openquatt/includes/incidents/oq_hp_incident_engine.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <limits>

using oq_boot_resume::Policy;

static void observe_running(Policy& p, uint32_t now, int level = 7) {
  p.observe(3999, 2, now);
  p.observe(1999, level, now);
  p.observe(2099, 2, now);
  p.observe(2103, 40, now);
}

static void bootstrap_safety_precedes_existing_link_release() {
  Policy boot;
  boot.begin(true, 0);
  oq_incidents::HpIncidentEngine engine;
  for (uint32_t now = 10000; now <= 70000; now += 10000) {
    oq_incidents::RunObservation run;
    run.now_ms = now;
    run.fresh = run.mode_matches_request = run.compressor_frequency_valid = true;
    run.compressor_frequency_hz = 40;
    engine.observe_run(run);
    engine.observe_link_round(now, true);
    observe_running(boot, now);
    const auto out = engine.outputs();
    assert(out.running_confirmed && !out.must_stop);
    const int adopted = boot.update(now, out.must_stop, boot.readback_ready(now), true, out.available_for_start);
    if (now < 70000) {
      assert(!out.available_for_start && adopted == 0 && boot.pending(now));
    } else {
      assert(out.available_for_start && adopted == 7 && !boot.pending(now));
    }
  }
  // A real communication loss retains the existing must-stop during recovery.
  engine.observe_link_round(80000, false);
  engine.observe_link_round(100000, false);
  engine.observe_link_round(120000, false);
  engine.observe_link_round(130000, true);
  const auto recovering = engine.outputs();
  assert(recovering.must_stop && !recovering.available_for_start);
  Policy interrupted;
  interrupted.begin(true, 130000);
  observe_running(interrupted, 130000);
  assert(interrupted.update(130000, recovering.must_stop, true, true, recovering.available_for_start) == 0);
  assert(interrupted.stop_required(130000));
}

static void protective_transition_revokes_regular_writes_without_arming_a_stop() {
  using oq_boot_resume::Cycle;
  using oq_boot_resume::provisional_action;
  using oq_boot_resume::ProvisionalAction;
  Policy boot;
  boot.begin(true, 0);
  observe_running(boot, 41000);
  assert(boot.update(41000, false, true, true, true, oq_boot_resume::Demand::HEAT) == 7);
  boot.set_regular_level(7);
  boot.observe(1999, 7, 41001);
  assert(boot.allows_regular_command(1999, 7));
  // Mode can arrive earlier than the separate protective-cycle bit.
  assert(!boot.observe(2099, 4, 41002));
  assert(boot.provisional() && !boot.stop_required(41002));
  assert(!boot.allows_regular_command(1999, 7) && !boot.confirm_regular(41002));
  assert(provisional_action(Cycle::TRANSITION, true, false, false, true) == ProvisionalAction::HOLD);
  assert(provisional_action(Cycle::TRANSITION, true, false, false, false) == ProvisionalAction::STOP);
  assert(provisional_action(Cycle::PROTECTION, false, false, false, true) == ProvisionalAction::HOLD);
  assert(provisional_action(Cycle::PROTECTION, true, true, false, true) == ProvisionalAction::STOP);
  assert(provisional_action(Cycle::PROTECTION, true, false, false, false) == ProvisionalAction::STOP);
  assert(provisional_action(Cycle::STANDBY, true, false, false, true) == ProvisionalAction::STOP);
  assert(provisional_action(Cycle::HEATING, false, false, true, true) == ProvisionalAction::STOP);
  observe_running(boot, 41003);
  boot.set_regular_level(7);
  assert(!boot.confirm_regular(41003));  // The pre-defrost R1999 receipt cannot release this handoff.
  boot.observe(1999, 7, 41004);
  assert(boot.confirm_regular(41004));
}

static void live_dip_waits_once_then_releases_only_to_the_regular_command() {
  using oq_boot_resume::Demand;
  using oq_boot_resume::Trigger;
  for (const bool demand_returns : {false, true}) {
    Policy boot;
    boot.begin(true, 0, Trigger::CONTROLLER_DIP);
    assert(boot.update(1000, false, false, false, true, Demand::WAIT_OT) == 0);
    for (uint32_t t = 10000; t <= 290000; t += 10000) {
      observe_running(boot, t);
      const auto demand = t < 140000 ? Demand::WAIT_OT : Demand::WAIT_COMMAND;
      assert(boot.update(t, false, true, false, true, demand) == 0);
      assert(boot.pending(t));
    }
    observe_running(boot, 299999);
    // Write guards can evaluate signals, but must never commit adoption.
    assert(boot.update(299999, false, true, true, false, Demand::HEAT) == 0);
    const int adopted =
        boot.update(299999, false, true, demand_returns, true, demand_returns ? Demand::HEAT : Demand::WAIT_COMMAND);
    assert(adopted == (demand_returns ? 7 : 0));
    // The provisional handoff never extends the original boot deadline.
    assert(boot.protection_hold(299999) == demand_returns);
    assert(!boot.protection_hold(300000));
    assert(!boot.pending(300000));
    if (demand_returns) {
      assert(boot.provisional());
      boot.cancel();
      assert(boot.stop_required(300000) && !boot.live_handoff_complete());
    } else {
      assert(boot.update(300000, false, true, true, true, Demand::HEAT) == 0);
      assert(boot.stop_required(300000));
    }
  }
}

static void live_dip_cannot_claim_standby_or_continue_after_a_veto() {
  using oq_boot_resume::Demand;
  using oq_boot_resume::Trigger;
  Policy standby;
  standby.begin(true, 0, Trigger::CONTROLLER_DIP);
  standby.observe(2099, 0, 1000);
  standby.observe(2103, 0, 1001);
  observe_running(standby, 1002);
  assert(standby.update(1002, false, true, true, true, Demand::HEAT) == 0);
  assert(standby.stop_required(1002));

  Policy late;
  late.begin(true, 0, Trigger::CONTROLLER_DIP);
  observe_running(late, 45000);
  assert(late.update(45000, false, true, true, true, Demand::HEAT) == 0);
  assert(late.stop_required(45000));

  for (const unsigned reason : {0, 1, 2}) {
    Policy vetoed;
    vetoed.begin(true, 0, Trigger::CONTROLLER_DIP);
    observe_running(vetoed, 10000);
    assert(vetoed.update(10000, false, true, false, true, Demand::WAIT_OT) == 0);
    // A hard guard (manual stop / flow), lost readback, or confirmed absence of demand.
    assert(vetoed.update(10001, reason == 0, reason != 1, true, true, reason == 2 ? Demand::STOP : Demand::HEAT) == 0);
    assert(vetoed.stop_required(10001));
    assert(vetoed.update(10002, false, true, true, true, Demand::HEAT) == 0);
  }

  Policy never_missing_ot;
  never_missing_ot.begin(true, 0, Trigger::CONTROLLER_DIP);
  observe_running(never_missing_ot, 10000);
  assert(never_missing_ot.update(10000, false, true, false, true, Demand::WAIT_COMMAND) == 0);
  assert(never_missing_ot.pending(119999));
  assert(never_missing_ot.stop_required(120000));  // Only actual OT wait can use the longer budget.
}

static void live_dip_rejects_stale_strategy_and_releases_without_a_timer() {
  using oq_boot_resume::Demand;
  using oq_boot_resume::Input;
  oq_boot_resume::FreshDemand strategy;
  assert(!strategy.ready(Input::OT_MISSING, 80, true));
  assert(!strategy.ready(Input::READY, 80, true));
  assert(!strategy.ready(Input::READY, 81, false));
  assert(strategy.ready(Input::READY, 82, true));
  assert(!strategy.ready(Input::BLOCKED, 82, true));
  assert(!strategy.ready(Input::READY, 82, true));

  Policy boot;
  boot.begin(true, 0, oq_boot_resume::Trigger::CONTROLLER_DIP);
  observe_running(boot, 41000);
  assert(boot.update(41000, false, true, true, false, Demand::HEAT) == 0);
  assert(boot.update(41000, false, true, true, true, Demand::HEAT) == 7);
  assert(boot.provisional() && boot.protection_hold(41001));
  Policy peer = boot;
  peer.set_regular_level(8);
  assert(!boot.allows_regular_command(1999, 8));  // A peer selecting 8 proves nothing for this ODU.
  assert(!boot.allows_regular_command(3999, 0));  // Old standby frame is stale.
  boot.observe(1999, 7, 41001);                   // Same old register before an authorized decision cannot release.
  assert(boot.provisional());
  boot.set_regular_level(9);
  assert(boot.allows_regular_command(1999, 9) && !boot.allows_regular_command(1999, 7));
  boot.observe(1999, 7, 41002);
  assert(boot.provisional());
  boot.observe(1999, 9, 41003);
  assert(boot.provisional());  // Readback alone cannot beat a new safety veto.
  Policy loses_flow = boot;
  loses_flow.cancel();
  assert(!loses_flow.confirm_regular(41003) && loses_flow.stop_required(41003));
  assert(boot.confirm_regular(41003));
  assert(peer.provisional());
  assert(boot.live_handoff_complete() && !boot.protection_hold(41003));
  assert(!boot.stop_required(120000));  // Normal authority persists past the old deadline.
}

static void warm_handoff_waits_for_own_regular_request_tick() {
  Policy first, second;
  first.begin(true, 0);
  second.begin(true, 0);
  observe_running(first, 85000, 6);
  observe_running(second, 85000, 2);
  assert(first.update(85000, false, true, true, true) == 6);

  // HP1 can get a normal decision while HP2 is still suppressed by startup.
  const uint8_t cached_mask = 0x02;
  assert(oq_request::has_regular_handoff_decision(cached_mask, 1, true, true));
  assert(second.update(85001, false, true, true, true) == 2);
  assert(second.provisional());
  assert(!oq_request::has_regular_handoff_decision(cached_mask, 2, true, true));

  // The next ready request tick may legitimately stop OR take over HP2.
  assert(oq_request::has_regular_handoff_decision(0U, 2, true, true));
  assert(!oq_request::has_regular_handoff_decision(0U, 2, false, true));
  assert(!oq_request::has_regular_handoff_decision(0U, 2, true, false));
}

static void a_new_attempt_starts_without_prior_receipts_or_extended_deadline() {
  using oq_boot_resume::Demand;
  using oq_boot_resume::Trigger;

  Policy boot;
  boot.begin(true, 0, Trigger::CONTROLLER_DIP);
  observe_running(boot, 1000);
  assert(boot.update(1000, false, true, false, true, Demand::WAIT_OT) == 0);
  assert(boot.pending(200000));

  constexpr uint32_t restarted = 2000;
  constexpr uint32_t deadline = restarted + oq_boot_resume::INPUT_ACQUISITION_MS;
  boot.begin(true, restarted, Trigger::CONTROLLER_DIP);
  assert(!boot.readback_ready(restarted + 1U) && !boot.safety_seen() && boot.level() == 0);
  assert(boot.update(restarted + 1U, false, false, true, true, Demand::HEAT) == 0);
  assert(boot.pending(deadline - 1U) && !boot.pending(deadline));
  assert(boot.stop_required(deadline));
}

int main() {
  a_new_attempt_starts_without_prior_receipts_or_extended_deadline();
  warm_handoff_waits_for_own_regular_request_tick();
  live_dip_rejects_stale_strategy_and_releases_without_a_timer();
  protective_transition_revokes_regular_writes_without_arming_a_stop();
  live_dip_waits_once_then_releases_only_to_the_regular_command();
  live_dip_cannot_claim_standby_or_continue_after_a_veto();
  bootstrap_safety_precedes_existing_link_release();
  Policy no_demand;
  no_demand.begin(true, 0);
  observe_running(no_demand, 20000);
  assert(no_demand.update(20000, false, true, true, true, oq_boot_resume::Demand::STOP) == 0);
  assert(no_demand.stop_required(20000));

  Policy cold;
  cold.begin(false, 0);
  observe_running(cold, 10000);
  assert(!cold.pending(10000));
  assert(cold.update(10000, false, true, true, true) == 0);

  Policy boot;
  boot.begin(true, 0);
  // Requests can arrive in any order. A missing readback is never a run permit.
  boot.observe(2103, 40, 1000);
  assert(!boot.readback_ready(1000));
  assert(boot.update(1000, false, false, false, true) == 0);
  observe_running(boot, 20000);
  assert(boot.readback_ready(20000));
  // Ordinary/queued writes cannot commit adoption, even with ready inputs.
  assert(boot.update(20000, false, true, true, false) == 0);
  assert(boot.pending(20000));
  assert(boot.update(20000, false, true, true, true) == 7);
  assert(!boot.pending(20000));
  assert(boot.protection_hold(119999));
  assert(!boot.protection_hold(120000));
  assert(boot.update(20001, false, true, true, true) == 0);  // Once only.

  // Comfort can wait while safety is continuously valid. Deadline is fixed.
  Policy waiting;
  waiting.begin(true, 0);
  observe_running(waiting, 20000);
  assert(waiting.update(20000, false, true, false, true) == 0);
  observe_running(waiting, 119999);
  assert(waiting.update(119999, false, true, false, true) == 0);
  assert(waiting.pending(119999));
  assert(!waiting.pending(120000));
  assert(waiting.stop_required(120000));
  assert(waiting.update(120000, false, true, true, true) == 0);
  observe_running(waiting, 120001);
  assert(waiting.update(120001, false, true, true, true) == 0);

  Policy blind;
  blind.begin(true, 0);
  assert(blind.update(44999, false, false, false, true) == 0);
  assert(blind.pending(44999));
  assert(blind.update(45000, false, false, false, true) == 0);
  assert(blind.stop_required(45000));

  // Permission/fault/flow/defrost/oil-return aborts are irreversible. A partial
  // recovery or repeated keepalive must not extend or reopen acquisition.
  Policy aborted;
  aborted.begin(true, 0);
  observe_running(aborted, 10000);
  assert(aborted.update(10000, true, true, true, true) == 0);
  assert(aborted.stop_required(10000));
  observe_running(aborted, 11000);
  assert(aborted.update(11000, false, true, true, true) == 0);

  Policy stale;
  stale.begin(true, 0);
  observe_running(stale, 10000);
  assert(stale.update(10000, false, true, false, true) == 0);
  assert(!stale.readback_ready(25001));
  assert(stale.update(25001, false, false, true, true) == 0);
  assert(stale.stop_required(25001));

  for (auto address : {3999, 1999, 2099, 2103}) {
    Policy stopping;
    stopping.begin(true, 0);
    observe_running(stopping, 10000);
    stopping.observe(address, 0, 10001);
    assert(stopping.stop_required(10001));
    observe_running(stopping, 10002);
    assert(stopping.update(10002, false, true, true, true) == 0);
    Policy invalid;
    invalid.begin(true, 0);
    invalid.observe(address, NAN, 10000);
    assert(invalid.stop_required(10000));
  }
  for (float mode : {1.0f, 3.0f, 4.0f}) {
    Policy other_mode;
    other_mode.begin(true, 0);
    other_mode.observe(2099, mode, 1000);
    assert(other_mode.stop_required(1000));
  }
  Policy hp1, hp2;
  hp1.begin(true, 0);
  hp2.begin(true, 0);
  observe_running(hp1, 10000);
  observe_running(hp2, 10000);
  hp1.cancel();
  assert(hp2.update(10000, false, true, true, true) == 7);

  // millis wrap and exact freshness boundaries.
  Policy wrap;
  constexpr uint32_t start = UINT32_MAX - 10000U;
  wrap.begin(true, start);
  observe_running(wrap, start);
  assert(wrap.readback_ready(start + 15000U));
  assert(!wrap.readback_ready(start + 15001U));
  observe_running(wrap, start + 119999U);
  assert(wrap.update(start + 119999U, false, true, true, true) == 7);

  // Continuation bypasses no new-start rest gate. Once stopped, normal
  // confirmed-off evidence is still required before another start.
  oq_hp_restart_guard::Policy rest;
  rest.configure(240000, 15000);
  rest.invalidate();
  assert(!rest.can_start(20000));
  assert(oq_thermal_actuator::decide_preflight(7, 7, false, 2, 240000, false, false) ==
         oq_thermal_actuator::PreflightBlock::NONE);
  assert(oq_thermal_actuator::decide_preflight(7, 0, false, 2, 240000, false, false) ==
         oq_thermal_actuator::PreflightBlock::HP_REST);

  // Pump and compressor writes queued before inputs change are revalidated;
  // reads remain unmodified (and can therefore feed the ODU watchdog).
  for (uint16_t address : {1999, 3999, 2006, 2010, 2015}) {
    const std::array<uint8_t, 5> write{6, static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address), 0, 0};
    assert(!oq_command_guard::allows(write.data(), write.size(), [](uint16_t, uint16_t) { return false; }));
  }
  const std::array<uint8_t, 5> read{3, 7, 207, 0, 1};
  assert(oq_command_guard::allows(read.data(), read.size(), [](uint16_t, uint16_t) { return false; }));
}
