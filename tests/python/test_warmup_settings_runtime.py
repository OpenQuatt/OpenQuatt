import pathlib
import re
import tempfile
import textwrap
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process


ROOT = pathlib.Path(__file__).resolve().parents[2]


class WarmupSettingsRuntimeTest(unittest.TestCase):
    def test_duration_setting_is_in_static_snapshot_capacity(self):
        header = (ROOT / "components/openquatt_debug_recorder/OpenQuattDebugRecorder.h").read_text()
        fields = (ROOT / "components/openquatt_debug_recorder/debug_recorder_default_fields.h").read_text()
        yaml = (ROOT / "openquatt/oq_warmup.yaml").read_text()
        learner = (ROOT / "openquatt/includes/control/oq_ph_learning_runtime.h").read_text()

        self.assertIn("CONFIGURATION_FIELD_CAPACITY = 17", header)
        self.assertIn('OQ_DEBUG_RECORDER_CONFIGURATION_FIELD("warmupMaxHours", "number"', fields)
        self.assertIn("id(oq_warmup_settings)[5] = static_cast<float>(hours);", yaml)
        self.assertIn("watch_shadow_number_(id(oq_warmup_max_hours));", learner)

    def test_replayed_settings_keep_session_but_changes_cancel_it(self):
        yaml = (ROOT / "openquatt/oq_warmup.yaml").read_text()
        callbacks = []
        for name in ("oq_warmup_trigger_c", "oq_warmup_step_c", "oq_warmup_step_minutes"):
            match = re.search(
                rf"    id: {name}\n.*?    on_value:\n      - lambda: \|-\n(.*?)(?=\n\n|\Z)",
                yaml,
                re.S,
            )
            self.assertIsNotNone(match, name)
            callbacks.append(textwrap.dedent(match.group(1)))

        power_house = (ROOT / "openquatt/includes/control/oq_power_house_runtime.h").read_text()
        clear = re.search(r"^  void clear_warmup_low_load_request\(\) \{[^\n]*\}", power_house, re.M)
        self.assertIsNotNone(clear)

        # Compile the actual YAML callbacks against the real runtime, including
        # template-number re-publication and pre-restore setup callbacks.
        source = r'''
#include <cassert>
#include "openquatt/includes/control/oq_warmup_runtime.h"
struct TemplateNumber { float published = -1; void publish_state(float value) { published = value; } };
#define id(name) name
namespace oq_power_house_runtime {
  struct Runtime {
    float warmup_low_load_request_w_ = 1234.0f;
''' + clear.group() + r'''
  };
  Runtime& runtime() { static Runtime value; return value; }
}
int main() {
  bool oq_warmup_settings_ready = true;
  float oq_warmup_settings[6] = {1, 1.5f, 0.1f, 45, 0.5f, 8};
  TemplateNumber oq_warmup_trigger_c;
  TemplateNumber oq_warmup_max_hours;
  auto &runtime = oq_warmup_runtime::runtime();
  auto &low_load = oq_power_house_runtime::runtime().warmup_low_load_request_w_;
  auto start = [&]() {
    runtime = {};
    oq_warmup::Input in{1000, true, true, true, 1, 1, 17, 17, 0.2f};
    runtime.update(in, {});
    in.requested_c = 20;
    runtime.update(in, {});
    in.now_ms += 60000;
    runtime.update(in, {});
    assert(runtime.active());
    return in;
  };
'''
        for index, callback in enumerate(callbacks, 1):
            source += f"""
  {{
    auto callback = [&](float x) {{
{callback}
    }};
    auto in = start();
    const float saved = oq_warmup_settings[{index}];
    const float target = runtime.intermediate_target();
    low_load = 1234.0f;
    callback(saved);
    assert(low_load == 1234.0f);
    assert(runtime.active() && runtime.intermediate_target() == target);
    assert(runtime.session_elapsed_s(in.now_ms) == 60);
    in.now_ms += 60000;
    runtime.update(in, {{}});
    assert(runtime.active() && runtime.session_elapsed_s(in.now_ms) == 120);
    callback(saved);
    assert(runtime.active());
    callback(saved + 0.1f);
    assert({index} == 1 ? std::isnan(low_load) : low_load == 1234.0f);
    assert(oq_warmup_settings[{index}] == saved + 0.1f);
    assert(!runtime.active() && runtime.status() == oq_warmup::Status::SETTINGS_CHANGED);
    runtime.update(in, {{}});
    assert(!runtime.active()); // Unchanged thermostat goal never restarts warmup.
    oq_warmup_settings[{index}] = saved;
    in = start();
    oq_warmup_settings_ready = false;
    low_load = 1234.0f;
    callback(saved + 0.1f);
    assert(low_load == 1234.0f);
    assert(oq_warmup_settings[{index}] == saved && runtime.active());
    oq_warmup_settings_ready = true;
  }}
"""
        max_hours_match = re.search(
            r"    id: oq_warmup_max_hours\n.*?    on_value:\n      - lambda: \|-\n(.*?)(?=\n\n|\Z)",
            yaml,
            re.S,
        )
        self.assertIsNotNone(max_hours_match)
        max_hours_callback = textwrap.dedent(max_hours_match.group(1))
        source += f"""
  {{
    auto callback = [&](float x) {{
{max_hours_callback}
    }};
    auto in = start();
    const uint32_t started = in.now_ms - 60000UL;
    oq_warmup::Settings settings;
    in.now_ms = started + 59UL * 60000UL;
    runtime.update(in, settings);
    assert(runtime.active() && runtime.session_elapsed_s(in.now_ms) == 3540U);
    callback(1.0f);
    assert(oq_warmup_settings[5] == 1.0f && runtime.active());
    assert(runtime.session_elapsed_s(in.now_ms) == 3540U);
    in.now_ms = started + 3600000UL - 1UL;
    settings.max_hours = oq_warmup_settings[5];
    runtime.update(in, settings);
    assert(runtime.active());
    in.now_ms = started + 3600000UL;
    runtime.update(in, settings);
    assert(!runtime.active() && runtime.status() == oq_warmup::Status::TIME_LIMIT);

    for (float invalid : {{0.0f, 1.5f, 24.1f, NAN}}) {{
      in = start();
      oq_warmup_settings[5] = 8.0f;
      callback(invalid);
      assert(oq_warmup_settings[5] == 8.0f && oq_warmup_max_hours.published == 8.0f);
      assert(runtime.active() && runtime.session_elapsed_s(in.now_ms) == 60U);
    }}
    in = start();
    for (float valid : {{1.0f, 8.0f, 24.0f}}) {{
      oq_warmup_settings[5] = valid == 1.0f ? 8.0f : valid - 1.0f;
      callback(valid);
      assert(oq_warmup_settings[5] == valid && runtime.active());
      assert(runtime.session_elapsed_s(in.now_ms) == 60U);
    }}
  }}
"""
        source += "}\n"
        with tempfile.TemporaryDirectory(prefix="openquatt-warmup-settings-") as directory:
            cpp = pathlib.Path(directory) / "callbacks.cpp"
            binary = pathlib.Path(directory) / "callbacks"
            cpp.write_text(source)
            run_process(
                [*compiler_command(), f"-I{ROOT}", str(cpp), "-o", str(binary)],
                check=True, capture_output=True, text=True, timeout=COMPILE_TIMEOUT_SECONDS,
            )
            run_process([str(binary)], check=True, capture_output=True, text=True, timeout=RUN_TIMEOUT_SECONDS)


if __name__ == "__main__":
    unittest.main()
