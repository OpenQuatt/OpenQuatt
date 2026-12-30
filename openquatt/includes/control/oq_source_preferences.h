#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace oq_source_preferences {

// ESPHome stored these size_t positions from at least v0.54. Keep the slots
// for supported values stable across builds that read the same ESPHome key. A null slot
// denotes a removed option. Restore it without writing over the old choice.
inline constexpr const char* SUPPLY[] = {"Local", nullptr, "HA input"};
inline constexpr const char* ROOM[] = {nullptr, "OT thermostat", "HA input", "API input", "MQTT"};
// The original Q Duo BLE build stored room temperature in slot 5. The
// setpoint never had this option, even on a controller with Bluetooth.
#ifdef USE_OPENQUATT_BLE
inline constexpr const char* ROOM_TEMPERATURE[] = {nullptr, "OT thermostat", "HA input", "API input", "MQTT", "BLE"};
#else
inline constexpr auto& ROOM_TEMPERATURE = ROOM;
#endif
inline constexpr const char* HEATING[] = {"Disabled", "OT thermostat", nullptr, "HA input", "API input", "MQTT"};
// Old slot 4 was "CIC or HA input". Restore its surviving HA branch. On an
// explicit selection of HA, save slot 1 so downgrades select HA alone.
inline constexpr const char* COOLING[] = {nullptr,    "HA input", "API input",     "MQTT",
                                          "HA input", "Disabled", "OT thermostat", "Schedule"};

inline constexpr const char* Q_FLOW[] = {"Auto", "Local", "Outdoor unit"};
inline constexpr uint32_t Q_FLOW_VERSION = 1;

enum class PreferenceKey { SUPPLY, ROOM_TEMPERATURE, ROOM_SETPOINT, HEATING, COOLING, FLOW, LEGACY_Q_FLOW, Q_FLOW };

// An ESPHome preference owns a backend for the lifetime of the entity. Reuse
// its handle instead of allocating one on every select write. The key must
// distinguish selectors even if their generated C++ types are identical.
template <PreferenceKey Key, uint32_t Version = 0, typename Select>
auto& preference(Select* select) {
  static auto pref = select->template make_entity_preference<size_t>(Version);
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

// Store the migrated value under the same key as later manual choices. An
// older image can still read its own Flow Source and Q Flow Source settings.
template <typename Select, typename Preference>
bool restore_q_flow(Select* select, Preference& current, Preference& previous_q_flow, Preference& previous_flow,
                    bool v1) {
  constexpr size_t auto_slot = 0;
  constexpr size_t local_slot = 1;
  constexpr size_t legacy_cic_slot = 1;
  constexpr size_t q_flow_slot_count = sizeof(Q_FLOW) / sizeof(*Q_FLOW);
  size_t option = 0;
  if (current.load(&option)) {
    select->publish_state(Q_FLOW[option < q_flow_slot_count ? option : auto_slot]);
    return true;
  }
  if (!previous_q_flow.load(&option) || option >= q_flow_slot_count) option = auto_slot;
  size_t old_flow = 0;
  const bool was_cic = previous_flow.load(&old_flow) && old_flow == legacy_cic_slot;
  if (was_cic && v1) option = local_slot;
  select->publish_state(Q_FLOW[option]);
  return !was_cic || (current.save(&option) && current.sync());
}

}  // namespace oq_source_preferences
