#pragma once

#include <cmath>
#include <cstdint>

#include "oq_heat_intent_logic.h"
#include "oq_power_house_warmup_policy.h"
#include "oq_power_house_run_extension_logic.h"
#include "oq_warmup_runtime.h"

namespace oq_power_house_tick_core {

struct IntentInput {
  uint32_t now_ms = 0;
  bool strategy_active = false;
  bool heating_enable_valid = false;
  bool heating_enabled = false;
  bool room_fresh = false;
  bool setpoint_fresh = false;
  bool compressor_active = false;
  uint8_t setpoint_source = 0;
  float room_c = NAN;
  float setpoint_c = NAN;
  float comfort_below_c = 0.0f;
  uint32_t room_confirm_ms = 0;
  float requested_setpoint_c = NAN;
};

inline oq_heat_intent::Input normal_input(const IntentInput& input) {
  return {input.now_ms,
          input.strategy_active,
          input.heating_enable_valid,
          input.heating_enabled,
          input.room_fresh,
          input.setpoint_fresh,
          input.compressor_active,
          input.setpoint_source,
          input.room_c,
          input.setpoint_c,
          input.comfort_below_c,
          0.20f,
          input.room_confirm_ms,
          input.requested_setpoint_c,
          true,
          false};
}

inline oq_heat_intent::Decision evaluate_normal(const IntentInput& input, const oq_heat_intent::State& state) {
  return oq_heat_intent::evaluate(normal_input(input), state);
}

struct NormalGateInput {
  bool power_house_strategy = false;
  bool control_mode_active = false;
  bool heating_mode = false;
  bool no_external_support = false;
  bool startup_ready = false;
  bool warmup_enabled = false;
  bool power_house_enabled = false;
  bool automatic_mode = false;
  bool no_manual_control = false;
  bool no_external_demand = false;
  bool warmup_settings_ready = false;
  bool extension_heat_demand = false;
};

struct NormalGateResult {
  oq_heat_intent::Decision decision;
  bool eligible = false;
  bool extension_eligible = false;
};

struct NormalStartInput {
  NormalGateInput gate;
  IntentInput intent;
};

inline NormalGateResult evaluate_normal_gate(const NormalGateInput& gate, const IntentInput& intent,
                                             const oq_heat_intent::State& state) {
  if (!gate.power_house_strategy || !gate.control_mode_active || !gate.heating_mode || !gate.no_external_support ||
      !gate.startup_ready || !gate.warmup_enabled || !gate.power_house_enabled || !gate.automatic_mode ||
      !gate.no_manual_control || !gate.no_external_demand || !gate.warmup_settings_ready)
    return {};
  const auto decision = evaluate_normal(intent, state);
  const bool extension = gate.extension_heat_demand && intent.strategy_active && intent.heating_enable_valid &&
                         intent.heating_enabled && intent.room_fresh && intent.setpoint_fresh &&
                         intent.setpoint_source != 0 && std::isfinite(intent.room_c) &&
                         std::isfinite(intent.setpoint_c) && intent.setpoint_c > 0.0f &&
                         std::isfinite(intent.comfort_below_c) && intent.comfort_below_c >= 0.0f;
  const bool normal = oq_power_house_warmup_policy::normal_heat_demand_eligible(decision, intent.compressor_active);
  return {decision, extension || normal, extension};
}

// Observe the actual existing comfort-latch release, including a release
// without an armed extension floor (WAIT_WARM_RESTART -> INACTIVE). Never
// modify the run-extension decision or use this observer as start permission.
inline bool observe_extension_restart(bool previous, oq_power_house_run_extension::Phase before,
                                      const oq_power_house_run_extension::Input& input,
                                      const oq_power_house_run_extension::Decision& decision,
                                      bool setpoint_dropped = false, bool previous_running = false) {
  using oq_power_house_run_extension::Phase;
  if (!input.enabled || !input.inputs_valid || !input.heating_allowed || decision.force_comfort_stop ||
      decision.next.phase == Phase::COMFORT_STOP || decision.next.phase == Phase::WAIT_WARM_RESTART)
    return false;
  // Remember a release even if demand is initially zero. The consumer still
  // requires a positive, already released request; this flag grants no heat.
  // A completed physical run, setback or renewed comfort stop ends the release.
  const float request_w = oq_power_house_run_extension::apply_to_request(decision, input.base_requested_w);
  if (setpoint_dropped || !std::isfinite(input.room_c) || !std::isfinite(decision.comfort_stop_c) ||
      input.room_c >= decision.comfort_stop_c ||
      (previous_running && !input.cycle_active && (!std::isfinite(request_w) || request_w <= 0.0f)))
    return false;
  return previous || before == Phase::WAIT_WARM_RESTART || before == Phase::WARM_RESTART;
}

struct StartPreparation {
  NormalGateResult normal;
  oq_warmup_runtime::ControlTarget target;
};

inline StartPreparation prepare_start(const NormalStartInput& input, const oq_heat_intent::State& state,
                                      oq_warmup_runtime::Runtime& warmup, float requested_c, float trigger_c,
                                      bool enabled, float room_c, float step_c) {
  const auto normal = evaluate_normal_gate(input.gate, input.intent, state);
  const auto target = warmup.control_target(requested_c, trigger_c, enabled, room_c, step_c, normal.eligible,
                                            normal.extension_eligible, input.intent.comfort_below_c);
  return {normal, target};
}

struct FinalIntentResult {
  oq_heat_intent::Decision decision;
  bool zero_trigger_pending = false;
};

inline FinalIntentResult evaluate_final(const IntentInput& input, float effective_target_c, bool warming,
                                        float trigger_c, int applied_total, const oq_heat_intent::State& state) {
  const bool pending = oq_power_house_warmup_policy::zero_trigger_pending(warming, trigger_c, applied_total);
  auto final_input = normal_input(input);
  final_input.setpoint_c = pending ? input.setpoint_c : effective_target_c;
  final_input.allow_setpoint_raise = !warming || pending;
  final_input.controlled_warmup = warming && !pending;
  return {oq_heat_intent::evaluate(final_input, state), pending};
}

}  // namespace oq_power_house_tick_core
