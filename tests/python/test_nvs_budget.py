from pathlib import Path
import contextlib
import io
import sys
import tempfile
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import check_nvs_budget as budget  # noqa: E402


def q_config(hp_count: int = 2) -> dict:
    config = {component: {} for component, _, _ in budget.CUSTOM_PREFERENCE_LAYOUTS}
    config["openquatt_odu_settings"] = [{} for _ in range(hp_count)]
    config["openquatt_odu_defrost"] = [{} for _ in range(hp_count)]
    config.update(wifi={}, api={"encryption": {}}, safe_mode={}, factory_reset={"resets_required": 3})
    return config


class NvsBudgetTest(unittest.TestCase):
    def test_custom_budget_tracks_configured_components_and_hp_instances(self) -> None:
        self.assertEqual(sum(budget.estimate_custom_preferences({}).values()), 0)
        self.assertEqual(sum(budget.estimate_custom_preferences(q_config(1)).values()), 175)
        duo = budget.estimate_custom_preferences(q_config(2))
        # Twee proefrecords van 160 bytes, twee catalogi van 468 bytes en twee correctierecords van 536 bytes.
        self.assertEqual(duo["openquatt_energy_history"], 2 * (7 + 17 + 19))
        self.assertEqual(sum(duo.values()), 184)
        config = q_config()
        del config["openquatt_debug_recorder"]
        self.assertEqual(sum(budget.estimate_custom_preferences(config).values()), 181)
        self.assertEqual(budget.estimate_custom_preferences({"openquatt_odu_defrost": []}), {})

    def test_flow_records_do_not_replace_the_tariff_catalogue_budget(self) -> None:
        config = q_config()
        config["openquatt_source_preferences"] = {}
        config["select"] = [{"id": "oq_q_flow_source"}]
        config["globals"] = [{"id": "oq_flow_calibration_ipwm", "restore_value": False}]
        entries = budget.estimate_custom_preferences(config)
        self.assertEqual(entries["openquatt_energy_history"], 2 * (7 + 17 + 19))
        self.assertEqual(entries["Q Flow Source migration"], budget.blob_entries(4))
        self.assertEqual(entries["oq_flow_curve"], budget.blob_entries(44))

    def test_flow_curve_is_budgeted_once_for_the_calibration_package(self) -> None:
        config = q_config()
        config["globals"] = [{"id": "oq_flow_calibration_ipwm", "restore_value": False}]
        self.assertEqual(budget.estimate_custom_preferences(config)["oq_flow_curve"], 4)
        self.assertEqual(budget.estimate_entity_preferences(config)[0], {})

    def test_phy_noise_factory_reset_and_namespaces_are_not_hidden_in_margin(self) -> None:
        entries = budget.estimate_system_preferences(q_config())
        self.assertEqual(entries["PHY calibration"], 63)
        self.assertEqual(entries["PHY version"], 1)
        self.assertEqual(entries["API Noise PSK"], 3)
        self.assertEqual(entries["factory reset"], 3)
        self.assertEqual(entries["ESPHome format metadata"], 1)
        self.assertEqual(sum(entries.values()), 92)
        config = q_config()
        config["esp32"] = {"framework": {"sdkconfig_options": {"CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE": False}}}
        self.assertNotIn("PHY calibration", budget.estimate_system_preferences(config))
        del config["wifi"]
        self.assertNotIn("WiFi settings", budget.estimate_system_preferences(config))
        config["safe_mode"]["disabled"] = True
        self.assertNotIn("safe mode", budget.estimate_system_preferences(config))
        del config["api"]["encryption"]
        self.assertNotIn("API Noise PSK", budget.estimate_system_preferences(config))

    def test_migration_reserves_both_entity_keys_but_globals_only_once(self) -> None:
        entries, keys = budget.estimate_entity_preferences({
            "number": [{"restore_value": True}, {"restore_value": False}],
            "switch": [{"restore_mode": "RESTORE_DEFAULT_OFF"}],
            "text": [{"restore_value": True, "max_length": 64}],
            "globals": [{"restore_value": True, "type": "int"}],
        })
        self.assertEqual(budget.migration_entries(entries, keys), 2 + budget.blob_entries(65))

    def test_blob_chunk_overhead(self) -> None:
        self.assertEqual(budget.blob_entries(1904), 62)
        self.assertEqual(budget.blob_entries(1904, chunk_count=2), 63)
        with self.assertRaises(ValueError):
            budget.blob_entries(-1)
        with self.assertRaises(ValueError):
            budget.blob_entries(32, chunk_count=0)

    def test_ble_blob_and_namespace_are_budgeted_once_per_controller(self) -> None:
        for hp_count in (1, 2):
            config = q_config(hp_count)
            self.assertEqual(budget.estimate_custom_preferences(config)["openquatt_ble"], 13)
            self.assertEqual(budget.estimate_system_preferences(config)["namespace oq_ble"], 1)
            self.assertEqual(budget.estimate_system_preferences(config)["BLE transaction marker"], 1)
            del config["openquatt_ble"]
            self.assertNotIn("openquatt_ble", budget.estimate_custom_preferences(config))
            self.assertNotIn("namespace oq_ble", budget.estimate_system_preferences(config))
            self.assertNotIn("BLE transaction marker", budget.estimate_system_preferences(config))

    def test_known_full_population_shortage_fails_without_lowering_policy(self) -> None:
        config = q_config()
        with tempfile.TemporaryDirectory() as directory:
            partition = Path(directory) / "partitions.csv"
            partition.write_text("nvs,data,nvs,0x9000,0x6000\n")
            config["esp32"] = {"partitions": str(partition)}
            with patch.object(budget, "load_validated_config", return_value=config), patch.object(
                budget, "estimate_entity_preferences", return_value=({"numbers": 300}, {"numbers": 100})
            ), contextlib.redirect_stdout(io.StringIO()) as output:
                result = budget.check_config(Path("unused.yaml"))
            self.assertEqual(result, 1)
            self.assertIn("estimated=676 available=-46 required=100", output.getvalue())
            self.assertIn("NVS budget: FAIL", output.getvalue())
            self.assertEqual(budget.REQUIRED_AVAILABLE_ENTRIES, 100)


if __name__ == "__main__":
    unittest.main()
