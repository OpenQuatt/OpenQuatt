#pragma once

#include <cstdint>

#include "esphome/components/modbus/modbus.h"

namespace esphome::modbus_controller {

class ModbusController {
 public:
  modbus::ModbusHub* hub() { return &this->hub_; }
  uint8_t device_address() const { return 1; }
  void set_online(bool, int, int) {}
  void increment_non_response_count() {}
  bool can_send() const { return true; }

 private:
  modbus::ModbusHub hub_{};
};

}  // namespace esphome::modbus_controller
