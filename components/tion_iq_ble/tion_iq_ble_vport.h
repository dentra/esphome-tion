#pragma once

#include "../tion-api/tion-api-iq.h"
#include "../tion-api/tion-api-ble-lt.h"
#include "../tion/tion_vport_ble.h"

namespace esphome {
namespace tion {

using TionIqBleIO = esphome::tion::TionBleIO<dentra::tion::TionLtBleProtocol>;

class TionIqBleVPort : public TionVPortBLEComponent<TionIqBleIO> {
 public:
  explicit TionIqBleVPort(io_type *io) : TionVPortBLEComponent(io) {}

  void dump_config() override;

  void set_api(void *) {}
};

}  // namespace tion
}  // namespace esphome
