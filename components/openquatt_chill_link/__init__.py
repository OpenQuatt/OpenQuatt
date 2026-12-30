import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, button, select, sensor, socket, switch, text, text_sensor
from esphome.const import (
    CONF_ID,
    CONF_PORT,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_CONFIG,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
    UNIT_PERCENT,
)

# Transport for the Chill coordination: carries the abstract command/status contract
# (includes/control/oq_chill_link_logic.h) over UDP on the local network. The socket
# is only open while Chill support is switched on.
DEPENDENCIES = ["network"]
AUTO_LOAD = ["binary_sensor", "button", "select", "sensor", "socket", "switch", "text", "text_sensor"]

MAX_SLOTS = 4  # oq_chill_link::kMaxSlots

ns = cg.esphome_ns.namespace("openquatt_chill_link")
OpenQuattChillLink = ns.class_("OpenQuattChillLink", cg.Component)
# Write-only: stores the derived link key in flash and always reports an empty value.
ChillPairingCodeText = ns.class_("ChillPairingCodeText", text.Text)
ChillUsageSwitch = ns.class_("ChillUsageSwitch", switch.Switch)
ChillClearLinkedIdButton = ns.class_("ChillClearLinkedIdButton", button.Button)

CONF_SUPPORT_SWITCH = "support_switch"
CONF_DISCOVERED = "discovered"
CONF_SLOTS = "slots"
SLOT_INPUTS = ("peer_id", "command_mode", "command_setpoint")
SLOT_BINARY_OUTPUTS = ("link", "flow", "fault", "running")


def validate_usage_slot(config):
    keys = (
        "usage_statistics",
        "usage_statistics_confirmed",
        "clear_linked_installation_id",
        "linked_installation_id_cleared",
        "linked_installation_id_synchronized",
    )
    if any(key in config for key in keys) and not all(key in config for key in keys):
        raise cv.Invalid("all Chill usage statistics entities must be configured together")
    return config


SLOT_SCHEMA = cv.All(cv.Schema(
    {
        cv.Required("peer_id"): cv.use_id(text.Text),
        cv.Required("pairing_code"): text.text_schema(
            ChillPairingCodeText, mode="PASSWORD", entity_category=ENTITY_CATEGORY_CONFIG
        ),
        cv.Required("command_mode"): cv.use_id(sensor.Sensor),
        cv.Required("command_setpoint"): cv.use_id(sensor.Sensor),
        cv.Required("link"): binary_sensor.binary_sensor_schema(),
        cv.Required("flow"): binary_sensor.binary_sensor_schema(),
        cv.Required("fault"): binary_sensor.binary_sensor_schema(),
        # Compressor on: the unit is moving heat into (cooling) or out of (heating) the loop.
        cv.Required("running"): binary_sensor.binary_sensor_schema(),
        cv.Required("water_out"): sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Required("reported_mode"): sensor.sensor_schema(accuracy_decimals=0),
        cv.Required("link_state"): text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        # Condensate water tank: unknown / ok / half / full / missing.
        cv.Required("water_tank"): text_sensor.text_sensor_schema(icon="mdi:cup-water"),
        # Loop water entering the unit, from its telemetry (guards the heating water limit).
        cv.Optional("water_in"): sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # Room air at the unit, from its telemetry (for Home Assistant, Homey and the like).
        cv.Optional("room"): sensor.sensor_schema(
            unit_of_measurement=UNIT_CELSIUS,
            accuracy_decimals=1,
            device_class=DEVICE_CLASS_TEMPERATURE,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        cv.Optional("humidity"): sensor.sensor_schema(
            unit_of_measurement=UNIT_PERCENT,
            accuracy_decimals=0,
            device_class=DEVICE_CLASS_HUMIDITY,
            state_class=STATE_CLASS_MEASUREMENT,
        ),
        # Fan preset sent with every enabled command (options laag / normaal / hoog).
        cv.Optional("fan_mode"): cv.use_id(select.Select),
        # Display telemetry as one compact JSON text (oq_chill_link::telemetry_json).
        cv.Optional("telemetry"): text_sensor.text_sensor_schema(
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:thermometer-lines"
        ),
        # Water-side flow test request (commissioning); turns itself off with the result.
        cv.Optional("flow_test"): cv.use_id(switch.Switch),
        # Purge request while OpenQuatt's pump circulates (options uit / klep dicht / klep open).
        cv.Optional("purge"): cv.use_id(select.Select),
        # Startup sound (an oq_chill_link::kStartupSounds key) for a controller that takes it.
        cv.Optional("startup_sound"): cv.use_id(select.Select),
        cv.Optional("usage_statistics"): switch.switch_schema(ChillUsageSwitch),
        cv.Optional("usage_statistics_confirmed"): binary_sensor.binary_sensor_schema(),
        cv.Optional("clear_linked_installation_id"): button.button_schema(ChillClearLinkedIdButton),
        cv.Optional("linked_installation_id_cleared"): binary_sensor.binary_sensor_schema(),
        cv.Optional("linked_installation_id_synchronized"): binary_sensor.binary_sensor_schema(),
    }
), validate_usage_slot)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenQuattChillLink),
            cv.Optional(CONF_PORT, default=18530): cv.port,
            cv.Required(CONF_SUPPORT_SWITCH): cv.use_id(switch.Switch),
            cv.Optional("usage_switch"): cv.use_id(switch.Switch),
            cv.Optional("installation_id_sensor"): cv.use_id(text_sensor.TextSensor),
            cv.Required(CONF_DISCOVERED): text_sensor.text_sensor_schema(entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
            cv.Required(CONF_SLOTS): cv.All(cv.ensure_list(SLOT_SCHEMA), cv.Length(min=1, max=MAX_SLOTS)),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    socket.consume_sockets(1, "openquatt_chill_link", socket.SocketType.UDP),
)


