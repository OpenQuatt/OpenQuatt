#include <cassert>
#include <cmath>
#include <cstdint>

#include "openquatt/includes/control/oq_power_house_tick_core.h"

namespace core = oq_power_house_tick_core;
namespace ext = oq_power_house_run_extension;
namespace warm = oq_warmup;

static constexpr ext::Tuning tuning{0.4f, 0.2f, 0.2f};
static constexpr warm::Settings settings{0.0f, 0.1f, 3600000U, 23U};

static core::NormalGateInput open_gate(bool extension) {
  return {true, true, true, true, true, true, true, true, true, true, true, extension};
}

static core::IntentInput intent(uint32_t now, float room, float goal, bool compressor = false) {
  return {now, true, true, true, true, true, compressor, 2, room, goal, 0.2f, 10000U, goal};
}

static warm::Input warm_input(const core::IntentInput& in, const core::NormalGateResult& gate) {
  return {in.now_ms,
          true,
          true,
          true,
          1,
          1,
          in.room_c,
          in.setpoint_c,
          in.comfort_below_c,
          gate.eligible,
          gate.extension_eligible,
          in.heating_enable_valid && in.heating_enabled};
}

static ext::Input extension_input(float room, bool running = false) {
  return {running, running, true, true, room, 18.5f, 2700.0f, 1800.0f, 1, 1.0f, true};
}

static void test_recorded_restart(bool armed) {
  // 11 Dec 2026: CM98, wait_warm_restart, 18.79688 -> 18.6875 C.
  ext::State state{ext::Phase::WAIT_WARM_RESTART, 18.5f, armed, false};
  oq_warmup_runtime::Runtime runtime;
  bool restart = false;
  auto in = extension_input(18.79688f);
  auto decision = ext::evaluate(in, tuning, state);
  assert(decision.force_comfort_stop);
  restart = core::observe_extension_restart(restart, state.phase, in, decision);
  assert(!restart && ext::apply_to_request(decision, in.base_requested_w) == 0.0f);
  state = decision.next;
  auto demand = intent(1000, in.room_c, in.setpoint_c);
  auto gate = core::evaluate_normal_gate(open_gate(restart), demand, {});
  runtime.update(warm_input(demand, gate), settings);
  assert(!runtime.active());

  in.room_c = 18.6875f;
  decision = ext::evaluate(in, tuning, state);
  assert(!decision.force_comfort_stop);
  assert(decision.next.phase == (armed ? ext::Phase::WARM_RESTART : ext::Phase::INACTIVE));
  restart = core::observe_extension_restart(restart, state.phase, in, decision);
  assert(restart && ext::apply_to_request(decision, in.base_requested_w) == 2700.0f);
  state = decision.next;
  demand = intent(2000, in.room_c, in.setpoint_c);
  gate = core::evaluate_normal_gate(open_gate(restart), demand, {});
  assert(gate.eligible && gate.extension_eligible && !gate.decision.fast_start);
  auto pending = core::prepare_start({open_gate(restart), demand}, {}, runtime, 18.5f, 0.0f, true, in.room_c, 0.1f);
  assert(pending.target.limited && pending.target.effective_c == 18.5f);
  // This is a limiter, not an ordinary cold-room/fast-start authorization.
  auto final = core::evaluate_final(demand, pending.target.effective_c, true, 0.0f, 0, {});
  assert(!final.decision.fast_start && !final.decision.active);
  runtime.update(warm_input(demand, gate), settings);
  assert(runtime.active() && runtime.offset() == 0.0f && runtime.effective_target() == 18.5f);

  // Confirm the physical run; the observer must survive both release paths.
  in = extension_input(18.6875f, true);
  decision = ext::evaluate(in, tuning, state);
  restart = core::observe_extension_restart(restart, state.phase, in, decision);
  assert(restart && !decision.force_comfort_stop);
  state = decision.next;
  for (uint32_t t : {3602000U, 7202000U}) {
    demand = intent(t, 18.6f, 18.5f, true);
    gate = core::evaluate_normal_gate(open_gate(restart), demand, {});
    runtime.update(warm_input(demand, gate), settings);
    assert(runtime.active() && runtime.offset() == 0.0f && runtime.effective_target() == 18.5f);
  }
  assert(runtime.session_elapsed_s(7202000U) == 7200U);

  // Below the thermostat goal: fresh step, fresh timer, same session.
  demand = intent(7203000, 18.3f, 18.5f, true);
  gate = core::evaluate_normal_gate(open_gate(restart), demand, {});
  pending = core::prepare_start({open_gate(restart), demand}, {}, runtime, 18.5f, 0.0f, true, 18.3f, 0.1f);
  assert(std::fabs(pending.target.effective_c - 18.4f) < 0.0001f && std::isnan(pending.target.boost_baseline_c));
  runtime.update(warm_input(demand, gate), settings);
  assert(runtime.active() && runtime.offset() == 0.0f);
  assert(std::fabs(runtime.intermediate_target() - 18.4f) < 0.0001f);
  demand.now_ms += settings.step_ms - 1;
  runtime.update(warm_input(demand, gate), settings);
  assert(runtime.offset() == 0.0f);
  ++demand.now_ms;
  runtime.update(warm_input(demand, gate), settings);
  assert(std::fabs(runtime.offset() - 0.1f) < 0.0001f);
  assert(runtime.effective_target() <= 18.5f);

  // Crossing back into comfort removes a stale boost before the owner tick.
  demand.room_c = 18.5f;
  auto target = runtime.control_target(18.5f, 0.0f, true, 18.5f, 0.1f, true, true);
  assert(target.limited && target.effective_c == 18.5f && std::isnan(target.boost_baseline_c));
  runtime.update(warm_input(demand, gate), settings);
  assert(runtime.active() && runtime.offset() == 0.0f);

  // The actual extension logic still owns the stop at 18.9, not warmup.
  in = extension_input(18.9f, true);
  decision = ext::evaluate(in, tuning, state);
  assert(decision.force_comfort_stop && ext::apply_to_request(decision, in.base_requested_w) == 0.0f);
  restart = core::observe_extension_restart(restart, state.phase, in, decision);
  assert(!restart);
  demand.room_c = in.room_c;
  gate = core::evaluate_normal_gate(open_gate(restart), demand, {});
  runtime.update(warm_input(demand, gate), settings);
  assert(!runtime.active() && runtime.status() == warm::Status::COMFORT_REACHED);
}

