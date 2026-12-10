#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace esphome {

inline uint32_t millis() { return 0; }

template <typename T>
class RAMAllocator {
 public:
  enum AllocType { ALLOC_INTERNAL, ALLOC_EXTERNAL };
  explicit RAMAllocator(AllocType) {}
  T* allocate(size_t count) { return static_cast<T*>(std::malloc(count * sizeof(T))); }
};

inline constexpr uint32_t fnv1_hash(const char* value) {
  uint32_t hash = 2166136261U;
  while (*value != '\0') {
    hash ^= static_cast<uint8_t>(*value++);
    hash *= 16777619U;
  }
  return hash;
}

}  // namespace esphome
