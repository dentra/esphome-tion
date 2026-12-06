#include "esphome/core/log.h"
#include "tion_iq_ble_vport.h"

namespace esphome {
namespace tion {

static const char *const TAG = "tion_iq_ble_vport";

void TionIqBleVPort::dump_config() { TION_VPORT_BLE_LOG("Tion IQ BLE"); }

}  // namespace tion
}  // namespace esphome
