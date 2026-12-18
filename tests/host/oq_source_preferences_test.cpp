#include <cassert>
#include <optional>
#include <string>

#include "../../openquatt/includes/control/oq_source_preferences.h"

struct FakeSelect {
  struct Preference {
    std::optional<size_t>& index;
    bool load(size_t* stored) {
      if (!index) return false;
      *stored = *index;
      return true;
    }
    void save(const size_t* stored) { index = *stored; }
  };
  std::optional<size_t> index;
  size_t allocations = 0;
  std::string option = "Initial";
  template <typename T>
  Preference make_entity_preference() {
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

int main() {
  using namespace oq_source_preferences;
  verify(SUPPLY, "Local");
  verify(ROOM, "OT thermostat");
  verify(HEATING, "OT thermostat");
  verify(COOLING, "Disabled");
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
  save(room_pref, ROOM, "MQTT");
  assert(room.index == 4 && setpoint.index == 3);
}
