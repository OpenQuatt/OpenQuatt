"""Compile the actual Power House gate and 1s YAML owner together for CM98."""

import pathlib
import re
import subprocess
import tempfile
import unittest

from tests.support.cpp import compiler_command

ROOT = pathlib.Path(__file__).resolve().parents[2]


class WarmupExtensionRuntimeTest(unittest.TestCase):
    def test_actual_gate_and_owner(self):
        runtime = (ROOT / 'openquatt/includes/control/oq_power_house_runtime.h').read_text()
        yaml = (ROOT / 'openquatt/oq_warmup.yaml').read_text()
        methods = []
        for name in ('warmup_compressor_active', 'normal_start_input', 'warmup_demand', 'warmup_extension_minimum_request',
                     'ordinary_warmup_start_request', 'publish_warmup_low_load_request', 'low_load_request_w'):
            match = re.search(rf'^  [\w:]+ {name}\([^{{]*\{{.*?^  \}}', runtime, re.M | re.S)
            self.assertIsNotNone(match, name)
            methods.append(match.group())
        clear = re.search(r'^  void clear_warmup_low_load_request\(\) \{[^\n]*\}', runtime, re.M)
        self.assertIsNotNone(clear)
        methods.append(clear.group())
        off_callback = yaml.split('    on_turn_off:', 1)[1].split('  - id: !extend oq_enabled', 1)[0]
        self.assertIn('oq_power_house_runtime::runtime().clear_warmup_low_load_request();', off_callback)
        strategy_yaml = (ROOT / 'openquatt/oq_power_house_strategy.yaml').read_text()
        extension_switch = strategy_yaml.split('    id: ph_run_extension_enabled\n', 1)[1].split('\nselect:', 1)[0]
        self.assertIn('    on_turn_off:\n      - lambda: |-\n', extension_switch)
        extension_off = extension_switch.split('    on_turn_off:\n      - lambda: |-\n', 1)[1].strip()
        observer = re.search(r'^    this->warmup_extension_restart_ = .*?^    this->run_extension_state_ = run_ext_decision.next;', runtime, re.M | re.S)
        self.assertIsNotNone(observer)
        start = runtime[runtime.index('    const auto start_preparation ='):runtime.index('    const bool normal_heat_demand =')]
        final_intent = runtime[runtime.index('    const bool intent_compressor_active ='):
                               runtime.index('    const auto& intent = intent_result.decision;')]
        reference_lifecycle = runtime[runtime.index('    // Temporary targets must not build comfort memory'):
                                      runtime.index('    const auto previous_demand_state =')]
        reference_gate = runtime[runtime.index('    float ordinary_start_w = NAN;'):
                                 runtime.index('    const float request_limit_w = oq_supervisory_power_runtime')]
        # Compile the actual post-extension cap and HP slew handoff, not a
        # second implementation of the request pipeline.
        cap = runtime[runtime.index('    const float effective_requested_w ='):
                      runtime.index('    id(oq_phouse_req_w) = requested_w;')]
        seed = runtime[runtime.index('    const float before_supervisory_limit_w = requested_w;'):
                       runtime.index('    dispatch_input.requested_w = requested_w;') +
                       len('    dispatch_input.requested_w = requested_w;')]
        self.assertLess(observer.end(), runtime.index(cap))
        self.assertLess(runtime.index(cap), runtime.index(seed))
        self.assertLess(runtime.index(seed), runtime.index('auto dispatch = oq_power_house_dispatch::decide_dispatch('))
        # Check that the HP-only request is not used as the house history.
        self.assertLess(runtime.index('this->demand_state_ = demand.next;'), runtime.index(cap))
        self.assertNotIn('demand_state_', cap + seed)
        standstill_scope = runtime[runtime.index('    const auto stopped ='):
                                   runtime.index('    // Fresh post-command heating feedback')]
        feedback_scope = runtime[runtime.index('    const bool restart_feedback ='):
                                 runtime.index('    const bool extension_minimum_allowed =')]
        allowed_scope = runtime[runtime.index('    const bool extension_minimum_allowed ='):
                                runtime.index('    const bool extension_pending =')]
        slew = runtime[runtime.index('    const bool restart_feedback ='):
                       runtime.index('    if (warming) demand.next.comfort_memory_c = 0.0f;')]
        supervisory = (ROOT / 'openquatt/includes/control/oq_supervisory_state_runtime.h').read_text()
        self.assertIn('runtime().low_load_request_w(p_req_w)', supervisory)
        self.assertIn('low_load_req_w,\n            live_minimum_power_w,', supervisory)
        self.assertIn('defer_power_house_low_load_stop(\n                      low_load, p_req_w,', supervisory)
        dispatch_clear = runtime[runtime.index('    if (!dispatch.output_valid || (dispatch.hp1_level <= 0 && dispatch.hp2_level <= 0))'):
                                 runtime.index('    id(oq_ph_request_hp1_level) = dispatch.hp1_level;')]
        self.assertIn('this->warmup_low_load_request_w_ = NAN;', dispatch_clear)
        self.assertIn('current_ph_request', supervisory)
        self.assertIn('p_req_w > low_load_off_w', supervisory)
        self.assertIn('this->warmup_low_load_request_w_ = NAN;',
                      runtime[runtime.index('void reset()'):runtime.index('std::string run_extension_status()')])
        self.assertIn('this->warmup_low_load_request_w_ = NAN;',
                      runtime[runtime.index('void publish_startup_wait_('):runtime.index('static void set_number_(')])
        owner = yaml.split('          const auto inputs = oq_sensor_source::runtime().room_control_snapshot(', 1)[1]
        owner = '          const auto inputs = oq_sensor_source::runtime().room_control_snapshot(' + owner.split('          if (changed) {', 1)[0]
        owner = (owner.replace('${oq_ot_room_temperature_fresh_expr}', 'ot_room_fresh')
                      .replace('${oq_ot_room_setpoint_fresh_expr}', 'ot_setpoint_fresh')
                      .replace('${ha_room_temperature_stale_s}', '900'))
        self.assertNotIn('${', owner)
        source = r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <string>
#include "openquatt/includes/control/oq_power_house_tick_core.h"
#include "openquatt/includes/control/oq_power_house_demand_logic.h"
#include "openquatt/includes/control/oq_input_source_logic.h"
#include "openquatt/includes/control/oq_power_house_dispatch_logic.h"
#include "openquatt/includes/control/oq_supervisory_state_logic.h"
#include "openquatt/includes/control/oq_compressor_feedback_logic.h"
#include "openquatt/includes/control/oq_supervisory_power_limiter_logic.h"
#include "openquatt/includes/incidents/oq_hp_incident_engine.h"
#include "openquatt/includes/sources/oq_raw_receipt.h"
#include "components/openquatt_debug_recorder/warmup_diagnostics.h"
#if OQ_POWER_HOUSE_LEARNING_TARGET
#include "openquatt/includes/control/oq_ph_shadow_demand_types.h"
#endif
#define id(value) value

