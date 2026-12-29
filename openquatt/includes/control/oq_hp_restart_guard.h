#pragma once

#include <cstdint>

namespace oq_hp_restart_guard {

class Policy {
 public:
  Policy() = default;
  Policy(uint32_t minimum_off_ms, uint32_t freshness_ms, uint32_t credit_ms = 0)
      : minimum_off_ms_(minimum_off_ms),
        freshness_ms_(minimum_off_ms <= MAX_INTERVAL_MS && freshness_ms <= MAX_INTERVAL_MS ? freshness_ms : 0) {
    if (configured()) credit_ms_ = credit_ms < minimum_off_ms ? credit_ms : minimum_off_ms;
  }

  bool configured() const { return freshness_ms_ != 0; }
  bool credit_pending() const { return !stop_confirmed_ && credit_ms_ != 0; }

  void observe_stopped(uint32_t now_ms) {
    if (!configured()) return;
    if (stop_confirmed_) credit_ms_ = fresh_(now_ms) ? credit_at_(now_ms) : 0;
    stop_confirmed_ = true;
    last_observation_ms_ = now_ms;
  }

  void invalidate() {
    stop_confirmed_ = false;
    credit_ms_ = 0;
  }

  bool can_start(uint32_t now_ms) const {
    return configured() && fresh_(now_ms) && credit_at_(now_ms) >= minimum_off_ms_;
  }

  uint32_t remaining_ms(uint32_t now_ms) const {
    if (!configured()) return UINT32_MAX;
    if (!fresh_(now_ms)) return minimum_off_ms_;
    const uint32_t credit_ms = credit_at_(now_ms);
    return credit_ms >= minimum_off_ms_ ? 0 : minimum_off_ms_ - credit_ms;
  }

  uint32_t snapshot_credit_ms(uint32_t now_ms) const {
    if (!configured() || !fresh_(now_ms)) return 0;
    return credit_ms_;
  }

 private:
  static constexpr uint32_t MAX_INTERVAL_MS = 0x7FFFFFFFU;

  bool fresh_(uint32_t now_ms) const {
    return stop_confirmed_ && static_cast<uint32_t>(now_ms - last_observation_ms_) <= freshness_ms_;
  }

  uint32_t credit_at_(uint32_t now_ms) const {
    const uint32_t elapsed = now_ms - last_observation_ms_;
    return elapsed >= minimum_off_ms_ - credit_ms_ ? minimum_off_ms_ : credit_ms_ + elapsed;
  }

  uint32_t minimum_off_ms_{0};
  uint32_t freshness_ms_{0};
  uint32_t credit_ms_{0};
  uint32_t last_observation_ms_{0};
  bool stop_confirmed_{false};
};

}  // namespace oq_hp_restart_guard
