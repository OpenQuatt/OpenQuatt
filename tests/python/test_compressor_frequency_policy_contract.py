from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
HP_IO = (ROOT / "openquatt" / "oq_HP_io.yaml").read_text()
SUPERVISORY = (ROOT / "openquatt" / "oq_supervisory_controlmode.yaml").read_text()
REQUEST = (ROOT / "openquatt" / "oq_thermal_request_control.yaml").read_text()
REQUEST_RUNTIME = (
    ROOT / "openquatt/includes/control/oq_thermal_request_runtime.h"
).read_text()
ACTUATOR = (ROOT / "openquatt/includes/control/oq_thermal_actuator_runtime.h").read_text()
STRATEGIES = "\n".join(
    (ROOT / "openquatt" / name).read_text()
    for name in (
        "oq_heating_curve_strategy.yaml",
        "oq_power_house_strategy.yaml",
        "oq_cooling_strategy.yaml",
    )
)
STRATEGY_RUNTIMES = "\n".join((ROOT / f"openquatt/includes/control/oq_{name}_runtime.h").read_text() for name in ("heating_curve", "power_house", "cooling"))
STRATEGY_RUNTIMES += "\n" + (ROOT / "openquatt/includes/control/oq_power_house_dispatch_runtime.h").read_text()
POLICY = (
    ROOT / "openquatt" / "includes" / "control" / "oq_compressor_frequency_policy.h"
).read_text()
RUNTIME = (
    ROOT / "openquatt" / "includes" / "control" / "oq_compressor_frequency_runtime.h"
).read_text()
DISPATCH = (ROOT / "openquatt" / "includes" / "control" / "oq_power_house_dispatch_logic.h").read_text()
WEB_CONFIG = (ROOT / "openquatt" / "web" / "js" / "src" / "core" / "config.js").read_text()

class CompressorFrequencyPolicyContractTest(unittest.TestCase):
    def test_day_and_silent_caps_have_direct_persistent_defaults(self) -> None:
        defaults = {
            "oq_day_max_frequency_hz": "90",
            "oq_silent_max_frequency_hz": "67",
        }
        for entity_id, initial_value in defaults.items():
            start = SUPERVISORY.index(f"id: {entity_id}")
            block = SUPERVISORY[start : start + 420]
            self.assertIn("restore_value: true", block)
            self.assertIn(f"initial_value: {initial_value}", block)

    def test_each_hp_has_one_persistent_excluded_range_shared_between_modes(self) -> None:
        for boundary in ("min", "max"):
            entity_id = f"${{hp_id}}_excluded_frequency_{boundary}_hz"
            start = HP_IO.index(f"id: {entity_id}")
            block = HP_IO[start : start + 420]
            self.assertIn("restore_value: true", block)
            self.assertIn("initial_value: 0", block)

    def test_invalid_or_unavailable_frequency_state_fails_closed(self) -> None:
        self.assertIn("if (frequency_hz <= 0", POLICY)
        self.assertIn("!valid_frequency_range(excluded)", POLICY)
        self.assertIn("if (frequency_hz > cap_hz) return false", POLICY)
        self.assertIn("return 0;", POLICY)

    def test_request_and_actuator_enforce_the_policy_independently(self) -> None:
        self.assertIn("frequency.pick_allowed_level(", REQUEST_RUNTIME)
        self.assertIn("cycle.frequency.pick_allowed_level(", ACTUATOR)
        for source in (REQUEST_RUNTIME, ACTUATOR):
            self.assertIn("oq_frequency_runtime::capture()", source)
        self.assertIn("const bool use_frequency_policy = !cycle.manual_service_active", ACTUATOR)
        self.assertGreaterEqual(REQUEST_RUNTIME.count("this->allowed_("), 4)

    def test_legacy_level_settings_and_migration_storage_are_removed(self) -> None:
        for removed in (
            "oq_day_max_level",
            "oq_silent_max_level",
            "${hp_id}_excluded_level_a",
            "${hp_id}_excluded_level_b",
            "oq_frequency_caps_migrated",
            "storage_has_migration",
            "store_configured_frequency_hz",
            "shared_cap_frequency",
        ):
            self.assertNotIn(removed, SUPERVISORY + HP_IO + REQUEST + ACTUATOR + POLICY + RUNTIME)
        for removed in ("dayMax:", "silentMax:", "hp1ExcludedA:", "hp2ExcludedA:"):
            self.assertNotIn(removed, WEB_CONFIG)
        self.assertIn('export const FREQUENCY_CAP_KEYS = ["dayMaxHz", "silentMaxHz"]', WEB_CONFIG)
        for hp in ("hp1", "hp2"):
            self.assertIn(f'"{hp}ExcludeMinHz", "{hp}ExcludeMaxHz", "{hp}ExcludeScope"', WEB_CONFIG)
        start = HP_IO.index("id: ${hp_id}_excluded_frequency_scope")
        scope = HP_IO[start : start + 420]
        self.assertIn('initial_option: "Always"', scope)
        self.assertIn("restore_value: true", scope)

    def test_strategies_only_offer_allowed_runtime_frequencies(self) -> None:
        self.assertEqual(STRATEGY_RUNTIMES.count("oq_frequency_runtime::capture()"), 4)
        self.assertEqual(STRATEGY_RUNTIMES.count("oq_perf::predict_candidate("), 3)
        # Verify the actual candidate gates; additional boot-retention checks
        # must not invalidate this wiring contract merely by adding calls.
        for gate in (
            "candidate_hp1 > 0 && !frequency.frequency_allowed(true, 2, candidate_hp1)",
            "candidate_hp2 > 0 && !frequency.frequency_allowed(false, 2, candidate_hp2)",
            "prediction.frequency_policy_allowed && power.valid() && power.thermal_w > 0",
        ):
            self.assertIn(gate, STRATEGY_RUNTIMES)
        self.assertIn("const auto boosted = make_candidate(", DISPATCH)
        self.assertIn("estimate.allowed", DISPATCH)
        self.assertIn("hp.levels[level] = {prediction.frequency_policy_allowed,", STRATEGY_RUNTIMES)
        self.assertIn("prediction.frequency_policy_allowed && thermal_valid && electrical_valid", STRATEGY_RUNTIMES)
        self.assertIn("frequency.frequency_allowed(hp1, 1, level)", STRATEGY_RUNTIMES)

    def test_runtime_inputs_are_captured_once_per_control_callback(self) -> None:
        control_sources = STRATEGIES + STRATEGY_RUNTIMES + REQUEST_RUNTIME + ACTUATOR
        self.assertEqual(control_sources.count("oq_frequency_runtime::capture()"), 6)
        for inline_adapter in (
            "auto runtime_frequency_snapshot",
            "auto excluded_frequency_range",
            "auto frequency_cap_hz",
            "auto cooling_cap_hz",
            "auto heating_cap_hz",
        ):
            self.assertNotIn(inline_adapter, control_sources)
        self.assertIn("const auto hp1_snapshot =", RUNTIME)
        self.assertIn("effective_excluded_range(false, silent)", RUNTIME)


if __name__ == "__main__":
    unittest.main()
