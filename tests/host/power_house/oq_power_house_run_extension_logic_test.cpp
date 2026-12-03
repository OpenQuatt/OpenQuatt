#include <assert.h>
#include <math.h>
#include <initializer_list>

#include "openquatt/includes/control/oq_power_house_run_extension_logic.h"

namespace {
using namespace oq_power_house_run_extension;

Input base_input() {
  Input in;
  in.cycle_active = true;
  in.actual_heating_active = true;
  in.inputs_valid = true;
  in.heating_allowed = true;
  in.room_c = 20.4f;
  in.setpoint_c = 20.5f;
  in.base_requested_w = 900.0f;
  in.minimum_viable_w = 1700.0f;
  in.minimum_viable_level = 1;
  in.water_limit_factor = 1.0f;
  return in;
}

Tuning tuning() { return {0.5f, 0.2f}; }

void test_idle_while_no_cycle_no_start() {
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.base_requested_w = 0.0f;
  const auto out = evaluate(in, tuning(), {});
  assert(out.next.phase == Phase::INACTIVE);
  assert(!out.floor_active);
}

void test_boiler_request_keeps_comfort_stop_without_compressor_floor() {
  Decision extension;
  extension.floor_active = true;
  extension.floor_w = 6500.0f;
  assert(apply_to_boiler_request(extension, 5000.0f, true, 21.0f, 21.5f) == 5000.0f);

  Decision held;
  held.force_comfort_stop = true;
  held.warm_restart_c = 21.3f;
  assert(apply_to_boiler_request(held, 5000.0f, true, 21.0f, 21.0f) == 5000.0f);
  assert(apply_to_boiler_request(held, 5000.0f, false, 21.0f, 21.0f) == 0.0f);
  held.warm_restart_c = 20.3f;
  assert(apply_to_boiler_request(held, 5000.0f, true, 21.0f, 20.0f) == 0.0f);
  assert(apply_to_boiler_request(held, 5000.0f, true, 20.25f, 20.0f) == 0.0f);
  assert(apply_to_boiler_request(held, 5000.0f, true, 19.9f, 20.0f) == 5000.0f);
}

void test_idle_without_cycle_does_not_block_normal_demand() {
  Input in = base_input();
  in.cycle_active = in.actual_heating_active = false;
  in.setpoint_c = 19.5f;
  in.base_requested_w = 2500.0f;
  // Boot, strategy reset and enabling while idle have no preceding comfort stop.
  for (float room_c : {19.8f, 19.9f, 20.27f}) {
    in.room_c = room_c;
    State current = reset_state();
    for (int tick = 0; tick < 3; ++tick) {
      const auto out = evaluate(in, {0.4f, 0.2f, 0.0f}, current);
      assert(out.next.phase == Phase::INACTIVE && !out.next.cycle_armed);
      assert(!out.force_comfort_stop && !out.floor_active && !out.warm_restart_intent);
      current = out.next;
    }
  }
}

void test_active_setback_during_outage_keeps_temperature_gate() {
  for (const auto phase : {Phase::RUNNING, Phase::EXTENDING}) {
    for (bool input_loss : {false, true}) {
      for (bool lowered_during_outage : {false, true}) {
        const State running{phase, 20.0f, true};
        Input in = base_input();
        in.inputs_valid = !input_loss;
        in.heating_allowed = input_loss;
        in.setpoint_c = lowered_during_outage ? 19.5f : 20.0f;
        in.room_c = 20.27f;
        const auto unavailable = evaluate(in, {0.4f, 0.2f, 0.0f}, running);
        assert(!unavailable.next.cycle_armed && unavailable.next.last_setpoint_c == 20.0f);
        assert(!unavailable.floor_active && !unavailable.warm_restart_intent);
        // The compressor stops before recovery. A genuine setback is still
        // pending even though input loss already cancelled extra heat/arming.
        in.inputs_valid = in.heating_allowed = true;
        in.cycle_active = in.actual_heating_active = false;
        in.setpoint_c = 19.5f;
        in.room_c = 19.8f;
        in.base_requested_w = 2500.0f;
        const auto recovered = evaluate(in, {0.4f, 0.2f, 0.0f}, unavailable.next);
        assert(recovered.next.phase == Phase::WAIT_WARM_RESTART && recovered.force_comfort_stop);
        assert(!recovered.next.cycle_armed && !recovered.floor_active && !recovered.warm_restart_intent);
        assert(evaluate(in, {0.4f, 0.2f, 0.0f}, recovered.next).force_comfort_stop);
        in.room_c = 19.69f;
        const auto cooled = evaluate(in, {0.4f, 0.2f, 0.0f}, recovered.next);
        assert(!cooled.force_comfort_stop && !cooled.floor_active && !cooled.warm_restart_intent);
      }
    }
  }
}

void test_armed_idle_at_stop_keeps_comfort_hold() {
  Input in = base_input();
  in.cycle_active = in.actual_heating_active = false;
  in.setpoint_c = 19.5f;
  in.room_c = 19.9f;
  for (const auto phase : {Phase::INACTIVE, Phase::RUNNING, Phase::EXTENDING}) {
    const State armed{phase, in.setpoint_c, true};
    const auto out = evaluate(in, {0.4f, 0.2f, 0.0f}, armed);
    assert(out.next.phase == Phase::WAIT_WARM_RESTART && out.force_comfort_stop);
    assert(!out.floor_active && !out.warm_restart_intent);
  }
}

void test_normal_run_above_pmin_no_floor() {
  Input in = base_input();
  in.base_requested_w = 2500.0f;
  State state;
  state.phase = Phase::RUNNING;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::RUNNING);
  assert(!out.floor_active);
}

