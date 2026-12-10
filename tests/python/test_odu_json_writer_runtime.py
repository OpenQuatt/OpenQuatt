from pathlib import Path
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "tests/fixtures/odu_json_writer"
HEADER = ROOT / "components/openquatt_common/OpenQuattChunkedJsonWriter.h"
SETTINGS_CPP = ROOT / "components/openquatt_odu_settings/OpenQuattOduSettings.cpp"
RUNTIME_CPP = ROOT / "components/openquatt_odu_runtime_frequency/OpenQuattOduRuntimeFrequency.cpp"
EEPROM_CPP = ROOT / "components/openquatt_odu_eeprom_dump/OpenQuattOduEepromDump.cpp"


class OduJsonWriterRuntimeTest(unittest.TestCase):
    def test_golden_output_chunks_failures_and_numeric_boundaries(self):
        with tempfile.TemporaryDirectory(prefix="openquatt-odu-json-writer-") as directory:
            binary = Path(directory) / "odu-json-writer"
            command = compiler_command("-Wno-unused-parameter")
            command.extend([
                "-std=c++20",
                "-I", str(FIXTURES),
                "-I", str(ROOT),
                "-I", str(ROOT / "components/openquatt_common"),
                "-I", str(ROOT / "openquatt"),
                str(FIXTURES / "odu_json_writer.cpp"),
                str(SETTINGS_CPP),
                str(RUNTIME_CPP),
                str(EEPROM_CPP),
                "-o", str(binary),
            ])
            result = run_process(command, capture_output=True, text=True, timeout=COMPILE_TIMEOUT_SECONDS)
            self.assertEqual(result.returncode, 0, result.stderr)
            run_process([str(binary)], check=True, timeout=15)

    def test_golden_fixture_calls_real_write_status_without_copied_serializers(self):
        fixture = (FIXTURES / "odu_json_writer.cpp").read_text()
        self.assertIn('#include "components/openquatt_odu_settings/OpenQuattOduSettings.h"', fixture)
        self.assertIn('#include "components/openquatt_odu_runtime_frequency/OpenQuattOduRuntimeFrequency.h"', fixture)
        self.assertIn("settings.write_status(&request);", fixture)
        self.assertEqual(fixture.count(".write_status(&"), 5)
        self.assertEqual(fixture.count(".write_download(&"), 3)
        self.assertNotIn("Mirrors OpenQuattOduSettings::write_status", fixture)
        self.assertNotIn("Mirrors OpenQuattOduRuntimeFrequency::write_status", fixture)
        self.assertNotIn("void write_frequency_values", fixture)
        self.assertNotIn("void write_settings_row", fixture)

    def test_components_use_the_shared_writer_with_explicit_newline_policy(self):
        header = HEADER.read_text()
        self.assertIn("template <size_t BufferSize = 256U>", header)
        self.assertIn("static constexpr size_t BUFFER_SIZE = BufferSize;", header)
        self.assertIn("enum class JsonStringEscape", header)
        self.assertIn("OMIT_CONTROLS", header)
        self.assertIn("ESCAPE_NEWLINE", header)
        self.assertIn("FULL", header)
        self.assertIn("write_uint64", header)
        self.assertIn("write_hex16", header)
        self.assertNotIn("JsonNewline", header)

        settings = SETTINGS_CPP.read_text()
        self.assertIn('#include "OpenQuattChunkedJsonWriter.h"', settings)
        self.assertNotIn("class ChunkedJsonWriter", settings)
        self.assertIn("openquatt_common::ChunkedJsonWriter writer(req);", settings)
        self.assertEqual(settings.count("openquatt_common::JsonStringEscape::OMIT_CONTROLS"), 2)
        self.assertNotIn("JsonStringEscape::ESCAPE_NEWLINE", settings)
        self.assertNotIn("JsonStringEscape::FULL", settings)
        self.assertNotIn("JsonNewline", settings)

        runtime = RUNTIME_CPP.read_text()
        self.assertIn('#include "OpenQuattChunkedJsonWriter.h"', runtime)
        self.assertNotIn("class ChunkedJsonWriter", runtime)
        self.assertIn("openquatt_common::ChunkedJsonWriter writer(req);", runtime)
        self.assertEqual(runtime.count("openquatt_common::JsonStringEscape::ESCAPE_NEWLINE"), 2)
        self.assertNotIn("JsonStringEscape::OMIT_CONTROLS", runtime)
        self.assertNotIn("JsonStringEscape::FULL", runtime)
        self.assertNotIn("JsonNewline", runtime)

    def test_eeprom_uses_the_shared_512_writer_and_keeps_download_contract(self):
        eeprom = EEPROM_CPP.read_text()
        self.assertIn('#include "OpenQuattChunkedJsonWriter.h"', eeprom)
        self.assertNotIn("class ChunkedJsonWriter", eeprom)
        self.assertEqual(eeprom.count("openquatt_common::ChunkedJsonWriter<512> writer(req);"), 2)
        self.assertEqual(eeprom.count("openquatt_common::JsonStringEscape::FULL"), 10)
        self.assertIn("/openquatt/odu-eeprom/hp%u/status", eeprom)
        self.assertIn("/openquatt/odu-eeprom/hp%u/download", eeprom)
        self.assertIn('attachment; filename=\\"openquatt-odu-eeprom-hp%u.json\\"', eeprom)
        self.assertIn('httpd_resp_set_hdr(req, "Content-Disposition", disposition);', eeprom)
        self.assertIn("this->parent_->begin_download()", eeprom)
        self.assertIn("this->parent_->write_download(req);", eeprom)
        self.assertIn("this->parent_->end_download();", eeprom)

    def test_status_routes_and_shared_header_wiring_are_unchanged(self):
        settings = SETTINGS_CPP.read_text()
        runtime = RUNTIME_CPP.read_text()
        self.assertIn("/openquatt/odu-settings/hp%u/status", settings)
        self.assertIn("/openquatt/odu-runtime/hp%u/status", runtime)
        for source in (settings, runtime):
            self.assertIn('httpd_resp_set_status(req, HTTPD_200);', source)
            self.assertIn('httpd_resp_set_type(req, "application/json; charset=utf-8");', source)
            self.assertIn('httpd_resp_set_hdr(req, "Cache-Control", "no-store");', source)

        substitutions = (ROOT / "openquatt/oq_substitutions_common.yaml").read_text()
        self.assertIn(
            'oq_component_chunked_json_writer_header: "${components_root}/openquatt_common/OpenQuattChunkedJsonWriter.h"',
            substitutions,
        )
        self.assertIn("${oq_component_chunked_json_writer_header}", (ROOT / "openquatt/base/common.yaml").read_text())


if __name__ == "__main__":
    unittest.main()
