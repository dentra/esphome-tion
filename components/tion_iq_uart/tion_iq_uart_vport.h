#pragma once

#include "esphome/components/vport/vport_uart.h"

#include "../tion/tion_vport_uart.h"
#include "../tion-api/tion-api-iq.h"
#include "../tion-api/tion-api-uart-4s.h"

namespace esphome {
namespace tion {

// same frame format as 4S UART, without heartbeat
using TionIqUartIO = TionUartIO<dentra::tion::Tion4sUartProtocol>;

class TionIqUartVPort : public TionVPortUARTComponent<TionIqUartIO> {
 public:
  explicit TionIqUartVPort(io_type *io) : TionVPortUARTComponent(io) {}

  void dump_config() override;

  void set_api(void *) {}
};

}  // namespace tion
}  // namespace esphome