static void test_permission_and_limits() {
  auto demand = intent(1000, 18.7f, 18.5f);
  auto gate = open_gate(true);
  assert(core::evaluate_normal_gate(gate, demand, {}).extension_eligible);
  for (auto member : {&core::NormalGateInput::power_house_strategy, &core::NormalGateInput::control_mode_active,
                      &core::NormalGateInput::heating_mode, &core::NormalGateInput::no_external_support,
                      &core::NormalGateInput::startup_ready, &core::NormalGateInput::warmup_enabled,
                      &core::NormalGateInput::power_house_enabled, &core::NormalGateInput::automatic_mode,
                      &core::NormalGateInput::no_manual_control, &core::NormalGateInput::no_external_demand,
                      &core::NormalGateInput::warmup_settings_ready}) {
    auto closed = gate;
    closed.*member = false;
    assert(!core::evaluate_normal_gate(closed, demand, {}).eligible);
  }
  for (auto member :
       {&core::IntentInput::strategy_active, &core::IntentInput::heating_enable_valid,
        &core::IntentInput::heating_enabled, &core::IntentInput::room_fresh, &core::IntentInput::setpoint_fresh}) {
    auto invalid = demand;
    invalid.*member = false;
    assert(!core::evaluate_normal_gate(gate, invalid, {}).extension_eligible);
  }
  auto invalid = demand;
  invalid.room_c = NAN;
  assert(!core::evaluate_normal_gate(gate, invalid, {}).eligible);
  invalid = demand;
  invalid.setpoint_source = 0;
  assert(!core::evaluate_normal_gate(gate, invalid, {}).eligible);

  // Existing cold starts and positive triggers retain their semantics.
  oq_warmup_runtime::Runtime runtime;
  auto qualified = core::evaluate_normal_gate(gate, demand, {});
  auto in = warm_input(demand, qualified);
  warm::Settings legacy{0.5f, 0.1f, 3600000U, 23U};
  runtime.update(in, legacy);
  assert(!runtime.active());
  assert(!runtime.control_target(18.5f, 0.5f, true, 18.7f, 0.1f, true, true).limited);
  runtime = {};
  runtime.update(in, settings);
  assert(runtime.active());
  // At timeout the above-goal condition must not instantly unlock the same cycle.
  in.now_ms += 23U * 3600000U;
  runtime.update(in, settings);
  assert(!runtime.active() && runtime.status() == warm::Status::TIME_LIMIT);
  for (int i = 0; i < 10; ++i) {
    in.now_ms += 1000;
    runtime.update(in, settings);
    assert(!runtime.active());
    assert(!runtime.control_target(18.5f, 0.0f, true, 18.7f, 0.1f, true, true).limited);
  }
  in.extension_heat_demand = in.normal_heat_demand = false;
  runtime.update(in, settings);
  in.extension_heat_demand = in.normal_heat_demand = true;
  runtime.update(in, settings);
  assert(runtime.active());
  in.requested_c = 17.5f;
  in.extension_heat_demand = in.normal_heat_demand = false;
  assert(!runtime.control_target(17.5f, 0.0f, true, 18.7f, 0.1f, false, false).limited);
  runtime.update(in, settings);
  assert(!runtime.active() && runtime.status() == warm::Status::SETPOINT_LOWERED);

  // No new heat right from the observer, including an unarmed, zero-watt release.
  auto ext_in = extension_input(18.6875f);
  ext_in.base_requested_w = 0.0f;
  ext::State state{ext::Phase::WAIT_WARM_RESTART, 18.5f, false, false};
  auto decision = ext::evaluate(ext_in, tuning, state);
  assert(!decision.force_comfort_stop && ext::apply_to_request(decision, 0.0f) == 0.0f);
  assert(core::observe_extension_restart(false, state.phase, ext_in, decision));
  assert(core::observe_extension_restart(true, ext::Phase::INACTIVE, ext_in, decision));
  assert(!core::observe_extension_restart(true, ext::Phase::INACTIVE, ext_in, decision, false, true));
  assert(!core::evaluate_normal_gate(open_gate(false), demand, {}).eligible);
  ext_in.base_requested_w = 2700.0f;
  auto later = ext::evaluate(ext_in, tuning, decision.next);
  assert(core::observe_extension_restart(true, decision.next.phase, ext_in, later));
  assert(core::evaluate_normal_gate(open_gate(true), demand, {}).extension_eligible);
  ext_in.room_c = 19.0f;
  decision = ext::evaluate(ext_in, tuning, decision.next);
  assert(!core::observe_extension_restart(true, ext::Phase::INACTIVE, ext_in, decision));
  ext_in.room_c = 18.6875f;
  decision = ext::evaluate(ext_in, tuning, state);
  assert(core::observe_extension_restart(false, state.phase, ext_in, decision));
  assert(!core::observe_extension_restart(true, state.phase, ext_in, decision, true));
  // Neither a setback nor an empty cycle grants new start permission.
  assert(!core::evaluate_normal_gate(open_gate(false), demand, {}).eligible);
  ext_in.enabled = false;
  decision = ext::evaluate(ext_in, tuning, state);
  assert(!core::observe_extension_restart(true, state.phase, ext_in, decision));
  ext_in.enabled = true;
  ext_in.heating_allowed = false;
  decision = ext::evaluate(ext_in, tuning, state);
  assert(!core::observe_extension_restart(true, state.phase, ext_in, decision));
}

