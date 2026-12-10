#pragma once

namespace esphome::openquatt_odu_eeprom_dump {

class OpenQuattOduEepromDump {
 public:
  bool try_begin_external_operation() { return true; }
  void end_external_operation() {}
};

}  // namespace esphome::openquatt_odu_eeprom_dump
