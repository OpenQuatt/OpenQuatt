#pragma once

#include <mutex>

#include "PsramBuffer.h"
#include "ble_registry.h"
#include "esphome/core/component.h"
#include "nimble_scanner.h"
#include "switchbot.h"

namespace esphome::openquatt_web_auth {
class OpenQuattWebAuth;
}
namespace esphome::openquatt_ble {
enum class Submit { ACCEPTED, BUSY, CONFLICT, INVALID, UNAVAILABLE };

class OpenQuattBle : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::WIFI; }
  void on_safe_shutdown() override {
    if (state_) scanner_.shutdown();
#ifdef USE_WIFI
    set_roaming_suppressed_(false);
#endif
  }
  void set_web_auth(openquatt_web_auth::OpenQuattWebAuth* auth) { auth_ = auth; }
  openquatt_web_auth::OpenQuattWebAuth* web_auth() const { return auth_; }
  bool snapshot(BleSnapshot& out);
  Submit submit_config(const BleConfig& candidate, uint32_t expected_revision);
  Submit submit_reset(uint32_t expected_revision);
  Submit submit_scan(bool active, uint32_t expected_revision);

 private:
  friend float room_temperature(uint32_t now_ms);
  friend uint32_t room_generation();
  friend DewPointInput dew_point(uint32_t now_ms);
  enum class Command { NONE, CONFIG, START, STOP, RESET };
  struct PollSlot {
    uint64_t mac{};
    uint32_t last{}, delay{};
    uint16_t handle{};
    uint8_t failures{};
  };
  struct State {
    BleConfig config{}, candidate{};
    Measurement paired[CAPACITY]{}, discovered[CAPACITY]{};
    PollSlot polls[2 * CAPACITY]{};
    uint32_t poll_revision{}, poll_search{}, last_resume{};
    bool poll_paired{};
    uint32_t recovery_epoch{}, search_start{}, room_generation{};
    RadioStart radio_start{};
    SwitchBotDiscovery switchbot{};
    size_t discoveries{};
    Command command{};
    bool searching{}, ready{}, driver_failed{}, storage_error{}, storage_unknown{true};
    bool start_on_first_loop{}, unknown_requires_dew{true};
  };
#ifdef USE_WIFI
  void set_roaming_suppressed_(bool suppress);
  bool roaming_suppressed_{};
#endif
  void register_http_handlers();
  void observe_(const NimbleScanner::Packet& adv);
  void schedule_(const NimbleScanner::Packet& adv, bool paired);
  void collect_(uint32_t now);
  void ingest_(uint64_t mac, const Frame& f, int rssi, uint32_t now);
  void apply_(uint32_t now);
  void radio_(bool enabled);
  Submit admission_(uint32_t expected, bool reset = false);
  bool observed_(const BleConfig& candidate, uint32_t now) const;
  openquatt_common::PsramObjectArray<State, 1> state_;
  bool missing_state_requires_dew_{true};
  std::mutex lock_;
  NimbleScanner scanner_;
  openquatt_web_auth::OpenQuattWebAuth* auth_{};
};
float room_temperature(uint32_t now_ms);
uint32_t room_generation();
DewPointInput dew_point(uint32_t now_ms);
}  // namespace esphome::openquatt_ble
