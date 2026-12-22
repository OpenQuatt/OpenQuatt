from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
LOGIC = (ROOT / "openquatt/includes/control/oq_chill_link_logic.h").read_text()
COMPONENT_CPP = (ROOT / "components/openquatt_chill_link/OpenQuattChillLink.cpp").read_text()
COMPONENT_H = (ROOT / "components/openquatt_chill_link/OpenQuattChillLink.h").read_text()
COMPONENT_PY = (ROOT / "components/openquatt_chill_link/__init__.py").read_text()
TRANSPORT = (ROOT / "openquatt/oq_chill_transport.yaml").read_text()
COORDINATION = (ROOT / "openquatt/oq_chill_coordination.yaml").read_text()
CHILL_FILES = (LOGIC, COMPONENT_CPP, COMPONENT_H, COMPONENT_PY, TRANSPORT, COORDINATION,
               (ROOT / "openquatt/includes/control/oq_chill_coordination_logic.h").read_text())


class ChillLinkContractTest(unittest.TestCase):
    def test_protocol_decisions_live_in_the_header(self) -> None:
        for marker in ("inline uint64_t siphash24(", "inline Accept session_accept(", "inline bool verify_tag(",
                       "inline RxResult master_receive(", "inline LinkState master_link_state(",
                       "inline size_t master_build_command(", "inline size_t discovery_json(",
                       "inline RxResult controller_receive(", "inline Command controller_effective_command("):
            self.assertIn(marker, LOGIC)
        # Authentication happens before any state is touched, and replays never apply.
        receive = LOGIC[LOGIC.index("inline RxResult master_receive("):]
        self.assertLess(receive.index("verify_tag("), receive.index("session_accept("))
        self.assertLess(receive.index("if (accept == Accept::REJECTED)"), receive.index("slot.status = s;"))

    def test_component_is_a_thin_transport(self) -> None:
        for marker in ("cl::master_receive(", "cl::master_build_command(", "cl::master_link_state(",
                       "cl::master_expire(", "cl::discovery_json(", "cl::derive_key(", "cl::parse_id("):
            self.assertIn(marker, COMPONENT_CPP)
        for marker in ("siphash24(", "session_accept(", "verify_tag(", "encode_command(", "parse_status("):
            self.assertNotIn(marker, COMPONENT_CPP)

    def test_socket_follows_the_support_switch(self) -> None:
        loop = COMPONENT_CPP[COMPONENT_CPP.index("void OpenQuattChillLink::loop()"):]
        loop = loop[:loop.index("\n}\n")]
        self.assertIn("this->support_enabled_()", loop)
        # A final off command goes out before the socket closes.
        self.assertLess(loop.index("this->send_commands_(true);"), loop.index("this->close_socket_();"))
        self.assertIn("socket.consume_sockets(1, \"openquatt_chill_link\", socket.SocketType.UDP)", COMPONENT_PY)

    def test_status_reads_as_disconnected_unless_fresh_and_authentic(self) -> None:
        publish = COMPONENT_CPP[COMPONENT_CPP.index("void OpenQuattChillLink::publish_slot_("):]
        self.assertIn("const bool connected = state == cl::LinkState::CONNECTED;", publish)
        for marker in ("connected && status.flow_ok", "connected && status.fault",
                       "connected ? status.water_out_c : NAN"):
            self.assertIn(marker, publish)
        # Water-in guards the heating limit: only from fresh telemetry of a connected controller.
        self.assertIn("connected ? cl::master_telemetry(this->master_(), slot, now) : nullptr;", publish)
        self.assertIn("telemetry != nullptr ? telemetry->water_in_c : NAN", publish)
        # Room air and humidity for integrations, from the same fresh telemetry; -1 = unknown humidity.
        self.assertIn("telemetry != nullptr ? telemetry->room_c : NAN", publish)
        self.assertIn("telemetry != nullptr && telemetry->humidity_pct >= 0", publish)

    def test_transport_wires_the_component(self) -> None:
        self.assertIn("openquatt_chill_link:", TRANSPORT)
        self.assertIn("support_switch: oq_chill_support_enabled", TRANSPORT)
        for slot in ("1", "2"):
            self.assertIn(f"command_mode: oq_chill_cmd_mode_{slot}", TRANSPORT)
            self.assertIn(f"command_setpoint: oq_chill_command_setpoint_{slot}", TRANSPORT)
            # The pairing code belongs to the link component, not to a template text.
            self.assertIn(f"pairing_code:\n        id: oq_chill_pairing_code_{slot}", TRANSPORT)
        # The compile-time packet_transport link and its shared demo key are gone.
        for marker in ("packet_transport", "encryption:", "openchill-link-demo-key"):
            self.assertNotIn(marker, TRANSPORT)

    def test_pairing_code_is_write_only(self) -> None:
        # Only the derived key is stored, and the entity never reports the code back
        # (not to the web server, the native API or Home Assistant's recorder).
        self.assertIn('text.text_schema(\n            ChillPairingCodeText, mode="PASSWORD"', COMPONENT_PY)
        control = COMPONENT_CPP[COMPONENT_CPP.index("void ChillPairingCodeText::control("):]
        self.assertIn('this->publish_state("");', control[:control.index("\n}\n")])
        setter = COMPONENT_CPP[COMPONENT_CPP.index("void OpenQuattChillLink::set_pairing_code("):]
        setter = setter[:setter.index("\n}\n")]
        self.assertIn("cl::derive_key(code.c_str(), key)", setter)
        self.assertIn("StoredKey{KEY_MAGIC, key.k0, key.k1}", setter)
        self.assertNotIn("code.c_str());", setter.replace("cl::derive_key(code.c_str(), key)", ""))

    def test_unpairing_sends_a_final_off(self) -> None:
        apply = COMPONENT_CPP[COMPONENT_CPP.index("void OpenQuattChillLink::apply_pairing_("):]
        apply = apply[:apply.index("\n}\n")]
        self.assertLess(apply.index("send_slot_command_(slot, cl::Mode::OFF, NAN)"), apply.index("cl::master_unpair("))
        self.assertLess(apply.index("send_slot_command_(slot, cl::Mode::OFF, NAN)"), apply.index("cl::master_pair("))

    def test_flow_test_retry_reaches_the_controller(self) -> None:
        # The request stays on for the whole run and a retry waits for commands without it; the
        # gate's sequence is exercised in tests/host/oq_chill_link_logic_test.cpp. Here: the
        # component decides through the gate, counts only frames that went out, and every
        # switch-off ends the request on the air.
        self.assertIn("constexpr uint8_t kFlowTestRearmCommands = 3;", LOGIC)
        self.assertIn("const bool flow_test = cl::flow_test_gate_request(s.flow_test_gate, flow_test_wanted);",
                      COMPONENT_CPP)
        self.assertIn(
            "if (this->send_slot_command_(i, mode, setpoint, this->slot_fan_mode_(i), flow_test, purge,\n"
            "                                 this->slot_startup_sound_(i, now), on_off, presses_handled))\n"
            "      cl::flow_test_gate_sent(s.flow_test_gate, flow_test);", COMPONENT_CPP)
        self.assertIn("    return false;\n  }\n  return true;\n}", COMPONENT_CPP)
        self.assertIn("        if (on) return;\n        Slot& slot = this->slots_[i];\n"
                      "        slot.flow_test_active = false;\n"
                      "        cl::flow_test_gate_end(slot.flow_test_gate);", COMPONENT_CPP)

    def test_link_state_lives_in_strict_psram(self) -> None:
        # The link state and the published JSON texts stay out of internal RAM; when PSRAM cannot
        # hold them the component fails closed instead of falling back.
        self.assertIn("openquatt_common::PsramObjectArray<LinkState, 1> state_storage_;", COMPONENT_H)
        for internal in ("oq_chill_link::Master master_;", "char telemetry_json[oq_chill_link::kTelemetryJsonBudget + 1] = {};",
                         "char discovered_json_["):
            self.assertNotIn(internal, COMPONENT_H)
        setup = COMPONENT_CPP.split("void OpenQuattChillLink::setup() {", 1)[1].split("\n}\n", 1)[0]
        self.assertIn("if (!this->state_storage_.allocate()) {", setup)
        self.assertIn("this->mark_failed();\n    return;", setup)
        self.assertIn("|| !this->state_storage_) return;", COMPONENT_CPP)

    def test_status_entities_have_a_single_writer(self) -> None:
        for entity in ("link", "flow", "fault", "water_out", "water_in", "room", "humidity", "reported_mode"):
            for slot in ("1", "2"):
                self.assertIn(f"id: oq_chill_{entity}_{slot}", TRANSPORT)
                self.assertNotIn(f"id: oq_chill_{entity}_{slot}\n", COORDINATION)
                self.assertNotRegex(COORDINATION, rf"id\(oq_chill_{entity}_{slot}\)\.publish_state")

    def test_clean_room_boundary(self) -> None:
        # Only the abstract contract crosses into OpenQuatt: no Chill bus/register details.
        for text in CHILL_FILES:
            for marker in ("modbus_controller", "register_type", "function_code", "uart_id", "holding_register"):
                self.assertNotIn(marker, text)
            self.assertIsNone(re.search(r"\bregister\s+0x[0-9a-f]+", text, re.IGNORECASE))


if __name__ == "__main__":
    unittest.main()
