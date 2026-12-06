import esphome.codegen as cg
from esphome.const import PLATFORM_ESP32

from .. import tion, vport  # pylint: disable=relative-beyond-top-level

CODEOWNERS = ["@dentra"]
ESP_PLATFORMS = [PLATFORM_ESP32]
DEPENDENCIES = ["ble_client"]
AUTO_LOAD = ["vport", "tion"]


TionIqBleVPort = tion.tion_ns.class_("TionIqBleVPort", cg.Component, vport.VPort)
TionIqBleIO = tion.tion_ns.class_("TionIqBleIO")

CONFIG_SCHEMA = vport.vport_ble_schema(TionIqBleVPort, TionIqBleIO)


async def to_code(config):
    await vport.setup_vport_ble(config)
    cg.add_define("USE_TION_IQ")
    # global build flag, changes TionStateCall layout for all translation units
    cg.add_build_flag("-DTION_ENABLE_IQ")
