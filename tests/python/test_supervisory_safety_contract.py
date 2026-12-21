from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
SUPERVISOR = (ROOT / "openquatt/oq_supervisory_controlmode.yaml").read_text()
SUPERVISOR_RUNTIME = (ROOT / "openquatt/includes/control/oq_supervisory_state_runtime.h").read_text()
LOGIC = (ROOT / "openquatt/includes/control/oq_supervisory_safety_logic.h").read_text()
RUNTIME = (ROOT / "openquatt/includes/control/oq_supervisory_safety_runtime.h").read_text()
NVS_CLEANUP = (ROOT / "openquatt/includes/storage/oq_nvs_cleanup.h").read_text()
CALIBRATION = (ROOT / "openquatt/includes/service/tasks/oq_flow_calibration_runtime.h").read_text()


class SupervisorySafetyContractTest(unittest.TestCase):
    def test_yaml_delegates_flow_and_frost_decisions_once(self) -> None:
        self.assertEqual(SUPERVISOR_RUNTIME.count("oq_supervisory_safety_runtime::runtime().tick"), 1)
        for removed_inline_state in ("oq_lowflow_since_ms", "oq_flow_recover_since_ms", "frost_nan_grace_active"):
            self.assertNotIn(removed_inline_state, SUPERVISOR)
        self.assertIn("const bool flow_low = safety.flow_low;", SUPERVISOR_RUNTIME)
        self.assertIn("const bool frost = safety.frost_active;", SUPERVISOR_RUNTIME)

    def test_runtime_owns_side_effects_and_preserves_shared_contracts(self) -> None:
        for marker in (
            "id(oq_lowflow_fault_active) =",
            "id(oq_cm_frost_prev) =",
            "id(oq_lowflow_fault_active_bs)",
            "REASON_FLOW_TOO_LOW",
            "id(hp1_set_working_mode)",
            "id(hp1_compressor_level)",
            "#if OQ_TOPOLOGY_DUO",
            "id(hp2_set_working_mode)",
            "id(hp2_compressor_level)",
        ):
            self.assertIn(marker, RUNTIME)
        frost_global = SUPERVISOR.split("id: oq_cm_frost_prev", 1)[1].split("# Pre/Postflow", 1)[0]
        self.assertIn("restore_value: false", frost_global)
        self.assertIn("erase_esphome_blob_if_size(2881445393U, 1U", NVS_CLEANUP)
        self.assertIn("frost_initialized", LOGIC)
        self.assertIn("config.frost_off_c", LOGIC)
        self.assertIn("id: oq_lowflow_fault_active", SUPERVISOR)

    def test_frost_start_is_one_persisted_number_with_fixed_hysteresis(self) -> None:
        entity = SUPERVISOR.split("id: oq_frost_start_c", 1)[1].split("  - platform:", 1)[0]
        self.assertIn("min_value: 5", entity)
        self.assertIn("max_value: 15", entity)
        self.assertIn("restore_value: true", entity)
        self.assertIn("initial_value: ${oq_cm_frost_on_c}", entity)
        self.assertIn("frost_start_temperature_c(x)", entity)
        self.assertIn("if (x != normalized_c) id(oq_frost_start_c).publish_state(normalized_c);", entity)
        self.assertIn("frost_start_temperature_c(id(oq_frost_start_c).state)", SUPERVISOR)
        self.assertIn("frost_start_c,\n              frost_start_c + 1.0f,", SUPERVISOR)
        self.assertNotIn("oq_cm_frost_off_c", SUPERVISOR)
        self.assertIn("oq_hp_cold_start_min_c", SUPERVISOR)

    def test_confirmed_pump_only_calibration_suppresses_reporting_without_relaxing_the_interlock(self) -> None:
        self.assertIn("running() && id(oq_control_mode_code) == 100 && safe_(", CALIBRATION)
        self.assertIn("id(oq_lowflow_fault_active) = output.state.low_flow_fault_active;", RUNTIME)
        self.assertIn(
            "!oq_flow_calibration::runtime().confirmed_pump_only(", RUNTIME
        )
        self.assertIn("publish_binary_if_changed_(notification, show_fault)", RUNTIME)
        self.assertIn("if (show_fault && !previously_visible)", RUNTIME)
        self.assertEqual(RUNTIME.count("force_standby(output.state.low_flow_fault_active"), 2)

    def test_open_therm_boiler_must_report_idle_to_hide_the_warning(self) -> None:
        for marker in (
            "boiler_idle_confirmed_(static_cast<uint32_t>(now), otb_status_timeout_ms)",
            "if (!id(oq_aux_heat_source_present).state) return true;",
            'if (connection.current_option() == "R1") return true;',
            "!id(oq_otb_link_available_state)",
            "status.valid && telemetry.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, status_timeout_ms)",
            "!oq_otb::status_may_deliver_cv_heat(status.value)",
            "(status.value & oq_otb::kDhwActiveStatus) == 0",
        ):
            self.assertIn(marker, CALIBRATION)

    def test_logic_covers_failure_boundaries(self) -> None:
        for marker in (
            "std::isfinite(input.flow_lph)",
            "std::isfinite(input.outside_temperature_c)",
            "low_flow_fault_started",
            "flow_recovery_timing",
            "frost_nan_grace_active",
            "force_standby(",
            "seconds_to_ms(",
        ):
            self.assertIn(marker, LOGIC)



if __name__ == "__main__":
    unittest.main()
