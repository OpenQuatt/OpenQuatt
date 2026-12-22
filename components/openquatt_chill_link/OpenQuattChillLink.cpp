#include "OpenQuattChillLink.h"

#include <math.h>

#include "esphome/components/network/util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::openquatt_chill_link {

namespace cl = oq_chill_link;

static const char* const TAG = "openquatt.chill_link";
static const uint32_t HOUSEKEEPING_INTERVAL_MS = 1000;
static const uint32_t SOCKET_RETRY_MS = 10000;
static const uint32_t AUTH_WARNING_INTERVAL_MS = 60000;
static const uint8_t MAX_FRAMES_PER_LOOP = 8;
static const uint32_t KEY_MAGIC = 0x4f514b31;  // "OQK1"
// Longest flow test request: the controller first waits for the compressor to stop
// (its own limit is 4 min), then circulates for 1 min.
static const uint32_t FLOW_TEST_MAX_MS = 6UL * 60UL * 1000UL;
// Longest purge request: two purge runs of OpenQuatt's pump take 5 min each.
static const uint32_t PURGE_MAX_MS = 12UL * 60UL * 1000UL;

static void publish_if_changed(sensor::Sensor* sensor, float value) {
  if (sensor == nullptr) return;
  const bool same = sensor->has_state() && ((isnan(sensor->state) && isnan(value)) || sensor->state == value);
  if (!same) sensor->publish_state(value);
}

static uint32_t fresh_random() {
  const uint32_t value = random_uint32();
  return value != 0 ? value : 1;
}

void ChillPairingCodeText::control(const std::string& value) {
  if (this->parent_ != nullptr) this->parent_->set_pairing_code(this->slot_, value);
  this->publish_state("");
}

void OpenQuattChillLink::set_slot_inputs(uint8_t slot, text::Text* peer_id, ChillPairingCodeText* pairing_code,
                                         sensor::Sensor* command_mode, sensor::Sensor* command_setpoint) {
  if (slot >= cl::kMaxSlots) return;
  Slot& s = this->slots_[slot];
  s.peer_id = peer_id;
  s.pairing_code = pairing_code;
  s.command_mode = command_mode;
  s.command_setpoint = command_setpoint;
  if (pairing_code != nullptr) pairing_code->set_parent(this, slot);
}

void OpenQuattChillLink::set_slot_outputs(uint8_t slot, binary_sensor::BinarySensor* link,
                                          binary_sensor::BinarySensor* flow, binary_sensor::BinarySensor* fault,
                                          binary_sensor::BinarySensor* running, sensor::Sensor* water_out,
                                          sensor::Sensor* reported_mode, text_sensor::TextSensor* link_state,
                                          text_sensor::TextSensor* water_tank) {
  if (slot >= cl::kMaxSlots) return;
  Slot& s = this->slots_[slot];
  s.link = link;
  s.flow = flow;
  s.fault = fault;
  s.running = running;
  s.water_out = water_out;
  s.reported_mode = reported_mode;
  s.link_state = link_state;
  s.water_tank = water_tank;
}

void OpenQuattChillLink::set_slot_water_in(uint8_t slot, sensor::Sensor* water_in) {
  if (slot < cl::kMaxSlots) this->slots_[slot].water_in = water_in;
}

void OpenQuattChillLink::set_slot_room(uint8_t slot, sensor::Sensor* room) {
  if (slot < cl::kMaxSlots) this->slots_[slot].room = room;
}

void OpenQuattChillLink::set_slot_humidity(uint8_t slot, sensor::Sensor* humidity) {
  if (slot < cl::kMaxSlots) this->slots_[slot].humidity = humidity;
}

void OpenQuattChillLink::set_slot_fan_mode(uint8_t slot, select::Select* fan_mode) {
  if (slot < cl::kMaxSlots) this->slots_[slot].fan_mode = fan_mode;
}