void test_active_run_below_pmin_floor() {
  Input in = base_input();
  State armed;
  armed.phase = Phase::RUNNING;
  armed.cycle_armed = true;
  armed.last_setpoint_c = 20.5f;
  const auto out = evaluate(in, tuning(), armed);
  assert(out.next.phase == Phase::EXTENDING);
  assert(out.floor_active && fabsf(out.floor_w - 1700.0f) < 0.01f);
}

void test_extending_allows_zero_base() {
  Input in = base_input();
  in.base_requested_w = 0.0f;
  State state;
  state.phase = Phase::EXTENDING;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::EXTENDING);
  assert(out.floor_active);
}

void test_comfort_stop_at_threshold() {
  Input in = base_input();
  in.room_c = 21.0f;
  State state;
  state.phase = Phase::EXTENDING;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::COMFORT_STOP);
  assert(out.force_comfort_stop);
}

void test_comfort_stop_latched_while_compressor_active() {
  // 21.0 comfort stop, compressor still spinning down, quantised dip to 20.9:
  // the stop must not be aborted and the 0.2 K hysteresis must not be bypassed.
  State state;
  state.phase = Phase::COMFORT_STOP;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.room_c = 20.9f;
  in.base_requested_w = 700.0f;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::COMFORT_STOP);
  assert(out.force_comfort_stop);
  assert(!out.warm_restart_intent);
}

void test_comfort_stop_transitions_to_wait() {
  State state;
  state.phase = Phase::COMFORT_STOP;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.actual_heating_active = false;
  in.cycle_active = false;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::WAIT_WARM_RESTART);
  assert(out.force_comfort_stop);
}

void test_stopped_run_waits_for_same_restart_temperature() {
  // An ordinary stop uses the same restart threshold as a comfort stop.
  for (const auto phase : {Phase::RUNNING, Phase::EXTENDING}) {
    Input in = base_input();
    in.cycle_active = in.actual_heating_active = false;
    in.room_c = 20.75f;
    in.base_requested_w = 2500.0f;
    const State running{phase, in.setpoint_c, true};
    const auto wait = evaluate(in, tuning(), running);
    assert(wait.next.phase == Phase::WAIT_WARM_RESTART);
    assert(wait.force_comfort_stop && !wait.floor_active && !wait.warm_restart_intent);
    assert(!wait.next.cycle_armed);

    in.room_c = in.setpoint_c + tuning().stop_margin_c - tuning().restart_cooldown_c + 0.01f;
    const auto held = evaluate(in, tuning(), wait.next);
    assert(held.next.phase == Phase::WAIT_WARM_RESTART);
    assert(held.force_comfort_stop && !held.floor_active && !held.warm_restart_intent);

    in.room_c = in.setpoint_c + tuning().stop_margin_c - tuning().restart_cooldown_c;
    const auto released = evaluate(in, tuning(), held.next);
    assert(released.next.phase == Phase::INACTIVE);
    assert(!released.force_comfort_stop && !released.floor_active && !released.warm_restart_intent);
    assert(!released.next.cycle_armed);
  }
}

void test_wait_needs_cooldown_and_base() {
  State wait;
  wait.phase = Phase::WAIT_WARM_RESTART;
  wait.cycle_armed = true;
  wait.last_setpoint_c = 20.5f;
  Input warm = base_input();
  warm.cycle_active = false;
  warm.actual_heating_active = false;
  warm.room_c = 20.9f;
  warm.base_requested_w = 700.0f;
  assert(evaluate(warm, tuning(), wait).next.phase == Phase::WAIT_WARM_RESTART);
  warm.room_c = 20.8f;
  warm.base_requested_w = 0.0f;
  assert(evaluate(warm, tuning(), wait).next.phase == Phase::WAIT_WARM_RESTART);
  warm.base_requested_w = 700.0f;
  const auto out = evaluate(warm, tuning(), wait);
  assert(out.next.phase == Phase::WARM_RESTART);
  assert(out.warm_restart_intent);
  assert(out.floor_active && fabsf(out.floor_w - 1700.0f) < 0.01f);
}

void test_warm_restart_keeps_intent_on_jitter() {
  State restart;
  restart.phase = Phase::WARM_RESTART;
  restart.cycle_armed = true;
  restart.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.room_c = 20.85f;
  in.base_requested_w = 700.0f;
  const auto out = evaluate(in, tuning(), restart);
  assert(out.next.phase == Phase::WARM_RESTART);
  assert(out.warm_restart_intent);
}

void test_warm_restart_hands_back_to_run() {
  State restart;
  restart.phase = Phase::WARM_RESTART;
  restart.cycle_armed = true;
  restart.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.room_c = 20.7f;
  in.base_requested_w = 700.0f;
  const auto out = evaluate(in, tuning(), restart);
  assert(out.next.phase == Phase::EXTENDING);
}

