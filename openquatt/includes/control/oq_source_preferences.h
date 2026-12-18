#pragma once

#include <cstddef>
#include <cstring>

namespace oq_source_preferences {

// ESPHome stored these size_t positions from at least v0.54. Keep the slots
// for supported values stable across builds that read the same ESPHome key. A null slot
// denotes a removed option. Restore it without writing over the old choice.
inline constexpr const char* SUPPLY[] = {"Local", nullptr, "HA input"};
inline constexpr const char* ROOM[] = {nullptr, "OT thermostat", "HA input", "API input", "MQTT"};
inline constexpr const char* HEATING[] = {"Disabled", "OT thermostat", nullptr, "HA input", "API input", "MQTT"};
// Old slot 4 was "CIC or HA input". Restore its surviving HA branch. On an
// explicit selection of HA, save slot 1 so downgrades select HA alone.
inline constexpr const char* COOLING[] = {nullptr,    "HA input", "API input",     "MQTT",
                                          "HA input", "Disabled", "OT thermostat", "Schedule"};

enum class PreferenceKey { SUPPLY, ROOM_TEMPERATURE, ROOM_SETPOINT, HEATING, COOLING };

// An ESPHome preference owns a backend for the lifetime of the entity. Reuse
// its handle instead of allocating one on every select write. The key must
// distinguish selectors even if their generated C++ types are identical.
template <PreferenceKey Key, typename Select>
auto& preference(Select* select) {
  static auto pref = select->template make_entity_preference<size_t>();
  return pref;
}

template <typename Select, typename Preference, size_t N>
void restore(Select* select, Preference& pref, const char* const (&slots)[N], const char* retired_fallback) {
  size_t index = 0;
  if (pref.load(&index)) select->publish_state(index < N && slots[index] ? slots[index] : retired_fallback);
}

template <typename Preference, size_t N>
void save(Preference& pref, const char* const (&slots)[N], const char* option) {
  for (size_t i = 0; i < N; ++i) {
    if (slots[i] && std::strcmp(slots[i], option) == 0) {
      pref.save(&i);
      return;
    }
  }
}

}  // namespace oq_source_preferences
