import asyncio
from hashlib import sha256
from importlib import resources, util
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]
SPEC = util.spec_from_file_location(
    "oq_hil_teardown", ROOT / "scripts/hil/components/oq_hil_teardown/__init__.py"
)
MODULE = util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class HilTeardownTest(unittest.TestCase):
    def setUp(self):
        self.upstream = resources.files("esphome.core").joinpath("application.cpp").read_bytes()

    def test_patch_matches_pinned_source_and_is_idempotent(self):
        patched = MODULE._transform(self.upstream)
        self.assertIn(b"std::bitset<ESPHOME_COMPONENT_COUNT> pending;", patched)
        self.assertEqual(sha256(patched).hexdigest(), MODULE._PATCHED_SHA)
        self.assertEqual(MODULE._transform(patched), patched)
        with self.assertRaisesRegex(RuntimeError, "unexpected ESPHome"):
            MODULE._transform(self.upstream + b"\n")

    def test_hardlinked_original_stays_untouched(self):
        with TemporaryDirectory() as work:
            folder = Path(work)
            original = folder / "application.cpp"
            original.write_bytes(self.upstream)
            generated = folder / "src/esphome/core/application.cpp"
            generated.parent.mkdir(parents=True)
            generated.hardlink_to(original)
            core = SimpleNamespace(build_path=work, relative_src_path=lambda *parts: generated)
            with patch.object(MODULE, "CORE", core):
                MODULE._patch_generated_source()
            self.assertEqual(original.read_bytes(), self.upstream)
            self.assertEqual(generated.read_bytes(), MODULE._transform(self.upstream))

    def test_no_production_identity_or_shared_build_directory(self):
        core = SimpleNamespace(
            name="openquatt",
            config={"esphome": {"project": {"name": "openquatt.test"}}},
            build_path="q_duo_hil",
        )
        with patch.object(MODULE, "CORE", core):
            with self.assertRaisesRegex(RuntimeError, "dedicated"):
                asyncio.run(MODULE.to_code({}))
            core.name = "openquatt-test"
            core.build_path = "q_duo"
            with self.assertRaisesRegex(RuntimeError, "separate _hil"):
                asyncio.run(MODULE.to_code({}))
            core.build_path = "q_duo_hil"
            with patch.object(MODULE, "__version__", "2026.12.0"):
                with self.assertRaisesRegex(RuntimeError, "only supports"):
                    asyncio.run(MODULE.to_code({}))
