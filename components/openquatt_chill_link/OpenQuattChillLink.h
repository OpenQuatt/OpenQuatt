#pragma once

#include <memory>

#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/select/select.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/socket/socket.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text/text.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "PsramBuffer.h"
#include "includes/control/oq_chill_link_logic.h"

namespace esphome::openquatt_chill_link {

class OpenQuattChillLink;

class ChillUsageSwitch : public switch_::Switch {
 public:
  void set_parent(OpenQuattChillLink* parent, uint8_t slot) {
    parent_ = parent;
    slot_ = slot;
  }

 protected:
  void write_state(bool state) override;
  OpenQuattChillLink* parent_ = nullptr;
  uint8_t slot_ = 0;
};

class ChillClearLinkedIdButton : public button::Button {
 public:
  void set_parent(OpenQuattChillLink* parent, uint8_t slot) {
    parent_ = parent;
    slot_ = slot;
  }

 protected:
  void press_action() override;
  OpenQuattChillLink* parent_ = nullptr;
  uint8_t slot_ = 0;
};

// Write-only pairing code: the derived link key is stored, never the code, and the
// entity always reports an empty value (to the web server, the API and the logs).
class ChillPairingCodeText : public text::Text {
 public:
  void set_parent(OpenQuattChillLink* parent, uint8_t slot) {
    this->parent_ = parent;
    this->slot_ = slot;
  }

 protected:
  void control(const std::string& value) override;
  OpenQuattChillLink* parent_ = nullptr;
  uint8_t slot_ = 0;
};

// Thin UDP transport for the Chill coordination. All protocol decisions (framing,
// authentication, replay protection, discovery, link state) live in
// includes/control/oq_chill_link_logic.h; this class only owns the socket, the
// stored link keys and mirrors the per-slot state into entities. The socket is
// opened while Chill support is on and closed (after a final off command) when it
// is switched off.
class OpenQuattChillLink : public Component {
 public:
  void set_port(uint16_t port) { this->port_ = port; }
  void set_support_switch(switch_::Switch* support) { this->support_ = support; }
  void set_discovered_sensor(text_sensor::TextSensor* sensor) { this->discovered_ = sensor; }
  void set_usage_switch(switch_::Switch* source) { usage_source_ = source; }
  void set_installation_id_sensor(text_sensor::TextSensor* source) { installation_id_source_ = source; }
  void set_slot_usage(uint8_t slot, ChillUsageSwitch* usage, binary_sensor::BinarySensor* confirmed,
                      ChillClearLinkedIdButton* clear, binary_sensor::BinarySensor* cleared,
                      binary_sensor::BinarySensor* synchronized);
  void request_usage(uint8_t slot, bool state);
  void request_clear_linked_id(uint8_t slot);
  void set_slot_count(uint8_t count) {
    this->slot_count_ = count > oq_chill_link::kMaxSlots ? oq_chill_link::kMaxSlots : count;
  }
  void set_slot_inputs(uint8_t slot, text::Text* peer_id, ChillPairingCodeText* pairing_code,
                       sensor::Sensor* command_mode, sensor::Sensor* command_setpoint);
  void set_slot_outputs(uint8_t slot, binary_sensor::BinarySensor* link, binary_sensor::BinarySensor* flow,
                        binary_sensor::BinarySensor* fault, binary_sensor::BinarySensor* running,
                        sensor::Sensor* water_out, sensor::Sensor* reported_mode, text_sensor::TextSensor* link_state,
                        text_sensor::TextSensor* water_tank);
  // Optional: the loop water entering the unit and the room air at the unit (from its telemetry),
  // the fan preset sent with every enabled command, and the telemetry JSON.
  void set_slot_water_in(uint8_t slot, sensor::Sensor* water_in);
  void set_slot_room(uint8_t slot, sensor::Sensor* room);
  void set_slot_humidity(uint8_t slot, sensor::Sensor* humidity);
  void set_slot_fan_mode(uint8_t slot, select::Select* fan_mode);
  void set_slot_telemetry(uint8_t slot, text_sensor::TextSensor* telemetry);
  // Optional: while on (and the coordination keeps the unit off) the controller runs its
  // water-side flow test; the switch turns itself off once the controller reports a result.
  void set_slot_flow_test(uint8_t slot, switch_::Switch* flow_test);
  // Optional: purge request (options "uit", "klep dicht", "klep open") while OpenQuatt's own
  // pump circulates; falls back to "uit" after a while or when the unit has to run.
  void set_slot_purge(uint8_t slot, select::Select* purge);
  // Optional: startup sound (an oq_chill_link::kStartupSounds key), sent only to a controller
  // that reports kFeatureStartupSound; it keeps the sound for when the unit gets power.
  void set_slot_startup_sound(uint8_t slot, select::Select* startup_sound);
  // Called by ChillPairingCodeText: an empty code forgets the key, an invalid one is ignored.
  void set_pairing_code(uint8_t slot, const std::string& code);
  // Why the controller in a slot holds its unit off or the unit waits, with the minutes it has
  // lasted (-1 unknown), from fresh telemetry of a connected controller. Read-only, for the
  // cloud status; false without it (link down, Chill support off, older controller firmware).
  bool slot_attention(uint8_t slot, oq_chill_link::Attention& attention, int32_t& minutes);
  // The press counter of the on/off button on a connected controller that has one
  // (kFeatureButton), with the controller session it belongs to: it counts from 0 when the
  // controller starts, so a new session only sets a new baseline. False without a fresh report
  // (oq_chill_link::master_button).
  bool slot_button(uint8_t slot, uint8_t& presses, uint32_t& session);
  // From the coordination, every round: the unit's on/off as OpenQuatt shows it (off while it does
  // not run the unit) and the press counter it has taken in for controller `session` (-1: it takes no
  // presses now). Sent only to a controller that reports kFeatureButton, so its button shows at once
  // what a press does.
  void set_slot_button_state(uint8_t slot, oq_chill_link::OnOff on_off, int16_t presses_handled, uint32_t session);

  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