void test_wait_suppresses_base_above_restart_threshold() {
  // Comfort stop at 21.0, compressor stopped, room 20.9 with 2500 W of modelled
  // house demand: WAIT must hold the normal request at 0 instead of passing
  // base through, otherwise the normal start logic restarts above the 20.8 C
  // hysteresis. At 20.8 C with house need the warm restart may go ahead.
  State wait;
  wait.phase = Phase::WAIT_WARM_RESTART;
  wait.cycle_armed = true;
  wait.last_setpoint_c = 20.5f;
  Input idle = base_input();
  idle.cycle_active = false;
  idle.actual_heating_active = false;
  idle.room_c = 20.9f;
  idle.base_requested_w = 2500.0f;
  const auto held = evaluate(idle, tuning(), wait);
  assert(held.next.phase == Phase::WAIT_WARM_RESTART);
  assert(held.force_comfort_stop);
  assert(!held.floor_active);
  assert(!held.warm_restart_intent);
  // An unexpectedly running compressor at 20.9 must not lift the hysteresis.
  Input running = idle;
  running.cycle_active = true;
  running.actual_heating_active = true;
  const auto held_running = evaluate(running, tuning(), wait);
  assert(held_running.next.phase == Phase::WAIT_WARM_RESTART);
  assert(held_running.force_comfort_stop);
  // Room at the restart threshold with house need: warm restart.
  Input cooled = idle;
  cooled.room_c = 20.8f;
  const auto restart = evaluate(cooled, tuning(), wait);
  assert(restart.next.phase == Phase::WARM_RESTART);
  assert(restart.warm_restart_intent);
  // A run already going at/below the restart threshold is a normal takeover.
  Input takeover = running;
  takeover.room_c = 20.7f;
  assert(evaluate(takeover, tuning(), wait).next.phase == Phase::RUNNING);
  // Room back above the stop with the compressor running re-latches the stop.
  Input overrun = running;
  overrun.room_c = 21.0f;
  const auto relatch = evaluate(overrun, tuning(), wait);
  assert(relatch.next.phase == Phase::COMFORT_STOP);
  assert(relatch.force_comfort_stop);
}

void test_warm_restart_reverts_when_base_drops_to_zero() {
  // Requested restart during minimum off-time: if house need falls to zero
  // before the compressor runs again, drop the intent and the floor instead of
  // forcing Pmin into a start.
  State restart;
  restart.phase = Phase::WARM_RESTART;
  restart.cycle_armed = true;
  restart.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.room_c = 20.7f;
  in.base_requested_w = 0.0f;
  const auto out = evaluate(in, tuning(), restart);
  assert(out.next.phase == Phase::WAIT_WARM_RESTART);
  assert(!out.warm_restart_intent);
  assert(!out.floor_active);
}

void test_warm_restart_confirmed_run_allows_zero_base() {
  // Once the new run is actually going, base == 0 may extend again.
  State restart;
  restart.phase = Phase::WARM_RESTART;
  restart.cycle_armed = true;
  restart.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.room_c = 20.7f;
  in.base_requested_w = 0.0f;
  const auto out = evaluate(in, tuning(), restart);
  assert(out.next.phase == Phase::EXTENDING);
  assert(out.floor_active);
}

void test_house_deficit_ignores_comfort_floor() {
  // CM3 invariant: the #608 floor must never count as house deficit.
  assert(compute_house_deficit_w(900.0f, 1500.0f, true, 800.0f) == 0.0f);
  assert(compute_house_deficit_w(4000.0f, 3000.0f, true, 0.0f) == 1000.0f);
  assert(compute_house_deficit_w(NAN, 1500.0f, true, 42.0f) == 42.0f);
  assert(compute_house_deficit_w(900.0f, NAN, true, 42.0f) == 42.0f);
  assert(compute_house_deficit_w(900.0f, 1500.0f, false, 42.0f) == 42.0f);
  assert(compute_house_saturated(5, 1000.0f));
  assert(!compute_house_saturated(5, 0.0f));
  assert(!compute_house_saturated(0, 1000.0f));
}

void test_stale_inputs_fail_closed() {
  State state;
  state.phase = Phase::EXTENDING;
  state.cycle_armed = true;
  Input in = base_input();
  in.inputs_valid = false;
  assert(evaluate(in, tuning(), state).next.phase == Phase::INACTIVE);
  State wait;
  wait.phase = Phase::WAIT_WARM_RESTART;
  wait.cycle_armed = true;
  const auto held = evaluate(in, tuning(), wait);
  assert(held.next.phase == Phase::WAIT_WARM_RESTART && !held.next.cycle_armed);
  assert(held.force_comfort_stop);
  in.inputs_valid = true;
  in.cycle_active = in.actual_heating_active = false;
  in.room_c = 20.9f;
  assert(evaluate(in, tuning(), held.next).force_comfort_stop);
}

void test_input_outage_cannot_abort_pending_comfort_stop() {
  for (bool input_loss : {false, true}) {
    Input in = base_input();
    in.room_c = 21.0f;
    in.inputs_valid = !input_loss;
    in.heating_allowed = input_loss;
    const State stopping{Phase::COMFORT_STOP, in.setpoint_c, true};
    const auto interrupted = evaluate(in, tuning(), stopping);
    assert(interrupted.next.phase == Phase::COMFORT_STOP && interrupted.force_comfort_stop);
    assert(!interrupted.next.cycle_armed);
    in.inputs_valid = in.heating_allowed = true;
    in.room_c = 20.7f;
    const auto still_running = evaluate(in, tuning(), interrupted.next);
    assert(still_running.next.phase == Phase::COMFORT_STOP && still_running.force_comfort_stop);
    in.cycle_active = in.actual_heating_active = false;
    const auto stopped = evaluate(in, tuning(), still_running.next);
    assert(stopped.next.phase == Phase::WAIT_WARM_RESTART && stopped.force_comfort_stop);
    const auto cooled = evaluate(in, tuning(), stopped.next);
    assert(!cooled.force_comfort_stop && !cooled.floor_active && !cooled.warm_restart_intent);
  }
}

