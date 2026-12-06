#include "esphome/core/log.h"
#include "tion_iq_uart_vport.h"

namespace esphome {
namespace tion {

static const char *const TAG = "tion_iq_uart_vport";

void TionIqUartVPort::dump_config() { VPORT_UART_LOG("Tion IQ UART"); }

}  // namespace tion
}  // namespace esphome
