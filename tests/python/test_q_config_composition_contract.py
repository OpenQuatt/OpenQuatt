from pathlib import Path
import importlib.util
import re
import shutil
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process


ROOT = Path(__file__).resolve().parents[2]
SINGLE_TARGET = (ROOT / "configs" / "heatpump_controller_q" / "single.yaml").read_text()
DUO_TARGET = (ROOT / "configs" / "heatpump_controller_q" / "duo.yaml").read_text()
SINGLE_TOPOLOGY = (ROOT / "openquatt" / "topology" / "single.yaml").read_text()
DUO_TOPOLOGY = (ROOT / "openquatt" / "topology" / "duo.yaml").read_text()
Q_PROFILE = (ROOT / "openquatt" / "profiles" / "heatpump_controller_q.yaml").read_text()
NETWORK_PROFILE = (ROOT / "openquatt" / "connection" / "wifi_eth.yaml").read_text()
HIL_DUO = (ROOT / "configs" / "heatpump_controller_q" / "duo_hil.yaml").read_text()


def yaml_scalar(text: str, key: str) -> str:
    match = re.search(
        rf'(?m)^\s*{re.escape(key)}\s*:\s*"([^"]*)"\s*(?:#.*)?$',
        text,
    )
    if not match:
        raise AssertionError(f"missing YAML scalar {key}")
    return match.group(1)


def yaml_key_pattern(key: str) -> str:
    return rf'(?m)^\s*{re.escape(key)}\s*:'


