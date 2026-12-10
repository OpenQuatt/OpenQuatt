#pragma once

#include <algorithm>
#include <cstdint>

namespace esphome {

inline uint32_t millis() { return 0; }

inline constexpr uint32_t fnv1_hash(const char* value) {
  uint32_t hash = 2166136261U;
  while (*value != '\0') {
    hash ^= static_cast<uint8_t>(*value++);
    hash *= 16777619U;
  }
  return hash;
}

}  // namespace esphome
