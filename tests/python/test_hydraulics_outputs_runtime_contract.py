from pathlib import Path
import unittest

from tests.python.test_manual_hp_start_runtime import compile_run
from tests.python.test_restart_handoff_runtime import function


ROOT = Path(__file__).resolve().parents[2]
FLOW_YAML = (ROOT / "openquatt/oq_flow_control.yaml").read_text()
THERMAL_YAML = (ROOT / "openquatt/oq_thermal_limits.yaml").read_text()
AUX_YAML = (ROOT / "openquatt/oq_aux_relay_control.yaml").read_text()
FLOW_RUNTIME = (ROOT / "openquatt/includes/control/oq_flow_runtime.h").read_text()
FLOW_LOGIC = (ROOT / "openquatt/includes/control/oq_flow_control_logic.h").read_text()
SUBSTITUTIONS = (ROOT / "openquatt/oq_substitutions_common.yaml").read_text()
THERMAL_RUNTIME = (ROOT / "openquatt/includes/control/oq_thermal_limits_runtime.h").read_text()
AUX_RUNTIME = (ROOT / "openquatt/includes/control/oq_aux_relay_runtime.h").read_text()


class HydraulicsOutputsRuntimeContractTest(unittest.TestCase):
    def test_failed_handoff_uses_boot_postflow_even_after_initial_pump_guard_ends(self):
        supervisor = (ROOT / "openquatt/includes/control/oq_supervisory_state_runtime.h").read_text()
        start = supervisor.index("    const bool controller_restart =")
        end = supervisor.index("    if (controller_restart &&", start)
        boot_postflow = supervisor[start:end]
        self.assertIn("boot_pump_ = BootPump::POSTFLOW;", supervisor)
        manager = (ROOT / "components/openquatt_incident_manager/OpenQuattIncidentManager.cpp").read_text()
        postflow_pending = function(manager, "bool OpenQuattIncidentManager::initial_stop_pending(")
        boot_runtime = (ROOT / "openquatt/includes/control/oq_boot_resume_runtime.h").read_text()
        active = function(boot_runtime, "inline bool handoff_active(")
        cpp = r"""
#include <cassert>
#include "openquatt/includes/control/oq_supervisory_state_logic.h"
#include "openquatt/includes/control/oq_hp_boot_resume.h"
#include "openquatt/includes/control/oq_flow_control_logic.h"
using namespace oq_flow_control;
struct UnitState {
  oq_boot_resume::Policy boot_resume;
  bool startup_released{};
  uint32_t rest_mode_generation{};
};
struct OpenQuattIncidentManager {
  UnitState units[2];
  const UnitState* unit_(unsigned hp) const { return hp==1 || (hp==2 && OQ_TOPOLOGY_DUO) ? &units[hp-1] : nullptr; }
  bool initial_stop_pending(uint8_t) const;
  bool boot_handoff_provisional(unsigned hp) const { return unit_(hp)->boot_resume.provisional(); }
  bool boot_resume_pending(unsigned hp, uint32_t now) const { return unit_(hp)->boot_resume.pending(now); }
  bool live_boot_resume(unsigned hp) const { return unit_(hp)->boot_resume.live(); }
} oq_incident_manager;
#define id(v) v
""" + postflow_pending + active + r"""
bool classify(bool first_required, bool second_required, uint32_t now_ms, bool cold_power_on_=true,
              bool software_restart_=false) {
  BootPump boot_pump_{};
  const oq_supervisory_state::CompressorPostflowStatus hp1_postflow{first_required,false};
  [[maybe_unused]] const oq_supervisory_state::CompressorPostflowStatus hp2_postflow{second_required,false};
""" + boot_postflow + r"""
  if (handoff_active(now_ms)) boot_pump_ = BootPump::HOLD;
  return pump_owner(1,first_required || second_required,boot_pump_) == PumpOwner::BOOT_POSTFLOW;
}

int main() {
  using Trigger = oq_boot_resume::Trigger;
  using Demand = oq_boot_resume::Demand;
  constexpr uint32_t late = 150000;
  oq_supervisory_state::BootCirculationGuard initial_pump;
  assert(!initial_pump.pending(late));
  // A second POWERON can refuse acquisition before the policy ever starts.
  for (unsigned i=0; i<(OQ_TOPOLOGY_DUO ? 2U : 1U); ++i) {
    oq_incident_manager = {};
    auto& unit = oq_incident_manager.units[i];
    unit.boot_resume.begin(false,0);
    oq_incident_manager.units[1-i].rest_mode_generation = 1;
    assert(classify(i==0,i==1,late));
    assert(!classify(i!=0,i!=1,late));
    assert(!classify(false,false,late));  // Cold standby.
    assert(classify(i==0,i==1,late,false,true));  // Software reboot without a valid record.
    assert(!classify(true,true,late,false,false));  // Unrelated reset.
    unit.startup_released = true;
    assert(!classify(true,true,late));
    unit.startup_released = false;
    unit.rest_mode_generation = 1;
    assert(!classify(true,true,late));  // Ordinary postflow after confirmed rest.
  }
  for (unsigned i=0; i<(OQ_TOPOLOGY_DUO ? 2U : 1U); ++i) {
    oq_incident_manager = {};
    auto& unit = oq_incident_manager.units[i];
    oq_incident_manager.units[1-i].startup_released = true;
    auto& boot = unit.boot_resume;
    boot.begin(true,0,Trigger::CONTROLLER_DIP);
    boot.observe(3999,2,10000);
    boot.observe(1999,7,10000);
    boot.observe(2099,2,10000);
    boot.observe(2103,45,10000);
    assert(boot.update(10000,false,true,false,false,Demand::WAIT_OT)==0);
    assert(boot.pending(late));
    assert(!classify(true,true,late));  // Still acquiring.
    assert(boot.update(late,true,false,false,false,Demand::STOP)==0);
    assert(classify(i==0,i==1,late));  // This unit is still moving or awaiting stop confirmation.
    assert(!classify(i!=0,i!=1,late));  // Only the other pump requires normal postflow.
    unit.rest_mode_generation = 1;
    assert(!classify(i==0,i==1,late+20000));  // A later stop revalidation cannot re-arm boot postflow.
    unit.startup_released = true;
    assert(!classify(true,true,late));  // A later ordinary cycle has obtained normal start permission.
  }
}
"""
        for duo in (False, True):
            with self.subTest(duo=duo):
                compile_run(self, cpp, duo=duo)

    def test_first_ordinary_postflow_tick_cannot_be_consumed_by_pi_resume(self):
        hold = function(FLOW_RUNTIME, "if (config.owner == PumpOwner::HOLD && cm_code != 0)")
        boot = function(FLOW_RUNTIME, "if (config.owner == PumpOwner::BOOT_POSTFLOW)")
        resume = function(FLOW_RUNTIME, "if (waiting_for_boot_pump_)")
        sample = FLOW_RUNTIME[FLOW_RUNTIME.index("    if (postflow) {"):FLOW_RUNTIME.index("      if (old_limit")]
        cpp = r"""
#include <cassert>
#include "openquatt/includes/control/oq_flow_control_logic.h"
using namespace oq_flow_control;
#define id(x) x
int main() {
  struct { PumpOwner owner; float minimum_flow_lph=400; } config{};
  bool waiting_for_boot_pump_=false, auto_after_frost_=false, last_auto_target_is_cooling_=false;
  bool oq_lowflow_fault_active=false, oq_water_temp_hard_trip_active=false;
  int oq_flow_last_good_pwm=440, oq_flow_last_good_pwm_cooling=460, postflow_limit=0, writes=0, seeds=0;
  auto write_pumps_=[&](int pwm, PumpOwner){assert(pwm==440);++writes;};
  auto publish_mode_=[](auto){};
  auto resumed_pump_=[](int,int){struct Resume {int pwm=440;};return Resume{};};
  auto start_auto_=[&](auto,auto,int){++seeds;};
  PostflowRecovery postflow_recovery_;
  auto tick=[&](PumpOwner owner){
    config.owner=owner;
    const int cm_code=1;
    const bool handoff=owner==PumpOwner::HOLD, want_manual=false, frost=false, postflow=owner==PumpOwner::POSTFLOW;
    (void)frost;
    PostflowSample circulation{};
""" + hold + boot + resume.replace("millis()", "0") + sample.replace(
            "oq_sensor_source::runtime().postflow_sample(oq_sources::monotonic_ms())", "PostflowSample{}") + r"""
      (void)old_limit;
    }
  };
  tick(PumpOwner::HOLD);
  assert(waiting_for_boot_pump_ && writes==0);
  tick(PumpOwner::BOOT_POSTFLOW);
  assert(writes==1 && postflow_limit==0);
  tick(PumpOwner::POSTFLOW);
  assert(seeds==0 && postflow_limit==50 && !waiting_for_boot_pump_);
  tick(PumpOwner::HOLD);
  tick(PumpOwner::FLOW);
  assert(seeds==1);
}
"""
        compile_run(self, cpp, duo=True)

    def test_yaml_delegates_to_runtime(self) -> None:
        for call in (
            "oq_flow_runtime::runtime().local_flow(",
            "oq_flow_runtime::runtime().flow_mismatch(",
            "oq_flow_runtime::runtime().service_tick(",
            "oq_flow_runtime::runtime().tick(",
        ):
            self.assertIn(call, FLOW_YAML)
        self.assertIn(
            "oq_thermal_limits_runtime::runtime().tick(${oq_cm_min_flow_lph}, ${oq_flow_mismatch_threshold_lph});",
            THERMAL_YAML,
        )
        self.assertIn("oq_aux_relay_runtime::runtime().tick()", AUX_YAML)
        self.assertEqual(AUX_YAML.count("oq_aux_relay_runtime::runtime().external_command("), 2)

    def test_stateful_decisions_live_in_cpp(self) -> None:
        for removed in (
            "id: oq_flow_i",
            "id: oq_flow_last_mode",
            "static std::string last_mode",
            "enum FlowExecMode",
        ):
            self.assertNotIn(removed, FLOW_YAML)
        self.assertNotIn("id: oq_water_temp_trip_since_ms", THERMAL_YAML)
        for removed in ("id: oq_aux_relay_on", "id: oq_aux_temp_gate_on", "static std::string last_status"):
            self.assertNotIn(removed, AUX_YAML)
        self.assertIn("oq_flow_control::update_pi", FLOW_RUNTIME)
        self.assertIn("oq_thermal_limits::update", THERMAL_RUNTIME)
        self.assertIn("oq_aux_relay::update", AUX_RUNTIME)

    def test_pending_handoff_preserves_the_physical_pump_command(self) -> None:
        pending = FLOW_RUNTIME.index("waiting_for_boot_pump_ |= handoff && !auto_after_frost_")
        resumed = FLOW_RUNTIME.index("resumed_pump_(millis(), 0)", pending)
        postflow = FLOW_RUNTIME.index("postflow_recovery_.update(")
        self.assertLess(pending, resumed)
        self.assertLess(resumed, postflow)
        pending_branch = function(FLOW_RUNTIME, "if (config.owner == PumpOwner::HOLD && cm_code != 0)")
        self.assertIn("return;", pending_branch)
        self.assertNotIn("write_pumps_", pending_branch)
        seed_only = FLOW_RUNTIME[resumed:FLOW_RUNTIME.index("    int pwm =", resumed)]
        self.assertIn("const int seed = resumed.pwm ? resumed.pwm", seed_only)
        self.assertIn('start_auto_(config, "boot handoff", seed)', seed_only)
        self.assertIn("return;", seed_only)
        self.assertNotIn("write_pumps_", seed_only)
        self.assertLess(resumed, FLOW_RUNTIME.index("oq_flow_control::update_pi"))

    def test_hidden_flow_pwm_entities_are_fixed_build_contracts(self) -> None:
        for retired_id in ("oq_flow_frost_pwm", "oq_flow_auto_start_pwm"):
            self.assertNotIn(f"id: {retired_id}", FLOW_YAML)
            self.assertNotIn(f"id({retired_id})", FLOW_RUNTIME)
        self.assertIn('oq_cm98_pump_ipwm: "800"', SUBSTITUTIONS)
        self.assertIn("config.frost_ipwm", FLOW_RUNTIME)
        self.assertIn("constexpr int kAutoStartFallbackIpwm = 440;", FLOW_LOGIC)


    def test_aux_runtime_is_only_compiled_for_its_hardware_owner(self) -> None:
        self.assertIn("#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q", AUX_RUNTIME)


if __name__ == "__main__":
    unittest.main()
