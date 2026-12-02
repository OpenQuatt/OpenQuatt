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
}
