#include <assert.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include "../../openquatt/includes/control/oq_hp_restart_guard.h"
#include "../../openquatt/includes/control/oq_supervisory_state_logic.h"
#include "../../openquatt/includes/control/oq_thermal_request_logic.h"
#include "../../openquatt/includes/incidents/oq_hp_incident_engine.h"

namespace {

void test_low_load_hysteresis_and_cache() {
  using namespace oq_supervisory_state;
  LowLoadInput input;
  input.now_ms = 1000;
  input.active = true;
  input.raw_heating_request = true;
  input.openquatt_enabled = true;
  input.requested_power_w = 1300.0f;
  input.live_minimum_power_w = 1200.0f;
  input.off_factor = 0.75f;
  input.on_factor = 1.0f;
  input.minimum_hysteresis_w = 200.0f;
  input.fallback_off_w = 900.0f;
  input.fallback_on_w = 1300.0f;
  input.cache_max_ms = 60000;

  auto output = update_low_load(input, {});
  assert(output.source_code == 1);
  assert(output.off_threshold_w == 900.0f);
  assert(output.on_threshold_w == 1200.0f);
  assert(output.state.heat_latched && output.heating_request);

  input.now_ms = 2000;
  input.requested_power_w = 901.0f;
  input.live_minimum_power_w = NAN;
  output = update_low_load(input, output.state);
  assert(output.source_code == 2 && output.heating_request);
  input.requested_power_w = 900.0f;
  output = update_low_load(input, output.state);
  assert(!output.state.heat_latched && !output.heating_request);

  input.now_ms = 62001;
  input.requested_power_w = NAN;
  output = update_low_load(input, output.state);
  assert(output.source_code == 3);
  assert(output.state.heat_latched && output.heating_request);

  input.active = false;
  input.raw_heating_request = false;
  output.state.reentry_block_until_ms = 70000;
  output = update_low_load(input, output.state);
  assert(output.source_code == 0 && !output.heating_request && output.state.reentry_block_until_ms == 0);
}

void test_power_house_low_load_stop_waits_for_minimum_runtime() {
  using namespace oq_supervisory_state;
  constexpr uint32_t started_ms = 10000;
  constexpr uint32_t minimum_runtime_ms = 300000;
  LowLoadInput input;
  input.active = input.raw_heating_request = input.openquatt_enabled = true;
  input.live_minimum_power_w = 2400.0f;
  input.now_ms = started_ms + 100000;
  input.requested_power_w = 2500.0f;
  auto output = update_low_load(input, {});

  const auto hold = [&](bool heat_allowed = true, bool running = true) {
    return defer_power_house_low_load_stop(
        output, input.requested_power_w, heat_allowed, running,
        oq_request::min_runtime_window_active(input.now_ms, started_ms, minimum_runtime_ms));
  };
  assert(output.heating_request && !hold());

  input.requested_power_w = output.off_threshold_w;
  output = update_low_load(input, output.state);
  assert(!output.heating_request && hold());
  assert(!hold(false) && !hold(true, false));

  input.requested_power_w = output.on_threshold_w - 1.0f;
  output = update_low_load(input, output.state);
  input.now_ms = started_ms + minimum_runtime_ms - 1;
  assert(!output.heating_request && hold());
  ++input.now_ms;
  assert(!hold());

  --input.now_ms;
  input.requested_power_w = output.on_threshold_w;
  output = update_low_load(input, output.state);
  assert(output.heating_request && !hold());

  input.requested_power_w = 0.0f;
  output = update_low_load(input, output.state);
  assert(!output.heating_request && !hold());
  input.requested_power_w = NAN;
  assert(!hold());
}

void test_power_house_duo_low_load_hold_requires_a_confirmed_stopped_peer() {
  using oq_supervisory_state::select_power_house_low_load_hold_hp;
  assert(select_power_house_low_load_hold_hp(0, true, false, false, true) == 1);
  assert(select_power_house_low_load_hold_hp(1, true, false, false, true) == 1);
  assert(select_power_house_low_load_hold_hp(0, false, true, true, false) == 2);
  assert(select_power_house_low_load_hold_hp(2, false, true, true, false) == 2);

  assert(select_power_house_low_load_hold_hp(0, true, true, false, false) == 0);
  assert(select_power_house_low_load_hold_hp(1, true, false, false, false) == 0);
  assert(select_power_house_low_load_hold_hp(2, false, true, false, false) == 0);
  assert(select_power_house_low_load_hold_hp(0, false, false, true, true) == 0);

  assert(select_power_house_low_load_hold_hp(1, false, true, true, false) == 0);
  assert(select_power_house_low_load_hold_hp(2, true, false, false, true) == 0);
}

void test_low_load_reentry_release_and_invalid_tuning() {
  using namespace oq_supervisory_state;
  LowLoadInput input;
  input.now_ms = 1000;
  input.active = true;
  input.raw_heating_request = true;
  input.openquatt_enabled = true;
  input.requested_power_w = 1000.0f;
  input.cache_max_ms = 1000;
  LowLoadState state;
  state.reentry_block_until_ms = 2000;
  auto output = update_low_load(input, state);
  assert(output.reentry_block_active);
  assert(output.off_threshold_w == 900.0f && output.on_threshold_w == 1300.0f);

  input.requested_power_w = 1300.0f;
  output = update_low_load(input, output.state);
  assert(!output.reentry_block_active && output.state.reentry_block_until_ms == 0);

  input.openquatt_enabled = false;
  input.off_factor = std::numeric_limits<float>::infinity();
  input.on_factor = std::numeric_limits<float>::infinity();
  output = update_low_load(input, output.state);
  assert(output.off_threshold_w == 900.0f && output.on_threshold_w == 1300.0f);
  assert(!output.heating_request);

  LowLoadState rollover;
  rollover.cached_minimum_power_w = 1200.0f;
  rollover.cached_minimum_power_updated_ms = UINT32_MAX - 20;
  input.openquatt_enabled = true;
  input.now_ms = 29;
  input.requested_power_w = 1300.0f;
  input.cache_max_ms = 50;
  output = update_low_load(input, rollover);
  assert(output.source_code == 2);
  input.now_ms = 30;
  output = update_low_load(input, output.state);
  assert(output.source_code == 3);
}

void test_low_load_minimum_off_does_not_restart_preflow() {
  using namespace oq_supervisory_state;
  // Issue #871: 1500 W correctly stops below 1600 W, but a 60 s cache used to
  // expire during the 240 s rest and re-arm preflow at the 1300 W fallback.
  constexpr uint32_t stopped_ms = 1000000;
  constexpr uint32_t minimum_off_ms = 240000;
  oq_hp_restart_guard::Policy rest;
  assert(rest.configure(minimum_off_ms, 30000));
  rest.observe_stopped(stopped_ms);
  oq_incidents::DerivedOutputs stopped;
  stopped.link_state = oq_incidents::LinkState::HEALTHY;
  stopped.run_state = oq_incidents::RunState::STOPPED;
  stopped.stop_confirmed = true;
  LowLoadInput input;
  input.now_ms = stopped_ms;
  input.active = true;
  input.raw_heating_request = true;
  input.openquatt_enabled = true;
  input.requested_power_w = 1500.0f;
  input.live_minimum_power_w = 2527.63f;
  input.cache_max_ms = 60000;
  auto output = update_low_load(input, {true});
  assert(!output.heating_request && output.off_threshold_w == 1600.0f && output.on_threshold_w == 2200.0f);

  for (uint32_t elapsed_ms = 10000; elapsed_ms <= minimum_off_ms; elapsed_ms += 10000) {
    input.now_ms = stopped_ms + elapsed_ms;
    rest.observe_stopped(input.now_ms);
    const bool resting = low_load_minimum_off_active(stopped, 0, rest.remaining_ms(input.now_ms));
    assert(resting == (elapsed_ms < minimum_off_ms));
    assert(rest.can_start(input.now_ms) == !resting);
    input.live_minimum_power_w = resting ? NAN : 2527.63f;
    input.cache_max_ms = low_load_cache_duration_ms(60000, minimum_off_ms, resting, false);
    output = update_low_load(input, output.state);
    assert(output.source_code == (resting ? 2 : 1));
    assert(!output.state.heat_latched && !output.heating_request);
    assert(output.off_threshold_w == 1600.0f && output.on_threshold_w == 2200.0f);
    assert(output.state.cached_minimum_power_updated_ms == (resting ? stopped_ms : input.now_ms));
    const auto startup = power_house_start(input.now_ms, output.heating_request, true, false, 30000, {});
    assert(!startup.preflow_request && !startup.heating_request);
  }

  // Genuine demand still passes the unchanged latch/confirmation path.
  input.requested_power_w = 2200.0f;
  output = update_low_load(input, output.state);
  assert(output.heating_request);
  auto startup = power_house_start(input.now_ms, output.heating_request, true, false, 30000, {});
  assert(startup.preflow_request && !startup.heating_request);
  startup = power_house_start(input.now_ms + 30000, output.heating_request, true, false, 30000, startup.state);
  assert(startup.heating_request && !startup.preflow_request);
}

void test_low_load_cache_only_extends_for_normal_rest() {
  using namespace oq_supervisory_state;
  using namespace oq_incidents;
  DerivedOutputs stopped;
  stopped.link_state = LinkState::HEALTHY;
  stopped.run_state = RunState::STOPPED;
  stopped.stop_confirmed = true;
  assert(low_load_minimum_off_active(stopped, 0, 240000));
  assert(!low_load_minimum_off_active(stopped, 1, 240000));
  assert(!low_load_minimum_off_active(stopped, 0, 0));
  stopped.protection_state = ProtectionState::LIMITED;
  assert(low_load_minimum_off_active(stopped, 0, 240000));
  stopped.protection_state = ProtectionState::CLEAR;
  for (auto state : {ProtectionState::START_BLOCKED, ProtectionState::FAULT_ACTIVE, ProtectionState::FAULT_RECOVERY}) {
    auto fault = stopped;
    fault.protection_state = state;
    assert(!low_load_minimum_off_active(fault, 0, 240000));
  }
  for (auto state : {LinkState::BOOTSTRAP, LinkState::SUSPECT, LinkState::LOST, LinkState::RECOVERING}) {
    auto offline = stopped;
    offline.link_state = state;
    assert(!low_load_minimum_off_active(offline, 0, 240000));
  }
  for (auto state : {RunState::UNKNOWN, RunState::RUNNING, RunState::STOPPING, RunState::STOP_UNCONFIRMED}) {
    auto running = stopped;
    running.run_state = state;
    assert(!low_load_minimum_off_active(running, 0, 240000));
  }
  auto unknown = stopped;
  unknown.stop_confirmed = false;
  assert(!low_load_minimum_off_active(unknown, 0, 240000));
  for (bool DerivedOutputs::* flag :
       {&DerivedOutputs::must_stop, &DerivedOutputs::fault_active, &DerivedOutputs::running_confirmed,
        &DerivedOutputs::stop_confirmation_pending, &DerivedOutputs::stop_unconfirmed}) {
    auto unsafe = stopped;
    unsafe.*flag = true;
    assert(!low_load_minimum_off_active(unsafe, 0, 240000));
  }

  // A failed Duo peer cannot extend ordinary model dropouts while the other
  // compressor is running. A healthy stopped peer may finish its real rest.
  auto failed_peer = stopped;
  failed_peer.must_stop = true;
  const bool running_or_fault =
      low_load_minimum_off_active(stopped, 1, 240000) || low_load_minimum_off_active(failed_peer, 0, 240000);
  assert(low_load_cache_duration_ms(60000, 240000, running_or_fault, true) == 60000);
  const bool healthy_rest_or_fault =
      low_load_minimum_off_active(stopped, 0, 1) || low_load_minimum_off_active(failed_peer, 0, 240000);
  assert(low_load_cache_duration_ms(60000, 240000, healthy_rest_or_fault, false) == 300000);
  // A running healthy peer keeps the original dropout deadline too.
  assert(low_load_cache_duration_ms(60000, 240000, healthy_rest_or_fault, true) == 60000);
}

void test_low_load_minimum_off_cache_limits() {
  using namespace oq_supervisory_state;
  assert(low_load_cache_duration_ms(60000, 240000, false, false) == 60000);
  assert(low_load_cache_duration_ms(60000, 240000, true, false) == 300000);
  assert(low_load_cache_duration_ms(60000, 0, true, false) == 60000);
  assert(low_load_cache_duration_ms(UINT32_MAX - 10, 240000, true, false) == UINT32_MAX);

  LowLoadInput input;
  input.active = true;
  input.raw_heating_request = true;
  input.openquatt_enabled = true;
  input.requested_power_w = 1500.0f;
  input.cache_max_ms = low_load_cache_duration_ms(60000, 240000, true, false);
  input.now_ms = 301000;
  LowLoadState cached{false, 2527.63f, 1000};
  auto output = update_low_load(input, cached);
  assert(output.source_code == 2 && !output.heating_request);
  input.now_ms++;
  output = update_low_load(input, output.state);
  assert(output.source_code == 3 && output.heating_request);

  // No rest or no previous model keeps the existing missing-model fallback.
  input.now_ms = 62000;
  input.cache_max_ms = low_load_cache_duration_ms(60000, 240000, false, false);
  output = update_low_load(input, cached);
  assert(output.source_code == 3 && output.heating_request);
  input.cache_max_ms = low_load_cache_duration_ms(60000, 240000, true, false);
  output = update_low_load(input, {});
  assert(output.source_code == 3 && output.heating_request);

  cached.cached_minimum_power_updated_ms = UINT32_MAX - 200000;
  input.now_ms = 99999;
  output = update_low_load(input, cached);
  assert(output.source_code == 2 && !output.heating_request);
  input.now_ms++;
  output = update_low_load(input, output.state);
  assert(output.source_code == 3 && output.heating_request);
}

void test_request_confirmation() {
  using namespace oq_supervisory_state;
  auto output = confirm_request(0, true, true, 1000, {});
  assert(output.state.timing && !output.confirmed);
  output = confirm_request(999, true, true, 1000, output.state);
  assert(!output.confirmed);
  output = confirm_request(1000, true, true, 1000, output.state);
  assert(output.confirmed);
  output = confirm_request(1001, false, true, 1000, output.state);
  assert(!output.state.timing && !output.confirmed);
  output = confirm_request(1002, true, true, 0, output.state);
  assert(!output.state.timing && output.confirmed);
  output = confirm_request(1003, true, false, 1000, output.state);
  assert(!output.state.timing && output.confirmed);

  ConfirmationState rollover{true, UINT32_MAX - 20};
  output = confirm_request(29, true, true, 50, rollover);
  assert(output.confirmed);

  auto startup = power_house_start(2000, true, true, false, 30000, {});
  assert(!startup.heating_request && startup.preflow_request && startup.state.timing);
  startup = power_house_start(31999, true, true, false, 30000, startup.state);
  assert(!startup.heating_request && startup.preflow_request);
  startup = power_house_start(32000, true, true, false, 30000, startup.state);
  assert(startup.heating_request && !startup.preflow_request);
  startup = power_house_start(33000, true, true, true, 30000, {});
  assert(startup.heating_request && !startup.preflow_request && !startup.state.timing);
  startup = power_house_start(34000, false, true, false, 30000, startup.state);
  assert(!startup.heating_request && !startup.preflow_request && !startup.state.timing);
}

void test_first_heating_preflow_overlaps_sensor_acquisition() {
  using namespace oq_supervisory_state;
  assert(start_heating_preflow(true, false, false, 0, 0, 1));
  const uint32_t until = 31000;
  assert(window_active(30000, until));
  // Getting flow and new samples during preflow cannot start a second window.
  assert(!start_heating_preflow(true, false, false, 1, until, 2));
  assert(!window_active(31001, until));
  assert(!hold_expired_heating_preflow(2, true, 2));
  // Missing/unsafe samples keep CM1 after 30 s. Cancellation discards the window.
  assert(hold_expired_heating_preflow(2, true, 1));
  assert(!start_heating_preflow(true, false, false, 1, until, 1));
  assert(!hold_expired_heating_preflow(2, false, 1));
  assert(!start_heating_preflow(false, false, false, 0, 0, 1));
  // Postflow, active compressors, cooling, CM4 and service retain ownership.
  assert(!hold_expired_heating_preflow(0, true, 1));
  assert(!hold_expired_heating_preflow(2, true, 4));
  assert(!start_heating_preflow(true, true, false, 0, 0, 1));
  assert(!start_heating_preflow(true, false, true, 1, 0, 1));
  assert(!start_heating_preflow(true, false, false, 4, 0, 2));
  assert(!start_heating_preflow(true, false, false, 100, 0, 2));
}

void test_idle_exit_boundaries() {
  using namespace oq_supervisory_state;
  IdleExitInput input;
  input.now_ms = 1000;
  input.timeout_ms = 5000;
  input.in_cm2 = true;
  input.heating_request = true;
  input.both_levels_off = true;
  input.both_units_idle = true;
  auto output = update_idle_exit(input, {});
  assert(output.reason == IdleExitReason::TIMING && !output.trip);
  input.now_ms = 5999;
  output = update_idle_exit(input, output.state);
  assert(!output.trip);
  input.now_ms = 6000;
  output = update_idle_exit(input, output.state);
  assert(output.trip && output.reason == IdleExitReason::TRIP);

  input.curve_mode = true;
  output = update_idle_exit(input, output.state);
  assert(!output.state.timing && output.reason == IdleExitReason::CURVE_MODE);
  input.curve_mode = false;
  input.high_load_block = true;
  output = update_idle_exit(input, output.state);
  assert(output.reason == IdleExitReason::HIGH_LOAD);
  assert(std::string(idle_exit_reason_name(output.reason)) == "blocked_high_load");

  input.high_load_block = false;
  input.heating_request = false;
  output = update_idle_exit(input, output.state);
  assert(output.reason == IdleExitReason::NO_HEAT_REQUEST && !output.state.timing);
  input.heating_request = true;
  input.both_levels_off = false;
  output = update_idle_exit(input, output.state);
  assert(output.reason == IdleExitReason::LEVELS_ON);
  input.both_levels_off = true;
  input.both_units_idle = false;
  output = update_idle_exit(input, output.state);
  assert(output.reason == IdleExitReason::UNITS_NOT_IDLE);
  input.both_units_idle = true;
  input.startup_grace_active = true;
  output = update_idle_exit(input, output.state);
  assert(output.reason == IdleExitReason::STARTUP_GRACE);
}

void test_override_timeout() {
  using namespace oq_supervisory_state;
  for (int mode = 1; mode <= 3; mode++) {
    const auto standard = control_mode_override(mode, 1800);
    const auto short_test = control_mode_override(mode + 3, 1800);
    const auto long_test = control_mode_override(mode + 6, 1800);
    const auto manual = control_mode_override(mode + 9, 1800);
    const int cm = mode == 3 ? 98 : mode - 1;
    assert(standard.mode == mode && standard.target_mode(false) == cm && standard.target_mode(true) == cm);
    assert(short_test.mode == mode && short_test.target_mode(false) == cm && short_test.target_mode(true) == cm);
    assert(long_test.mode == mode && long_test.target_mode(false) == cm && long_test.target_mode(true) == 98);
    assert(manual.mode == mode && manual.target_mode(false) == cm && manual.target_mode(true) == 98);

    assert(!standard.expired(1799999, 0) && standard.expired(1800000, 0));
    assert(!short_test.expired(599999, 0) && short_test.expired(600000, 0));
    assert(!long_test.expired(7199999, 0) && long_test.expired(7200000, 0));
    assert(!manual.expired(UINT32_MAX, 0) && !manual.expired(0, UINT32_MAX));
  }
  const auto standard = control_mode_override(3, 1);
  assert(!standard.expired(978, UINT32_MAX - 20));
  assert(standard.expired(979, UINT32_MAX - 20));
  assert(!standard.expired(979, 950));  // A new command renews the timer.
  assert(control_mode_override(0, 1800).mode == 0);
  assert(!control_mode_override(0, 1800).expired(UINT32_MAX, 0));
  assert(control_mode_override(99, 1800).mode == 0);
  assert(control_mode_override(1, 0).expired(100, 100));
}

void test_silent_window() {
  using namespace oq_supervisory_state;
  auto output = silent_window(true, 22 * 60, 21 * 60, 7 * 60, SilentOverride::SCHEDULE);
  assert(output.active && std::string(output.status) == "in_window");
  output = silent_window(true, 12 * 60, 21 * 60, 7 * 60, SilentOverride::SCHEDULE);
  assert(!output.active && std::string(output.status) == "out_of_window");
  output = silent_window(true, 12 * 60, 12 * 60, 12 * 60, SilentOverride::SCHEDULE);
  assert(!output.active && std::string(output.status) == "window_disabled");
  output = silent_window(false, 0, 0, 1, SilentOverride::ON);
  assert(output.active && std::string(output.status) == "forced_on");
  output = silent_window(true, 0, 23 * 60, 1 * 60, SilentOverride::OFF);
  assert(!output.active && std::string(output.status) == "forced_off");
}

void test_flow_guard_and_cm1_idle_hold() {
  using namespace oq_supervisory_state;
  assert(flow_guard_required(true, false, false));
  assert(flow_guard_required(false, true, false));
  assert(flow_guard_required(false, false, true));
  assert(!flow_guard_required(false, false, false));

  assert(hold_cm1_until_hp_idle(true, 0, true));
  assert(hold_cm1_until_hp_idle(true, 98, true));
  assert(!hold_cm1_until_hp_idle(true, 98, false));
  assert(!hold_cm1_until_hp_idle(false, 98, true));
  assert(!hold_cm1_until_hp_idle(true, 2, true));
  // Recovered demand can still yield CM0 when Power House postflow expires.
  // Decide from the actual destination, not demand/base_target: keep the pump on.
  assert(hold_cm1_until_hp_idle(true, 0, true));
}

void test_boot_pump_consumes_one_readback_after_release() {
  oq_supervisory_state::BootPumpHandoff pump;
  pump.update(false);
  assert(!pump.holding() && !pump.needs_seed());
  pump.update(true);
  assert(pump.holding() && !pump.needs_seed());
  pump.seeded();  // A standby tick cannot lose a retention decision.
  assert(pump.holding());
  pump.update(false);
  assert(!pump.holding() && pump.needs_seed());
  pump.update(false);
  assert(pump.needs_seed());
  pump.seeded();
  pump.update(false);
  assert(!pump.holding() && !pump.needs_seed());
}

void test_boot_circulation_waits_for_live_postflow_or_confirmed_stop() {
  using namespace oq_supervisory_state;
  for (const bool stopped : {false, true}) {
    BootCirculationGuard guard;
    const auto awaiting_feedback = guard.update(1U, false, false, false);
    assert(awaiting_feedback.preserve_pump && !awaiting_feedback.require_postflow);
    const auto feedback = guard.update(10000U, stopped, !stopped, false);
    assert(!feedback.preserve_pump && !feedback.require_postflow);
    assert(!guard.update(10001U, false, false, false).preserve_pump);
  }
}

void test_boot_circulation_releases_for_unsafe_flow_or_deadline() {
  using namespace oq_supervisory_state;
  for (const bool confirmed_unsafe : {false, true}) {
    BootCirculationGuard guard;
    const auto before_deadline = guard.update(kBootPumpReadbackMs - 1U, false, false, false);
    assert(before_deadline.preserve_pump && !before_deadline.require_postflow);
    const auto fallback =
        guard.update(kBootPumpReadbackMs - (confirmed_unsafe ? 1U : 0U), false, false, confirmed_unsafe);
    assert(!fallback.preserve_pump && fallback.require_postflow);
    assert(standby_requires_postflow(0, fallback.require_postflow));
    assert(flow_guard_required(false, fallback.require_postflow, false));
    // A transient fault clearing without confirmed flow does not rearm the hold.
    assert(!guard.update(kBootPumpReadbackMs, false, false, false).preserve_pump);
    assert(guard.update(kPostflowLinkLossHoldMs - 1U, false, false, false).require_postflow);
    assert(!guard.update(kPostflowLinkLossHoldMs, false, false, false).require_postflow);
  }

  BootCirculationGuard fresh_stop;
  assert(fresh_stop.update(kBootPumpReadbackMs, false, false, false).require_postflow);
  assert(!fresh_stop.update(kBootPumpReadbackMs + 1U, true, false, true).require_postflow);
}

void test_boot_standby_waits_for_second_stop_poll_without_postflow() {
  using namespace oq_supervisory_state;
  oq_incidents::HpIncidentEngine hp;
  oq_sources::RawFloatReceipt mode, frequency;
  BootCirculationGuard guard;
  assert(guard.update(15000U, false, false, false).standby_pending);
  mode.observe(0.0f, 16000U, true);
  frequency.observe(0.0f, 16000U, true);
  hp.observe_run({16000U, true, false, true, true, 0.0f});
  assert(hp.outputs().run_state == oq_incidents::RunState::STOPPING);
  assert(!boot_compressor_activity(hp.outputs(), mode, frequency, 20000U));
  assert(boot_standby_observed(mode, frequency, 20000U));
  const auto pending = guard.update(20000U, false, false, false, false, true);
  assert(pending.standby_pending && pending.preserve_pump && !pending.require_postflow);
  hp.observe_run({26500U, true, false, true, true, 0.0f});
  assert(hp.outputs().stop_confirmed);
  const auto stopped = guard.update(27000U, true, false, false, false, true);
  assert(!stopped.preserve_pump && !stopped.require_postflow);
}

void test_boot_standby_does_not_mask_activity_or_missing_feedback() {
  using namespace oq_supervisory_state;
  oq_incidents::DerivedOutputs out;
  oq_sources::RawFloatReceipt mode, frequency;
  assert(!boot_standby_observed(mode, frequency, 1000U));
  mode.observe(2.0f, 1000U, true);
  assert(boot_compressor_activity(out, mode, frequency, 1000U));
  mode.observe(0.0f, 2000U, true);
  frequency.observe(42.0f, 2000U, true);
  assert(boot_compressor_activity(out, mode, frequency, 2000U));
  frequency.observe(0.0f, 3000U, true);
  out.must_stop = true;
  assert(!boot_compressor_activity(out, mode, frequency, 3000U));
  out.stop_confirmation_pending = true;
  assert(boot_compressor_activity(out, mode, frequency, 3000U));
  assert(!boot_standby_observed(mode, frequency, 20000U));

  BootCirculationGuard earlier_activity;
  const auto running = earlier_activity.update(2000U, false, false, false, true);
  assert(running.preserve_pump && !running.standby_pending);
  assert(earlier_activity.update(20000U, false, false, false, false, true).require_postflow);
  BootCirculationGuard failed_read, hard_trip, bounded;
  assert(failed_read.update(19999U, false, false, false, false, true).standby_pending);
  assert(failed_read.update(20000U, false, false, false).require_postflow);
  assert(hard_trip.update(10000U, false, false, true, false, true).require_postflow);
  assert(bounded.update(kBootStandbyConfirmationMs - 1U, false, false, false, false, true).standby_pending);
  assert(bounded.update(kBootStandbyConfirmationMs, false, false, false, false, true).require_postflow);
}

void test_power_on_idle_stop_does_not_require_postflow() {
  using namespace oq_supervisory_state;
  using namespace oq_incidents;
  HpIncidentEngine hp;
  CompressorPostflowGuard guard;
  oq_sources::RawFloatReceipt mode, frequency;
  const auto observe_idle = [&](uint32_t t) {
    mode.observe(0.0f, t, true);
    frequency.observe(0.0f, t, true);
  };

  assert(hp.request_stop(1000U));
  assert(guard.update(hp.outputs(), frequency, 1000U, mode, true).required);
  hp.observe_run({10000U, true, false, true, true, 0.0f});
  observe_idle(10000U);
  assert(hp.outputs().run_state == RunState::STOPPING && !hp.outputs().stop_confirmed);
  assert(!guard.update(hp.outputs(), frequency, 10000U, mode, true).required);
  assert(guard.update(hp.outputs(), frequency, 10000U, mode, false).required);
  assert(guard.update(hp.outputs(), frequency, 25001U, mode, true).required);

  hp.observe_run({26000U, true, false, true, true, 0.0f});
  observe_idle(26000U);
  assert(hp.outputs().stop_confirmed);
  assert(!guard.update(hp.outputs(), frequency, 26000U, mode, true).required);
  auto later_stop = hp.outputs();
  later_stop.run_state = RunState::STOPPING;
  later_stop.stop_confirmed = false;
  assert(guard.update(later_stop, frequency, 26000U, mode, true).required);
}

void test_power_on_preserves_postflow_evidence_and_safety_waits() {
  using namespace oq_supervisory_state;
  using namespace oq_incidents;
  DerivedOutputs outputs;
  outputs.run_state = RunState::STOPPING;
  oq_sources::RawFloatReceipt mode, frequency;
  mode.observe(0.0f, 10000U, true);
  frequency.observe(0.0f, 10000U, true);

  for (const auto block : {&DerivedOutputs::stop_unconfirmed, &DerivedOutputs::confirmed_link_loss_active}) {
    CompressorPostflowGuard guard;
    outputs.*block = true;
    assert(guard.update(outputs, frequency, 10000U, mode, true).required);
    outputs.*block = false;
    assert(guard.update(outputs, frequency, 10000U, mode, true).required);
  }

  CompressorPostflowGuard moving_guard, mode_guard, start_guard, invalid_guard;
  auto active = frequency;
  active.observe(1.0f, 10000U, true);
  auto heating = mode;
  heating.observe(2.0f, 10000U, true);
  assert(moving_guard.update(outputs, active, 10000U, mode, true).required);
  assert(moving_guard.update(outputs, frequency, 10000U, mode, true).required);
  assert(mode_guard.update(outputs, frequency, 10000U, heating, true).required);
  assert(mode_guard.update(outputs, frequency, 10000U, mode, true).required);
  assert(invalid_guard.update(outputs, frequency, 10000U, {}, true).required);
  outputs.run_state = RunState::WAIT_COMPRESSOR;
  assert(start_guard.update(outputs, frequency, 10000U, mode, true).required);
  outputs.run_state = RunState::STOPPING;
  assert(start_guard.update(outputs, frequency, 10000U, mode, true).required);
}

void test_cold_standby_does_not_invent_postflow_when_startup_stop_confirmation_is_slow() {
  using namespace oq_supervisory_state;
  using namespace oq_incidents;
  DerivedOutputs outputs;
  outputs.run_state = RunState::STOPPING;
  outputs.stop_confirmation_pending = true;
  oq_sources::RawFloatReceipt mode, frequency;
  CompressorPostflowGuard actual;
  BootCirculationGuard boot;
  assert(boot.update(1000U, false, false, false).preserve_pump);

  // A slow startup still needs current measurements, not merely a pending stop.
  assert(actual.update(outputs, frequency, 41000U, mode, true).required);
  assert(!boot_pump_can_release(false, false, true, true));
  mode.observe(0.0f, 41000U, true);
  frequency.observe(0.0f, 41000U, true);
  const bool needed = actual.update(outputs, frequency, 42000U, mode, true).required;
  assert(!needed && outputs.stop_confirmation_pending && !outputs.stop_confirmed);
  assert(boot_pump_can_release(true, false, true, needed));
  const auto release = boot.update(42000U, boot_pump_can_release(true, false, true, needed), false, false, true, true);
  assert(!release.preserve_pump && !release.require_postflow);
  assert(!boot_pump_can_release(true, false, false, false));  // Software restart unchanged.
  assert(!boot_pump_can_release(true, false, true, true));    // Real activity still needs circulation.
  frequency.observe(30.0f, 43000U, true);
  assert(actual.update(outputs, frequency, 43000U, mode, true).required);
  frequency.observe(0.0f, 44000U, true);
  assert(actual.update(outputs, frequency, 44000U, mode, true).required);
}

void test_postflow_waits_for_both_fresh_stop_reads_after_watchdog_timeout() {
  using namespace oq_supervisory_state;
  oq_incidents::HpIncidentEngine hp;
  CompressorPostflowGuard guard;
  const auto required = [&](uint32_t now_ms, float hz = NAN) {
    oq_sources::RawFloatReceipt frequency;
    frequency.observe(hz, now_ms, true);
    return guard.update(hp.outputs(), frequency, now_ms).required;
  };
  assert(!required(0U));

  hp.observe_run({1U, true, true, false, true, 68.0f});
  assert(required(1U, 68.0f));
  assert(hp.request_stop(1000U));

  hp.observe_run({31000U, true, false, true, true, 47.0f});
  assert(standby_requires_postflow(98, required(31000U, 47.0f)));
  assert(standby_requires_postflow(0, required(31000U, 47.0f)));
  assert(flow_guard_required(false, required(31000U, 47.0f), false));

  hp.observe_run({56000U, true, false, true, true, 27.0f});
  hp.tick(61000U);
  assert(hp.outputs().stop_unconfirmed);
  assert(standby_requires_postflow(98, required(61000U)));
  hp.observe_run({66000U, true, false, true, true, 20.0f});
  assert(standby_requires_postflow(98, required(66000U, 20.0f)));
  hp.observe_run({76000U, true, false, true, true, 0.0f});
  assert(standby_requires_postflow(98, required(76000U, 0.0f)));
  hp.observe_run({86000U, true, false, true, true, 0.0f});
  assert(hp.outputs().stop_confirmed);
  assert(!standby_requires_postflow(98, required(86000U, 0.0f)));
  assert(standby_requires_postflow(98, required(86001U, 1.0f)));
}

void test_postflow_releases_an_offline_unit_without_clearing_incident_stop() {
  using namespace oq_supervisory_state;
  for (const bool previously_stopped : {false, true}) {
    oq_incidents::HpIncidentEngine hp;
    CompressorPostflowGuard guard;
    if (previously_stopped) {
      for (uint32_t t : {100U, 30100U, 60100U}) hp.observe_link_round(t, true);
      hp.observe_run({60101U, true, false, true, true, 0.0f});
      hp.observe_run({70101U, true, false, true, true, 0.0f});
      assert(hp.outputs().stop_confirmed);
    }
    assert(!guard.update(hp.outputs(), {}, 80000U).required);
    for (uint32_t t : {90100U, 121100U, 122100U}) hp.observe_link_round(t, false);
    assert(hp.outputs().confirmed_link_loss_active && hp.outputs().stop_confirmation_pending);
    assert(hp.request_stop(122100U));
    assert(guard.update(hp.outputs(), {}, 122100U).required);
    assert(guard.update(hp.outputs(), {}, 182099U).required);

    hp.tick(182100U);
    assert(hp.outputs().stop_unconfirmed && hp.outputs().must_stop);
    assert(!hp.outputs().available_for_start);
    const auto expired = guard.update(hp.outputs(), {}, 182100U);
    assert(expired.link_loss_hold_expired && !expired.required);
    assert(!standby_requires_postflow(0, expired.required));
    assert(!standby_requires_postflow(98, expired.required));
    assert(!guard.update(hp.outputs(), {}, 922100U).required);
  }
}

void test_postflow_link_recovery_requires_new_motion_to_extend_hold() {
  using namespace oq_supervisory_state;
  using namespace oq_incidents;
  DerivedOutputs outputs;
  outputs.confirmed_link_loss_active = true;
  outputs.stop_unconfirmed = true;
  outputs.run_state = RunState::STOP_UNCONFIRMED;
  outputs.link_state = LinkState::LOST;
  CompressorPostflowGuard guard;
  assert(guard.update(outputs, {}, 1000U).required);

  outputs.link_state = LinkState::RECOVERING;
  assert(guard.update(outputs, {}, 60000U).required);
  assert(guard.update(outputs, {}, 61000U).link_loss_hold_expired);

  oq_sources::RawFloatReceipt frequency;
  frequency.observe(20.0f, 62000U, true);
  assert(guard.update(outputs, frequency, 66000U).required);
  assert(guard.update(outputs, frequency, 92000U).required);
  outputs.link_state = LinkState::LOST;
  assert(guard.update(outputs, frequency, 121999U).required);
  assert(guard.update(outputs, frequency, 122000U).link_loss_hold_expired);

  outputs.link_state = LinkState::HEALTHY;
  outputs.confirmed_link_loss_active = false;
  assert(guard.update(outputs, {}, 123000U).required);
  outputs.link_state = LinkState::LOST;
  outputs.confirmed_link_loss_active = true;
  assert(guard.update(outputs, {}, 124000U).required);
}

void test_sticky_pump_timing() {
  using namespace oq_supervisory_state;
  auto output = update_sticky_pump(0, true, 1000, 500, {});
  assert(output.state.cm0_timing && !output.active);
  output = update_sticky_pump(999, true, 1000, 500, output.state);
  assert(!output.active);
  output = update_sticky_pump(1000, true, 1000, 500, output.state);
  assert(output.active && output.started);
  output = update_sticky_pump(1499, true, 1000, 500, output.state);
  assert(output.active && !output.started);
  output = update_sticky_pump(1500, true, 1000, 500, output.state);
  assert(output.active && !output.started);
  output = update_sticky_pump(1501, true, 1000, 500, output.state);
  assert(!output.active && output.state.cm0_since_ms == 1501);
  output = update_sticky_pump(1502, false, 1000, 500, output.state);
  assert(!output.active && !output.state.cm0_timing && output.state.active_until_ms == 0);

  StickyPumpState rollover{true, UINT32_MAX - 20, 0};
  output = update_sticky_pump(29, true, 50, 100, rollover);
  assert(output.active && output.started);

  output = update_sticky_pump(2000, true, 0, 0, {});
  assert(output.active && output.started && output.state.active_until_ms == 2000);
}

}  // namespace

