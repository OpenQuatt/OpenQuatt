from pathlib import Path
import re
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components/openquatt_energy_history/OpenQuattEnergyHistory"


class EnergyHistoryContentionRuntimeTest(unittest.TestCase):
    def test_control_loop_retries_without_moving_samples_across_boundaries(self):
        header = COMPONENT.with_suffix(".h").read_text()
        source = COMPONENT.with_suffix(".cpp").read_text()
        calendar = COMPONENT.with_name("ContractTariffTime.h").read_text()
        calendar = calendar[calendar.index("namespace esphome::"):]
        lock = source[source.index("constexpr uint32_t SHUTDOWN_LOCK_TIMEOUT_MS"):source.index("static std::string base64_encode_bytes_")]
        records = header[header.index("  struct __attribute__((packed)) EnergyHistoryValues"):
                         header.index("  struct ExternalState {")]
        records += header[header.index("  enum class ContractCarrier"):header.index("  // Main-loop only.")]
        records += header[header.index("  enum class ContractUseChange"):header.index("  uint32_t enqueue_history_correction_")]
        records = re.sub(r"^  ContractEdit apply_contract_edit_.*;\n", "", records, flags=re.MULTILINE)
        methods = (
            "loop", "on_shutdown", "force_flush", "refresh_hourly_retention", "service_pending_history_",
            "enqueue_contract_operation_", "restore_contract_backup_", "restore_correction_backup_",
            "process_pending_history_locked_", "flush_current_day_locked_", "setup_daily_counters_",
            "observe_daily_date_", "load_contracts_", "retry_contract_load_", "finish_unpriced_contract_interval_", "reset_unavailable_contracts_", "commit_contract_catalog_", "publish_contract_catalog_", "configure_contract_sources_", "enqueue_contract_edit_", "apply_contract_edit_", "set_fixed_contracts", "contract_ticks_", "synchronize_contract_clock", "contract_rate_", "apply_planned_contracts_", "capture_day_totals", "set_cost_rates", "set_dynamic_cost_rates", "set_cost_auxiliary_quality", "current_heating_rates", "apply_sample_locked_",
            "load_corrections_", "prepare_history_replacement_locked_", "history_correction_source_current_locked_",
            "enqueue_history_correction_", "read_correction_response_", "service_history_correction_", "contract_correction_current_",
            "qualified_correction_date_", "prepare_history_correction", "confirm_history_correction", "undo_history_correction",
            "list_history_corrections", "read_saved_history_correction", "clear_history", "clear_hour_records_", "pack_values_", "record_has_values_", "encode_kwh_", "delta_values_",
            "hour_day_record_crc_", "hour_day_recovery_crc_", "recovered_hour_mask_", "read_hour_day_record_",
            "hour_day_record_valid_", "dual_hour_cost_", "write_hour_day_import_record_locked_", "snapshot_hour_day_values_",
            "write_hour_day_record_", "add_wh_", "delta_wh_", "capture_hour_delta_", "restore_current_day_hours_",
            "cost_storage_ready_", "read_cost_record_", "load_cost_checkpoint_", "checkpoint_costs_", "find_day_costs_",
            "apply_checkpoint_offset_", "restore_costs_", "write_cost_record_",
            "inspect_import_target_", "verify_import_write_", "import_history_records", "parse_import_csrf_token", "clear_history_locked_", "write_record_", "read_record_", "record_valid_",
            "scan_archive_", "advance_correction_preview", "fnv1a_hash_", "record_crc_", "date_key_valid_", "date_bitmap_index_",
            "date_bitmap_get_", "date_bitmap_set_", "split_import_fields_", "parse_import_uint32_",
        )
        declarations = []
        definitions = []
        for name in methods:
            declarations.append(re.search(r"(?m)^  [^\n]*\b" + name + r"\([^;]*?;", header)[0].replace(" override", ""))
            start = re.search(r"(?m)^[^\n;]+ OpenQuattEnergyHistory::" + name + r"\(", source).start()
            line_end = source.index("\n", start)
            end = line_end if source[start:line_end].endswith("}") else source.index("\n}", line_end) + 2
            implementation = source[start:end]
            if name == "write_hour_day_record_":
                # Existing contention scenarios inject a write observer. New
                # persistence scenarios call the actual slot writer through it.
                declarations[-1] = declarations[-1].replace(name, "write_hour_slot")
                implementation = implementation.replace("::" + name, "::write_hour_slot", 1)
            definitions.append(implementation)
        start = source.index("static std::string trim_copy(")
        definitions.insert(0, source[start:source.index("\n}", start) + 2])
        fixture = (ROOT / "tests/fixtures/energy_history/contention_runtime.cpp").read_text()
        program = (fixture.replace("// COMPONENT_LOCK", lock)
                   .replace("// COMPONENT_RECORDS", records)
                   .replace("// COMPONENT_TARIFF_DATES", calendar)
                   .replace("// COMPONENT_DECLARATIONS", "\n".join(declarations))
                   .replace("// COMPONENT_DEFINITIONS", "\n".join(definitions)))
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "energy_history_contention"
            result = run_process(compiler_command("-I", str(COMPONENT.parent), "-x", "c++", "-", "-o", str(binary)), input=program,
                                 text=True, capture_output=True, timeout=COMPILE_TIMEOUT_SECONDS)
            self.assertEqual(result.returncode, 0, result.stderr[-6000:])
            result = run_process([str(binary)], text=True, capture_output=True, timeout=RUN_TIMEOUT_SECONDS)
            self.assertEqual(result.returncode, 0, result.stderr[-6000:])