 protected:
  struct StoredKey {
    uint32_t magic;
    uint64_t k0;
    uint64_t k1;
  };

  struct Slot {
    text::Text* peer_id = nullptr;
    ChillPairingCodeText* pairing_code = nullptr;
    sensor::Sensor* command_mode = nullptr;
    sensor::Sensor* command_setpoint = nullptr;
    binary_sensor::BinarySensor* link = nullptr;
    binary_sensor::BinarySensor* flow = nullptr;
    binary_sensor::BinarySensor* fault = nullptr;
    binary_sensor::BinarySensor* running = nullptr;
    sensor::Sensor* water_out = nullptr;
    sensor::Sensor* water_in = nullptr;
    sensor::Sensor* room = nullptr;
    sensor::Sensor* humidity = nullptr;
    sensor::Sensor* reported_mode = nullptr;
    text_sensor::TextSensor* link_state = nullptr;
    text_sensor::TextSensor* water_tank = nullptr;
    select::Select* fan_mode = nullptr;
    text_sensor::TextSensor* telemetry = nullptr;
    switch_::Switch* flow_test = nullptr;
    bool flow_test_active = false;  // the switch was seen on
    bool flow_test_running_seen = false;
    uint32_t flow_test_since_ms = 0;
    oq_chill_link::FlowTestGate flow_test_gate;
    select::Select* purge = nullptr;
    select::Select* startup_sound = nullptr;
    oq_chill_link::OnOff on_off = oq_chill_link::OnOff::UNKNOWN;
    int16_t presses_handled = -1;
    uint32_t presses_session = 0;
    bool purge_active = false;
    uint32_t purge_since_ms = 0;
    bool telemetry_published = false;
    ChillUsageSwitch* usage = nullptr;
    binary_sensor::BinarySensor* usage_confirmed = nullptr;
    binary_sensor::BinarySensor* linked_id_cleared = nullptr;
    binary_sensor::BinarySensor* linked_id_synchronized = nullptr;
    oq_chill_link::Configuration configuration;
    uint32_t configuration_peer_session = 0;
    bool configuration_pending = false;
    bool force_clear_id = false;
    uint32_t force_clear_started = 0;
    bool invalid_id_reported = false;
    ESPPreferenceObject key_store;
    bool has_key = false;
    oq_chill_link::Key key;
    bool pairing_dirty = true;
    bool state_published = false;
    oq_chill_link::LinkState published_state = oq_chill_link::LinkState::UNPAIRED;
    bool tank_published = false;
    oq_chill_link::WaterTank published_tank = oq_chill_link::WaterTank::UNKNOWN;
    uint32_t last_auth_warning_ms = 0;
  };