int main() {
  using oq_supervisory_state::seconds_to_ms;
  using oq_supervisory_state::window_active;
  assert(seconds_to_ms(UINT32_MAX) == (UINT32_MAX / 1000UL) * 1000UL);
  assert(window_active(1000, 1001));
  assert(window_active(1000, 1000));
  assert(!window_active(1000, 0));
  assert(window_active(UINT32_MAX - 10, 20));
  assert(!window_active(20, UINT32_MAX - 10));
  test_low_load_hysteresis_and_cache();
  test_power_house_low_load_stop_waits_for_minimum_runtime();
  test_power_house_duo_low_load_hold_requires_a_confirmed_stopped_peer();
  test_low_load_reentry_release_and_invalid_tuning();
  test_low_load_minimum_off_does_not_restart_preflow();
  test_low_load_cache_only_extends_for_normal_rest();
  test_low_load_minimum_off_cache_limits();
  test_request_confirmation();
  test_first_heating_preflow_overlaps_sensor_acquisition();
  test_idle_exit_boundaries();
  test_override_timeout();
  test_silent_window();
  test_flow_guard_and_cm1_idle_hold();
  test_boot_pump_consumes_one_readback_after_release();
  test_boot_circulation_waits_for_live_postflow_or_confirmed_stop();
  test_boot_circulation_releases_for_unsafe_flow_or_deadline();
  test_boot_standby_waits_for_second_stop_poll_without_postflow();
  test_boot_standby_does_not_mask_activity_or_missing_feedback();
  test_power_on_idle_stop_does_not_require_postflow();
  test_power_on_preserves_postflow_evidence_and_safety_waits();
  test_cold_standby_does_not_invent_postflow_when_startup_stop_confirmation_is_slow();
  test_postflow_waits_for_both_fresh_stop_reads_after_watchdog_timeout();
  test_postflow_releases_an_offline_unit_without_clearing_incident_stop();
  test_postflow_link_recovery_requires_new_motion_to_extend_hold();
  test_sticky_pump_timing();
  return 0;
}