void test_setpoint_drop_cancels_restart() {
  State wait;
  wait.phase = Phase::WAIT_WARM_RESTART;
  wait.cycle_armed = true;
  wait.last_setpoint_c = 20.5f;
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.setpoint_c = 19.5f;
  in.room_c = 19.3f;
  in.base_requested_w = 700.0f;
  assert(evaluate(in, tuning(), wait).next.phase == Phase::INACTIVE);
}

void test_setpoint_drop_comfort_stop_does_not_arm_restart() {
  const Tuning night{0.4f, 0.2f, 0.0f};
  State extending;
  extending.phase = Phase::EXTENDING;
  extending.cycle_armed = true;
  extending.last_setpoint_c = 20.0f;
  Input lowered = base_input();
  lowered.setpoint_c = 19.5f;
  lowered.room_c = 20.27f;
  lowered.base_requested_w = 700.0f;
  const auto stopping = evaluate(lowered, night, extending);
  assert(stopping.next.phase == Phase::COMFORT_STOP);
  assert(stopping.force_comfort_stop);
  assert(!stopping.next.cycle_armed);

  lowered.actual_heating_active = false;
  lowered.cycle_active = false;
  const auto stopped = evaluate(lowered, night, stopping.next);
  assert(stopped.next.phase == Phase::WAIT_WARM_RESTART);
  assert(!stopped.warm_restart_intent);

  // Night setback 20.0 -> 19.5: ordinary model demand must not restart a
  // stopped HP at 19.9 while the new restart threshold is still 19.7.
  State current = stopped.next;
  for (float room_c : {20.27f, 19.90f, 19.80f, 19.71f}) {
    lowered.room_c = room_c;
    lowered.base_requested_w = 2171.0f;
    for (int tick = 0; tick < 3; ++tick) {
      const auto held = evaluate(lowered, night, current);
      assert(held.next.phase == Phase::WAIT_WARM_RESTART);
      assert(held.force_comfort_stop && !held.floor_active && !held.warm_restart_intent);
      assert(!held.next.cycle_armed);
      const float effective_w = held.force_comfort_stop ? 0.0f : std::max(lowered.base_requested_w, held.floor_w);
      assert(effective_w == 0.0f);
      current = held.next;
    }
  }
  lowered.room_c = evaluate(lowered, night, current).warm_restart_c;
  const auto cooled = evaluate(lowered, night, current);
  assert(cooled.next.phase == Phase::INACTIVE);
  assert(!cooled.force_comfort_stop && !cooled.floor_active && !cooled.warm_restart_intent);
  // Cooling below the threshold releases normal house demand, without a
  // minimum-power floor or extra restart intent from the cancelled old cycle.
  lowered.base_requested_w = 0.0f;
  const auto no_demand = evaluate(lowered, night, current);
  assert(!no_demand.force_comfort_stop && !no_demand.floor_active && !no_demand.warm_restart_intent);
}

void test_setpoint_drop_while_waiting_keeps_temperature_gate() {
  Input idle = base_input();
  idle.cycle_active = idle.actual_heating_active = false;
  idle.setpoint_c = 19.5f;
  idle.room_c = 19.8f;
  idle.base_requested_w = 2500.0f;
  for (const auto phase :
       {Phase::INACTIVE, Phase::RUNNING, Phase::EXTENDING, Phase::WAIT_WARM_RESTART, Phase::WARM_RESTART}) {
    const State previous{phase, 20.0f, true};
    const auto held = evaluate(idle, {0.4f, 0.2f, 0.0f}, previous);
    assert((held.next.phase == Phase::WAIT_WARM_RESTART || held.next.phase == Phase::COMFORT_STOP) &&
           !held.next.cycle_armed);
    assert(held.force_comfort_stop && !held.floor_active && !held.warm_restart_intent);
    assert(evaluate(idle, {0.4f, 0.2f, 0.0f}, held.next).force_comfort_stop);
    // The selected room value can still be finite during a source outage.
    // Consuming the setback on that invalid tick must not release a start.
    for (bool input_loss : {false, true}) {
      Input unavailable = idle;
      unavailable.inputs_valid = !input_loss;
      unavailable.heating_allowed = input_loss;
      const auto interrupted = evaluate(unavailable, {0.4f, 0.2f, 0.0f}, previous);
      assert(interrupted.force_comfort_stop && !interrupted.next.cycle_armed);
      const auto recovered = evaluate(idle, {0.4f, 0.2f, 0.0f}, interrupted.next);
      assert(recovered.force_comfort_stop && !recovered.floor_active && !recovered.warm_restart_intent);
    }
  }
}

void test_water_limit_blocks_floor() {
  Input in = base_input();
  in.water_limit_factor = 0.8f;
  State state;
  state.phase = Phase::RUNNING;
  state.cycle_armed = true;
  state.last_setpoint_c = 20.5f;
  const auto out = evaluate(in, tuning(), state);
  assert(out.next.phase == Phase::RUNNING);
  assert(!out.floor_active);
}

