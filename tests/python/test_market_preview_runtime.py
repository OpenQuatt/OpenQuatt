"""Run the real tariff worker and both publication paths with offline TLS fixtures."""

from pathlib import Path
import tempfile
import unittest

from tests.python.test_weather_transport_runtime import PLATFORM_HEADERS
from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command
from tests.support.process import run_process


ROOT = Path(__file__).resolve().parents[2]


class MarketPreviewRuntimeTest(unittest.TestCase):
    def test_preview_uses_the_shared_slot_but_cannot_supply_a_contract_price(self):
        with tempfile.TemporaryDirectory(prefix="oq-market-preview-") as directory:
            temporary = Path(directory)
            for header in PLATFORM_HEADERS:
                path = temporary / header
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('#pragma once\n#include "weather_transport_stubs.h"\n')

            for name in ("OpenQuattWeatherHttp.h", "WeatherForecastJson.h", "WeatherHttpsSlot.h"):
                path = temporary / "esphome/components/openquatt_weather" / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(f'#pragma once\n#include "components/openquatt_weather/{name}"\n')

            for name in (
                "OpenQuattHttpStatus.h",
                "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h",
                "esphome/components/web_server_base/web_server_base.h",
            ):
                path = temporary / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('#pragma once\n#include "weather_endpoint_stubs.h"\n')

            binary = temporary / "market-preview"
            compile_result = run_process(
                compiler_command(
                    "-I", str(temporary), "-I", str(ROOT / "tests/fixtures/weather"),
                    "-I", str(ROOT), "-I", str(ROOT / "components/openquatt_common"),
                    str(ROOT / "tests/fixtures/electricity/market_preview_runtime.cpp"), "-o", str(binary),
                ),
                capture_output=True, text=True, timeout=COMPILE_TIMEOUT_SECONDS,
            )
            self.assertEqual(compile_result.returncode, 0, compile_result.stderr)
            tested = run_process([str(binary)], capture_output=True, text=True, timeout=RUN_TIMEOUT_SECONDS)
            self.assertEqual(tested.returncode, 0, tested.stdout + tested.stderr)
