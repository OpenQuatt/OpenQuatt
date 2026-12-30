#include <cassert>
#include <optional>
#include <string>

#define USE_OPENQUATT_BLE
#include "../../openquatt/includes/control/oq_source_preferences.h"

struct FakeSelect {
  struct Preference {
    std::optional<size_t>& index;
    bool sync_ok = true;
    bool load(size_t* stored) {
      if (!index) return false;
      *stored = *index;
      return true;
    }
    bool sync() const { return sync_ok; }
    bool save(const size_t* stored) {
      index = *stored;
      return true;
    }
  };
  std::optional<size_t> index;
  size_t allocations = 0;
  std::string option = "Initial";
  template <typename T>
  Preference make_entity_preference(uint32_t = 0) {
    ++allocations;
    return {index};
  }
  void publish_state(const char* value) { option = value; }
};

template <size_t N>
void verify(const char* const (&slots)[N], const char* fallback) {
  FakeSelect fresh;
  auto fresh_pref = fresh.make_entity_preference<size_t>();
  oq_source_preferences::restore(&fresh, fresh_pref, slots, fallback);
  assert(fresh.option == "Initial" && !fresh.index);
  FakeSelect invalid{N};
  auto invalid_pref = invalid.make_entity_preference<size_t>();
  oq_source_preferences::restore(&invalid, invalid_pref, slots, fallback);
  assert(invalid.option == fallback && invalid.index == N);
  for (size_t position = 0; position < N; ++position) {
    FakeSelect upgraded{position};
    auto upgraded_pref = upgraded.make_entity_preference<size_t>();
    oq_source_preferences::restore(&upgraded, upgraded_pref, slots, fallback);
    assert(upgraded.option == (slots[position] ? slots[position] : fallback));
    assert(upgraded.index == position);
    oq_source_preferences::save(upgraded_pref, slots, "CIC");
    assert(upgraded.index == position);
    if (slots[position]) {
      oq_source_preferences::save(upgraded_pref, slots, slots[position]);
      assert(slots[*upgraded.index] == slots[position] || std::string(slots[*upgraded.index]) == slots[position]);
    }
  }
}

void verify_legacy_flow_migration() {
  using namespace oq_source_preferences;
  FakeSelect device;
  FakeSelect previous_q{2};
  FakeSelect previous_flow{1};
  auto current = device.make_entity_preference<size_t>();
  auto old_q = previous_q.make_entity_preference<size_t>();
  auto old_flow = previous_flow.make_entity_preference<size_t>();

  current.sync_ok = false;
  assert(!restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Local" && previous_flow.index == 1);

  device.index.reset();  // A power loss can discard an unsynced migration.
  current.sync_ok = true;
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Local" && device.index == 1 && previous_q.index == 2);
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Local");
  save(current, Q_FLOW, "Outdoor unit");
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Outdoor unit" && previous_flow.index == 1);

  device.index.reset();
  assert(restore_q_flow(&device, current, old_q, old_flow, false));
  assert(device.option == "Outdoor unit" && device.index == 2);
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Outdoor unit");

  device.index.reset();
  previous_flow.index = 0;
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Outdoor unit" && !device.index);
  previous_q.index.reset();
  assert(restore_q_flow(&device, current, old_q, old_flow, true));
  assert(device.option == "Auto" && !device.index);
}

int main() {
  using namespace oq_source_preferences;
  verify(SUPPLY, "Local");
  verify(ROOM, "OT thermostat");
  verify(ROOM_TEMPERATURE, "OT thermostat");
  verify(HEATING, "OT thermostat");
  verify(COOLING, "Disabled");
  verify_legacy_flow_migration();
  FakeSelect cooling{4};
  auto cooling_pref = cooling.make_entity_preference<size_t>();
  restore(&cooling, cooling_pref, COOLING, "Disabled");
  assert(cooling.option == "HA input" && cooling.index == 4);
  save(cooling_pref, COOLING, "HA input");
  assert(cooling.index == 1);

  FakeSelect room{2};
  FakeSelect setpoint{3};
  auto& room_pref = preference<PreferenceKey::ROOM_TEMPERATURE>(&room);
  auto& setpoint_pref = preference<PreferenceKey::ROOM_SETPOINT>(&setpoint);
  assert(&room_pref == &preference<PreferenceKey::ROOM_TEMPERATURE>(&room));
  assert(&room_pref != &setpoint_pref && room.allocations == 1 && setpoint.allocations == 1);
  save(room_pref, ROOM_TEMPERATURE, "MQTT");
  assert(room.index == 4 && setpoint.index == 3);
  save(room_pref, ROOM_TEMPERATURE, "BLE");
  save(setpoint_pref, ROOM, "BLE");
  assert(room.index == 5 && setpoint.index == 3);
  restore(&room, room_pref, ROOM, "OT thermostat");
  assert(room.option == "OT thermostat" && room.index == 5);
  restore(&room, room_pref, ROOM_TEMPERATURE, "OT thermostat");
  assert(room.option == "BLE" && room.index == 5);
}