void test_missing_pmin_no_floor() {
  Input in = base_input();
  in.minimum_viable_w = NAN;
  State state;
  state.phase = Phase::RUNNING;
  state.cycle_armed = true;
  const auto out = evaluate(in, tuning(), state);
  assert(!out.floor_active);
}

void test_no_restart_after_reboot_reset() {
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.base_requested_w = 700.0f;
  in.room_c = 20.7f;
  const auto out = evaluate(in, tuning(), reset_state());
  assert(out.next.phase == Phase::INACTIVE);
  assert(!out.warm_restart_intent);
}

void test_configurable_restart_and_cold_edge() {
  Input in = base_input();
  in.setpoint_c = 21.0f;
  in.cycle_active = false;
  in.actual_heating_active = false;
  State wait{Phase::WAIT_WARM_RESTART, 21.0f, true};
  for (const auto settings :
       {Tuning{0.7f, 0.2f, 0.2f}, Tuning{0.7f, 0.7f, 0.2f}, Tuning{0.7f, 0.9f, 0.2f}, Tuning{0.7f, 1.2f, 0.2f}}) {
    const float expected = std::max(21.7f - settings.restart_cooldown_c, 20.8f);
    in.room_c = expected + 0.01f;
    in.base_requested_w = 2500.0f;
    const auto held = evaluate(in, settings, wait);
    assert(fabsf(held.warm_restart_c - expected) < 0.001f);
    assert(held.force_comfort_stop && !held.warm_restart_intent);
    in.room_c = held.warm_restart_c;
    in.base_requested_w = 0.0f;
    assert(!evaluate(in, settings, wait).warm_restart_intent);
    in.base_requested_w = 900.0f;
    const auto restart = evaluate(in, settings, wait);
    assert(restart.warm_restart_intent && !restart.force_comfort_stop);
    assert(restart.floor_active);
  }
  // The new comfort guard intentionally wins even with the default cooldown.
  in.room_c = 21.0f;
  assert(evaluate(in, {0.1f, 0.2f, 0.0f}, wait).warm_restart_c == 21.0f);
}

void test_cold_room_intent_releases_wait() {
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.room_c = oq_heat_intent::room_cold_edge_c(in.setpoint_c, 0.2f);
  in.base_requested_w = 0.0f;
  const Tuning settings{0.7f, 1.2f, 0.2f};
  State wait{Phase::WAIT_WARM_RESTART, in.setpoint_c, true};
  oq_heat_intent::Input room;
  room.now_ms = 1;
  room.strategy_active = room.heating_enable_valid = room.heating_enabled = true;
  room.room_fresh = room.setpoint_fresh = true;
  room.setpoint_source = 1;
  room.room_c = in.room_c;
  room.setpoint_c = in.setpoint_c;
  room.room_resume_delta_c = settings.room_resume_delta_c;
  room.room_confirm_ms = 10000;
  auto intent = oq_heat_intent::evaluate(room, {});
  assert(intent.room_condition && !intent.fast_start);
  assert(!evaluate(in, settings, wait).floor_active);
  room.now_ms += 10000;
  intent = oq_heat_intent::evaluate(room, intent.next);
  assert(intent.fast_start);
  // Runtime promotes normal confirmed room demand before capturing base demand.
  in.base_requested_w = in.minimum_viable_w;
  const auto out = evaluate(in, settings, wait);
  assert(out.warm_restart_intent && !out.force_comfort_stop);
  assert(!out.floor_active);
}

void test_restart_setting_changes_and_failure_boundaries() {
  Input in = base_input();
  in.cycle_active = false;
  in.actual_heating_active = false;
  in.room_c = 20.7f;
  State wait{Phase::WAIT_WARM_RESTART, in.setpoint_c, true};
  assert(evaluate(in, {0.5f, 0.2f}, wait).warm_restart_intent);
  assert(evaluate(in, {0.5f, 0.7f}, wait).force_comfort_stop);
  State restart{Phase::WARM_RESTART, in.setpoint_c, true};
  // A permitted restart keeps its existing latch across temperature/settings jitter.
  assert(evaluate(in, {0.5f, 0.7f}, restart).warm_restart_intent);
  for (const auto phase : {Phase::EXTENDING, Phase::WAIT_WARM_RESTART, Phase::WARM_RESTART}) {
    State state{phase, in.setpoint_c, true};
    Input invalid = in;
    invalid.inputs_valid = false;
    const auto stale = evaluate(invalid, tuning(), state);
    assert(!stale.floor_active && !stale.warm_restart_intent && !stale.next.cycle_armed);
    invalid = in;
    invalid.heating_allowed = false;
    assert(!evaluate(invalid, tuning(), state).next.cycle_armed);
  }
  for (const bool water_limited : {false, true}) {
    Input limited = in;
    if (water_limited)
      limited.water_limit_factor = 0.8f;
    else
      limited.minimum_viable_w = NAN;
    assert(!evaluate(limited, tuning(), wait).floor_active);
    assert(!evaluate(limited, tuning(), restart).floor_active);
  }
}

