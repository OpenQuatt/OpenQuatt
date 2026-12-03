from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
MANAGER_CPP = (
    ROOT
    / "components"
    / "openquatt_incident_manager"
    / "OpenQuattIncidentManager.cpp"
).read_text()
MANAGER_YAML = (ROOT / "openquatt" / "oq_web_access.yaml").read_text()
HP_IO_YAML = (ROOT / "openquatt" / "oq_HP_io.yaml").read_text()


def handler_source() -> str:
    start = MANAGER_CPP.index("class IncidentManagerRequestHandler")
    end = MANAGER_CPP.index("}  // namespace", start)
    return MANAGER_CPP[start:end]


class IncidentManagerActionContractTest(unittest.TestCase):
    def test_http_actions_are_deferred_to_the_main_loop(self) -> None:
        handler = handler_source()
        self.assertIn("defer_start_failure_retry", handler)
        self.assertIn("defer_odu_power_cycle_confirmation", handler)
        self.assertNotIn("->retry_start_failure(", handler)
        self.assertNotIn("->confirm_odu_power_cycle(", handler)
        self.assertIn('request->arg("request_id")', handler)
        self.assertIn('"action_in_progress"', handler)
        self.assertIn('"duplicate":%s', handler)
        self.assertIn('send_json(request, "202 Accepted"', handler)
        self.assertNotIn("request->send(202", handler)

    def test_incident_endpoint_checks_runtime_auth_on_every_request(self) -> None:
        handler = handler_source()
        self.assertIn("request_is_authenticated(request)", handler)
        self.assertIn("request->requestAuthentication()", handler)
        self.assertIn("web_auth: oq_web_auth_store", MANAGER_YAML)

    def test_power_cycle_release_has_no_generic_entity_endpoint(self) -> None:
        self.assertNotIn("oq_confirm_odu_power_cycle_", HP_IO_YAML)
        self.assertNotIn("Confirm HP${hp_index} ODU power cycle", HP_IO_YAML)

    def test_power_cycle_release_checks_the_offered_revision_on_execution(self) -> None:
        handler = handler_source()
        self.assertIn('parse_positive_request_id(request->arg("confirmation_revision"))', handler)
        self.assertLess(handler.index("confirmation_revision == 0U"), handler.index("->defer_odu_power_cycle_confirmation"))
        method = MANAGER_CPP.split("OpenQuattIncidentManager::defer_odu_power_cycle_confirmation(", 1)[1].split("\n}\n", 1)[0]
        self.assertLess(method.index("confirmation_revision != unit->engine.power_cycle_confirmation_revision()"),
                        method.index("this->confirm_odu_power_cycle("))
        self.assertRegex(method, r'"incident_state_changed", false, now_ms,\s*request_id')
        fault_word = MANAGER_CPP.split("OpenQuattIncidentManager::observe_fault_word(", 1)[1].split("\n}\n", 1)[0]
        self.assertLess(fault_word.index("note_pending_power_cycle_fault_edge()"), fault_word.index("process_fault_snapshot_"))
        confirmation = MANAGER_CPP.split("OpenQuattIncidentManager::confirm_odu_power_cycle(", 1)[1].split("\n}\n", 1)[0]
        self.assertLess(confirmation.index("power_cycle_fault_known_clear_(*unit)"), confirmation.index("persist_manual_reset_mask_"))

    def test_successful_recovery_probe_reports_transport_online(self) -> None:
        # PR3: probe now uses shim queue_modbus_read; bind R2099 and is_online to the same callback block.
        probe_idx = HP_IO_YAML.index("2099, 1,")
        probe_block = HP_IO_YAML[max(0, probe_idx - 800) : probe_idx + 800]
        self.assertIn("queue_modbus_read", probe_block)
        self.assertIn("id(${hp_id}_is_online) = true;", probe_block)
        self.assertIn("id(oq_incident_manager).observe_transport(", probe_block)


if __name__ == "__main__":
    unittest.main()
