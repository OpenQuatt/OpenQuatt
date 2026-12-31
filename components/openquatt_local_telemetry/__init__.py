import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, globals as globals_comp, number, sensor, socket, switch
from esphome.const import CONF_ID, CONF_PORT

DEPENDENCIES = ["network"]
AUTO_LOAD = ["binary_sensor", "number", "sensor", "socket", "switch"]

ns = cg.esphome_ns.namespace("openquatt_local_telemetry")
OpenQuattLocalTelemetry = ns.class_("OpenQuattLocalTelemetry", cg.Component)

CONF_ENABLE_SWITCH = "enable_switch"
CONF_INTERVAL_MS = "interval_ms"
CONF_HP1 = "hp1"
CONF_HP2 = "hp2"
CONF_SUPPLY_TEMP_OUT = "supply_temp_out"
CONF_SUPPLY_VALID_OUT = "supply_valid_out"
CONF_ROOM_TEMP_OUT = "room_temp_out"
CONF_ROOM_SETPOINT_OUT = "room_setpoint_out"
CONF_HEATING_ENABLE_OUT = "heating_enable_out"
CONF_FLOW_OUT = "flow_out"
CONF_FLOW_OUT = "flow_out"

UNIT_SCHEMA = cv.Schema(
    {
        cv.Required("online"): cv.use_id(globals_comp.GlobalsComponent),
        cv.Required("working_mode"): cv.use_id(sensor.Sensor),
        cv.Required("ac_voltage"): cv.use_id(sensor.Sensor),
        cv.Required("ac_current"): cv.use_id(sensor.Sensor),
        cv.Required("comp_freq_demand"): cv.use_id(sensor.Sensor),
        cv.Required("comp_freq"): cv.use_id(sensor.Sensor),
        cv.Required("fan_speed_max"): cv.use_id(sensor.Sensor),
        cv.Required("fan_speed"): cv.use_id(sensor.Sensor),
        cv.Required("eev_steps"): cv.use_id(sensor.Sensor),
        cv.Required("bottom_plate_heater"): cv.use_id(binary_sensor.BinarySensor),
        cv.Required("crankcase_heater"): cv.use_id(binary_sensor.BinarySensor),
        cv.Required("four_way_valve"): cv.use_id(binary_sensor.BinarySensor),
        cv.Required("pump_relay"): cv.use_id(binary_sensor.BinarySensor),
        cv.Required("defrost"): cv.use_id(binary_sensor.BinarySensor),
        cv.Required("outside_temp"): cv.use_id(sensor.Sensor),
        cv.Required("evap_coil_temp"): cv.use_id(sensor.Sensor),
        cv.Required("gas_discharge_temp"): cv.use_id(sensor.Sensor),
        cv.Required("gas_return_temp"): cv.use_id(sensor.Sensor),
        cv.Required("evap_pressure"): cv.use_id(sensor.Sensor),
        cv.Required("cond_pressure"): cv.use_id(sensor.Sensor),
        cv.Required("condensing_temp"): cv.use_id(sensor.Sensor),
        cv.Required("evaporating_temp"): cv.use_id(sensor.Sensor),
        cv.Required("water_in_temp"): cv.use_id(sensor.Sensor),
        cv.Required("water_out_temp"): cv.use_id(sensor.Sensor),
        cv.Required("inner_coil_temp"): cv.use_id(sensor.Sensor),
        cv.Required("pump_power"): cv.use_id(sensor.Sensor),
        cv.Required("flow"): cv.use_id(sensor.Sensor),
    }
)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(OpenQuattLocalTelemetry),
            cv.Optional(CONF_PORT, default=18531): cv.port,
            cv.Optional(CONF_INTERVAL_MS, default=2000): cv.positive_int,
            cv.Required(CONF_ENABLE_SWITCH): cv.use_id(switch.Switch),
            cv.Required(CONF_HP1): UNIT_SCHEMA,
            cv.Optional(CONF_HP2): UNIT_SCHEMA,
            cv.Optional(CONF_SUPPLY_TEMP_OUT): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_SUPPLY_VALID_OUT): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_ROOM_TEMP_OUT): cv.use_id(number.Number),
            cv.Optional(CONF_ROOM_SETPOINT_OUT): cv.use_id(number.Number),
            cv.Optional(CONF_HEATING_ENABLE_OUT): cv.use_id(switch.Switch),
            cv.Optional(CONF_FLOW_OUT): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_FLOW_OUT): cv.use_id(sensor.Sensor),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    socket.consume_sockets(1, "openquatt_local_telemetry", socket.SocketType.UDP),
)


async def _bind_unit(var, idx, cfg):
    keys = [
        "online", "working_mode", "ac_voltage", "ac_current", "comp_freq_demand",
        "comp_freq", "fan_speed_max", "fan_speed", "eev_steps", "bottom_plate_heater",
        "crankcase_heater", "four_way_valve", "pump_relay", "defrost", "outside_temp",
        "evap_coil_temp", "gas_discharge_temp", "gas_return_temp", "evap_pressure",
        "cond_pressure", "condensing_temp", "evaporating_temp", "water_in_temp",
        "water_out_temp", "inner_coil_temp", "pump_power", "flow",
    ]
    objs = [await cg.get_variable(cfg[k]) for k in keys]
    cg.add(var.set_unit(idx, *objs))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_port(config[CONF_PORT]))
    cg.add(var.set_interval_ms(config[CONF_INTERVAL_MS]))
    cg.add(var.set_enable_switch(await cg.get_variable(config[CONF_ENABLE_SWITCH])))
    await _bind_unit(var, 0, config[CONF_HP1])
    if CONF_HP2 in config:
        await _bind_unit(var, 1, config[CONF_HP2])
    if CONF_SUPPLY_TEMP_OUT in config and CONF_SUPPLY_VALID_OUT in config:
        cg.add(
            var.set_supply_outputs(
                await cg.get_variable(config[CONF_SUPPLY_TEMP_OUT]),
                await cg.get_variable(config[CONF_SUPPLY_VALID_OUT]),
            )
        )
    if CONF_ROOM_TEMP_OUT in config and CONF_ROOM_SETPOINT_OUT in config and CONF_HEATING_ENABLE_OUT in config:
        cg.add(
            var.set_thermostat_outputs(
                await cg.get_variable(config[CONF_ROOM_TEMP_OUT]),
                await cg.get_variable(config[CONF_ROOM_SETPOINT_OUT]),
                await cg.get_variable(config[CONF_HEATING_ENABLE_OUT]),
            )
        )
    if CONF_FLOW_OUT in config:
        cg.add(var.set_flow_output(await cg.get_variable(config[CONF_FLOW_OUT])))
    if CONF_FLOW_OUT in config:
        cg.add(var.set_flow_output(await cg.get_variable(config[CONF_FLOW_OUT])))
