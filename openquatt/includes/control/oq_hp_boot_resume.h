#pragma once

#include <cmath>
#include <cstdint>

namespace oq_boot_resume {
// These are controller deadlines, independent of the ODU's nominal 120 s
// watchdog: successful Modbus reads also feed that watchdog.
constexpr uint32_t SAFETY_ACQUISITION_MS = 45000U;
constexpr uint32_t INPUT_ACQUISITION_MS = 120000U;
constexpr uint32_t OT_RECOVERY_LIMIT_MS = 300000U;
constexpr uint32_t OT_HANDOVER_SETTLE_MS = 10000U;  // Two 5 s strategy/actuator ticks.
constexpr uint32_t TELEMETRY_FRESH_MS = 15000U;
constexpr uint32_t COMMAND_FRESH_MS = 45000U;  // Existing slow polling: 30 s.
constexpr uint32_t PROTECTION_HOLD_MS = 180000U;

enum class Phase : uint8_t { DISABLED, ACQUIRING, RESUMED, STOP_REQUIRED };

struct Sample {
  float value{NAN};
  uint32_t at_ms{0};
  bool seen{false};
  void observe(float next, uint32_t now) {
    value = next;
    at_ms = now;
    seen = true;
  }
  bool fresh(uint32_t now, uint32_t age) const {
    return seen && std::isfinite(value) && static_cast<uint32_t>(now - at_ms) <= age;
  }
};

// One-shot, main-loop-owned acquisition. No persistence, allocation or task.
class Policy {
 public:
  void begin(bool eligible, uint32_t now, bool live = false) {
    phase_ = eligible ? Phase::ACQUIRING : Phase::DISABLED;
    started_ms_ = now;
    live_ = live;
  }
  bool observe(uint16_t address, float value, uint32_t now) {
    Sample* sample = address == 3999   ? &requested_mode_
                     : address == 1999 ? &requested_level_
                     : address == 2099 ? &actual_mode_
                     : address == 2103 ? &frequency_
                                       : nullptr;
    if (sample == nullptr) return false;
    sample->observe(value, now);
    if (phase_ != Phase::ACQUIRING) return false;
    const bool valid =
        std::isfinite(value) && ((address == 3999 || address == 2099) ? value == 2.0f
                                 : address == 1999 ? value >= 1.0f && value <= 20.0f && std::floor(value) == value
                                                   : value > 0.5f);
    // A stopping/stopped ODU must never be restarted by acquiring more inputs.
    if (!valid) cancel();
    return !valid;
  }
  void cancel() {
    if (phase_ == Phase::ACQUIRING) phase_ = Phase::STOP_REQUIRED;
  }
  bool pending(uint32_t now) const {
    if (phase_ != Phase::ACQUIRING) return false;
    const uint32_t elapsed = now - started_ms_;
    if (elapsed < INPUT_ACQUISITION_MS) return true;
    return waiting_for_ot_ && elapsed < OT_RECOVERY_LIMIT_MS &&
           (!ot_recovered_ || static_cast<uint32_t>(now - ot_recovered_ms_) < OT_HANDOVER_SETTLE_MS);
  }
  bool expire(uint32_t now) {
    if (phase_ != Phase::ACQUIRING || pending(now)) return false;
    cancel();
    return true;
  }
  bool safety_seen() const { return safety_seen_; }
  bool live() const { return live_; }
  bool stop_required(uint32_t now) const {
    return phase_ == Phase::STOP_REQUIRED || (phase_ == Phase::ACQUIRING && !pending(now));
  }
  bool readback_ready(uint32_t now) const {
    return requested_mode_.fresh(now, TELEMETRY_FRESH_MS) && requested_mode_.value == 2.0f &&
           requested_level_.fresh(now, COMMAND_FRESH_MS) && requested_level_.value >= 1.0f &&
           requested_level_.value <= 20.0f && actual_mode_.fresh(now, TELEMETRY_FRESH_MS) &&
           actual_mode_.value == 2.0f && frequency_.fresh(now, TELEMETRY_FRESH_MS) && frequency_.value > 0.5f;
  }
  int level() const {
    return requested_level_.seen && std::isfinite(requested_level_.value) && requested_level_.value >= 1.0f &&
                   requested_level_.value <= 20.0f
               ? static_cast<int>(requested_level_.value)
               : 0;
  }
  int update(uint32_t now, bool abort, bool safety_ready, bool inputs_ready, bool allow_resume,
             bool awaiting_ot = false) {
    if (!pending(now)) {
      cancel();
      return 0;
    }
    safety_ready = safety_ready && readback_ready(now);
    if (abort || (safety_seen_ && !safety_ready) ||
        ((!safety_ready || (live_ && !safety_seen_)) &&
         static_cast<uint32_t>(now - started_ms_) >= SAFETY_ACQUISITION_MS)) {
      cancel();
      return 0;
    }
    safety_seen_ = safety_seen_ || safety_ready;
    // Extend only from the same boot, after positive running and safety proof.
    if (live_ && safety_ready && awaiting_ot && !ot_recovered_) waiting_for_ot_ = true;
    if (waiting_for_ot_ && !awaiting_ot && !ot_recovered_) {
      ot_recovered_ = true;
      ot_recovered_ms_ = now;
    }
    if (ot_recovered_ && awaiting_ot) {
      cancel();  // A second source outage must not renew this boot window.
      return 0;
    }
    if (!safety_ready || !inputs_ready || !allow_resume || (live_ && awaiting_ot)) return 0;
    phase_ = Phase::RESUMED;
    resumed_ms_ = now;
    return level();
  }
  bool pump_handoff_ready(uint32_t now) const {
    return phase_ == Phase::RESUMED &&
           static_cast<uint32_t>(now - resumed_ms_) < (live_ ? TELEMETRY_FRESH_MS : PROTECTION_HOLD_MS);
  }
  bool protection_hold(uint32_t now) const {
    // Live recovery bridges only the cached request/strategy tick; planned
    // handoff retains the existing defrost/oil-return protection tail.
    return phase_ == Phase::RESUMED &&
           static_cast<uint32_t>(now - resumed_ms_) < (live_ ? OT_HANDOVER_SETTLE_MS : PROTECTION_HOLD_MS);
  }

 private:
  Phase phase_{Phase::DISABLED};
  bool safety_seen_{false};
  bool live_{false}, waiting_for_ot_{false}, ot_recovered_{false};
  uint32_t started_ms_{0}, resumed_ms_{0}, ot_recovered_ms_{0};
  Sample requested_mode_, requested_level_, actual_mode_, frequency_;
};
}  // namespace oq_boot_resume