void OpenQuattChillLink::set_slot_startup_sound(uint8_t slot, select::Select* startup_sound) {
  if (slot < cl::kMaxSlots) this->slots_[slot].startup_sound = startup_sound;
}

void OpenQuattChillLink::set_slot_telemetry(uint8_t slot, text_sensor::TextSensor* telemetry) {
  if (slot < cl::kMaxSlots) this->slots_[slot].telemetry = telemetry;
}

void OpenQuattChillLink::set_slot_flow_test(uint8_t slot, switch_::Switch* flow_test) {
  if (slot < cl::kMaxSlots) this->slots_[slot].flow_test = flow_test;
}

void OpenQuattChillLink::set_slot_purge(uint8_t slot, select::Select* purge) {
  if (slot < cl::kMaxSlots) this->slots_[slot].purge = purge;
}

void OpenQuattChillLink::set_pairing_code(uint8_t slot, const std::string& code) {
  // Without its state (setup failed) the component has no key store to write to.
  if (slot >= this->slot_count_ || !this->state_storage_) return;
  Slot& s = this->slots_[slot];
  StoredKey stored{};
  if (code.empty()) {
    s.has_key = false;
    s.key = cl::Key{};
  } else {
    cl::Key key;
    if (!cl::derive_key(code.c_str(), key)) {
      ESP_LOGW(TAG, "Chill %u: pairing code needs %u to %u letters or digits; ignored", slot + 1,
               static_cast<unsigned>(cl::kMinCodeLen), static_cast<unsigned>(cl::kMaxCodeLen));
      return;
    }
    s.has_key = true;
    s.key = key;
    stored = StoredKey{KEY_MAGIC, key.k0, key.k1};
  }
  s.key_store.save(&stored);
  s.pairing_dirty = true;
  ESP_LOGI(TAG, "Chill %u: pairing code %s", slot + 1, s.has_key ? "stored" : "cleared");
}

void OpenQuattChillLink::setup() {
  // Fail closed: without the state the link stays down (no socket, no commands) and every
  // controller falls back to its own timeout; nothing moves to internal RAM instead.
  if (!this->state_storage_.allocate()) {
    ESP_LOGE(TAG, "Could not allocate the %u-byte Chill link state in PSRAM", static_cast<unsigned>(sizeof(LinkState)));
    this->mark_failed();
    return;
  }
  cl::PeerId self;
  get_mac_address_raw(self.bytes);
  cl::master_init(this->master_(), self, fresh_random(), this->slot_count_);
  for (uint8_t i = 0; i < this->slot_count_; i++) {
    Slot& s = this->slots_[i];
    s.key_store = global_preferences->make_preference<StoredKey>(fnv1_hash("openquatt_chill_key") + i, true);
    StoredKey stored{};
    if (s.key_store.load(&stored) && stored.magic == KEY_MAGIC) {
      s.has_key = true;
      s.key = cl::Key{stored.k0, stored.k1};
    }
    if (s.pairing_code != nullptr) s.pairing_code->publish_state("");
    // Pairing changes are applied from loop(), never from inside an entity callback.
    if (s.peer_id != nullptr)
      s.peer_id->add_on_state_callback([this, i](const std::string&) { this->slots_[i].pairing_dirty = true; });
    // Every switch-off ends the request, also when it is switched on again before the next command
    // or housekeeping tick: that is a retry, which needs a fresh run and its own result and timeout.
    if (s.flow_test != nullptr)
      s.flow_test->add_on_state_callback([this, i](bool on) {
        if (on) return;
        Slot& slot = this->slots_[i];
        slot.flow_test_active = false;
        cl::flow_test_gate_end(slot.flow_test_gate);
      });
  }
}

