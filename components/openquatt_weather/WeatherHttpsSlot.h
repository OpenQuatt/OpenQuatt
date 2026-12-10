#pragma once

#include <atomic>

namespace esphome::openquatt_weather {

// One slot for manifest checks, HTTP OTA, Open-Meteo (including location lookup) and the cloud
// check-in session. A failed attempt marks the slot wanted, so a long holder can give it up.
class HttpsSlot {
 public:
  bool try_acquire() {
    if (!busy_.exchange(true, std::memory_order_acquire)) return true;
    wanted_.store(true, std::memory_order_release);
    return false;
  }
  bool try_acquire_weather() { return !manifest_waiting_.load(std::memory_order_acquire) && try_acquire(); }
  void set_manifest_waiting(bool waiting) { manifest_waiting_.store(waiting, std::memory_order_release); }
  bool wanted() const { return wanted_.load(std::memory_order_acquire); }
  void release() {
    wanted_.store(false, std::memory_order_relaxed);
    busy_.store(false, std::memory_order_release);
  }

 private:
  std::atomic<bool> busy_{false};
  std::atomic<bool> manifest_waiting_{false};
  std::atomic<bool> wanted_{false};
};

inline HttpsSlot https_slot;

}  // namespace esphome::openquatt_weather
