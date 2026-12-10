#pragma once

#include <cstdint>
#include <optional>
#include <span>

namespace esphome::modbus {

enum class EntityType : uint8_t { HOLDING = 3 };
enum class ExceptionCode : uint8_t { ILLEGAL_FUNCTION = 1 };

inline constexpr uint16_t MAX_NUM_OF_REGISTERS_TO_READ = 125;

class ModbusHub {
 public:
  bool tx_buffer_empty() const { return true; }
  bool tx_blocked() const { return false; }
};

class ModbusClientDevice {
 public:
  virtual ~ModbusClientDevice() = default;
  void set_parent(ModbusHub*) {}
  void set_address(uint8_t) {}
  bool read_holding_registers(uint16_t, uint16_t) { return false; }
  bool write_single_register(uint16_t, uint16_t) { return false; }

 protected:
  virtual void on_response(std::span<const uint8_t>, std::span<const uint8_t>) {}
  virtual void on_error(std::span<const uint8_t>, ExceptionCode) {}
  virtual bool on_no_response(std::span<const uint8_t>) { return false; }
  virtual void on_not_sent(std::span<const uint8_t>) {}
};

namespace helpers {
inline std::optional<uint16_t> client_pdu_start_address(std::span<const uint8_t>) { return std::nullopt; }
inline uint8_t pdu_function_code(std::span<const uint8_t>) { return 0; }
inline std::span<const uint8_t> server_pdu_payload(std::span<const uint8_t>) { return {}; }
}  // namespace helpers

}  // namespace esphome::modbus
