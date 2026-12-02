#include <cassert>
#include <limits>
#include <string>

#include "../../openquatt/includes/diagnostics/oq_ha_debug_state.h"

namespace {

struct Output {
  std::string value;
  unsigned publications = 0;

  bool has_state() const { return this->publications != 0; }
  const std::string& get_state() const { return this->value; }
  void publish_state(const char* data, size_t size) {
    this->value.assign(data, size);
    this->publications++;
  }
};

}  // namespace

int main() {
  using namespace oq_ha_debug;
  State state;
  state.field("hold", "Room Setpoint");
  state.field("bad", "\xc3\xa9");
  state.decimal("room", 20.25f, 2);
  state.decimal("water", std::numeric_limits<float>::infinity(), 1);
  state.decimal("out", -8.25f, 2);
  state.field("heap", std::numeric_limits<unsigned>::max());
  state.hex("r2120", 65535.0f);
  assert(state.view() == "hold=Room_Setpoint bad=? room=20.25 water=? out=-8.25 heap=4294967295 r2120=FFFF");

  Output output;
  publish_if_changed(&output, state.view());
  publish_if_changed(&output, state.view());
  assert(output.publications == 1);
  publish_if_changed(&output, DISABLED);
  publish_if_changed(&output, DISABLED);
  assert(output.value == DISABLED && output.publications == 2);
  publish_if_changed(&output, state.view());
  assert(output.publications == 3);

  state.reset();
  const std::string exact_key(MAX_STATE_LENGTH - 2, 'k');
  state.field(exact_key.c_str(), "a");
  assert(state.view().size() == MAX_STATE_LENGTH);
  state.field("additional", 0);
  assert(state.view() == "error=overflow");
  state.reset();
  state.hex("r2121", -1.0f);
  assert(state.view() == "r2121=?");

  state.reset();
  state.field("hold", hold_mask({true, true, false, false, false, false, true}));
  state.field("block", cooling_block_token("Cooling enabled, waiting for room temperature above cooling setpoint"));
  assert(state.view() == "hold=67 block=room_satisfied");
  assert(hold_mask({}) == 0);
  assert(cooling_block_token("Fallback blocked below 20\xC2\xB0"
                             "C outdoor") == "fallback_too_cold");
  assert(cooling_block_token("Unknown") == "?");

  assert(hp_status_token({0, 0, 0}) == "none");
  assert(hp_status_token({8, 0, 0}) == "compressor_oil_return");
  assert(hp_status_token({8, 0x0040, 0}) == "high_pressure_switch_lock");
  assert(hp_status_token({8, 0, 0x0080}) == "eeprom");
  assert(hp_status_token({0, 0, 0x2000}) == "raw_only");
  assert(hp_status_token({8, NAN, 0}) == "?");
  assert(hp_status_token({0, 0, 65536}) == "?");

  for (const auto& incident : oq_incidents::kHpIncidentCatalog) {
    if (!oq_incidents::has_effect(incident.effects, oq_incidents::IncidentEffect::DISPLAY)) continue;
    std::array<float, oq_incidents::kFaultRegisterCount> words{};
    words[incident.register_address - oq_incidents::kFirstFaultRegister] = static_cast<float>(1U << incident.bit);
    state.reset();
    state.hp_status(words);
    assert(state.view() == std::string("status=") + incident.key);
  }

  state.reset();
  const std::string large_key(170, 'k');
  state.field(large_key.c_str(), "a");
  state.hex("r2119", 0x0800);
  state.hex("r2120", 0);
  state.hex("r2121", 0);
  state.hp_status({0x0800, 0, 0});
  assert(state.view().size() <= MAX_STATE_LENGTH);
  assert(state.view().substr(large_key.size()) == "=a r2119=0800 r2120=0000 r2121=0000 status=see_raw");
}