class QConfigCompositionContractTest(unittest.TestCase):
    @unittest.skipUnless(importlib.util.find_spec("esphome"), "ESPHome is required for package composition")
    def test_standard_q_builds_include_ble_weather_and_measurement_archive(self) -> None:
        from esphome.config import read_config
        from esphome.core import CORE

        self.addCleanup(CORE.reset)
        for target in ("single.yaml", "duo.yaml", "duo_hil.yaml"):
            with self.subTest(target=target):
                CORE.reset()
                CORE.config_path = ROOT / "configs/heatpump_controller_q" / target
                config = read_config({})
                self.assertIsNotNone(config)
                sdkconfig = config["esp32"]["framework"]["sdkconfig_options"]
                self.assertEqual(sdkconfig["CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY"], "y")
                self.assertEqual(str(config["openquatt_usage_telemetry"]["cloud"]), "oq_cloud")
                self.assertEqual(
                    str(config["openquatt_usage_telemetry"]["pt1000_ignore_faults_switch"]),
                    "oq_pt1000_ignore_master_initiated_fault_detection_faults",
                )
                self.assertNotIn("cic_polling_switch", config["openquatt_usage_telemetry"])
                self.assertNotIn("openquatt_cic", config)
                self.assertEqual(str(config["openquatt_ble"]["id"]), "oq_ble_receiver")
                self.assertEqual(str(config["openquatt_ble"]["web_auth"]), "oq_web_auth_store")
                self.assertNotIn("esp32_ble_tracker", config)
                self.assertNotIn("esp32_ble", config)
                self.assertEqual([str(bus["uart_id"]) for bus in config["openquatt_modbus"]], ["uart_bus"])
                self.assertNotIn("modbus_server", config)
                self.assertEqual(config.get("modbus", []), [])
                self.assertEqual(config["logger"]["hardware_uart"], "USB_SERIAL_JTAG")
                self.assertEqual([str(bus["id"]) for bus in config["uart"]], ["oq_uart0_reservation", "uart_bus"])
                console, m1 = config["uart"]
                self.assertEqual(console["rx_pin"]["number"], 44)
                self.assertTrue(console["rx_pin"]["mode"]["pullup"])
                self.assertNotIn("tx_pin", console)
                self.assertNotIn("flow_control_pin", console)
                self.assertEqual([m1[key]["number"] for key in ("tx_pin", "rx_pin", "flow_control_pin")], [40, 42, 41])
                self.assertTrue(m1["rx_pin"]["mode"]["pullup"])
                self.assertEqual((m1["baud_rate"], m1["data_bits"], str(m1["parity"]), m1["stop_bits"]),
                                 (19200, 8, "EVEN", 1))
                outputs = {str(item["id"]): item for item in config["output"]}
                m2_enable = outputs["oq_m2_driver_enable"]["pin"]
                self.assertEqual(m2_enable["number"], 38)
                self.assertFalse(m2_enable["inverted"])
                startup_actions = [
                    action for trigger in config["esphome"]["on_boot"] if trigger["priority"] == -100
                    for action in trigger["then"]
                ]
                self.assertTrue(any(
                    str(action.get("text_sensor.template.publish", {}).get("id")) == "oq_project_version_text"
                    for action in startup_actions
                ))
                self.assertEqual(sum(
                    str(action.get("script.execute", {}).get("id")) == "oq_update_cost_rates"
                    for action in startup_actions
                ), 1, "The merged configuration must apply restored tariffs after component setup")
                self.assertIn("openquatt_xtensa_literals", config, "Q main.cpp needs its Xtensa literal pools nearby")
                archive = config["openquatt_measurement_archive"]
                self.assertEqual(str(archive["id"]), "oq_measurement_archive_store")
                self.assertEqual(archive["enabled_switch"]["name"], "Measurement Archive enabled")
                self.assertEqual(archive["enabled_switch"]["restore_mode"], "DISABLED")
                self.assertEqual(archive["status"]["name"], "Meetarchief")
                weather = config["openquatt_weather"]
                self.assertEqual(str(weather["location"]["id"]), "oq_weather_location")
                self.assertEqual(str(weather["enabled_switch"]["id"]), "oq_weather_experiment_enabled")
                self.assertEqual(weather["enabled_switch"]["restore_mode"], "DISABLED")
                self.assertEqual(str(weather["pause_sensor"]), "oq_runtime_polling_paused")
                self.assertEqual(str(config["openquatt_energy_history"]["tariff_pause_sensor"]),
                                 str(weather["pause_sensor"]))
                for key in ("temperature_30m", "temperature_1h", "temperature_3h"):
                    self.assertIn(key, weather)
                selects = {str(item["id"]): item for item in config["select"]}
                ble_sources = {key for key, item in selects.items() if "BLE" in item.get("options", [])}
                self.assertEqual(ble_sources, {"room_temp_source", "cooling_dew_point_source"})
                for key, previous, default in (
                    ("room_temp_source", ["OT thermostat", "HA input", "API input", "MQTT"], "OT thermostat"),
                    ("cooling_dew_point_source", ["Auto", "Home Assistant", "API input", "MQTT"], "Auto"),
                ):
                    self.assertEqual(selects[key]["options"], [*previous, "BLE"])
                    self.assertEqual(selects[key]["initial_option"], default)
                for tariff in ("oq_electricity_tariff_source", "oq_gas_tariff_source"):
                    actions = selects[tariff]["on_value"][0]["then"]
                    self.assertEqual([str(a["script.execute"]["id"]) for a in actions], ["oq_update_cost_rates"])
                    self.assertEqual(selects[tariff]["options"], ["Off", "Fixed", "Dynamic"])
                    self.assertTrue(selects[tariff]["restore_value"])
                legacy = {str(item["id"]): item for item in config["switch"] if "id" in item}
                self.assertNotIn("cic_compatibility_enable", legacy)
                for carrier in ("electricity", "gas"):
                    for mode in ("fixed", "dynamic"):
                        self.assertTrue(legacy[f"oq_{mode}_{carrier}_enabled"]["internal"])
                scripts = {str(item["id"]): item for item in config["script"]}
                fixed = str(scripts["oq_update_cost_rates"]["then"][0]["lambda"])
                self.assertIn('id(oq_electricity_tariff_source).current_option() == "Fixed"', fixed)
                self.assertIn('id(oq_gas_tariff_source).current_option() == "Fixed"', fixed)
                self.assertIn('id(oq_electricity_tariff_source).current_option() == "Dynamic"', fixed)
                self.assertIn('id(oq_gas_tariff_source).current_option() == "Dynamic"', fixed)
                self.assertLess(fixed.index(".set_dynamic_cost_rates("), fixed.index(".set_cost_rates("))
                self.assertEqual(selects["outside_temp_source"]["options"],
                                 ["Auto", "Outdoor unit", "HA input", "API input", "MQTT", "Open-Meteo"])
                self.assertEqual(selects["outside_temp_source"]["initial_option"], "Auto")
                sensors = {str(item["id"]): item for item in config["sensor"] if "id" in item}
                self.assertIn("current_outside_temperature()", str(sensors["outside_temp_selected"]["lambda"]))

    @unittest.skipUnless(importlib.util.find_spec("esphome"), "ESPHome is required for package composition")
    def test_archive_hil_baseline_excludes_recorder_and_candidate_includes_it(self) -> None:
        from esphome.config import read_config
        from esphome.core import CORE

        self.addCleanup(CORE.reset)
        for target, has_archive in (("measurement_archive_baseline_duo.yaml", False),
                                    ("measurement_archive_duo.yaml", True)):
            with self.subTest(target=target):
                CORE.reset()
                CORE.config_path = ROOT / "scripts/hil/configs" / target
                config = read_config({})
                self.assertIsNotNone(config)
                self.assertEqual("openquatt_measurement_archive" in config, has_archive)
                self.assertEqual(config["esphome"]["name"], "openquatt-test")
                self.assertEqual(config["esphome"]["project"]["name"], "openquatt.test")
                self.assertIn("openquatt_weather", config)

    def test_release_targets_only_pin_topology(self) -> None:
        for target, flag in (
            (SINGLE_TARGET, '-DOQ_TOPOLOGY_DUO=0'),
            (DUO_TARGET, '-DOQ_TOPOLOGY_DUO=1'),
        ):
            self.assertRegex(
                target,
                rf'(?m)^\s*oq_topology_build_flag\s*:\s*"{re.escape(flag)}"\s*$',
            )
            for key in (
                "oq_hardware_profile",
                "oq_hardware_build_flag",
                "oq_connection",
                "oq_connection_text_internal",
                "main_release_manifest_url",
                "alternate_topology",
            ):
                self.assertNotRegex(target, yaml_key_pattern(key))

        for package in (SINGLE_TOPOLOGY, DUO_TOPOLOGY):
            self.assertNotRegex(package, yaml_key_pattern("oq_topology_build_flag"))

    def test_hardware_and_network_have_single_owners(self) -> None:
        self.assertIn('oq_hardware_profile: "heatpump_controller_q"', Q_PROFILE)
        self.assertIn('oq_hardware_build_flag: "-DOQ_HARDWARE_HEATPUMP_CONTROLLER_Q=1"', Q_PROFILE)
        self.assertIn('oq_local_supply_temp_sensor_id: "water_supply_temp_pt1000"', Q_PROFILE)
        self.assertIn('oq_local_supply_temp_selector_id: "oq_local_supply_temp_source"', Q_PROFILE)
        self.assertIn('oq_connection: "auto"', NETWORK_PROFILE)
        self.assertIn('oq_connection_text_internal: "false"', NETWORK_PROFILE)

    def test_q_profile_owns_expanded_manifest_routing(self) -> None:
        for package, topology_config, topology, alternate in (
            (Q_PROFILE, SINGLE_TOPOLOGY, "single", "duo"),
            (Q_PROFILE, DUO_TOPOLOGY, "duo", "single"),
        ):
            self.assertEqual(yaml_scalar(topology_config, "oq_topology"), topology)
            self.assertEqual(yaml_scalar(topology_config, "alternate_topology"), alternate)

            main_url = yaml_scalar(package, "main_release_manifest_url").replace(
                "${oq_topology}", topology
            )
            dev_url = yaml_scalar(package, "dev_release_manifest_url").replace(
                "${oq_topology}", topology
            )
            alternate_main_url = yaml_scalar(
                package, "alternate_topology_main_release_manifest_url"
            ).replace("${alternate_topology}", alternate)
            alternate_dev_url = yaml_scalar(
                package, "alternate_topology_dev_release_manifest_url"
            ).replace("${alternate_topology}", alternate)

            self.assertEqual(
                main_url,
                f"https://github.com/OpenQuatt/OpenQuatt/releases/latest/download/openquatt-heatpump-controller-q-{topology}-ota.manifest.json",
            )
            self.assertEqual(
                dev_url,
                f"https://github.com/OpenQuatt/OpenQuatt/releases/download/dev-latest/openquatt-heatpump-controller-q-{topology}-ota.manifest.json",
            )
            self.assertEqual(
                alternate_main_url,
                f"https://github.com/OpenQuatt/OpenQuatt/releases/latest/download/openquatt-heatpump-controller-q-{alternate}-ota.manifest.json",
            )
            self.assertEqual(
                alternate_dev_url,
                f"https://github.com/OpenQuatt/OpenQuatt/releases/download/dev-latest/openquatt-heatpump-controller-q-{alternate}-ota.manifest.json",
            )
            self.assertEqual(
                yaml_scalar(package, "release_manifest_url"),
                "${main_release_manifest_url}",
            )

    def test_grouped_headers_are_not_also_included_as_files(self) -> None:
        grouped_header = re.compile(r"^\s+-\s+[^\n]*(?:\$\{openquatt_root\}|(?:\.\./)+openquatt)/includes/[^\n]+\.(?:h|hpp|tcc)\s*$", re.MULTILINE)
        for path in (ROOT / "openquatt").rglob("*.yaml"):
            self.assertNotRegex(path.read_text(), grouped_header, str(path.relative_to(ROOT)))

    def test_usage_telemetry_detects_hardware_header_in_generated_layout(self) -> None:
        telemetry = (ROOT / "components/openquatt_usage_telemetry/OpenQuattUsageTelemetry.cpp").read_text()
        conditional_include = re.search(
            r"#if __has_include\([^\n]+\)\n.*?#endif", telemetry, re.DOTALL
        )
        self.assertIsNotNone(conditional_include)
        with tempfile.TemporaryDirectory() as directory:
            src = Path(directory)
            (src / "esp_efuse.h").write_text(
                "#pragma once\n#include <cstdint>\n"
                "using esp_err_t = int;\nconstexpr esp_err_t ESP_OK = 0;\n"
                "inline esp_err_t esp_efuse_read_field_blob(const void*, void*, unsigned) { return ESP_OK; }\n"
            )
            (src / "esp_efuse_table.h").write_text(
                "#pragma once\ninline constexpr const void* ESP_EFUSE_USER_DATA = nullptr;\n"
            )
            for available in (False, True):
                with self.subTest(header_available=available):
                    if available:
                        shutil.copytree(ROOT / "openquatt/includes/hardware", src / "includes/hardware")
                    expectation = (
                        "#ifndef OPENQUATT_HAS_Q_HARDWARE_REVISION\n#error Missing Q hardware revision\n#endif\n"
                        "int main() { return oq_hardware::read_hardware_revision_efuse().error; }\n"
                        if available else
                        "#ifdef OPENQUATT_HAS_Q_HARDWARE_REVISION\n#error Unexpected Q hardware revision\n#endif\n"
                        "int main() { return 0; }\n"
                    )
                    result = run_process(
                        compiler_command("-fsyntax-only", "-x", "c++", "-I", str(src), "-"),
                        timeout=COMPILE_TIMEOUT_SECONDS, input=conditional_include.group(0) + "\n" + expectation,
                        text=True, capture_output=True, check=False,
                    )
                    self.assertEqual(result.returncode, 0, result.stderr)

    def test_hil_build_has_canonical_unified_entrypoint(self) -> None:
        self.assertIn('openquatt_q_duo: !include duo.yaml', HIL_DUO)


if __name__ == "__main__":
    unittest.main()
