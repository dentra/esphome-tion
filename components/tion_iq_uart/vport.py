import esphome.codegen as cg
from esphome.const import PLATFORM_ESP32

from .. import tion, vport  # pylint: disable=relative-beyond-top-level

CODEOWNERS = ["@dentra"]
ESP_PLATFORMS = [PLATFORM_ESP32]
AUTO_LOAD = ["vport", "tion"]

TionIqUartVPort = tion.tion_ns.class_("TionIqUartVPort", cg.Component, vport.VPort)
TionIqUartIO = tion.tion_ns.class_("TionIqUartIO")

CONFIG_SCHEMA = vport.vport_uart_schema(TionIqUartVPort, TionIqUartIO)


async def to_code(config):
    await vport.setup_vport_uart(config)
    cg.add_define("USE_TION_IQ")
    # global build flag, changes TionStateCall layout for all translation units
    cg.add_build_flag("-DTION_ENABLE_IQ")