static void test_timeout_consumer_owner_agreement() {
  const warm::Settings short_session{0.0f, 0.1f, 300000U, 1U};
  for (const bool extension : {false, true}) {
    oq_warmup_runtime::Runtime runtime;
    auto demand = intent(UINT32_MAX - 1000U, 18.3f, 20.0f, true);
    const auto gate = open_gate(extension);
    const auto prepare = [&]() {
      return core::prepare_start({gate, demand}, {}, runtime, demand.setpoint_c, 0.0f, true, demand.room_c, 0.1f);
    };
    runtime.update(warm_input(demand, prepare().normal), short_session);
    assert(runtime.active());
    demand.now_ms += 3600000U;
    runtime.update(warm_input(demand, prepare().normal), short_session);
    assert(!runtime.active() && runtime.status() == warm::Status::TIME_LIMIT);
    assert(!prepare().target.limited);
    // A changed goal releases the old lockout in the consumer before the owner runs.
    demand.setpoint_c = demand.requested_setpoint_c = 21.0f;
    auto before = prepare();
    assert(before.normal.eligible && before.target.limited && !runtime.active());
    runtime.update(warm_input(demand, before.normal), short_session);
    auto after = prepare();
    assert(runtime.active() && after.target.limited && before.target.effective_c == after.target.effective_c);
    assert(std::fabs(after.target.effective_c - 18.4f) < 0.0001f);
  }
  // The other lockout release is leaving the cold band in an ordinary run.
  oq_warmup_runtime::Runtime runtime;
  auto demand = intent(1000U, 18.3f, 20.0f, true);
  auto gate = open_gate(false);
  oq_heat_intent::State recovered{true, 2, 20.0f, false, 0, false, true};
  const auto prepare = [&]() {
    return core::prepare_start({gate, demand}, recovered, runtime, demand.setpoint_c, 0.0f, true, demand.room_c, 0.1f);
  };
  runtime.update(warm_input(demand, prepare().normal), short_session);
  demand.now_ms += 3600000U;
  runtime.update(warm_input(demand, prepare().normal), short_session);
  assert(!prepare().target.limited);
  demand.room_c = 19.9f;
  auto before = prepare();
  assert(before.normal.eligible && before.target.limited);
  runtime.update(warm_input(demand, before.normal), short_session);
  assert(runtime.active() && prepare().target.effective_c == before.target.effective_c);
}

