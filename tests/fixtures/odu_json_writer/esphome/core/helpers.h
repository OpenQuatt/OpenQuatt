#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace esphome {

inline uint32_t millis() { return 0; }

inline bool fixture_external_available = true;
inline size_t fixture_internal_allocations = 0;

template <typename T>
class RAMAllocator {
 public:
  enum AllocType { ALLOC_INTERNAL, ALLOC_EXTERNAL };
  explicit RAMAllocator(AllocType type) : type_(type) {}
  T* allocate(size_t count) {
    if (type_ == ALLOC_EXTERNAL && !fixture_external_available) return nullptr;
    if (type_ == ALLOC_INTERNAL) ++fixture_internal_allocations;
    return static_cast<T*>(std::malloc(count * sizeof(T)));
  }

 private:
  AllocType type_;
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