  // Link state and the last published JSON texts: long-lived and only touched from the main
  // loop, so they live in strict PSRAM (allocated in setup, no fallback to internal RAM).
  struct LinkState {
    oq_chill_link::Master master;
    char telemetry_json[oq_chill_link::kMaxSlots][oq_chill_link::kTelemetryJsonBudget + 1];
    char discovered_json[oq_chill_link::kDiscoveryJsonBudget + 1];
  };

  oq_chill_link::Master& master_() { return this->state_storage_[0].master; }
  bool support_enabled_() const { return this->support_ != nullptr && this->support_->state; }
  bool open_socket_();
  void close_socket_();
  void receive_(uint32_t now);
  void send_commands_(bool force_off);
  bool send_slot_command_(uint8_t slot, oq_chill_link::Mode mode, float setpoint,
                          oq_chill_link::FanMode fan = oq_chill_link::FanMode::DEFAULT, bool flow_test = false,
                          oq_chill_link::Purge purge = oq_chill_link::Purge::NONE,
                          uint8_t startup_sound = oq_chill_link::kStartupSoundKeep,
                          oq_chill_link::OnOff on_off = oq_chill_link::OnOff::UNKNOWN, int16_t presses_handled = -1);
  bool slot_commands_off_(uint8_t slot) const;
  void update_flow_test_(uint8_t slot, uint32_t now);
  oq_chill_link::Purge slot_purge_(uint8_t slot) const;
  void update_purge_(uint8_t slot, uint32_t now);
  oq_chill_link::FanMode slot_fan_mode_(uint8_t slot) const;
  uint8_t slot_startup_sound_(uint8_t slot, uint32_t now);
  bool slot_takes_button_state_(uint8_t slot, uint32_t now);
  void publish_telemetry_(uint8_t slot, uint32_t now);
  void apply_pairing_(uint8_t slot);
  void publish_slot_(uint8_t slot, uint32_t now);
  void publish_discovered_();
  void update_configuration_(uint8_t slot, uint32_t now);
  bool send_configuration_(uint8_t slot);
  void invalidate_id_sync_();

  uint16_t port_ = oq_chill_link::kDefaultPort;
  switch_::Switch* support_ = nullptr;
  switch_::Switch* usage_source_ = nullptr;
  text_sensor::TextSensor* installation_id_source_ = nullptr;
  text_sensor::TextSensor* discovered_ = nullptr;
  uint8_t slot_count_ = 0;
  Slot slots_[oq_chill_link::kMaxSlots];
  openquatt_common::PsramObjectArray<LinkState, 1> state_storage_;
  std::unique_ptr<socket::Socket> socket_;
  uint32_t last_tx_ms_ = 0;
  uint32_t last_housekeeping_ms_ = 0;
  uint32_t socket_retry_ms_ = 0;
  bool socket_failed_ = false;
  bool discovered_published_ = false;
  uint32_t configuration_revision_ = 0;
  bool support_clearing_ = false;
  uint32_t support_clear_started_ = 0;
};

}  // namespace esphome::openquatt_chill_link