void test_same_logic_with_three_emitter_lags() {
  // Synthetic thermal smoke test, not calibrated emitter-specific control modes.
  for (const float lag_s : {300.0f, 1200.0f, 3600.0f}) {
    for (const float cooldown_c : {0.2f, 0.9f, 1.2f}) {
      const Tuning settings{0.7f, cooldown_c, 0.2f};
      State state;
      float room_c = 20.8f;
      float emitted_w = 0.0f;
      bool running = true;
      int stopped_s = 240;
      bool saw_stop = false, saw_restart = false;
      for (int tick = 0; tick < 2880; ++tick) {
        Input in = base_input();
        in.setpoint_c = 21.0f;
        in.room_c = room_c;
        in.cycle_active = in.actual_heating_active = running;
        in.base_requested_w = std::max(0.0f, 1400.0f + 3000.0f * (21.0f - room_c));
        const auto out = evaluate(in, settings, state);
        assert(out.warm_restart_c >= oq_heat_intent::room_cold_edge_c(21.0f, 0.2f));
        if (state.phase == Phase::WAIT_WARM_RESTART && room_c <= 20.8f && in.base_requested_w > 0.0f)
          assert(!out.force_comfort_stop);
        saw_stop |= out.next.phase == Phase::COMFORT_STOP;
        saw_restart |= out.warm_restart_intent;
        const float request_w = out.force_comfort_stop ? 0.0f : std::max(in.base_requested_w, out.floor_w);
        if (request_w == 0.0f)
          running = false;
        else if (running || stopped_s >= 240)
          running = true;
        stopped_s = running ? 0 : stopped_s + 60;
        emitted_w += (running ? std::max(request_w, 1700.0f) - emitted_w : -emitted_w) * (60.0f / lag_s);
        room_c += (emitted_w - 1400.0f) * 60.0f / 10000000.0f;
        assert(std::isfinite(room_c) && room_c > 19.0f && room_c < 23.0f);
        state = out.next;
      }
      assert(saw_stop && saw_restart);
    }
  }
}

void test_elevated_minimum_stops_optional_extension_at_setpoint() {
  Input in = base_input();
  in.setpoint_c = 19.5f;
  in.room_c = 19.82f;
  in.base_requested_w = 999.0f;
  in.minimum_viable_w = 2936.72f;
  State state;
  state.phase = Phase::EXTENDING;
  state.cycle_armed = true;
  state.last_setpoint_c = in.setpoint_c;
  const Tuning settings{0.4f, 0.2f, 0.1f};
  const auto f1 = evaluate(in, settings, state);
  assert(f1.next.phase == Phase::EXTENDING && f1.floor_active);
  assert(fabsf(f1.comfort_stop_c - 19.9f) < 0.001f);

  in.minimum_viable_level = 3;
  in.minimum_viable_w = 4058.0f;
  const auto f3 = evaluate(in, settings, f1.next);
  assert(f3.next.phase == Phase::COMFORT_STOP && f3.force_comfort_stop);
  assert(!f3.floor_active && !f3.warm_restart_intent && f3.next.stop_at_setpoint);
  assert(fabsf(f3.comfort_stop_c - 19.5f) < 0.001f);
  assert(fabsf(f3.warm_restart_c - 19.4f) < 0.001f);

  // A falling room reading, missing model or F1 becoming available must not
  // cancel the pending stop or restart above the reduced restart threshold.
  state = f3.next;
  in.room_c = 19.45f;
  for (int level : {0, 1, 3}) {
    in.minimum_viable_level = level;
    in.minimum_viable_w = level == 0 ? NAN : 2936.72f;
    const auto spinning = evaluate(in, settings, state);
    assert(spinning.force_comfort_stop && !spinning.floor_active);
    assert(fabsf(spinning.warm_restart_c - 19.4f) < 0.001f);
    in.cycle_active = in.actual_heating_active = false;
    const auto stopped = evaluate(in, settings, spinning.next);
    const auto waiting = evaluate(in, settings, stopped.next);
    assert(waiting.next.phase == Phase::WAIT_WARM_RESTART && waiting.force_comfort_stop);
    assert(!waiting.floor_active && !waiting.warm_restart_intent);
    in.cycle_active = in.actual_heating_active = true;
  }

  in.minimum_viable_level = 3;
  in.minimum_viable_w = 4058.0f;
  in.cycle_active = in.actual_heating_active = false;
  auto stopped = evaluate(in, settings, state);
  in.room_c = 19.39f;
  const auto restart = evaluate(in, settings, stopped.next);
  assert(restart.next.phase == Phase::WARM_RESTART && restart.warm_restart_intent);
  assert(restart.floor_active && restart.floor_w == 4058.0f);
  in.cycle_active = in.actual_heating_active = true;
  const auto running = evaluate(in, settings, restart.next);
  assert(running.next.phase == Phase::EXTENDING && running.floor_active);
  in.room_c = 19.5f;
  assert(evaluate(in, settings, running.next).force_comfort_stop);
}

