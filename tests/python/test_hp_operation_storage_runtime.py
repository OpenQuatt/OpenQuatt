"""Inject storage errors into the Duo operation firmware path."""

from pathlib import Path
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process


ROOT = Path(__file__).resolve().parents[2]

NVS_STUB = """
#pragma once
#include <cstdint>
using nvs_handle_t = int;
constexpr int ESP_OK = 0, ESP_ERR_NVS_NOT_FOUND = 1, ESP_ERR_NVS_NOT_ENOUGH_SPACE = 2, ESP_FAIL = 3;
constexpr int NVS_READONLY = 0, NVS_READWRITE = 1;
int nvs_open(const char*, int, nvs_handle_t*);
int nvs_get_u8(nvs_handle_t, const char*, uint8_t*);
int nvs_set_u8(nvs_handle_t, const char*, uint8_t);
int nvs_commit(nvs_handle_t);
void nvs_close(nvs_handle_t);
"""

HARNESS = """
#include <cassert>
#include <optional>
#include <vector>

#include "openquatt/includes/control/oq_hp_operation.h"
#undef ESP_PLATFORM  // The command fixture supplies the other peripherals.
#include "tests/fixtures/compressor_command_runtime.h"

using namespace oq_hp_operation;

std::optional<uint8_t> stored;
std::vector<uint8_t> writes;
unsigned write_failures = 0, commit_failures = 0;
bool read_fails = false;

int nvs_open(const char*, int, nvs_handle_t* handle) {
  *handle = 1;
  return ESP_OK;
}

int nvs_get_u8(nvs_handle_t, const char*, uint8_t* value) {
  if (read_fails) return ESP_FAIL;
  if (!stored.has_value()) return ESP_ERR_NVS_NOT_FOUND;
  *value = *stored;
  return ESP_OK;
}

int nvs_set_u8(nvs_handle_t, const char*, uint8_t value) {
  writes.push_back(value);
  if (write_failures > 0) {
    --write_failures;
    return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
  }
  stored = value;
  return ESP_OK;
}

int nvs_commit(nvs_handle_t) {
  if (commit_failures == 0) return ESP_OK;
  --commit_failures;
  return ESP_FAIL;
}

void nvs_close(nvs_handle_t) {}

void boot() {
  active_mode = Mode::UNAVAILABLE;
  save_failed = false;
  load();
}

int main() {
  assert(!initialized() && !allows(1) && !allows(2));
  boot();
  assert(initialized());
  assert(mode() == Mode::AUTO);
  assert(commit(Mode::HP1));

  // Failed commit after a write. A successful rollback retains the previous choice.
  commit_failures = 1;
  assert(!commit(Mode::HP2));
  assert(mode() == Mode::HP1 && save_failed && stored == uint8_t{1});

  // Full storage on both the requested write and rollback result in an unknown choice.
  write_failures = 2;
  assert(!commit(Mode::HP2));
  assert(mode() == Mode::UNAVAILABLE && allowed_mask() == 0U && save_failed);
  assert(!allows(1U) && !allows(2U));

  // Retrying from the unknown state must never write the sentinel to NVS.
  writes.clear();
  write_failures = 1;
  assert(!commit(Mode::HP2));
  assert(writes == std::vector<uint8_t>{2});
  assert(mode() == Mode::UNAVAILABLE && save_failed);

  assert(commit(Mode::HP2) && mode() == Mode::HP2 && !save_failed);
  boot();
  assert(mode() == Mode::HP2 && !allows(1U) && allows(2U));

  read_fails = true;
  boot();
  assert(mode() == Mode::UNAVAILABLE && allowed_mask() == 0U);
  read_fails = false;
  assert(initialized() && !allows(1) && !allows(2));
  stored = 3;
  boot();
  assert(mode() == Mode::UNAVAILABLE && allowed_mask() == 0U);

  for (const bool hp1 : {true, false}) {
    for (int saved : {0, 1, 2, 3, -1}) {
      active_mode = Mode::AUTO;
      compressor_command_fixture::prepare_running_boot(hp1);
      active_mode = Mode::UNAVAILABLE;
      load_complete = false;
      auto& policy = oq_incident_manager.boot[hp1 ? 0 : 1];
      assert(oq_boot_resume_runtime::update(hp1, true, true) == 0);
      for (int reg : {1999, 3999, 2010, 2015}) {
        assert(!compressor_command_fixture::queued(hp1, reg, 0));
      }
      assert(policy.pending(test_now_ms));
      stored = static_cast<uint8_t>(saved);
      read_fails = saved < 0;
      load();
      const bool allowed = saved == 0 || saved == (hp1 ? 1 : 2);
      assert(oq_boot_resume_runtime::update(hp1, true, true) == (allowed ? 17 : 0));
      if (!allowed) {
        assert(policy.stop_required(test_now_ms));
        assert(!compressor_command_fixture::queued(hp1, 3999, 2));
      }
    }
  }
}
"""


class HeatPumpOperationStorageRuntimeTest(unittest.TestCase):
    def test_write_failures_and_recovery(self) -> None:
        with tempfile.TemporaryDirectory(prefix="openquatt-hp-operation-nvs-") as directory:
            temp = Path(directory)
            (temp / "nvs.h").write_text(NVS_STUB)
            source, binary = temp / "test.cpp", temp / "test"
            source.write_text(HARNESS)
            args = compiler_command(
                "-std=c++20", "-DESP_PLATFORM", "-DOQ_TOPOLOGY_DUO=1", "-I", str(temp), "-I", str(ROOT), "-I", str(ROOT / "openquatt"),
            )
            compiled = run_process(
                args + [str(source), "-o", str(binary)],
                timeout=COMPILE_TIMEOUT_SECONDS, capture_output=True, text=True,
            )
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            executed = run_process([str(binary)], timeout=RUN_TIMEOUT_SECONDS, capture_output=True, text=True)
            self.assertEqual(executed.returncode, 0, executed.stderr)