async def to_code(config):
    cg.add_define("USE_OPENQUATT_CHILL_LINK")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_support_switch(await cg.get_variable(config[CONF_SUPPORT_SWITCH])))
    if "usage_switch" in config:
        cg.add(var.set_usage_switch(await cg.get_variable(config["usage_switch"])))
    if "installation_id_sensor" in config:
        cg.add(var.set_installation_id_sensor(await cg.get_variable(config["installation_id_sensor"])))
    cg.add(var.set_discovered_sensor(await text_sensor.new_text_sensor(config[CONF_DISCOVERED])))
    cg.add(var.set_slot_count(len(config[CONF_SLOTS])))
    for index, slot in enumerate(config[CONF_SLOTS]):
        peer_id, command_mode, command_setpoint = [await cg.get_variable(slot[key]) for key in SLOT_INPUTS]
        pairing_code = await text.new_text(slot["pairing_code"], min_length=0, max_length=32)
        cg.add(var.set_slot_inputs(index, peer_id, pairing_code, command_mode, command_setpoint))
        binaries = [await binary_sensor.new_binary_sensor(slot[key]) for key in SLOT_BINARY_OUTPUTS]
        water_out = await sensor.new_sensor(slot["water_out"])
        reported_mode = await sensor.new_sensor(slot["reported_mode"])
        link_state = await text_sensor.new_text_sensor(slot["link_state"])
        water_tank = await text_sensor.new_text_sensor(slot["water_tank"])
        cg.add(var.set_slot_outputs(index, *binaries, water_out, reported_mode, link_state, water_tank))
        if "water_in" in slot:
            cg.add(var.set_slot_water_in(index, await sensor.new_sensor(slot["water_in"])))
        if "room" in slot:
            cg.add(var.set_slot_room(index, await sensor.new_sensor(slot["room"])))
        if "humidity" in slot:
            cg.add(var.set_slot_humidity(index, await sensor.new_sensor(slot["humidity"])))
        if "fan_mode" in slot:
            cg.add(var.set_slot_fan_mode(index, await cg.get_variable(slot["fan_mode"])))
        if "telemetry" in slot:
            cg.add(var.set_slot_telemetry(index, await text_sensor.new_text_sensor(slot["telemetry"])))
        if "flow_test" in slot:
            cg.add(var.set_slot_flow_test(index, await cg.get_variable(slot["flow_test"])))
        if "purge" in slot:
            cg.add(var.set_slot_purge(index, await cg.get_variable(slot["purge"])))
        if "startup_sound" in slot:
            cg.add(var.set_slot_startup_sound(index, await cg.get_variable(slot["startup_sound"])))
        if "usage_statistics" in slot:
            usage = await switch.new_switch(slot["usage_statistics"])
            confirmed = await binary_sensor.new_binary_sensor(slot["usage_statistics_confirmed"])
            clear = await button.new_button(slot["clear_linked_installation_id"])
            cleared = await binary_sensor.new_binary_sensor(slot["linked_installation_id_cleared"])
            synchronized = await binary_sensor.new_binary_sensor(slot["linked_installation_id_synchronized"])
            cg.add(var.set_slot_usage(index, usage, confirmed, clear, cleared, synchronized))