static void test_zero_trigger_blocked_step_timer() {
  warm::Settings settings{0.0f, 0.1f, 300000U, 8U};
  warm::Input in{UINT32_MAX - 1000U, true, true, true, 1, 1, 18.3f, 20.0f, 0.2f, true, false};
  auto state = warm::evaluate(in, settings, {});
  assert(state.active);
  const auto started = state.started_ms;
  const auto fixed_target = state.target_c;
  // Merely losing the start qualification does not pause an allowed run.
  in.normal_heat_demand = false;
  in.now_ms += settings.step_ms;
  state = warm::evaluate(in, settings, state);
  assert(state.offset_c == settings.step_c);
  in.heating_permitted = false;
  for (int i = 0; i < 6; ++i) {
    in.now_ms += settings.step_ms;
    state = warm::evaluate(in, settings, state);
    assert(state.active && state.offset_c == settings.step_c && state.target_c == fixed_target);
  }
  in.heating_permitted = in.normal_heat_demand = true;
  in.now_ms += settings.step_ms;
  state = warm::evaluate(in, settings, state);
  assert(state.offset_c == settings.step_c && state.started_ms == started);
  in.now_ms += settings.step_ms - 1U;
  state = warm::evaluate(in, settings, state);
  assert(state.offset_c == settings.step_c);
  ++in.now_ms;
  state = warm::evaluate(in, settings, state);
  assert(std::fabs(state.offset_c - 2 * settings.step_c) < 0.0001f);
  // A paused session still times out on the original wall-clock deadline.
  in.heating_permitted = false;
  in.now_ms = started + settings.max_hours * 3600000U;
  state = warm::evaluate(in, settings, state);
  assert(!state.active && state.status == warm::Status::TIME_LIMIT);
  assert(!warm::evaluate(in, settings, {}).active);  // Blocked even with stale qualified demand.
  // Positive trigger behavior (including observation while CH is off) is unchanged.
  settings.trigger_c = 1.5f;
  in.requested_c = 17.0f;
  state = warm::evaluate(in, settings, {});
  in.requested_c = 21.0f;
  state = warm::evaluate(in, settings, state);
  assert(state.active);
  in.now_ms += settings.step_ms;
  state = warm::evaluate(in, settings, state);
  assert(state.offset_c == settings.step_c);
}

