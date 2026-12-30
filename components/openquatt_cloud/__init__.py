import re

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, socket, time
from esphome.components.esp32 import include_builtin_idf_component, require_certificate_bundle
from esphome.components.ota import request_ota_state_listeners
from esphome.const import CONF_ID, CONF_STATE

AUTO_LOAD = ["web_server_base"]
DEPENDENCIES = [
    "esp32",
    "network",
    "psram",
    "time",
    "ota",
    "openquatt_weather",
    "openquatt_web_auth",
    "web_server",
]

CONF_WEB_AUTH = "web_auth"
CONF_CLOCK = "clock"
CONF_PAUSE_SENSOR = "pause_sensor"
CONF_HOST = "host"
CONF_FIRMWARE_VERSION = "firmware_version"
CONF_HARDWARE_PROFILE = "hardware_profile"
CONF_HISTORY = "history"
CONF_INCIDENTS = "incidents"
CONF_LEARNING_STATUS = "learning_status"
CONF_LEARNING = "learning"
CONF_CHILL_COMMAND = "chill_command"

HOSTNAME_RE = re.compile(r"^(?=.{1,64}$)[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*$")


def cloud_host(value):
    value = cv.string_strict(value)
    if not HOSTNAME_RE.match(value):
        raise cv.Invalid("Cloud host must be a plain host name, such as cloud.openquatt.nl")
    return value


ns = cg.esphome_ns.namespace("openquatt_cloud")
OpenQuattCloud = ns.class_("OpenQuattCloud", cg.Component)
StateSnapshot = ns.namespace("policy").struct("StateSnapshot")
HistorySnapshot = ns.namespace("policy").struct("HistorySnapshot")
IncidentList = ns.namespace("policy").struct("IncidentList")
LearningSnapshot = ns.namespace("policy").struct("LearningSnapshot")
ChillCommand = ns.namespace("policy").struct("ChillCommand")
HouseLearningStatus = cg.esphome_ns.namespace("openquatt_house_learning_status").class_(
    "OpenQuattHouseLearningStatus", cg.Component
)
WebAuth = cg.esphome_ns.namespace("openquatt_web_auth").class_("OpenQuattWebAuth", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenQuattCloud),
            cv.Required(CONF_WEB_AUTH): cv.use_id(WebAuth),
            cv.Required(CONF_CLOCK): cv.use_id(time.RealTimeClock),
            cv.Optional(CONF_PAUSE_SENSOR): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_HOST, default="cloud.openquatt.nl"): cloud_host,
            cv.Required(CONF_FIRMWARE_VERSION): cv.string_strict,
            cv.Required(CONF_HARDWARE_PROFILE): cv.string_strict,
            # Fills `s` with the values of one `state` message and returns true; runs on the main
            # loop at every check-in.
            cv.Optional(CONF_STATE): cv.returning_lambda,
            # Fills the hours and power of a history window (`history`); returns false when busy.
            cv.Optional(CONF_HISTORY): cv.returning_lambda,
            # Fills the current incidents; returns false while they are unknown. Main loop, once a second.
            cv.Optional(CONF_INCIDENTS): cv.returning_lambda,
            # The passive house learning whose status and export go to POST /api/v1/device/learning,
            # and a lambda that fills `s` with the switch, the configured house line and the
            # fingerprint. Main loop, at most every 5 s. Both or neither.
            cv.Optional(CONF_LEARNING_STATUS): cv.use_id(HouseLearningStatus),
            cv.Optional(CONF_LEARNING): cv.returning_lambda,
            # Carries out `command` for a Chill (mode, setpoint or both) and returns nullptr, or the
            # reason why it is refused. Main loop, only while the local switch for remote control is on.
            cv.Optional(CONF_CHILL_COMMAND): cv.returning_lambda,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.has_none_or_all_keys(CONF_LEARNING_STATUS, CONF_LEARNING),
    socket.consume_sockets(1, "openquatt_cloud"),
)


async def to_code(config):
    require_certificate_bundle()
    request_ota_state_listeners()
    include_builtin_idf_component("esp-tls")
    include_builtin_idf_component("mbedtls")
    include_builtin_idf_component("nvs_flash")
    include_builtin_idf_component("esp_http_server")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_web_auth(await cg.get_variable(config[CONF_WEB_AUTH])))
    cg.add(var.set_clock(await cg.get_variable(config[CONF_CLOCK])))
    if CONF_PAUSE_SENSOR in config:
        cg.add(var.set_pause_sensor(await cg.get_variable(config[CONF_PAUSE_SENSOR])))
    cg.add(var.set_host(config[CONF_HOST]))
    cg.add(var.set_firmware_version(config[CONF_FIRMWARE_VERSION]))
    cg.add(var.set_hardware_profile(config[CONF_HARDWARE_PROFILE]))
    if CONF_STATE in config:
        provider = await cg.process_lambda(
            config[CONF_STATE], [(StateSnapshot.operator("ref"), "s")], return_type=cg.bool_
        )
        cg.add(var.set_state_provider(provider))
    if CONF_HISTORY in config:
        provider = await cg.process_lambda(
            config[CONF_HISTORY], [(HistorySnapshot.operator("ref"), "history")], return_type=cg.bool_
        )
        cg.add(var.set_history_provider(provider))
    if CONF_INCIDENTS in config:
        provider = await cg.process_lambda(
            config[CONF_INCIDENTS], [(IncidentList.operator("ref"), "incidents")], return_type=cg.bool_
        )
        cg.add(var.set_incidents_provider(provider))
    if CONF_LEARNING_STATUS in config:
        cg.add_define("USE_OPENQUATT_CLOUD_LEARNING")
        cg.add(var.set_learning_source(await cg.get_variable(config[CONF_LEARNING_STATUS])))
        provider = await cg.process_lambda(
            config[CONF_LEARNING], [(LearningSnapshot.operator("ref"), "s")], return_type=cg.bool_
        )
        cg.add(var.set_learning_provider(provider))
    if CONF_CHILL_COMMAND in config:
        handler = await cg.process_lambda(
            config[CONF_CHILL_COMMAND],
            [(ChillCommand.operator("const").operator("ref"), "command")],
            return_type=cg.const_char_ptr,
        )
        cg.add(var.set_chill_command_handler(handler))