void test_elevated_minimum_preserves_real_demand_and_guards() {
  for (int level : {2, 3, 10}) {
    Input in = base_input();
    in.minimum_viable_level = level;
    in.room_c = 20.6f;
    in.base_requested_w = in.minimum_viable_w;
    State state{Phase::RUNNING, 20.5f, true};
    const auto real_demand = evaluate(in, tuning(), state);
    assert(!real_demand.force_comfort_stop && !real_demand.floor_active);
    assert(real_demand.comfort_stop_c == 21.0f);

    in.base_requested_w = 900.0f;
    in.room_c = 20.49f;
    const auto below = evaluate(in, tuning(), state);
    assert(below.floor_active && !below.force_comfort_stop);
    in.room_c = 20.5f;
    assert(evaluate(in, tuning(), below.next).force_comfort_stop);

    in.cycle_active = in.actual_heating_active = false;
    const auto idle = evaluate(in, tuning(), {});
    assert(!idle.force_comfort_stop && !idle.floor_active && !idle.warm_restart_intent);
    in.cycle_active = in.actual_heating_active = true;
    in.room_c = 20.4f;
    in.water_limit_factor = 0.8f;
    assert(!evaluate(in, tuning(), state).floor_active);
  }
}

void test_elevated_stop_survives_input_loss_during_pending_restart() {
  Input in = base_input();
  in.setpoint_c = 19.5f;
  in.room_c = 19.39f;
  in.cycle_active = in.actual_heating_active = false;
  in.minimum_viable_level = 3;
  State wait{Phase::WAIT_WARM_RESTART, 19.5f, true, true};
  const Tuning settings{0.4f, 0.2f, 0.1f};
  const auto restart = evaluate(in, settings, wait);
  assert(restart.warm_restart_intent);
  for (bool heating_allowed : {false, true}) {
    auto lost = in;
    lost.inputs_valid = heating_allowed;
    lost.heating_allowed = !heating_allowed;
    const auto outage = evaluate(lost, settings, restart.next);
    assert(outage.next.phase == Phase::WAIT_WARM_RESTART);
    assert(outage.force_comfort_stop && !outage.warm_restart_intent && !outage.floor_active);
    assert(!outage.next.cycle_armed && outage.next.stop_at_setpoint);
    auto recovered = in;
    recovered.minimum_viable_level = 1;
    recovered.room_c = 19.45f;
    recovered.base_requested_w = 5000.0f;
    const auto held = evaluate(recovered, settings, outage.next);
    assert(held.force_comfort_stop && !held.warm_restart_intent && !held.floor_active);
    assert(fabsf(held.warm_restart_c - 19.4f) < 0.001f);
    recovered.room_c = 19.39f;
    const auto cold = evaluate(recovered, settings, held.next);
    assert(cold.next.phase == Phase::INACTIVE && !cold.force_comfort_stop);
    assert(!cold.warm_restart_intent && !cold.floor_active);
  }

  // A zero cold margin makes restart and stop meet at the setpoint. The
  // existing idle stop gate must win at equality; a cold reading releases it.
  in.room_c = 19.5f;
  const Tuning zero_margin{0.4f, 0.2f, 0.0f};
  for (int tick = 0; tick < 4; ++tick) {
    const auto held = evaluate(in, zero_margin, wait);
    assert(held.force_comfort_stop && !held.warm_restart_intent && !held.floor_active);
    wait = held.next;
  }
  in.room_c = 19.49f;
  assert(evaluate(in, zero_margin, wait).warm_restart_intent);
}
void test_pending_setpoint_restart_checks_room_again_before_first_command() {
  Input input = base_input();
  input.cycle_active = false;
  input.actual_heating_active = false;
  input.setpoint_c = 20.0f;
  input.room_c = 19.99f;
  input.base_requested_w = 4560.0f;
  State waiting;
  waiting.phase = Phase::WAIT_WARM_RESTART;
  waiting.last_setpoint_c = input.setpoint_c;
  waiting.cycle_armed = true;
  waiting.stop_at_setpoint = true;

  const Tuning zero_margin{0.4f, 0.2f, 0.0f};
  const auto preflow = evaluate(input, zero_margin, waiting);
  assert(preflow.warm_restart_intent);
  assert(!pending_setpoint_restart_blocked(preflow.next, true, 19.99f, 20.0f, zero_margin));
  assert(pending_setpoint_restart_blocked(preflow.next, true, 20.03f, 20.0f, zero_margin));
  assert(pending_setpoint_restart_blocked(preflow.next, true, 20.0f, 20.0f, zero_margin));
  assert(pending_setpoint_restart_blocked(preflow.next, false, 19.99f, 20.0f, zero_margin));
  assert(pending_setpoint_restart_blocked(preflow.next, true, NAN, 20.0f, zero_margin));
  assert(pending_setpoint_restart_blocked(preflow.next, true, 19.99f, NAN, zero_margin));
  assert(!pending_setpoint_restart_blocked(preflow.next, true, 19.95f, 20.0f, zero_margin));
  assert(!pending_setpoint_restart_blocked(preflow.next, true, 20.03f, 20.5f, zero_margin));

  State ordinary_restart = preflow.next;
  ordinary_restart.stop_at_setpoint = false;
  assert(!pending_setpoint_restart_blocked(ordinary_restart, true, 20.03f, 20.0f, zero_margin));
  State running = preflow.next;
  running.phase = Phase::RUNNING;
  assert(!pending_setpoint_restart_blocked(running, true, 20.03f, 20.0f, zero_margin));
  const Tuning setback_tuning{0.4f, 0.2f, 0.1f};
  assert(pending_setpoint_restart_blocked(preflow.next, true, 19.90f, 19.95f, setback_tuning));
  assert(!pending_setpoint_restart_blocked(preflow.next, true, 19.84f, 19.95f, setback_tuning));
}