static void test_extension_timeout_context_transition() {
  const warm::Settings short_session{0.0f, 0.1f, 300000U, 1U};
  oq_warmup_runtime::Runtime runtime;
  warm::Input in{1000U, true, true, true, 1, 1, 19.9f, 20.0f, 0.2f, true, true};
  runtime.update(in, short_session);
  assert(runtime.active());
  in.now_ms += 3600000U;
  runtime.update(in, short_session);
  assert(runtime.status() == warm::Status::TIME_LIMIT);
  in.extension_heat_demand = false;
  ++in.now_ms;
  // An explicit invalidation must retain the timeout across the same demand.
  runtime.invalidate(warm::Status::MODE_CHANGED);
  // The same uninterrupted demand must not restart merely because the
  // extension context disappears while the room is already in the band.
  assert(!runtime.control_target(20.0f, 0.0f, true, in.room_c, 0.1f, true, false, 0.2f).limited);
  runtime.update(in, short_session);
  assert(!runtime.active());
  in.normal_heat_demand = false;
  ++in.now_ms;
  runtime.update(in, short_session);
  in.normal_heat_demand = true;
  in.room_c = 19.7f;
  ++in.now_ms;
  runtime.update(in, short_session);
  assert(runtime.active());
}

// Cold-review regressions: run each independently so a failure does not hide another.
static void test_timeout_cumulative_setpoint() {
  const warm::Settings short_session{0.0f, 0.1f, 300000U, 1U};
  for (bool extension : {false, true}) {
    oq_warmup_runtime::Runtime runtime;
    warm::Input in{1000U, true, true, true, 1, 1, 18.0f, 20.0f, 0.2f, true, extension};
    runtime.update(in, short_session);
    in.now_ms += 3600000U;
    runtime.update(in, short_session);
    assert(runtime.status() == warm::Status::TIME_LIMIT);
    for (float goal : {20.004f, 20.008f}) {
      in.requested_c = goal;
      ++in.now_ms;
      assert(!runtime.control_target(goal, 0.0f, true, in.room_c, 0.1f, true, extension, 0.2f).limited);
      runtime.update(in, short_session);
      assert(!runtime.active());
      runtime.invalidate(warm::Status::MODE_CHANGED);
      runtime.update(in, short_session);
      assert(!runtime.active());
    }
    in.requested_c = 20.012f;
    ++in.now_ms;
    assert(runtime.control_target(in.requested_c, 0.0f, true, in.room_c, 0.1f, true, extension, 0.2f).limited);
    runtime.update(in, short_session);
    assert(runtime.active());
  }
}

static void test_positive_trigger_timeout_invalidation() {
  const warm::Settings positive{1.5f, 0.1f, 300000U, 1U};
  oq_warmup_runtime::Runtime runtime;
  warm::Input in{1000U, true, true, true, 1, 1, 18.0f, 19.0f, 0.2f, true, false};
  runtime.update(in, positive);
  in.requested_c = 20.0f;
  ++in.now_ms;
  runtime.update(in, positive);
  assert(runtime.active());
  in.now_ms += 3600000U;
  runtime.update(in, positive);
  assert(runtime.status() == warm::Status::TIME_LIMIT);
  runtime.invalidate(warm::Status::MODE_CHANGED);
  in.requested_c = 20.004f;
  ++in.now_ms;
  runtime.update(in, positive);
  assert(!runtime.active());
  ++in.now_ms;
  assert(!runtime.control_target(in.requested_c, positive.trigger_c, true, in.room_c).limited);
  runtime.update(in, positive);
  assert(!runtime.active());
  in.requested_c = 20.2f;
  ++in.now_ms;
  assert(runtime.control_target(in.requested_c, positive.trigger_c, true, in.room_c).limited);
  runtime.update(in, positive);
  assert(runtime.active());
}

int main() {
  test_positive_trigger_timeout_invalidation();
  test_timeout_cumulative_setpoint();
  test_extension_timeout_context_transition();
  test_timeout_consumer_owner_agreement();
  test_zero_trigger_blocked_step_timer();
  test_recorded_restart(false);
  test_recorded_restart(true);
  test_permission_and_limits();
}