bool OpenQuattChillLink::open_socket_() {
  auto sock = socket::socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (sock == nullptr) {
    ESP_LOGW(TAG, "Could not create the link socket");
    return false;
  }
  int enable = 1;
  sock->setsockopt(SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
  sock->setsockopt(SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable));
  if (sock->setblocking(false) < 0) {
    ESP_LOGW(TAG, "Could not make the link socket non-blocking: errno %d", errno);
    return false;
  }
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = ESPHOME_INADDR_ANY;
  addr.sin_port = htons(this->port_);
  if (sock->bind(reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
    ESP_LOGW(TAG, "Could not bind UDP port %u: errno %d", this->port_, errno);
    return false;
  }
  this->socket_ = std::move(sock);
  ESP_LOGI(TAG, "Chill link listening on UDP port %u", this->port_);
  return true;
}

void OpenQuattChillLink::close_socket_() {
  if (this->socket_ == nullptr) return;
  this->socket_->close();
  this->socket_.reset();
  ESP_LOGI(TAG, "Chill link closed");
}

void OpenQuattChillLink::loop() {
  const uint32_t now = millis();
  const bool support = this->support_enabled_();
  if (support && this->socket_ == nullptr &&
      (!this->socket_failed_ || static_cast<uint32_t>(now - this->socket_retry_ms_) >= SOCKET_RETRY_MS)) {
    this->socket_failed_ = !this->open_socket_();
    this->socket_retry_ms_ = now;
    this->last_tx_ms_ = now - cl::kCommandIntervalMs;  // send right away once open
  } else if (!support && this->socket_ != nullptr) {
    // Tell every controller to stop before going quiet; its own timeout is the backstop.
    this->send_commands_(true);
    this->close_socket_();
  }

  if (this->socket_ != nullptr) this->receive_(now);

  if (static_cast<uint32_t>(now - this->last_housekeeping_ms_) >= HOUSEKEEPING_INTERVAL_MS) {
    this->last_housekeeping_ms_ = now;
    for (uint8_t i = 0; i < this->slot_count_; i++) {
      if (this->slots_[i].pairing_dirty) this->apply_pairing_(i);
    }
    cl::master_expire(this->master_(), now);
    for (uint8_t i = 0; i < this->slot_count_; i++) {
      this->publish_slot_(i, now);
      this->update_flow_test_(i, now);
      this->update_purge_(i, now);
    }
    this->publish_discovered_();
  }

  if (this->socket_ != nullptr && static_cast<uint32_t>(now - this->last_tx_ms_) >= cl::kCommandIntervalMs) {
    this->last_tx_ms_ = now;
    this->send_commands_(false);
  }
}

void OpenQuattChillLink::receive_(uint32_t now) {
  uint8_t frame[cl::kMaxFrameLen + 1];
  for (uint8_t n = 0; n < MAX_FRAMES_PER_LOOP; n++) {
    struct sockaddr_storage from{};
    socklen_t from_len = sizeof(from);
    const ssize_t len =
        this->socket_->recvfrom(frame, sizeof(frame), reinterpret_cast<struct sockaddr*>(&from), &from_len);
    if (len <= 0) return;
    uint32_t ip = 0;
    if (static_cast<size_t>(len) > cl::kMaxFrameLen ||
        !socket::sockaddr_to_ipv4(reinterpret_cast<struct sockaddr*>(&from), &ip)) {
      continue;
    }
    const cl::RxResult result =
        cl::master_receive(this->master_(), frame, static_cast<size_t>(len), ip, now, fresh_random());
    if (result == cl::RxResult::MALFORMED || result == cl::RxResult::REJECTED) {
      ESP_LOGV(TAG, "Dropped frame (%s)", result == cl::RxResult::MALFORMED ? "malformed" : "replay");
    }
  }
}

bool OpenQuattChillLink::send_slot_command_(uint8_t slot, cl::Mode mode, float setpoint, cl::FanMode fan,
                                            bool flow_test, cl::Purge purge, uint8_t startup_sound, cl::OnOff on_off,
                                            int16_t presses_handled) {
  if (this->socket_ == nullptr || !network::is_connected()) return false;
  uint8_t frame[cl::kMaxFrameLen];
  const size_t len = cl::master_build_command(this->master_(), slot, mode, setpoint, frame, sizeof(frame), fan,
                                              flow_test, purge, startup_sound, on_off, presses_handled);
  if (len == 0) return false;
  struct sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(this->port_);
  to.sin_addr.s_addr = this->master_().slots[slot].ip;
  if (this->socket_->sendto(frame, len, 0, reinterpret_cast<struct sockaddr*>(&to), sizeof(to)) < 0) {
    ESP_LOGV(TAG, "Command to Chill %u failed: errno %d", slot + 1, errno);
    return false;
  }
  return true;
}

void OpenQuattChillLink::send_commands_(bool force_off) {
  for (uint8_t i = 0; i < this->slot_count_; i++) {
    Slot& s = this->slots_[i];
    cl::Mode mode = cl::Mode::OFF;
    float setpoint = NAN;
    if (!force_off && s.command_mode != nullptr && s.command_mode->has_state()) {
      const float raw = s.command_mode->state;
      if (raw == 1.0f) mode = cl::Mode::COOL;
      if (raw == 2.0f) mode = cl::Mode::HEAT;
      if (s.command_setpoint != nullptr && s.command_setpoint->has_state()) setpoint = s.command_setpoint->state;
    }
    // The flow test only rides on an off command: never while the coordination runs the unit.
    const bool flow_test_wanted = !force_off && mode == cl::Mode::OFF && s.flow_test != nullptr && s.flow_test->state;
    const bool flow_test = cl::flow_test_gate_request(s.flow_test_gate, flow_test_wanted);
    const cl::Purge purge = !force_off && mode == cl::Mode::OFF ? this->slot_purge_(i) : cl::Purge::NONE;
    const uint32_t now = millis();
    // The user's on/off and the presses handled, for a controller with a button. Going quiet (support
    // switched off) the unit is off, and no press is taken any more.
    cl::OnOff on_off = cl::OnOff::UNKNOWN;
    int16_t presses_handled = -1;
    if (this->slot_takes_button_state_(i, now)) {
      on_off = force_off ? cl::OnOff::OFF : s.on_off;
      // The bound session: a controller that restarted binds a new one before its first telemetry.
      const bool same_session = s.presses_session == this->master_().slots[i].session.nonce;
      presses_handled = !force_off && same_session ? s.presses_handled : -1;
    }
    if (this->send_slot_command_(i, mode, setpoint, this->slot_fan_mode_(i), flow_test, purge,
                                 this->slot_startup_sound_(i, now), on_off, presses_handled))
      cl::flow_test_gate_sent(s.flow_test_gate, flow_test);
  }
}

// The coordination keeps this unit off (no cooling or heating command).
bool OpenQuattChillLink::slot_commands_off_(uint8_t slot) const {
  const Slot& s = this->slots_[slot];
  if (s.command_mode == nullptr || !s.command_mode->has_state()) return true;
  return s.command_mode->state != 1.0f && s.command_mode->state != 2.0f;
}

// The select's options are "uit", "klep dicht" and "klep open".
cl::Purge OpenQuattChillLink::slot_purge_(uint8_t slot) const {
  const select::Select* chooser = this->slots_[slot].purge;
  if (chooser == nullptr || !chooser->has_state()) return cl::Purge::NONE;
  const auto option = chooser->current_option();
  if (option == "klep dicht") return cl::Purge::VALVE_CLOSED;
  if (option == "klep open") return cl::Purge::VALVE_OPEN;
  return cl::Purge::NONE;
}

// Ends a purge request after PURGE_MAX_MS or when the coordination wants the unit running.
void OpenQuattChillLink::update_purge_(uint8_t slot, uint32_t now) {
  Slot& s = this->slots_[slot];
  if (s.purge == nullptr) return;
  if (this->slot_purge_(slot) == cl::Purge::NONE) {
    s.purge_active = false;
    return;
  }
  if (!s.purge_active) {
    s.purge_active = true;
    s.purge_since_ms = now;
  }
  const bool expired = static_cast<uint32_t>(now - s.purge_since_ms) >= PURGE_MAX_MS;
  if (expired || !this->slot_commands_off_(slot)) {
    ESP_LOGI(TAG, "Chill %u purge request ends (%s)", slot + 1, expired ? "timed out" : "unit commanded to run");
    s.purge->make_call().set_option("uit").perform();
    s.purge_active = false;
  }
}

// Ends a flow test request once the controller reports the outcome of the run it started,
// when the coordination wants the unit running, or after FLOW_TEST_MAX_MS.
void OpenQuattChillLink::update_flow_test_(uint8_t slot, uint32_t now) {
  Slot& s = this->slots_[slot];
  if (s.flow_test == nullptr) return;
  if (!s.flow_test->state) {
    s.flow_test_active = false;
    return;
  }
  if (!s.flow_test_active) {
    s.flow_test_active = true;
    s.flow_test_running_seen = false;
    s.flow_test_since_ms = now;
  }
  const cl::Telemetry* telemetry =
      this->support_enabled_() && this->socket_ != nullptr ? cl::master_telemetry(this->master_(), slot, now) : nullptr;
  const cl::FlowTest state = telemetry != nullptr ? telemetry->flow_test : cl::FlowTest::UNSUPPORTED;
  if (state == cl::FlowTest::RUNNING) s.flow_test_running_seen = true;
  const bool reported = s.flow_test_running_seen && state != cl::FlowTest::RUNNING && state != cl::FlowTest::IDLE &&
                        state != cl::FlowTest::UNSUPPORTED;
  const bool expired = static_cast<uint32_t>(now - s.flow_test_since_ms) >= FLOW_TEST_MAX_MS;
  if (reported || expired || !this->slot_commands_off_(slot)) {
    ESP_LOGI(TAG, "Chill %u flow test request ends (%s)", slot + 1,
             reported  ? "result reported"
             : expired ? "timed out"
                       : "unit commanded to run");
    s.flow_test->turn_off();
    s.flow_test_active = false;
  }
}

// The select's options are "laag", "normaal" and "hoog"; anything else keeps the controller's own setting.
cl::FanMode OpenQuattChillLink::slot_fan_mode_(uint8_t slot) const {
  const select::Select* chooser = this->slots_[slot].fan_mode;
  if (chooser == nullptr || !chooser->has_state()) return cl::FanMode::DEFAULT;
  const auto option = chooser->current_option();
  if (option == "laag") return cl::FanMode::LOW;
  if (option == "normaal") return cl::FanMode::NORMAL;
  if (option == "hoog") return cl::FanMode::HIGH;
  return cl::FanMode::DEFAULT;
}

// The chosen sound only goes to a controller whose telemetry says it takes it: older controllers
// reject a longer command. "zoals op de controller" (no kStartupSounds key) and anything else
// keeps the controller's own setting.
uint8_t OpenQuattChillLink::slot_startup_sound_(uint8_t slot, uint32_t now) {
  const select::Select* chooser = this->slots_[slot].startup_sound;
  if (chooser == nullptr || !chooser->has_state()) return cl::kStartupSoundKeep;
  const cl::Telemetry* telemetry = cl::master_telemetry(this->master_(), slot, now);
  if (telemetry == nullptr || (telemetry->features & cl::kFeatureStartupSound) == 0) return cl::kStartupSoundKeep;
  return cl::startup_sound_id(chooser->current_option().c_str());
}

// The user's on/off and the presses handled only go to a controller whose telemetry says it has a
// button (it takes the longer command).
bool OpenQuattChillLink::slot_takes_button_state_(uint8_t slot, uint32_t now) {
  const cl::Telemetry* telemetry = cl::master_telemetry(this->master_(), slot, now);
  return telemetry != nullptr && (telemetry->features & cl::kFeatureButton) != 0;
}

void OpenQuattChillLink::apply_pairing_(uint8_t slot) {
  Slot& s = this->slots_[slot];
  s.pairing_dirty = false;
  cl::PeerId peer;
  const bool valid = s.peer_id != nullptr && s.has_key && cl::parse_id(s.peer_id->state.c_str(), peer);
  bool duplicate = false;
  for (uint8_t other = 0; valid && other < this->slot_count_; other++) {
    duplicate |= other != slot && this->master_().slots[other].paired && this->master_().slots[other].peer == peer;
  }
  const cl::MasterSlot& current = this->master_().slots[slot];
  const bool unchanged = valid && !duplicate && current.paired && current.peer == peer && current.key.k0 == s.key.k0 &&
                         current.key.k1 == s.key.k1;
  if (unchanged) return;
  // Whatever the slot pointed at before gets a final off before it is forgotten;
  // the controller's own timeout is the backstop when this cannot be delivered.
  if (current.paired) {
    this->send_slot_command_(slot, cl::Mode::OFF, NAN);
    // The controller it held is free again: a slot refused as its duplicate gets another look.
    for (uint8_t other = 0; other < this->slot_count_; other++) {
      if (other != slot) this->slots_[other].pairing_dirty = true;
    }
  }
  if (!valid || duplicate) {
    if (duplicate) ESP_LOGW(TAG, "Chill %u: that controller is already paired in another slot", slot + 1);
    if (current.paired) ESP_LOGI(TAG, "Chill %u unpaired", slot + 1);
    cl::master_unpair(this->master_(), slot);
    return;
  }
  cl::master_pair(this->master_(), slot, peer, s.key);
  char id[2 * cl::kIdLen + 1];
  cl::format_id(peer, id);
  ESP_LOGI(TAG, "Chill %u paired with controller %s", slot + 1, id);
}

void OpenQuattChillLink::publish_slot_(uint8_t slot, uint32_t now) {
  Slot& s = this->slots_[slot];
  const cl::LinkState state = this->support_enabled_() && this->socket_ != nullptr
                                  ? cl::master_link_state(this->master_(), slot, now)
                                  : cl::LinkState::DISABLED;
  const bool connected = state == cl::LinkState::CONNECTED;
  const cl::Status& status = this->master_().slots[slot].status;
  // Everything but a fresh, authenticated status reads as "not connected, no flow".
  if (s.link != nullptr) s.link->publish_state(connected);
  if (s.flow != nullptr) s.flow->publish_state(connected && status.flow_ok);
  if (s.fault != nullptr) s.fault->publish_state(connected && status.fault);
  if (s.running != nullptr) s.running->publish_state(connected && status.running);
  publish_if_changed(s.water_out, connected ? status.water_out_c : NAN);
  // Fresh, authenticated telemetry from the same controller (master_telemetry), else unknown.
  const cl::Telemetry* telemetry = connected ? cl::master_telemetry(this->master_(), slot, now) : nullptr;
  publish_if_changed(s.water_in, telemetry != nullptr ? telemetry->water_in_c : NAN);
  publish_if_changed(s.room, telemetry != nullptr ? telemetry->room_c : NAN);
  publish_if_changed(s.humidity, telemetry != nullptr && telemetry->humidity_pct >= 0
                                     ? static_cast<float>(telemetry->humidity_pct)
                                     : NAN);
  publish_if_changed(s.reported_mode, connected ? static_cast<float>(status.active_mode) : 0.0f);
  const cl::WaterTank tank = connected ? status.tank : cl::WaterTank::UNKNOWN;
  if (s.water_tank != nullptr && (!s.tank_published || s.published_tank != tank)) {
    s.water_tank->publish_state(cl::water_tank_name(tank));
    s.published_tank = tank;
    s.tank_published = true;
  }
  this->publish_telemetry_(slot, now);
  if (!s.state_published || s.published_state != state) {
    if (s.state_published) {
      ESP_LOGI(TAG, "Chill %u link: %s -> %s", slot + 1, cl::link_state_name(s.published_state),
               cl::link_state_name(state));
    }
    if (s.link_state != nullptr) s.link_state->publish_state(cl::link_state_name(state));
    s.published_state = state;
    s.state_published = true;
  }
  if (state == cl::LinkState::AUTH_FAILED &&
      (s.last_auth_warning_ms == 0 ||
       static_cast<uint32_t>(now - s.last_auth_warning_ms) >= AUTH_WARNING_INTERVAL_MS)) {
    s.last_auth_warning_ms = now == 0 ? 1 : now;
    ESP_LOGW(TAG, "Chill %u: frames from the paired controller fail authentication; check the pairing code", slot + 1);
  }
}

bool OpenQuattChillLink::slot_attention(uint8_t slot, cl::Attention& attention, int32_t& minutes) {
  if (this->is_failed() || slot >= this->slot_count_ || !this->support_enabled_() || this->socket_ == nullptr)
    return false;
  const uint32_t now = millis();
  if (cl::master_link_state(this->master_(), slot, now) != cl::LinkState::CONNECTED) return false;
  const cl::Telemetry* telemetry = cl::master_telemetry(this->master_(), slot, now);
  if (telemetry == nullptr || telemetry->attention == cl::Attention::UNSUPPORTED) return false;
  attention = telemetry->attention;
  minutes = telemetry->attention_min;
  return true;
}

bool OpenQuattChillLink::slot_button(uint8_t slot, uint8_t& presses, uint32_t& session) {
  if (this->is_failed() || slot >= this->slot_count_ || !this->support_enabled_() || this->socket_ == nullptr)
    return false;
  return cl::master_button(this->master_(), slot, millis(), presses, session);
}

void OpenQuattChillLink::set_slot_button_state(uint8_t slot, cl::OnOff on_off, int16_t presses_handled,
                                               uint32_t session) {
  if (slot >= cl::kMaxSlots) return;
  Slot& s = this->slots_[slot];
  s.on_off = on_off;
  s.presses_handled = presses_handled;
  s.presses_session = session;
}

// Display values only, as one JSON text so a unit costs a single entity; "{}" when nothing fresh.
void OpenQuattChillLink::publish_telemetry_(uint8_t slot, uint32_t now) {
  Slot& s = this->slots_[slot];
  if (s.telemetry == nullptr) return;
  char* published = this->state_storage_[0].telemetry_json[slot];
  char json[cl::kTelemetryJsonBudget + 1];
  const cl::Telemetry* telemetry =
      this->support_enabled_() && this->socket_ != nullptr ? cl::master_telemetry(this->master_(), slot, now) : nullptr;
  if (telemetry == nullptr || cl::telemetry_json(*telemetry, json, sizeof(json)) == 0) {
    json[0] = '{';
    json[1] = '}';
    json[2] = '\0';
  }
  if (s.telemetry_published && strcmp(json, published) == 0) return;
  memcpy(published, json, sizeof(json));
  s.telemetry_published = true;
  s.telemetry->publish_state(published);
}

void OpenQuattChillLink::publish_discovered_() {
  if (this->discovered_ == nullptr) return;
  char* published = this->state_storage_[0].discovered_json;
  char json[cl::kDiscoveryJsonBudget + 1];
  if (cl::discovery_json(this->master_(), json, sizeof(json)) == 0) return;
  if (this->discovered_published_ && strcmp(json, published) == 0) return;
  memcpy(published, json, sizeof(json));
  this->discovered_published_ = true;
  this->discovered_->publish_state(published);
}

void OpenQuattChillLink::dump_config() {
  if (!this->state_storage_) {
    ESP_LOGCONFIG(TAG, "OpenQuatt Chill link: no state (PSRAM allocation failed)");
    return;
  }
  char id[2 * cl::kIdLen + 1];
  cl::format_id(this->master_().self, id);
  ESP_LOGCONFIG(TAG,
                "OpenQuatt Chill link:\n"
                "  UDP port: %u\n"
                "  Slots: %u\n"
                "  Own id: %s",
                this->port_, this->slot_count_, id);
}

}  // namespace esphome::openquatt_chill_link
