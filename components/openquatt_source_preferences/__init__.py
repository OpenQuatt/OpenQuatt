from esphome import automation
from esphome.const import CONF_TRIGGER_ID
from esphome.core.config import StartupCallback
import esphome.config_validation as cv

MULTI_CONF = True
CONFIG_SCHEMA = automation.validate_automation(
    {cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(StartupCallback)}, single=True
)


async def to_code(config):
    # The selects initialize at hardware priority (800). Register a separate
    # callback so package merging cannot delay restoration behind other actions.
    await automation.build_component_automation(config, StartupCallback, 700.0)
