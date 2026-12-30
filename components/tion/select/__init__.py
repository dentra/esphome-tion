import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select
from esphome.const import (
    CONF_ENTITY_CATEGORY,
    CONF_ICON,
    CONF_RESTORE_VALUE,
    ENTITY_CATEGORY_CONFIG,
)

from .. import cgp, new_pc, tion_ns

TionSelect = tion_ns.class_("TionSelect", select.Select, cg.Component)

CONF_INITIAL_OPTION = "initial_option"

PC = new_pc(
    {
        "air_intake": {
            CONF_ENTITY_CATEGORY: ENTITY_CATEGORY_CONFIG,
            CONF_ICON: cgp.ICON_VALVE,
        },
        "presets": {
            CONF_ICON: cgp.ICON_TUNE,
        },
        "fan_speed": {
            CONF_ICON: cgp.ICON_FAN,
        },
        # Tion IQ only
        "led_mode": {
            CONF_ENTITY_CATEGORY: ENTITY_CATEGORY_CONFIG,
            CONF_ICON: cgp.ICON_LED_OUTLINE,
        },
        "auto_pi_profile": {
            CONF_ENTITY_CATEGORY: ENTITY_CATEGORY_CONFIG,
            CONF_ICON: "mdi:tune-variant",
        },
        # aliases
        "gate_position": "air_intake",
        "fan": "fan_speed",
        "speed": "fan_speed",
    }
)

CONFIG_SCHEMA = PC.select_schema(
    TionSelect,
    {
        cv.Optional(CONF_INITIAL_OPTION): cv.string_strict,
        cv.Optional(CONF_RESTORE_VALUE): cv.boolean,
    },
)


async def to_code(config: dict):
    var = await PC.new_select(config)
    cgp.setup_value(config, CONF_RESTORE_VALUE, var.set_restore_value)
    cgp.setup_value(config, CONF_INITIAL_OPTION, var.set_initial_option)
