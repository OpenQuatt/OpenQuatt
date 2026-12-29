#pragma once

#include <array>
#include <cstdint>

namespace esphome::openquatt_ble {
struct XiaomiResult {
  uint64_t mac{};
  uint32_t received_at{};
  uint16_t handle{};
  int8_t rssi{};
  bool valid{};
  std::array<uint8_t, 5> payload{};
};

// One receiver, one connection. The loop advances the client; the NimBLE
// callbacks only copy results and wake the next step.
class XiaomiClient {
 public:
  static bool begin(uint64_t mac, int8_t rssi, uint16_t cached_handle, uint32_t now);
  static bool busy();
  static bool poll(uint32_t now, XiaomiResult& result);
  static void cancel();
  static void reset();
};
}  // namespace esphome::openquatt_ble
