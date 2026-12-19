from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
FLOW_YAML = (ROOT / "openquatt/oq_flow_control.yaml").read_text()
THERMAL_YAML = (ROOT / "openquatt/oq_thermal_limits.yaml").read_text()
AUX_YAML = (ROOT / "openquatt/oq_aux_relay_control.yaml").read_text()
FLOW_RUNTIME = (ROOT / "openquatt/includes/control/oq_flow_runtime.h").read_text()
FLOW_LOGIC = (ROOT / "openquatt/includes/control/oq_flow_control_logic.h").read_text()
FLOW_CALIBRATION = (ROOT / "openquatt/includes/service/tasks/oq_flow_calibration_runtime.h").read_text()
SUBSTITUTIONS = (ROOT / "openquatt/oq_substitutions_common.yaml").read_text()
THERMAL_RUNTIME = (ROOT / "openquatt/includes/control/oq_thermal_limits_runtime.h").read_text()
AUX_RUNTIME = (ROOT / "openquatt/includes/control/oq_aux_relay_runtime.h").read_text()


class HydraulicsOutputsRuntimeContractTest(unittest.TestCase):
    def test_yaml_delegates_to_runtime(self) -> None:
        for call in (
            "oq_flow_runtime::runtime().local_flow(",
            "oq_flow_runtime::runtime().flow_mismatch(",
            "oq_flow_runtime::runtime().service_tick()",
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
        pending = FLOW_RUNTIME.index("oq_boot_resume_runtime::hold_pump()")
        resume = FLOW_RUNTIME.index("running_pump_pwm_(ignore, config, flow_lph)", pending)
        self.assertIn("return;", FLOW_RUNTIME[pending:FLOW_RUNTIME.index("postflow_recovery_.update")])
        self.assertIn("flow_lph = flow;", FLOW_RUNTIME)
        self.assertLess(FLOW_RUNTIME.index("id(flow_rate_selected).state"), resume)
        self.assertLess(resume, FLOW_RUNTIME.index("oq_flow_control::update_pi"))
        self.assertIn('start_auto_(config, resumed ? "AUTO resume" : "idle->*", resumed)', FLOW_RUNTIME)
        self.assertIn("verified_flow_lph(", FLOW_RUNTIME)
        self.assertIn("confirmed_common_pump_pwm(", FLOW_RUNTIME)

    def test_hidden_flow_pwm_entities_are_fixed_build_contracts(self) -> None:
        for retired_id in ("oq_flow_frost_pwm", "oq_flow_auto_start_pwm"):
            self.assertNotIn(f"id: {retired_id}", FLOW_YAML)
            self.assertNotIn(f"id({retired_id})", FLOW_RUNTIME)
        self.assertIn('oq_cm98_pump_ipwm: "800"', SUBSTITUTIONS)
        self.assertIn("config.frost_ipwm", FLOW_RUNTIME)
        self.assertIn("constexpr int kAutoStartFallbackIpwm = 440;", FLOW_LOGIC)

    def test_calibration_uses_the_conservative_receipt_and_respects_pump_ownership(self) -> None:
        self.assertIn("sources.postflow_sample(now)", FLOW_CALIBRATION)
        self.assertIn("lph = sample.flow.value", FLOW_CALIBRATION)
        self.assertNotIn("verified_flow_lph", FLOW_CALIBRATION)
        self.assertIn("flow_calibration.uses_emergency_minimum_flow()", FLOW_RUNTIME)
        scope = FLOW_CALIBRATION.split("bool uses_emergency_minimum_flow()", 1)[1].split(
            "float minimum_interlock_flow()", 1
        )[0]
        for condition in ("mode != 4", "oq_boiler_only_runtime::requested()", "!id(oq_boiler_output_request)"):
            self.assertIn(condition, scope)

        for implementation in (FLOW_RUNTIME.split("void service_tick()", 1)[1].split("void tick(", 1)[0],
                               FLOW_CALIBRATION.split("static bool safe_", 1)[1].split("static bool command_since_", 1)[0]):
            self.assertIn("id(oq_system_water_temp_hard_trip_active)", implementation)
            self.assertIn("id(oq_runtime_polling_paused).state", implementation)

    def test_aux_runtime_is_only_compiled_for_its_hardware_owner(self) -> None:
        self.assertIn("#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q", AUX_RUNTIME)


if __name__ == "__main__":
    unittest.main()
