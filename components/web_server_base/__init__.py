import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, __version__
from esphome.core import CORE, coroutine_with_priority
from esphome.coroutine import CoroPriority
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
# The http_request patch below uses the HTTPS slot of openquatt_weather.
DEPENDENCIES = ["network", "openquatt_weather"]


AUTO_LOAD = ["web_server_idf"]


web_server_base_ns = cg.esphome_ns.namespace("web_server_base")
WebServerBase = web_server_base_ns.class_("WebServerBase")

CONF_WEB_SERVER_BASE_ID = "web_server_base_id"
DOMAIN = "web_server_base"


def add_httpd_clients(count: int, consumer: str) -> None:
    from esphome.components import socket

    socket.consume_sockets(count, consumer)({})
    CORE.data[DOMAIN] = get_httpd_client_count() + count


def get_httpd_client_count() -> int:
    return CORE.data.get(DOMAIN, 0)


def _consume_web_server_base_sockets(config: ConfigType) -> ConfigType:
    """Count the listening socket shared by web_server and captive_portal once."""
    from esphome.components import socket

    socket.consume_sockets(1, "web_server_base", socket.SocketType.TCP_LISTEN)(config)
    return config


def _validate_version(config: ConfigType) -> ConfigType:
    if __version__ != "2026.12.1":
        raise cv.Invalid(
            "OpenQuatt web_server_base compatibility override requires ESPHome 2026.12.1; "
            "review the upstream auth changes before updating this override."
        )
    if not CORE.is_esp32:
        raise cv.Invalid("OpenQuatt web_server_base override supports ESP32 targets only")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WebServerBase),
        }
    ),
    _consume_web_server_base_sockets,
    _validate_version,
)


@coroutine_with_priority(CoroPriority.WEB_SERVER_BASE)
async def to_code(config: ConfigType) -> None:
    from esphome import writer

    from .http_request_update_source import install_native_stream_patch, install_update_source_patch

    install_native_stream_patch(CORE, writer)
    if "update/http_request" in CORE.loaded_platforms:
        install_update_source_patch(CORE, writer)
        if "wifi" in CORE.config:
            from esphome.components import wifi

            wifi.enable_runtime_roaming_suppression()
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(cg.RawExpression(f"{web_server_base_ns}::global_web_server_base = {var}"))

    # Count for StaticVector in web_server_idf; matches the header added in init().
    cg.add_define("WEB_SERVER_DEFAULT_HEADERS_COUNT", 1)
