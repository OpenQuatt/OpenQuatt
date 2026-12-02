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
  state.field<32>("hold", "Room Setpoint");
  state.field<32>("bad", "\xc3\xa9");
  state.decimal<14>("room", 20.25f, 2);
  state.decimal<14>("water", std::numeric_limits<float>::infinity(), 1);
  state.decimal<14>("out", -8.25f, 2);
  state.field<32>("heap", std::numeric_limits<unsigned>::max());
  state.hp_registers({0, 65535, NAN});
  assert(state.view() == "hold=Room_Setpoint bad=? room=20.25 water=? out=-8.25 heap=4294967295 regs=0000/FFFF/?");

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
  state.field<32>(exact_key.c_str(), "a");
  assert(state.view().size() == MAX_STATE_LENGTH);
  state.field<32>("additional", 0);
  assert(state.view() == "error=overflow");
  state.reset();
  state.hp_registers({NAN, -1, 65536});
  assert(state.view() == "regs=?/?/?");

  state.reset();
  state.field<32>("hold", hold_mask({true, true, false, false, false, false, true}));
  state.field<32>("block", cooling_block_token("Cooling enabled, waiting for room temperature above cooling setpoint"));
  assert(state.view() == "hold=67 block=room_satisfied");
  assert(hold_mask({}) == 0);
  assert(cooling_block_token("Fallback blocked below 20\xC2\xB0"
                             "C outdoor") == "fallback_too_cold");
  assert(cooling_block_token("Unknown") == "?");

  const auto status = [&](const std::array<float, 3>& registers) {
    state.reset();
    state.hp_status<40>(registers);
    return state.view();
  };
  assert(status({0, 0, 0}) == "status=none");
  assert(status({8, 0, 0}) == "status=compressor_oil_return");
  assert(status({8, 0x0040, 0}) == "status=high_pressure_switch_lock+");
  assert(status({8, 0, 0x0080}) == "status=eeprom,compressor_oil_return");
  assert(status({0, 0, 0x2000}) == "status=raw_only");
  assert(status({8, NAN, 0}) == "status=?");
  assert(status({0, 0, 65536}) == "status=?");
  assert(status({65535, 65535, 65535}).back() == '+');
  assert(state.view().size() <= sizeof("status=") - 1 + 40);

  for (const auto& incident : oq_incidents::kHpIncidentCatalog) {
    if (!oq_incidents::has_effect(incident.effects, oq_incidents::IncidentEffect::DISPLAY)) continue;
    std::array<float, oq_incidents::kFaultRegisterCount> words{};
    words[incident.register_address - oq_incidents::kFirstFaultRegister] = static_cast<float>(1U << incident.bit);
    assert(status(words) == std::string("status=") + incident.key);
  }

  state.reset();
  state.field<3>("cm", 100);
  state.hp_frequencies(255, 120, 120);
  state.hp_registers({65535, 65535, 65535});
  state.field<6>("small", -99999);
  state.field<6>("wide", -999999);
  state.decimal<5>("round", 999.96f, 1);
  state.decimal<5>("huge", std::numeric_limits<float>::max(), 1);
  state.decimal<5>("normal", -10.0f, 1);
  state.field<5>("label", "too_long");
  assert(state.view() ==
         "cm=100 Hz=255/120/120 regs=FFFF/FFFF/FFFF small=-99999 wide=? round=? huge=? normal=-10.0 label=?");

  state.reset();
  state.field<19>("mode", "AUTO (starting)");
  assert(state.view() == "mode=AUTO_(starting)");
  assert(cooling_guard_token("Dew point (API input)") == "dew_api");
  assert(cooling_guard_token("Fallback blocked") == "fallback_blocked");
  assert(hp_mode(2) == "Heating" && hp_mode(4) == "Defrost" && hp_mode(NAN) == "?");
  for (int reason = oq_boiler::BLOCK_NONE; reason <= oq_boiler::BLOCK_TARGET_HOLD_OFF; ++reason) {
    state.reset();
    const auto token = boiler_block_token(reason);
    state.field<19>("block", token);
    assert(token != "?" && state.view() == std::string("block=") + std::string(token));
  }
}
