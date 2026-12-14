from pathlib import Path
import unittest

from tests.python.test_manual_hp_start_runtime import compile_run


ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components" / "openquatt_incident_manager"
CODEGEN = (COMPONENT / "__init__.py").read_text()
HANDOFF = (COMPONENT / "OpenQuattRestartHandoff.cpp").read_text()
MANAGER = (COMPONENT / "OpenQuattIncidentManager.cpp").read_text()


def function_body(source: str, signature: str) -> str:
    opening = source.index("{", source.index(signature))
    depth = 0
    for index in range(opening, len(source)):
        depth += (source[index] == "{") - (source[index] == "}")
        if depth == 0:
            return source[opening + 1:index]
    raise AssertionError(f"Unclosed function: {signature}")


class RestartHandoffBootContractTest(unittest.TestCase):
    def test_permission_load_precedes_all_setup_exits_and_queued_writes(self):
        setup = function_body(MANAGER, "void OpenQuattIncidentManager::setup()")
        self.assertLess(setup.index("oq_hp_operation::load()"), setup.index("external_state_.allocate()"))
        self.assertLess(setup.index("oq_hp_operation::load()"), setup.index("unit.boot_resume.begin"))
        control = ROOT / "openquatt/includes/control"
        write = function_body((control / "oq_compressor_command_runtime.h").read_text(), "inline bool guarded_write")
        self.assertLess(write.index("!oq_hp_operation::initialized()"), write.index("oq_boot_resume_runtime::update"))
        acquire = function_body((control / "oq_boot_resume_runtime.h").read_text(), "inline int update")
        permission = acquire.index("!oq_hp_operation::initialized()")
        self.assertLess(permission, acquire.index(".live_boot_resume(hp)"))
        self.assertLess(permission, acquire.index("const auto safety = capture("))


    def test_planned_handoff_preserves_safe_odu_defrost_only_for_ordinary_ot_stop(self):
        boot_sources = function_body((ROOT / "openquatt/oq_common.yaml").read_text(),
                                     "oq_boot_resume_runtime::read_sources =")
        planned = boot_sources[:boot_sources.index("auto ot =")]
        cpp = r"""
#include "tests/fixtures/compressor_command_runtime.h"
using namespace oq_boot_resume;
using namespace oq_boot_resume_runtime;

namespace oq_sensor_source {
struct TestSources {
  bool enabled = true;
  float flow = 800;
  oq_input_source::FlowSelection flow_selection() const {
    oq_input_source::FlowSelection selected{};
    selected.valid = true;
    selected.route = oq_input_source::FlowRoute::HP1;
    selected.value = flow;
    return selected;
  }
  bool heating_enable_valid() const { return true; }
  bool heating_enable_value() const { return enabled; }
} inputs;
const TestSources& runtime() { return inputs; }
}
FakeSelect source;
FakeSelect* heating_enable_source = &source;
namespace oq_sources { RawFloatReceipt controller_flow; }
#define OQ_HARDWARE_HEATPUMP_CONTROLLER_Q 1
#define id(value) value

Sources planned_sources(uint64_t now, bool live) {
""" + planned + r"""
  (void)ot_permission;
  return {};
}
#undef id

int main() {
  using compressor_command_fixture::prepare_running_boot;
  using compressor_command_fixture::queued;
  enum class Case { Ot, External, UnknownSource, Disable, LowFlow, StaleFlow, InvalidWater, HardTrip, Heating };
  for (bool first : {true,false}) {
    if (!first && !OQ_TOPOLOGY_DUO) continue;
    for (auto c : {Case::Ot, Case::External, Case::UnknownSource, Case::Disable, Case::LowFlow,
                   Case::StaleFlow, Case::InvalidWater, Case::HardTrip, Case::Heating}) {
      prepare_running_boot(first);
      source = {c == Case::External ? "API input" : "OT thermostat", {}, c != Case::UnknownSource, {}};
      oq_sensor_source::inputs = {};
      oq_sources::hp1.flow.observe(800, test_now_ms, true);
      read_sources = planned_sources;
      assert(update(first, true, true, Demand::HEAT) > 0);
#if OQ_TOPOLOGY_DUO
      auto& raw = first ? oq_sources::hp1 : oq_sources::hp2;
#else
      auto& raw = oq_sources::hp1;
#endif
      auto& service = first ? hp1_odu_defrost : hp2_odu_defrost;
      if (c != Case::Heating) {
        service.cycle.observe_mode(4, test_now_ms);
        raw.working_mode.observe(4, test_now_ms, true);
        if (c == Case::InvalidWater) raw.water_out.observe(NAN, test_now_ms, false);
      }
      oq_sensor_source::inputs.enabled = false;
      oq_enabled.state = c != Case::Disable;
      oq_water_temp_hard_trip_active = c == Case::HardTrip;
      if (c == Case::LowFlow) oq_sensor_source::inputs.flow = 300;
      if (c == Case::StaleFlow) {
        test_now_ms += TELEMETRY_FRESH_MS + 1U;
        raw.working_mode.observe(4, test_now_ms, true);
        raw.water_in.observe(32.5, test_now_ms, true);
        raw.water_out.observe(35, test_now_ms, true);
        raw.outside.observe(-7, test_now_ms, true);
        service.cycle.observe_mode(4, test_now_ms);
        service.cycle.observe_bit(1, test_now_ms);
      }
      const unsigned hp = first ? 1U : 2U;
      update(first, true, true, Demand::STOP);
      assert(oq_incident_manager.boot_handoff_provisional(hp) == (c == Case::Ot));
      for (auto address : {3999,1999}) {
        assert(oq_command_runtime::guarded_write(first, address, 0) == (c != Case::Ot));
        assert(queued(first, address, 0) == (c != Case::Ot));
      }
    }
  }
}
"""
        for duo in (False, True):
            with self.subTest(duo=duo):
                compile_run(self, cpp, duo=duo)

    def test_failed_consume_cannot_manufacture_a_software_reset(self) -> None:
        codegen = CODEGEN[CODEGEN.index("async def to_code("):CODEGEN.index("async def _runtime_to_code(")]
        initialize = function_body(HANDOFF, "bool initialize_restart_handoff(")
        self.assertIn("cg.add(initialize)", codegen)
        for text in (codegen, initialize):
            for reset in ("arch_restart(", "safe_reboot(", "App.reboot("):
                self.assertNotIn(reset, text)

    def test_storage_retries_use_one_original_boot_context(self) -> None:
        initialize = function_body(HANDOFF, "bool initialize_restart_handoff(")
        self.assertEqual(initialize.count("capture_boot_context("), 1)
        self.assertLess(initialize.index("capture_boot_context("), initialize.index("for ("))
        self.assertIn("attempt < 3U", initialize)
        self.assertIn("consume_record(storage, context,", initialize)
        rejected = function_body(initialize, "if (!consumed)")
        self.assertIn("return false;", rejected)
        self.assertLess(initialize.index("storage_ready = false;"), initialize.index("capture_boot_context("))
        self.assertLess(initialize.index("if (!consumed)"), initialize.index("storage_ready = true;"))

    def test_unavailable_storage_keeps_control_and_manual_restart_inhibited(self) -> None:
        restart = function_body(MANAGER, "void OpenQuattIncidentManager::perform_restart_(")
        rejected = function_body(restart, "if (!restart_handoff_storage_ready())")
        self.assertIn("return;", rejected)
        self.assertLess(restart.index("if (!restart_handoff_storage_ready())"), restart.index("App.safe_reboot();"))
        outputs = function_body(MANAGER, "oq_incidents::DerivedOutputs OpenQuattIncidentManager::outputs_for_slot_(")
        self.assertIn("!restart_handoff_storage_ready()", outputs)
        failed_storage_gate = outputs[outputs.index("if (this->restarting_"):]
        self.assertIn("outputs.available_for_start = false;", failed_storage_gate)
        self.assertIn("outputs.must_stop = true;", failed_storage_gate)

    def test_incomplete_consume_marker_cannot_turn_into_positive_restart_intent(self) -> None:
        initialize = function_body(HANDOFF, "bool initialize_restart_handoff(")
        self.assertIn("RTC_NOINIT_ATTR volatile uint32_t consume_incomplete;", HANDOFF)
        begin = initialize.index("begin_boot_consume(consume_incomplete)")
        first_barrier = initialize.index("__sync_synchronize();", begin)
        capture = initialize.index("capture_boot_context(")
        deny = initialize.index("if (!previous_consume_complete) context.software_reset = false;")
        retry = initialize.index("for (")
        rejected = initialize.index("if (!consumed)")
        finish = initialize.index("finish_boot_consume(consume_incomplete)")
        final_barrier = initialize.index("__sync_synchronize();", finish)
        ready = initialize.index("storage_ready = true;")
        positions = [begin, first_barrier, capture, deny, retry, rejected, finish, final_barrier, ready]
        self.assertEqual(positions, sorted(positions))
        self.assertEqual(initialize.count("finish_boot_consume("), 1)


if __name__ == "__main__":
    unittest.main()
