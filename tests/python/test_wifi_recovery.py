"""Compile the actual patched storage methods with a failure-injecting backend.

Radio/IDF integration remains a firmware/HIL check, not a host simulation claim.
"""
from pathlib import Path
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process

ROOT = Path(__file__).resolve().parents[2]
CPP = (ROOT / "components/wifi/wifi_component.cpp").read_text()
HEADER = (ROOT / "components/wifi/wifi_component.h").read_text()


def method(signature):
    start = CPP.index(signature)
    end = CPP.index("{", start)
    depth = 1
    while depth:
        end += 1
        depth += (CPP[end] == "{") - (CPP[end] == "}")
    return CPP[start:end + 1]


class WifiRecoveryTest(unittest.TestCase):
    def test_actual_storage_methods(self):
        declarations = HEADER.split("struct SavedWifiSettings", 1)[1].split("enum WiFiComponentState", 1)[0]
        methods = "\n".join(method(signature) for signature in (
            "void WiFiComponent::init_preferences_()",
            "bool WiFiComponent::clear_saved_sta_checked()",
            "void WiFiComponent::save_wifi_sta(const char",
            "void WiFiComponent::persist_pending_credentials_()",
            "void WiFiComponent::stop_provisioning_ap_()",
        ))
        fixture = (ROOT / "tests/fixtures/wifi_recovery.cpp").read_text()
        source = fixture.replace("// PRODUCTION_RECORDS", "struct SavedWifiSettings" + declarations)
        source = source.replace("// PRODUCTION_METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="oq-wifi-test-") as directory:
            source_path = Path(directory) / "test.cpp"
            source_path.write_text(source)
            for flags in ([], ["-DUSE_WIFI_FAST_CONNECT"],
                          ["-DUSE_WIFI_FAST_CONNECT", "-DUSE_WIFI_FAST_CONNECT_IN_FLASH"]):
                with self.subTest(flags=flags):
                    command = compiler_command(*flags)
                    binary = Path(directory) / "test"
                    result = run_process(
                        [*command, str(source_path), "-o", str(binary)],
                        timeout=COMPILE_TIMEOUT_SECONDS, capture_output=True, text=True,
                    )
                    self.assertEqual(result.returncode, 0, result.stderr)
                    run_process([str(binary)], check=True, timeout=15)

    def test_improv_counts_only_started_joins_for_current_credentials(self):
        set_sta = method("void WiFiComponent::set_sta(")
        start = method("void WiFiComponent::start_connecting(")
        self.assertIn("uint8_t get_connect_attempts() const { return this->connect_attempts_; }", HEADER)
        self.assertIn("this->connect_attempts_ = 0;", set_sta)
        failure, success = start.split("if (!this->wifi_sta_connect_(ap))", 1)[1].split("} else {", 1)
        self.assertNotIn("connect_attempts_", failure)
        self.assertIn("if (this->connect_attempts_ != UINT8_MAX) this->connect_attempts_++;", success)

    def test_hidden_network_retry_retains_configured_bssid(self):
        retry = CPP.split("switch (this->retry_phase_) {")
        params = next(part for part in retry if "case WiFiRetryPhase::SCAN_CONNECTING:" in part
                      and "params.clear_channel();" in part)
        hidden = params.split("case WiFiRetryPhase::RETRY_HIDDEN:", 1)[1].split("break;", 1)[0]
        self.assertIn("params.clear_channel();", hidden)
        self.assertNotIn("params.clear_bssid();", hidden)

    def test_native_integration_boundaries(self):
        start = method("void WiFiComponent::start()")
        self.assertNotIn("make_preference", start)
        self.assertIn("save.ssid[0] != '\\0'", start)
        fast = method("void WiFiComponent::save_fast_connect_settings_")
        self.assertIn("if (this->provisioning_required_) return;", fast)
        portal = (ROOT / "components/captive_portal/captive_portal.cpp").read_text()
        for source in (CPP, portal):
            self.assertNotIn("add_on_closed_callback", source)
            self.assertNotIn("is_provisioning_closed()", source)
        network = (ROOT / "components/openquatt_network/OpenQuattNetworkManager.cpp").read_text()
        self.assertIn("Preference::ETHERNET && !this->provisioning_override_", network)
        override = network.split("if (this->provisioning_override_) {", 1)[1].split("switch (this->phase_)", 1)[0]
        self.assertIn("ensure_wifi_enabled_()", override)
        self.assertIn("requires_provisioning()", override)
        self.assertNotIn("save_preference_", override)
        self.assertIn('DEFAULT_AP_TIMEOUT = "90s"', (ROOT / "components/wifi/__init__.py").read_text())


if __name__ == "__main__":
    unittest.main()