template <typename T> struct Field {
  T state;
  bool has_state() const { return true; }
};
struct Select {
  std::string value;
  std::string current_option() const { return value; }
};
int oq_control_mode_code = 98, oq_heat_mode_code = 0, oq_strategy_active_code = 3;
int hp1_last_applied_level = 0, hp2_last_applied_level = 0;
bool oq_heating_external_support_run = false, oq_manual_hp_active = false, oq_manual_flow_active = false;
bool oq_warmup_settings_ready = true, oq_strategy_heat_request_active = false;
Field<bool> oq_warmup_enabled{true}, oq_enabled{true}, ph_run_extension_enabled{true};
Field<bool> heating_enable_valid{true}, heating_enable_selected{true};
Field<float> oq_warmup_trigger_c{0.0f}, oq_warmup_step_c{0.1f}, oq_warmup_step_minutes{60.0f};
Field<float> oq_warmup_max_hours{23.0f}, ph_comfort_band_below_c{0.2f};
Field<float> room_temp_selected{18.79688f}, room_setpoint_selected{18.5f};
Select oq_cm_override{"Auto"}, external_heat_demand_source{"Disabled"};
bool ot_room_fresh = true, ot_setpoint_fresh = true;
float oq_water_temp_limit_factor = 1.0f;
uint32_t clock_ms = 1000;
uint32_t millis() { return clock_ms; }
struct IncidentManager {
  std::array<oq_incidents::DerivedOutputs, 2> outputs{};
  const auto& get_outputs(unsigned hp) const { return outputs[hp - 1]; }
} oq_incident_manager;
bool hp1_is_online = true;
#if OQ_TOPOLOGY_DUO
bool hp2_is_online = true;
#endif
namespace oq_sources {
  struct HeatPumpReceipts { RawFloatReceipt working_mode, compressor_frequency; };
  HeatPumpReceipts hp1, hp2;
  uint64_t monotonic_ms() { return clock_ms; }
}
namespace oq_boiler_only_runtime {
  bool selected = false;
  bool requested() { return selected; }
}
namespace oq_heat_intent_runtime {
  bool room_temperature_fresh(bool fresh) { return fresh; }
  bool room_setpoint_fresh(bool fresh) { return fresh; }
  uint8_t setpoint_source_code() { return 2; }
}
namespace oq_sensor_source {
  struct Reading { bool valid, fresh, held; uint32_t configuration_generation; float value; };
  struct Snapshot { Reading room, setpoint; };
  struct Runtime {
    float room_control_temperature() const { return room_temp_selected.state; }
    Snapshot room_control_snapshot(bool room, bool setpoint, uint32_t) const {
      return {{room, room, false, 1, room_temp_selected.state},
              {setpoint, setpoint, false, 1, room_setpoint_selected.state}};
    }
  };
  Runtime& runtime() { static Runtime value; return value; }
}
namespace oq_power_house_runtime {
  struct Runtime {
    oq_power_house::StartupPhase startup_phase_ = oq_power_house::StartupPhase::READY;
    oq_heat_intent::State intent_state_;
    oq_power_house_run_extension::State run_extension_state_{
      oq_power_house_run_extension::Phase::WAIT_WARM_RESTART, 18.5f, false, false};
    bool warmup_extension_restart_ = false, warmup_extension_running_ = false;
    bool warmup_low_load_extension_ = false;
    oq_power_house::DemandState warmup_normal_demand_state_, demand_state_;
    bool was_warming_ = false, ordinary_warmup_slew_ = false;
    float warmup_request_w_ = NAN, run_ext_effective_w_ = NAN, warmup_low_load_request_w_ = NAN;
#if OQ_POWER_HOUSE_LEARNING_TARGET
    oq_power_house::DemandEvaluationFrame demand_frame_;
#endif
''' + '\n'.join(methods) + r'''
    bool confirmed_standstill() const {
      const int applied_total = hp1_last_applied_level + hp2_last_applied_level;
''' + standstill_scope + r'''
      return ordinary_standstill;
    }
    oq_power_house_tick_core::StartPreparation prepare() {
      const uint32_t now_ms = clock_ms;
      struct Config { bool ot_room_temperature_fresh, ot_room_setpoint_fresh; } config{ot_room_fresh, ot_setpoint_fresh};
      const float room_c = oq_sensor_source::runtime().room_control_temperature();
''' + start + r'''
      return start_preparation;
    }
    oq_power_house_tick_core::FinalIntentResult final_intent(float effective_target_c, bool warming) {
      const auto input = normal_start_input(clock_ms, ot_room_fresh, ot_setpoint_fresh, true);
      const uint32_t now_ms = clock_ms;
      const int applied_total = oq_heating_external_support_run ? 0 : hp1_last_applied_level + hp2_last_applied_level;
      const bool intent_room_fresh = input.intent.room_fresh, intent_setpoint_fresh = input.intent.setpoint_fresh;
      const float intent_room_c = input.intent.room_c, intent_setpoint_c = input.intent.setpoint_c;
      const float room_resume_delta_c = input.intent.comfort_below_c;
''' + final_intent + r'''
      return intent_result;
    }
    float reference_tick(oq_power_house::DemandInput demand_input,
                         const oq_power_house::DemandTuning& demand_tuning, bool qualifying, bool warming = true) {
''' + reference_lifecycle + r'''
      auto demand = oq_power_house::decide_demand(demand_input, demand_tuning, demand_state_);
      demand_state_ = demand.next;
      oq_power_house_tick_core::FinalIntentResult intent_result;
      intent_result.zero_trigger_pending = warming;
      oq_power_house_tick_core::StartPreparation start_preparation{};
      oq_heat_intent::Decision intent;
      intent.fast_start = qualifying;
      oq_power_house_dispatch::DispatchInput dispatch_input;
      dispatch_input.performance_valid = true;
      oq_power_house_run_extension::Decision run_ext_decision;
      const bool water_guard_clear = true, room_inputs_valid = true, heating_allowed = qualifying;
      const bool protection_hold = false, hp1_defrost_active = false, hp2_defrost_active = false;
      const bool hp1_valve_defrost = false, hp2_valve_defrost = false, hp1_oil_return = false, hp2_oil_return = false;
      const float minimum_viable_w = 1800.0f;
''' + reference_gate + r'''
      return ordinary_start_w;
    }
    void observe(const oq_power_house_run_extension::Input& run_ext_input,
                 const oq_power_house_run_extension::Decision& run_ext_decision, bool physical_feedback = false) {
      const bool extension_setpoint_dropped = ext_setpoint_dropped(run_ext_input.setpoint_c);
      struct Config { bool ot_room_temperature_fresh, ot_room_setpoint_fresh; } config{ot_room_fresh, ot_setpoint_fresh};
      const uint32_t now_ms = clock_ms;
      const int retained_hp1 = hp1_last_applied_level, retained_hp2 = hp2_last_applied_level;
      const int applied_total = retained_hp1 + retained_hp2;
      std::array<oq_compressor_feedback::Snapshot, 2> feedback{};
      feedback[0].actual_hz = physical_feedback ? 30 : 0;
''' + feedback_scope + r'''
''' + observer.group() + r'''
    }
    bool ext_setpoint_dropped(float goal) const {
      return oq_power_house_run_extension::setpoint_dropped(goal, run_extension_state_.last_setpoint_c);
    }
    float request(const oq_power_house_run_extension::Input& run_ext_input,
                  const oq_power_house_run_extension::Decision& run_ext_decision,
                  oq_power_house_dispatch::DispatchInput& dispatch_input, float request_limit_w = INFINITY,
                  bool water_guard_clear = true, bool protection_hold = false,
                  bool external = false, bool extension_setpoint_dropped = false,
                  float peak_limit_w = 10000.0f, float soft_limit_w = NAN, float ordinary_start_w = NAN) {
      const float base_requested_w = run_ext_input.base_requested_w;
      const float room_c = room_temp_selected.state, setpoint_c = room_setpoint_selected.state;
      const int applied_total = hp1_last_applied_level + hp2_last_applied_level;
      oq_power_house_dispatch::DispatchTuning dispatch_tuning{
          std::isfinite(soft_limit_w) ? soft_limit_w : peak_limit_w, peak_limit_w};
      struct Config { bool ot_room_temperature_fresh, ot_room_setpoint_fresh; } config{ot_room_fresh, ot_setpoint_fresh};
      const uint32_t now_ms = clock_ms;
      const bool hp1_defrost_active = false, hp2_defrost_active = false, hp1_valve_defrost = false,
                 hp2_valve_defrost = false, hp1_oil_return = false, hp2_oil_return = false;
      oq_power_house::DemandDecision demand;
      demand.external = external;
      demand.valid = run_ext_input.inputs_valid;
      const bool room_inputs_valid = std::isfinite(room_c) && std::isfinite(setpoint_c) && ot_room_fresh && ot_setpoint_fresh;
      const bool heating_allowed = heating_enable_valid.state && heating_enable_selected.state;
      demand.contributions.selected_feedforward_w = base_requested_w;
      demand.contributions.room_feedback_w = 0;
      namespace diagnostics = esphome::openquatt_debug_recorder;
      diagnostics::WarmupPowerSnapshot warmup_power;
      bool warming = oq_warmup_runtime::runtime().active();
#if OQ_POWER_HOUSE_LEARNING_TARGET
      demand_frame_.reason = oq_power_house::ShadowDemandReason::READY;
#endif
      auto request_adjustments = demand.adjustments;
      float requested_w = NAN;
''' + allowed_scope + '\n' + cap + '\n' + seed + r'''
      // The published parts must keep explaining the full request, without a false comfort stop.
      if (std::isfinite(requested_w))
        assert(std::fabs(base_requested_w + request_adjustments.warmup_w + run_extension_adjustment_w +
                         supervisory_limit_adjustment_w - requested_w) < 0.01f);
      if (extension_minimum_active) {
        assert(warming && warmup_power.path == (room_c >= setpoint_c ? diagnostics::WarmupPath::NO_BOOST
                                                                     : diagnostics::WarmupPath::NO_RECOVERY));
        assert(warmup_power.extra_w == 0.0f && warmup_power.minimum_w == gentle_minimum_w);
        assert(warmup_power.base_w == base_requested_w);
        assert(requested_w <= effective_requested_w);
#if OQ_POWER_HOUSE_LEARNING_TARGET
        assert(demand_frame_.reason == oq_power_house::ShadowDemandReason::WARMUP_ACTIVE);
#endif
      }
      return requested_w;
    }
    void check_dispatch(const oq_power_house_dispatch::DispatchDecision& dispatch) {
''' + dispatch_clear + r'''
    }
    float slew_request(const oq_power_house::DemandState& previous_demand_state,
                       const oq_power_house_dispatch::DispatchInput& dispatch_input, float minimum_viable_w,
                       bool physical_running = true, bool ordinary_standstill = false,
                       float outside_c = -4.0f) {
      const auto input = normal_start_input(clock_ms, ot_room_fresh, ot_setpoint_fresh, true);
      const auto start_preparation = oq_power_house_tick_core::prepare_start(
          input, intent_state_, oq_warmup_runtime::runtime(), input.intent.setpoint_c, 0.0f, true, input.intent.room_c, 0.1f);
      const auto& warmup = start_preparation.target;
      const float effective_target_c = warmup.effective_c;
      const bool warming = warmup.limited;
      const auto intent = oq_power_house_tick_core::evaluate_final(
          input.intent, effective_target_c, warming, 0.0f, physical_running ? 1 : 0, intent_state_).decision;
      assert(warming);
      const bool intent_room_fresh = input.intent.room_fresh, support_run = oq_heating_external_support_run;
      const float intent_room_c = input.intent.room_c, intent_setpoint_c = input.intent.setpoint_c;
      const int retained_hp1 = hp1_last_applied_level, retained_hp2 = hp2_last_applied_level;
      const int applied_total = retained_hp1 + retained_hp2;
      std::array<oq_compressor_feedback::Snapshot, 2> feedback{};
      feedback[0].actual_hz = physical_running ? 30 : 0;
      const oq_power_house::DemandInput demand_input{clock_ms, outside_c, -10.0f, 13.0f, 7460.0f,
          input.intent.room_c, effective_target_c, NAN, 1.0f, false};
      const oq_power_house::DemandTuning demand_tuning{0.0f, 3000.0f, 0.2f, 0.2f, 20.0f, 10.0f, 0.2f};
      auto demand = oq_power_house::decide_demand(demand_input, demand_tuning, previous_demand_state);
      const bool water_guard_clear = true, protection_hold = false, hp1_defrost_active = false,
                 hp2_defrost_active = false, hp1_valve_defrost = false, hp2_valve_defrost = false,
                 hp1_oil_return = false, hp2_oil_return = false;
      assert(demand.valid && demand.requested_w > 5000.0f);
      float requested_w = demand.requested_w;
      auto request_adjustments = demand.adjustments;
      auto request_contributions = demand.contributions;
      namespace diagnostics = esphome::openquatt_debug_recorder;
      diagnostics::WarmupPowerSnapshot warmup_power;
''' + '\n'.join('  ' + line for line in slew.splitlines()) + r'''
      if (physical_running)
        assert(warmup_power.path == diagnostics::WarmupPath::FALLING ||
               warmup_power.path == diagnostics::WarmupPath::APPLIED);
      return requested_w;
    }
  };
  Runtime& runtime() { static Runtime value; return value; }
}
static void extension_off_callback() {
''' + extension_off + r'''
}
static bool owner_tick() {
''' + owner + r'''
    return changed;
}
int main(int argc, char** argv) {
  namespace ext = oq_power_house_run_extension;
  auto& ph = oq_power_house_runtime::runtime();
  auto& warmup = oq_warmup_runtime::runtime();
  if (argc > 1 && std::string(argv[1]) == "standstill") {
    namespace dispatch = oq_power_house_dispatch;
    oq_control_mode_code = 1;
    ph_run_extension_enabled.state = false;
    ph.run_extension_state_ = {};
    room_temp_selected.state = 18.72f;
    room_setpoint_selected.state = 20.0f;
    clock_ms += 60000U;
    ph.intent_state_ = ph.warmup_demand(clock_ms, true, true).decision.next;
    clock_ms += 10000U;
    owner_tick();
    assert(warmup.active() && warmup.offset() == 0.0f);
    dispatch::DispatchInput candidates{};
    candidates.performance_valid = true;
    const oq_power_house::DemandState stale{5400.0f, clock_ms - 10000U, 0.0f};
    assert(!ph.confirmed_standstill());
    assert(ph.slew_request(stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f) > 5000.0f);
    for (auto& output : oq_incident_manager.outputs) {
      output = {};
      output.link_state = oq_incidents::LinkState::HEALTHY;
      output.stop_confirmed = true;
    }
    for (auto* hp : {&oq_sources::hp1, &oq_sources::hp2}) {
      hp->working_mode.observe(0.0f, clock_ms, true);
      hp->compressor_frequency.observe(0.0f, clock_ms, true);
    }
    assert(ph.confirmed_standstill());
    oq_sources::hp1.compressor_frequency.observe(0.0f, clock_ms - 30001U, true);
    assert(!ph.confirmed_standstill());
    oq_sources::hp1.compressor_frequency.observe(0.0f, clock_ms, true);
    oq_incident_manager.outputs[0].stop_confirmation_pending = true;
    assert(!ph.confirmed_standstill());
    oq_incident_manager.outputs[0].stop_confirmation_pending = false;
    hp1_last_applied_level = 1;
    assert(!ph.confirmed_standstill());
    hp1_last_applied_level = 0;
#if OQ_TOPOLOGY_DUO
    hp2_is_online = false;
    assert(!ph.confirmed_standstill());
    hp2_is_online = true;
#endif
    assert(ph.confirmed_standstill());
    const float gentle = ph.slew_request(stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f);
    assert(gentle > 1900.0f && gentle < 2500.0f);
    assert(ph.ordinary_warmup_slew_ && stale.last_w == 5400.0f);
    clock_ms += 10000U;
    const oq_power_house::DemandState still_stale{5400.0f, clock_ms - 10000U, 0.0f};
    assert(ph.slew_request(still_stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f) < 2500.0f);
    ext::Input ordinary{false, false, true, true, 18.72f, 20.0f, gentle, 2060.0f, 1, 1.0f, false};
    const auto decision = ext::evaluate(ordinary, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
    const oq_power_house::DemandTuning tuning{0, 3000, 0.2f, 0.2f, 20, 10, 0.2f};
    const oq_power_house::DemandInput reduced{clock_ms, 6.5f, -10.0f, 13.0f, 7460.0f,
        18.72f, 18.82f, NAN, 1.0f, false};
    ph.was_warming_ = true;
    ph.warmup_normal_demand_state_ = still_stale;
    const float ordinary_reference = ph.reference_tick(reduced, tuning, true);
    assert(ordinary_reference > 5000.0f);
    assert(ph.request(ordinary, decision, candidates, 2000, true, false, false, false,
                      10000, NAN, ordinary_reference) == 2000.0f);
    assert(ph.warmup_request_w_ == 2000.0f && ph.low_load_request_w(2000.0f) == 2000.0f);
    assert(ph.request(ordinary, decision, candidates, 10000, true, false, false, false,
                      10000, NAN, ordinary_reference) == gentle);
    assert(ph.low_load_request_w(gentle) == ordinary_reference);
    assert(ph.request(ordinary, decision, candidates, 0, true, false, false, false,
                      10000, NAN, ordinary_reference) == 0.0f);
    assert(!ph.ordinary_warmup_slew_ && std::isnan(ph.warmup_request_w_) && ph.low_load_request_w(0) == 0.0f);
    assert(ph.slew_request(still_stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f) < 2500.0f);
    // A real compressor run uses the seeded heat-pump history, not the old house history.
    hp1_last_applied_level = 1;
    oq_incident_manager.outputs[0].stop_confirmed = false;
    oq_incident_manager.outputs[0].running_confirmed = true;
    clock_ms += 10000U;
    assert(!ph.confirmed_standstill());
    const oq_power_house::DemandState running_stale{5400.0f, clock_ms - 10000U, 0.0f};
    assert(ph.slew_request(running_stale, candidates, 2060.0f, true, ph.confirmed_standstill(), 6.5f) < 2500.0f);
    hp1_last_applied_level = 0;
    oq_incident_manager.outputs[0].stop_confirmed = true;
    oq_incident_manager.outputs[0].running_confirmed = false;
    for (auto* hp : {&oq_sources::hp1, &oq_sources::hp2}) {
      hp->working_mode.observe(0.0f, clock_ms, true);
      hp->compressor_frequency.observe(0.0f, clock_ms, true);
    }
    oq_water_temp_limit_factor = 0.0f;
    ph.slew_request(still_stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f);
    assert(!ph.ordinary_warmup_slew_ && std::isnan(ph.warmup_request_w_));
    oq_water_temp_limit_factor = 1.0f;
    assert(ph.slew_request(still_stale, candidates, 2060.0f, false, ph.confirmed_standstill(), 6.5f) < 2500.0f);
    return 0;
  }
  if (argc > 1 && std::string(argv[1]) == "physical-start") {
    oq_control_mode_code = 1;
    ph_run_extension_enabled.state = false;
    room_temp_selected.state = 19.85f;
    room_setpoint_selected.state = 19.7f;
    auto first = ph.final_intent(19.7f, false);
    ph.intent_state_ = first.decision.next;
    room_setpoint_selected.state = 20.0f;
    clock_ms += 1000;
    auto start = ph.final_intent(19.95f, true);
    assert(start.zero_trigger_pending && start.decision.fast_start);
    ph.intent_state_ = start.decision.next;
    hp1_last_applied_level = 1;
    ++clock_ms;
    auto waiting = ph.final_intent(19.95f, true);
    assert(waiting.zero_trigger_pending && !waiting.decision.room_recovery_active);
    ph.intent_state_ = waiting.decision.next;
    oq_incident_manager.outputs[0].running_confirmed = true;
    auto running = ph.final_intent(19.95f, true);
    assert(!running.zero_trigger_pending && running.decision.room_recovery_active);
    ph.intent_state_ = running.decision.next;
    oq_incident_manager.outputs[0].running_confirmed = false;
    oq_incident_manager.outputs[0].stop_confirmed = true;
    auto stopped = ph.final_intent(19.95f, true);
    assert(stopped.zero_trigger_pending && !stopped.decision.room_recovery_active);
    if (OQ_TOPOLOGY_DUO) {
      hp2_last_applied_level = 1;
      oq_incident_manager.outputs[1].running_confirmed = true;
      assert(!ph.final_intent(19.95f, true).zero_trigger_pending);
    }
    return 0;
  }
  if (argc > 1 && std::string(argv[1]) == "support-only") {
    oq_control_mode_code = 1;
    ph_run_extension_enabled.state = false;
    room_temp_selected.state = 19.9f;
    room_setpoint_selected.state = 20.0f;
    hp1_last_applied_level = 1;
    oq_incident_manager.outputs[0].running_confirmed = true;
    oq_heating_external_support_run = true;
    const auto result = ph.final_intent(20.0f, true);
    assert(result.zero_trigger_pending && !result.decision.room_recovery_active);
    assert(!result.decision.fast_start);
    assert(!oq_power_house_warmup_policy::recovery_floor_active(result.decision, 1800.0f, 1.0f));
    oq_heating_external_support_run = false;
    const auto house = ph.final_intent(20.0f, true);
    assert(!house.zero_trigger_pending && house.decision.room_recovery_active);
    return 0;
  }
  if (argc > 1 && std::string(argv[1]) == "reference-interruption") {
    namespace demand = oq_power_house;
    const demand::DemandTuning tuning{0, 1500, 0.2f, 0.2f, 8, 3, 0.2f};
    room_setpoint_selected.state = 20.0f;
    ph_run_extension_enabled.state = false;
    demand::DemandInput in{1000, 15, -10, 15, 6000, 19.9f, 20, NAN, 1, false};
    // Start from zero load, then spend thirty minutes in the comfort band.
    assert(ph.reference_tick(in, tuning, true) == 1800.0f);
    demand::DemandState baseline = demand::decide_demand(in, tuning, {}).next;
    for (unsigned i = 0; i < 60; ++i) {
      in.now_ms += 30000;
      assert(std::isnan(ph.reference_tick(in, tuning, false)));
      baseline = demand::decide_demand(in, tuning, baseline).next;
    }
    in.room_c = 17.0f;
    in.now_ms += 30000;
    auto reduced = in;
    reduced.setpoint_c = 17.1f;
    const auto reference = demand::decide_demand(in, tuning, baseline);
    const float expected = std::max(reference.requested_w, 1800.0f);
    const float actual = ph.reference_tick(reduced, tuning, true);
    assert(std::fabs(actual - expected) < 0.01f);
    assert(actual < 1980.0f);
    return 0;
  }
  if (argc > 1 && std::string(argv[1]) == "ordinary-low-load") {
    oq_control_mode_code = 1;
    ph_run_extension_enabled.state = false;
    room_temp_selected.state = 18.0f;
    room_setpoint_selected.state = 20.0f;
    namespace demand = oq_power_house;
    const demand::DemandTuning tuning{0, 1500, 0.2f, 0.2f, 2, 1, 0.2f};
    const demand::DemandInput original{clock_ms, 15, -10, 15, 6000, 18, 20, NAN, 1, false};
    auto reduced = original;
    reduced.setpoint_c = 18.1f;
    const auto normal = demand::decide_demand(original, tuning, {});
    const auto gentle = demand::decide_demand(reduced, tuning, {});
    const auto floor = [](float watts) {
      return oq_power_house_warmup_policy::apply_recovery_floor(
          {watts, watts, watts, 0, NAN, 1800, true, true}).requested_w;
    };
    assert(normal.valid && gentle.valid && floor(normal.requested_w) > 1980 && floor(gentle.requested_w) == 1800);
    namespace sup = oq_supervisory_state;
    sup::LowLoadInput low{clock_ms, true, true, true, floor(normal.requested_w), 1800, 0.75f, 1.1f, 200, 900, 1300, 100000};
    assert(sup::update_low_load(low, {}).heating_request);
    const float ordinary = ph.ordinary_warmup_start_request(reduced, tuning, 1800);
    assert(ordinary == floor(normal.requested_w));
    ph.publish_warmup_low_load_request(true, false, 1800, ordinary, INFINITY);
    low.requested_power_w = ph.low_load_request_w(floor(gentle.requested_w));
    assert(sup::update_low_load(low, {}).heating_request);
    ph.publish_warmup_low_load_request(true, false, 1800, ordinary, 1900);
    low.requested_power_w = ph.low_load_request_w(1800);
    assert(low.requested_power_w == 1900 && !sup::update_low_load(low, {}).heating_request);
    ph.publish_warmup_low_load_request(false, false, 0, ordinary, INFINITY);
    assert(ph.low_load_request_w(1800) == 1800);
    ph.publish_warmup_low_load_request(true, false, 1800, ordinary, INFINITY);
    oq_warmup_enabled.state = false;
    assert(ph.low_load_request_w(1800) == 1800);
    return 0;
  }
  owner_tick();
  assert(!warmup.active());
  // Synthetic dispatch model: the existing optimizer must choose a single
  // minimum-level candidate from either unit, with no frequency forced.
  namespace dispatch = oq_power_house_dispatch;
  dispatch::DispatchInput candidates;
  candidates.performance_valid = true;
  candidates.duo = OQ_TOPOLOGY_DUO != 0;
  for (auto* hp : {&candidates.hp1, &candidates.hp2}) {
    hp->candidate.available_for_start = true;
    hp->levels[0] = {true, true, true, 0, 0};
    hp->levels[1] = {true, true, true, 1800, 300, 30};
    hp->levels[2] = {true, true, true, 2700, 500, 39};
    hp->levels[3] = {true, true, true, 3600, 750, 49};
  }
  dispatch::DispatchTuning limits{9000, 10000};
  ext::Input waiting{false, false, true, true, 18.79688f, 18.5f, 5400.0f, 1800.0f, 1, 1.0f, true};
  const auto blocked = ext::evaluate(waiting, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  assert(blocked.force_comfort_stop && ph.request(waiting, blocked, candidates) == 0.0f);
  room_temp_selected.state = 18.6875f;
  ext::Input input{false, false, true, true, 18.6875f, 18.5f, 5400.0f, 1800.0f, 1, 1.0f, true};
  // Release while demand is zero, wait through another idle cycle, then
  // apply a positive request without granting a new start permission.
  input.base_requested_w = 0.0f;
  auto decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  assert(!decision.force_comfort_stop && decision.next.phase == ext::Phase::INACTIVE);
  ph.observe(input, decision);
  assert(ph.warmup_extension_restart_ && ph.request(input, decision, candidates) == 0.0f);
  assert(!ph.warmup_demand(clock_ms, true, true).extension_eligible);
  owner_tick();
  assert(!warmup.active());
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  ph.observe(input, decision);
  assert(ph.warmup_extension_restart_);
  input.base_requested_w = 5400.0f;
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  ph.observe(input, decision);
  // In the real runtime this is published after all existing request caps.
  assert(ph.warmup_extension_restart_);
  assert(!ph.warmup_demand(clock_ms, true, true).extension_eligible);
  // First request in the same tick as the release, before the 1s owner
  // and before the previous-request flag can become true.
  input.base_requested_w = 5400.0f;
  assert(ph.request(input, decision, candidates) == 1800.0f);
  assert(ph.warmup_request_w_ == 1800.0f && !warmup.active());
  assert(ph.run_ext_effective_w_ == 5400.0f && ph.low_load_request_w(1800.0f) == 5400.0f);
  // Pmin alone would fail a legitimate configured 110% ON threshold. The
  // original supervisory request passes without altering that threshold.
  namespace sup = oq_supervisory_state;
  sup::LowLoadInput low{clock_ms, true, true, true, 1800.0f, 1800.0f, 0.75f, 1.1f, 200.0f,
                        900.0f, 1300.0f, 100000U};
  assert(!sup::update_low_load(low, {}).heating_request);
  low.requested_power_w = ph.low_load_request_w(1800.0f);
  assert(sup::update_low_load(low, {}).heating_request);
  // Switch-off before another PH tick: the old 5400 W override must not
  // make the same 1800 W request pass the 110% low-load threshold.
  oq_warmup_enabled.state = false;
  low.requested_power_w = ph.low_load_request_w(1800.0f);
  assert(low.requested_power_w == 1800.0f && !sup::update_low_load(low, {}).heating_request);
  ph.clear_warmup_low_load_request();  // The actual off callback clears the cached request.
  oq_warmup_enabled.state = true;
  assert(ph.low_load_request_w(1800.0f) == 1800.0f);
  assert(ph.request(input, decision, candidates) == 1800.0f);
  assert(ph.low_load_request_w(1800.0f) == 5400.0f);
  // Extension off/on between PH ticks must not resurrect the cached request.
  ph_run_extension_enabled.state = false;
  low.requested_power_w = ph.low_load_request_w(1800.0f);
  assert(low.requested_power_w == 1800.0f && !sup::update_low_load(low, {}).heating_request);
  extension_off_callback();
  ph_run_extension_enabled.state = true;
  low.requested_power_w = ph.low_load_request_w(1800.0f);
  assert(low.requested_power_w == 1800.0f && !sup::update_low_load(low, {}).heating_request);
  // A new eligible PH tick may publish a fresh override.
  assert(ph.request(input, decision, candidates) == 1800.0f);
  assert(ph.low_load_request_w(1800.0f) == 5400.0f);
  // Auxiliary-only demand must retain the upstream boiler request, not the HP cap.
  oq_boiler_only_runtime::selected = true;
  assert(ph.request(input, decision, candidates) == 5400.0f);
  assert(ph.low_load_request_w(1800.0f) == 1800.0f);
  // A new zero-trigger session must not alter the boiler-only room target.
  oq_control_mode_code = 1;
  room_temp_selected.state = 18.0f;
  hp1_last_applied_level = 1;
  const auto boiler_gate = ph.normal_start_input(clock_ms, true, true, true);
  assert(!oq_power_house_tick_core::evaluate_normal_gate(boiler_gate.gate, boiler_gate.intent, ph.intent_state_).eligible);
  assert(!ph.prepare().target.limited && ph.prepare().target.effective_c == 18.5f);
  owner_tick();
  assert(!warmup.active());
  // An existing zero-trigger session must also be ignored before the owner runs.
  oq_boiler_only_runtime::selected = false;
  oq_incident_manager.outputs[0].running_confirmed = true;
  owner_tick();
  assert(warmup.active());
  oq_boiler_only_runtime::selected = true;
  assert(!ph.prepare().target.limited && ph.prepare().target.effective_c == 18.5f);
  owner_tick();
  assert(!warmup.active());
  hp1_last_applied_level = 0;
  oq_incident_manager.outputs[0] = {};
  oq_control_mode_code = 98;
  room_temp_selected.state = 18.6875f;
  auto boiler_stop = decision;
  boiler_stop.force_comfort_stop = true;
  boiler_stop.warm_restart_c = 18.4f;
  assert(ph.request(input, boiler_stop, candidates) == 0.0f);
  room_temp_selected.state = 18.3f;
  assert(ph.request(input, boiler_stop, candidates) == 5400.0f);
  heating_enable_selected.state = false;
  assert(ph.request(input, boiler_stop, candidates) == 0.0f);
  heating_enable_selected.state = true;
  room_temp_selected.state = 18.6875f;
  oq_boiler_only_runtime::selected = false;
  assert(ph.request(input, decision, candidates) == 1800.0f);
  auto selected = dispatch::decide_dispatch(candidates, limits, {});
  assert(selected.expected_w == 1800.0f);
  assert((selected.hp1_level == 1 && selected.hp2_level == 0) ||
         (selected.hp2_level == 1 && selected.hp1_level == 0));
  ph.check_dispatch(selected);
  assert(ph.low_load_request_w(1800.0f) == 5400.0f);
  ph.check_dispatch({});
  assert(ph.low_load_request_w(1800.0f) == 1800.0f);
  // Ordinary dispatch of the same high request chooses substantially more heat.
  candidates.requested_w = input.base_requested_w;
  assert(dispatch::decide_dispatch(candidates, limits, {}).expected_w > 1800.0f);
  assert(ph.request(input, decision, candidates, 1000.0f) == 1000.0f);
  assert(ph.warmup_request_w_ == 1000.0f && ph.low_load_request_w(1000.0f) == 1000.0f);
  low.requested_power_w = ph.low_load_request_w(1000.0f);
  assert(!sup::update_low_load(low, {}).heating_request);
  assert(ph.request(input, decision, candidates, 0.0f) == 0.0f);
  assert(std::isnan(ph.warmup_request_w_) && ph.low_load_request_w(0.0f) == 0.0f);
  assert(std::isnan(ph.low_load_request_w(NAN)));
  // No request injection, no override of protection or external demand.
  input.base_requested_w = 1200.0f;
  assert(ph.request(input, decision, candidates) == 1200.0f);
  assert(ph.low_load_request_w(1200.0f) == 1200.0f);
  input.base_requested_w = 0.0f;
  assert(ph.request(input, decision, candidates) == 0.0f);
  input.base_requested_w = 5400.0f;
  assert(ph.request(input, decision, candidates, INFINITY, false) == 5400.0f);
  assert(ph.request(input, decision, candidates, INFINITY, true, true) == 5400.0f);
  assert(ph.request(input, decision, candidates, INFINITY, true, false, true) == 5400.0f);
  assert(ph.request(input, decision, candidates, INFINITY, true, false, false, true) == 5400.0f);
  candidates.performance_valid = false;
  assert(ph.request(input, decision, candidates) == 5400.0f);
  candidates.performance_valid = true;
  input.minimum_viable_w = NAN;
  // The actual dispatch candidate, not the coarse house minimum, owns the cap.
  assert(ph.request(input, decision, candidates) == 1800.0f);
  auto limited = candidates;
  limited.hp1.levels[1].electrical_w = 2000.0f;
  limited.hp1.levels[2].electrical_w = limited.hp1.levels[3].electrical_w = 2000.0f;
  limited.hp2.levels[1] = {true, true, true, 4000, 400, 30};
  limited.hp2.levels[2].allowed = limited.hp2.levels[3].allowed = false;
  if (OQ_TOPOLOGY_DUO) {
    assert(ph.request(input, decision, limited, INFINITY, true, false, false, false, 1000) == 4000.0f);
    assert(dispatch::decide_dispatch(limited, {1000, 1000}, {}).expected_w == 4000.0f);
    // Soft budget too: prefer the healthy peer if the smaller candidate
    // incurs a large soft penalty, without changing ordinary dispatch.
    assert(dispatch::minimum_restart_request(limited, {1000, 3000}) == 4000.0f);
    assert(dispatch::minimum_restart_request(limited, {100, 3000}) == 4000.0f);
    limited.hp2.candidate.minimum_off_ready = false;
    assert(std::isnan(dispatch::minimum_restart_request(limited, {1000, 1000})));
    limited.hp2.candidate.minimum_off_ready = true;
    limited.hp2.candidate.must_stop = true;
    assert(std::isnan(dispatch::minimum_restart_request(limited, {1000, 1000})));
  } else {
    assert(ph.request(input, decision, limited, INFINITY, true, false, false, false, 1000) == 5400.0f);
    assert(ph.low_load_request_w(5400.0f) == 5400.0f);
  }
  // Every positive candidate is above the soft budget, but a small overage
  // must not discard the gentle request. Exercise real configured thresholds.
  auto soft = candidates;
  for (auto* hp : {&soft.hp1, &soft.hp2}) {
    hp->levels[1].electrical_w = 1280.0f;
    hp->levels[2].electrical_w = 1310.0f;
    hp->levels[3].electrical_w = 1350.0f;
  }
  const auto thresholds = oq_supervisory_power::thresholds(6.0f, 230.0f);
  const dispatch::DispatchTuning soft_tuning{thresholds.soft_w, thresholds.peak_w};
  assert(dispatch::minimum_restart_request(soft, soft_tuning) == 1800.0f);
  soft.requested_w = 1800.0f;
  assert(dispatch::decide_dispatch(soft, soft_tuning, {}).expected_w == 1800.0f);
  assert(std::isnan(dispatch::minimum_restart_request(soft, {1000, 1200})));
  // The actual request pipeline gets the same fallback with a soft limit.
  assert(ph.request(input, decision, soft, INFINITY, true, false, false, false, 1370, 1275) == 1800.0f);
  input.minimum_viable_w = 1800.0f;
  assert(std::isnan(ph.warmup_extension_minimum_request(clock_ms, true, true, NAN, 1800.0f, false)));
  oq_warmup_enabled.state = false;
  assert(ph.request(input, decision, candidates) == 5400.0f);
  oq_warmup_enabled.state = true;
  oq_warmup_trigger_c.state = 0.5f;
  assert(ph.request(input, decision, candidates) == 5400.0f);
  oq_warmup_trigger_c.state = 0.0f;
  oq_strategy_heat_request_active = true;
  assert(ph.warmup_demand(clock_ms, true, true).extension_eligible);
  oq_cm_override.value = "Force CM98";
  assert(ph.request(input, decision, candidates) == 5400.0f);
  owner_tick();
  assert(!warmup.active());
  oq_cm_override.value = "Auto";
  heating_enable_selected.state = false;
  assert(ph.request(input, decision, candidates) == 5400.0f); // central permission gate remains downstream
  owner_tick();
  assert(!warmup.active());
  heating_enable_selected.state = true;
  ot_room_fresh = false;
  assert(ph.request(input, decision, candidates) == 5400.0f);
  owner_tick();
  assert(!warmup.active());
  ot_room_fresh = true;
  clock_ms += 1000;
  owner_tick();
  assert(warmup.active() && warmup.offset() == 0.0f && warmup.effective_target() == 18.5f);
  oq_control_mode_code = 1;
  clock_ms += 1000;
  owner_tick();
  assert(warmup.active());
  // Cross the real goal during preflow, with no applied compressor yet.
  room_temp_selected.state = 18.3f;
  const oq_power_house::DemandState pending_house{5400.0f, clock_ms - 10000U, 0.0f};
  input.base_requested_w = ph.slew_request(pending_house, candidates, 1800.0f, false);
  assert(input.base_requested_w > 5000.0f);
  assert(ph.request(input, decision, candidates) == 1800.0f);
  assert(ph.low_load_request_w(1800.0f) > 5000.0f);
  // Applied command, but no physical frequency yet: still stay at minimum.
  hp1_last_applied_level = 1;
  assert(ph.request(input, decision, candidates) == 1800.0f);
  room_temp_selected.state = 18.6875f;
  input.base_requested_w = 5400.0f;
  oq_control_mode_code = 2;
  input.cycle_active = input.actual_heating_active = true;
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  ph.observe(input, decision);
  assert(!ph.warmup_extension_running_); // command only
  ph.observe(input, decision, true);
  assert(ph.warmup_extension_running_);
  ph.observe(input, decision, false);
  assert(ph.warmup_extension_running_); // no new receipt during modulation
  // Use the real incident engine: zero Hz while in heating mode and one
  // standby observation do not confirm a stop. Two standby observations do.
  oq_incidents::HpIncidentEngine incident;
  incident.observe_link_round(100, true);
  incident.observe_link_round(30100, true);
  incident.observe_link_round(60100, true);
  auto receipt = [](uint32_t ms, float hz, bool standby) {
    oq_incidents::RunObservation sample;
    sample.now_ms = ms;
    sample.fresh = sample.compressor_frequency_valid = true;
    sample.mode_matches_request = !standby;
    sample.stop_mode_confirmed = standby;
    sample.compressor_frequency_hz = hz;
    return sample;
  };
  incident.observe_run(receipt(60101, 0, true));
  incident.observe_run(receipt(70101, 0, true));
  assert(incident.request_start(80100));
  incident.observe_run(receipt(80101, 30, false));
  assert(incident.outputs().running_confirmed);
  incident.observe_run(receipt(90101, 0, false));
  oq_incident_manager.outputs[0] = incident.outputs();
  ph.observe(input, decision);
  assert(ph.warmup_extension_running_);
  incident.observe_run(receipt(100101, 0, true));
  oq_incident_manager.outputs[0] = incident.outputs();
  ph.observe(input, decision);
  assert(ph.warmup_extension_running_);
  incident.observe_run(receipt(110101, 0, true));
  assert(incident.outputs().stop_confirmed);
  oq_incident_manager.outputs[0] = incident.outputs();
  room_temp_selected.state = 18.3f;
  ph.observe(input, decision);
  assert(!ph.warmup_extension_running_);
  assert(ph.request(input, decision, candidates) == 1800.0f);
  oq_incident_manager.outputs[0] = {};
  room_temp_selected.state = 18.6875f;
  ph.observe(input, decision, true);
  assert(ph.warmup_extension_running_);
  clock_ms += 3600000;
  owner_tick();
  assert(warmup.active() && warmup.offset() == 0.0f);
  // Active session at/above the goal still uses the cap, below it the existing
  // controlled-warmup path owns the demand again.
  room_temp_selected.state = 18.5f;
  assert(ph.request(input, decision, candidates) == 1800.0f);
  room_temp_selected.state = 18.3f;
  clock_ms += 10000;
  // The actual existing warmup slew block must start from the capped HP
  // request, not jump to the much higher unmodified house demand.
  const oq_power_house::DemandState house{5400.0f, clock_ms - 10000U, 0.0f};
  const float recovery = ph.slew_request(house, candidates, 1800.0f);
  assert(recovery > 1800.0f && recovery < 1900.0f);
  assert(house.last_w == 5400.0f);
  input.base_requested_w = recovery;
  assert(ph.request(input, decision, candidates) == recovery);
  assert(ph.low_load_request_w(recovery) == recovery);
  input.base_requested_w = 5400.0f;
  clock_ms += 1000;
  owner_tick();
  assert(warmup.active() && warmup.offset() == 0.0f);
  clock_ms += 3600000;
  owner_tick();
  assert(std::fabs(warmup.offset() - 0.1f) < 0.0001f);
  room_temp_selected.state = 18.7f;
  clock_ms += 1000;
  owner_tick();
  assert(warmup.active() && warmup.offset() == 0.0f);
  assert(ph.request(input, decision, candidates) == 1800.0f);
  // Owner and consumer both refuse to retain warmup on a lower real goal.
  room_setpoint_selected.state = 17.5f;
  assert(!ph.warmup_demand(clock_ms, true, true).extension_eligible);
  owner_tick();
  assert(!warmup.active() && warmup.status() == oq_warmup::Status::SETPOINT_LOWERED);
  input.setpoint_c = 17.5f;
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  assert(decision.force_comfort_stop);
  ph.observe(input, decision);
  assert(!ph.warmup_extension_restart_);
  assert(ph.request(input, decision, candidates) == 0.0f);
  assert(ph.low_load_request_w(0.0f) == 0.0f);

  // A remembered idle release must not survive a manual mode or disabled
  // warmup. The actual demand gate remains closed for zero power.
  warmup = {};
  hp1_last_applied_level = 0;
  oq_strategy_heat_request_active = false;
  room_setpoint_selected.state = 18.5f;
  room_temp_selected.state = 18.6875f;
  input = {false, false, true, true, 18.6875f, 18.5f, 0.0f, 1800.0f, 1, 1.0f, true};
  ph.run_extension_state_ = {ext::Phase::WAIT_WARM_RESTART, 18.5f, false, false};
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  ph.observe(input, decision);
  assert(ph.warmup_extension_restart_);
  oq_cm_override.value = "Force CM98";
  ph.observe(input, decision);
  assert(!ph.warmup_extension_restart_);
  oq_cm_override.value = "Auto";
  ph.run_extension_state_ = {ext::Phase::WAIT_WARM_RESTART, 18.5f, false, false};
  ph.observe(input, decision);
  assert(ph.warmup_extension_restart_);
  oq_warmup_enabled.state = false;
  ph.observe(input, decision);
  assert(!ph.warmup_extension_restart_);
  oq_warmup_enabled.state = true;
  oq_strategy_heat_request_active = true;

  // Armed restart: the original extension floor is retained, including a
  // positive sub-minimum house request. No cap is applied at the stop.
  warmup = {};
  ph.run_extension_state_ = {ext::Phase::WAIT_WARM_RESTART, 18.5f, true, false};
  room_setpoint_selected.state = 18.5f;
  room_temp_selected.state = 18.6875f;
  input = {false, false, true, true, 18.6875f, 18.5f, 1200.0f, 1800.0f, 1, 1.0f, true};
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  assert(decision.floor_active && decision.next.phase == ext::Phase::WARM_RESTART);
  ph.observe(input, decision);
  assert(ph.request(input, decision, candidates) == 1800.0f);
  input.cycle_active = input.actual_heating_active = true;
  input.room_c = room_temp_selected.state = 18.9f;
  decision = ext::evaluate(input, {0.4f, 0.2f, 0.2f}, ph.run_extension_state_);
  assert(decision.force_comfort_stop);
  ph.observe(input, decision);
  assert(ph.request(input, decision, candidates) == 0.0f);
  assert(!ph.warmup_extension_restart_ && ph.low_load_request_w(0.0f) == 0.0f);
  // Actual YAML owner: CH permission differs from qualified heat demand.
  warmup = {};
  ph = {};
  oq_control_mode_code = 1;
  hp1_last_applied_level = 1;
  oq_incident_manager.outputs[0].running_confirmed = true;
  room_temp_selected.state = 18.3f;
  room_setpoint_selected.state = 20.0f;
  heating_enable_selected.state = true;
  owner_tick();
  assert(warmup.active());
  clock_ms += 3600000U;
  owner_tick();
  const float boost_before_block = warmup.offset();
  assert(std::fabs(boost_before_block - 0.1f) < 0.0001f);
  heating_enable_selected.state = false;
  for (int i = 0; i < 3; ++i) {
    clock_ms += 3600000U;
    owner_tick();
    assert(warmup.active() && warmup.offset() == boost_before_block);
  }
  heating_enable_selected.state = true;
  heating_enable_valid.state = false;
  clock_ms += 3600000U;
  owner_tick();
  assert(warmup.active() && warmup.offset() == boost_before_block);
  heating_enable_valid.state = true;
  clock_ms += 3600000U;
  owner_tick();
  assert(warmup.active() && warmup.offset() == boost_before_block);
  clock_ms += 3599999U;
  owner_tick();
  assert(warmup.offset() == boost_before_block);
  ++clock_ms;
  owner_tick();
  assert(std::fabs(warmup.offset() - 0.2f) < 0.0001f);
}
'''
        with tempfile.TemporaryDirectory(prefix='openquatt-warmup-extension-') as tmp:
            path = pathlib.Path(tmp) / 'runtime.cpp'
            path.write_text(source)
            for duo in (0, 1):
                for learning in (0, 1):
                    with self.subTest(duo=duo, learning=learning):
                        binary = pathlib.Path(tmp) / f'runtime-{duo}-{learning}'
                        command = compiler_command('-I', str(ROOT), f'-DOQ_TOPOLOGY_DUO={duo}',
                                                   f'-DOQ_POWER_HOUSE_LEARNING_TARGET={learning}')
                        subprocess.run([*command, str(path), '-o', str(binary)], check=True, timeout=60)
                        subprocess.run([str(binary)], check=True, timeout=20)
                        for scenario in ('ordinary-low-load', 'physical-start', 'support-only', 'reference-interruption', 'standstill'):
                            with self.subTest(duo=duo, learning=learning, scenario=scenario):
                                subprocess.run([str(binary), scenario], check=True, timeout=20)


if __name__ == '__main__':
    unittest.main()
