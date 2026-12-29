"""Configure the OpenQuatt application sources for the Xtensa toolchain."""

import esphome.config_validation as cv
from esphome.components import esp32
from esphome.components.esp32.const import VARIANT_ESP32S3
from esphome.const import Framework

DEPENDENCIES = ["esp32"]
CONFIG_SCHEMA = cv.All(
    cv.Schema({}),
    esp32.only_on_variant(supported=[VARIANT_ESP32S3]),
    cv.only_with_framework(Framework.ESP_IDF),
)


async def to_code(config):
    # The generated lambdas share one large translation unit. Separate literal
    # pools can exceed the L32R range as unrelated lambdas are added.
    esp32.add_src_cmake(
        'set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"\n'
        "    PROPERTIES\n"
        "      COMPILE_OPTIONS -mtext-section-literals\n"
        "      SKIP_PRECOMPILE_HEADERS ON)"
    )
    # IDF 6 / picolibc lacks ::isfinite in C++. Keep the import local to
    # OpenQuatt sources and generated lambdas, outside the shared PCH.
    esp32.add_src_cmake(
        'set(oq_sources ${app_sources})\n'
        'list(FILTER oq_sources INCLUDE REGEX "/(main[.]cpp|includes/.*[.]cpp|esphome/components/openquatt_[^/]+/.*[.]cpp)$")\n'
        'set_property(SOURCE ${oq_sources} APPEND PROPERTY COMPILE_OPTIONS '
        '"-include${CMAKE_CURRENT_SOURCE_DIR}/esphome/components/openquatt_xtensa_literals/oq_math_compat.h")'
    )
