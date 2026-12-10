#pragma once

#include <string>

class AsyncWebServerRequest;

namespace esphome::time {

struct ESPTime {
  uint64_t timestamp{0};
  bool is_valid() const { return false; }
};

class RealTimeClock {
 public:
  virtual ~RealTimeClock() = default;
  ESPTime now() const { return {}; }
};

}  // namespace esphome::time
