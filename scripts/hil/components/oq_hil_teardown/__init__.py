"""Temporary, HIL-only ESPHome shutdown stack fix. Remove on upstream upgrade."""

from functools import wraps
from hashlib import sha256
import logging
from pathlib import Path
from tempfile import NamedTemporaryFile

from esphome import writer
import esphome.config_validation as cv
from esphome.components import esp32
from esphome.components.esp32.const import VARIANT_ESP32S3
from esphome.const import Framework, __version__
from esphome.core import CORE

DEPENDENCIES = ["esp32"]
CONFIG_SCHEMA = cv.All(
    cv.Schema({}),
    esp32.only_on_variant(supported=[VARIANT_ESP32S3]),
    cv.only_with_framework(Framework.ESP_IDF),
)

_LOGGER = logging.getLogger(__name__)
_VERSION = "2026.11.1"
_ORIGINAL_SHA = "2f1c5e83b60900075f736a8669d1ab338e0f35e84533d55ac712d53981d90636"
_PATCHED_SHA = "1aa7e52fb61fcbb2750cc5c125df955eea3bc183f9693412d9849024533cf62c"
_ENABLED_KEY = "oq_hil_teardown_enabled"
_HOOK_MARKER = "_oq_hil_teardown"

_TEARDOWN = b"""\
void Application::teardown_components(uint32_t timeout_ms) {
  const uint32_t start_time = MillisInternal::get();
  const size_t num_components = this->components_.size();

  // Component order is fixed after setup. Track pending indices, not a second
  // array of pointers on the loop stack while component callbacks run.
  std::bitset<ESPHOME_COMPONENT_COUNT> pending;
  pending.set();

  uint32_t now = start_time;
  size_t pending_count = num_components;
  while (pending_count > 0 && (now - start_time) < timeout_ms) {
    this->feed_wdt_with_time(now);

    // Keep reverse setup order on every pass; never revisit a completed component.
    for (size_t next = num_components; next > 0; --next) {
      const size_t i = next - 1;
      if (pending[i] && this->components_[i]->teardown()) {
        pending[i] = false;
        --pending_count;
      }
    }

    if (pending_count > 0) {
      esphome::internal::wakeable_delay(1);
    }
    now = MillisInternal::get();
  }

  if (pending_count > 0) {
    for (size_t next = num_components; next > 0; --next) {
      const size_t i = next - 1;
      if (pending[i]) {
        ESP_LOGW(TAG, "%s did not complete teardown within %" PRIu32 " ms",
                 LOG_STR_ARG(this->components_[i]->get_component_log_str()), timeout_ms);
      }
    }
  }
}
"""


def _transform(source: bytes) -> bytes:
    digest = sha256(source).hexdigest()
    if digest == _PATCHED_SHA:
        return source
    if digest != _ORIGINAL_SHA:
        raise RuntimeError("HIL teardown patch: unexpected ESPHome application.cpp source")
    start = source.index(b"void Application::teardown_components(")
    end = source.index(b"\nvoid Application::add_looping_components_by_state_(", start)
    patched = source[:start] + _TEARDOWN + source[end:]
    patched = patched.replace(b"#include <algorithm>\n", b"#include <algorithm>\n#include <bitset>\n", 1)
    if sha256(patched).hexdigest() != _PATCHED_SHA:
        raise RuntimeError("HIL teardown patch: unexpected result")
    return patched


def _patch_generated_source() -> None:
    src = CORE.relative_src_path("esphome", "core", "application.cpp")
    if src.is_symlink() or not src.resolve().is_relative_to(Path(CORE.build_path).resolve() / "src"):
        raise RuntimeError("HIL teardown patch: refusing to modify a file outside generated sources")
    source = src.read_bytes()
    patched = _transform(source)
    if patched == source:
        return
    temporary_path = None
    try:
        # ESPHome may hard-link sources; replace the generated file, never write through it.
        with NamedTemporaryFile(dir=src.parent, delete=False) as temporary:
            temporary_path = Path(temporary.name)
            temporary.write(patched)
        temporary_path.replace(src)
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)
    _LOGGER.info("OpenQuatt HIL: ESPHome shutdown stack patch active")


async def to_code(config):
    project = CORE.config["esphome"].get("project", {})
    if CORE.name != "openquatt-test" or project.get("name") != "openquatt.test":
        raise RuntimeError("HIL teardown patch requires the dedicated OpenQuatt test controller")
    if not Path(CORE.build_path).name.endswith("_hil"):
        raise RuntimeError("HIL teardown patch requires a separate _hil build directory")
    if __version__ != _VERSION:
        raise RuntimeError(f"HIL teardown patch only supports ESPHome {_VERSION}; review or remove it")
    CORE.data[_ENABLED_KEY] = True
    if getattr(writer.copy_src_tree, _HOOK_MARKER, False):
        return
    original = writer.copy_src_tree

    @wraps(original)
    def copy_src_tree(*args, **kwargs):
        result = original(*args, **kwargs)
        if CORE.data.get(_ENABLED_KEY, False):
            _patch_generated_source()
        return result

    setattr(copy_src_tree, _HOOK_MARKER, True)
    writer.copy_src_tree = copy_src_tree
