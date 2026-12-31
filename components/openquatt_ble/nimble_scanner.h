#pragma once

#include "esphome/core/defines.h"

#include <array>
#include <atomic>
#include <mutex>

#include "PsramBuffer.h"

struct ble_gap_event;

namespace esphome::openquatt_ble {

class NimbleScanner {
 public:
  static constexpr size_t QUEUE_CAPACITY = 16;
  struct Packet {
    uint64_t address;
    uint32_t received_at;
    int8_t rssi;
    bool connectable_public, scan_response;
    uint8_t length;
    std::array<uint8_t, 31> data;
  };

  void set_enabled(bool enabled);
  void shutdown();
  bool started() const { return started_; }
  void service(uint32_t now, bool active = false);
  bool pop(Packet& packet);
  bool pause_scan();
  bool ready() const { return !failed_ && enabled_ && synced_ && active_scan_ != 0; }
  bool failed() const { return failed_; }

 private:
  static void host_task_(void*);
  static void on_sync_();
  static void on_reset_(int reason);
  static int on_gap_(ble_gap_event* event, void* arg);

  static NimbleScanner* instance_;
  openquatt_common::PsramObjectArray<Packet, QUEUE_CAPACITY> queue_;
  std::mutex queue_lock_;
  size_t head_{}, count_{};
  std::atomic<bool> enabled_{false}, synced_{false};
  std::atomic<uintptr_t> active_scan_{};
  uintptr_t next_scan_{};
  bool started_{}, failed_{}, requesting_responses_{}, retry_passive_{};
  uint32_t last_scan_attempt_{}, active_failure_{};
};

}  // namespace esphome::openquatt_ble