void test_disabled_switch_restores_pre_v059_behaviour() {
  // Switched off: no floor below Pmin, no comfort stop and no restart latch.
  Input in = base_input();
  in.enabled = false;
  const State extending{Phase::EXTENDING, in.setpoint_c, true};
  const auto running = evaluate(in, tuning(), extending);
  assert(running.next.phase == Phase::INACTIVE && !running.next.cycle_armed);
  assert(!running.floor_active && !running.force_comfort_stop);

  in.room_c = in.setpoint_c + tuning().stop_margin_c + 0.3f;
  assert(!evaluate(in, tuning(), extending).force_comfort_stop);

  // An ordinary stop followed by demand well above the old restart threshold.
  for (const auto phase : {Phase::RUNNING, Phase::EXTENDING, Phase::WAIT_WARM_RESTART, Phase::COMFORT_STOP}) {
    Input stopped = base_input();
    stopped.enabled = false;
    stopped.cycle_active = stopped.actual_heating_active = false;
    stopped.room_c = stopped.setpoint_c + 0.45f;
    stopped.base_requested_w = 2500.0f;
    const auto out = evaluate(stopped, tuning(), {phase, stopped.setpoint_c, true});
    assert(out.next.phase == Phase::INACTIVE);
    assert(!out.force_comfort_stop && !out.floor_active && !out.warm_restart_intent);
  }
}

void test_switch_toggled_mid_cycle_takes_effect_on_next_tick() {
  // Disabled publishes no thresholds the control no longer uses.
  Input off = base_input();
  off.enabled = false;
  const auto disabled = evaluate(off, tuning(), {});
  assert(!std::isfinite(disabled.comfort_stop_c) && !std::isfinite(disabled.warm_restart_c));

  // Off while held stopped or waiting: the hold is released at once, so normal
  // demand may restart the compressor (pre-v0.59 behaviour, intended).
  for (const auto phase : {Phase::COMFORT_STOP, Phase::WAIT_WARM_RESTART, Phase::WARM_RESTART}) {
    Input stopped = off;
    stopped.cycle_active = stopped.actual_heating_active = false;
    stopped.room_c = stopped.setpoint_c + 0.3f;
    const auto out = evaluate(stopped, tuning(), {phase, stopped.setpoint_c, true, true});
    assert(out.next.phase == Phase::INACTIVE && !out.force_comfort_stop && !out.warm_restart_intent);
    assert(!out.next.cycle_armed && !out.next.stop_at_setpoint);
  }

  // On again during a running cycle with the room at or above the stop
  // threshold: the comfort stop is requested on the very next tick.
  State state = evaluate(off, tuning(), {Phase::EXTENDING, off.setpoint_c, true}).next;
  Input on = base_input();
  on.room_c = on.setpoint_c + tuning().stop_margin_c;
  const auto resumed = evaluate(on, tuning(), state);
  assert(resumed.next.phase == Phase::COMFORT_STOP && resumed.force_comfort_stop);
  assert(std::isfinite(resumed.comfort_stop_c) && std::isfinite(resumed.warm_restart_c));

  // On again below the stop threshold simply re-arms the running cycle.
  on.room_c = on.setpoint_c - 0.05f;
  const auto below = evaluate(on, tuning(), state);
  assert(below.next.cycle_armed && !below.force_comfort_stop);
}

}  // namespace

int main() {
  test_pending_setpoint_restart_checks_room_again_before_first_command();
  test_disabled_switch_restores_pre_v059_behaviour();
  test_switch_toggled_mid_cycle_takes_effect_on_next_tick();
  test_elevated_minimum_stops_optional_extension_at_setpoint();
  test_elevated_minimum_preserves_real_demand_and_guards();
  test_elevated_stop_survives_input_loss_during_pending_restart();
  test_configurable_restart_and_cold_edge();
  test_cold_room_intent_releases_wait();
  test_restart_setting_changes_and_failure_boundaries();
  test_same_logic_with_three_emitter_lags();
  test_idle_while_no_cycle_no_start();
  test_boiler_request_keeps_comfort_stop_without_compressor_floor();
  test_idle_without_cycle_does_not_block_normal_demand();
  test_active_setback_during_outage_keeps_temperature_gate();
  test_armed_idle_at_stop_keeps_comfort_hold();
  test_normal_run_above_pmin_no_floor();
  test_active_run_below_pmin_floor();
  test_extending_allows_zero_base();
  test_comfort_stop_at_threshold();
  test_comfort_stop_latched_while_compressor_active();
  test_comfort_stop_transitions_to_wait();
  test_stopped_run_waits_for_same_restart_temperature();
  test_wait_needs_cooldown_and_base();
  test_wait_suppresses_base_above_restart_threshold();
  test_warm_restart_keeps_intent_on_jitter();
  test_warm_restart_reverts_when_base_drops_to_zero();
  test_warm_restart_confirmed_run_allows_zero_base();
  test_warm_restart_hands_back_to_run();
  test_stale_inputs_fail_closed();
  test_input_outage_cannot_abort_pending_comfort_stop();
  test_setpoint_drop_cancels_restart();
  test_setpoint_drop_comfort_stop_does_not_arm_restart();
  test_setpoint_drop_while_waiting_keeps_temperature_gate();
  test_water_limit_blocks_floor();
  test_missing_pmin_no_floor();
  test_house_deficit_ignores_comfort_floor();
  test_no_restart_after_reboot_reset();
  return 0;
}
