#pragma once

#include <cstdint>

namespace esphome {

class ESPPreferenceObject {
 public:
  template <typename T>
  bool save(const T*) const {
    return false;
  }
  template <typename T>
  bool load(T*) const {
    return false;
  }
};

class ESPPreferences {
 public:
  template <typename T>
  ESPPreferenceObject make_preference(uint32_t, bool) const {
    return {};
  }
  bool sync() { return true; }
};

inline ESPPreferences* global_preferences = nullptr;

}  // namespace esphome
