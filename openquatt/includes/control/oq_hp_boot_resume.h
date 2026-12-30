#pragma once

#include <cmath>
#include <cstdint>

namespace oq_boot_resume {
// These are controller deadlines, independent of the ODU's nominal 120 s
// watchdog: successful Modbus reads also feed that watchdog.
constexpr uint32_t SAFETY_ACQUISITION_MS = 60000U;
constexpr uint32_t INPUT_ACQUISITION_MS = 120000U;
constexpr uint32_t OT_LIMIT_MS = 300000U;
constexpr uint32_t TELEMETRY_FRESH_MS = 15000U;
constexpr uint32_t COMMAND_FRESH_MS = 45000U;  // Existing slow polling: 30 s.

enum class Phase : uint8_t { DISABLED, ACQUIRING, INITIALIZED, VERIFYING, STOP_REQUIRED };

struct Safety {
  bool abort, ready;
  bool cycle{false}, wait_ot{false};
};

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
    *this = Policy{};
    phase_ = eligible ? Phase::ACQUIRING : Phase::DISABLED;
    started_ms_ = now;
    live_ = live;
  }
  void observe(uint16_t address, float value, uint32_t now, bool protected_cycle = false) {
    Sample* sample = address == 3999   ? &requested_mode_
                     : address == 1999 ? &requested_level_
                     : address == 2099 ? &actual_mode_
                     : address == 2103 ? &frequency_
                                       : nullptr;
    if (sample == nullptr) return;
    sample->observe(value, now);
    if (!active()) return;
    const uint8_t bit = address == 3999 ? 1 : address == 1999 ? 2 : 0;
    if (reading_ & bit) {
      reading_ &= ~bit;
      if (address == 3999 ? value == 2 : value == expected_)
        confirmed_ |= bit;
      else
        confirmed_ &= ~bit;
    }
    // Reject an unexplained pause immediately, even if a later poll reports a running compressor.
    const bool valid =
        std::isfinite(value) &&
        (address == 3999   ? value == 2
         : address == 2099 ? value == 2 || value == 4
         : address == 1999
             ? value >= 1 && value <= 20 && std::floor(value) == value
             : value > 0.5f || (value >= 0 && actual_mode_.fresh(now, TELEMETRY_FRESH_MS) &&
                                (actual_mode_.value == 4 || (actual_mode_.value == 2 && protected_cycle))));
    if ((address == 2099 && value == 4) || (address == 2103 && value <= 0.5f)) suspend_();
    if (!valid) cancel();
  }
  const Sample& actual_mode() const { return actual_mode_; }
  bool initialized() const { return phase_ == Phase::INITIALIZED || phase_ == Phase::VERIFYING; }
  bool verifying_level(int physical) const {
    return phase_ == Phase::VERIFYING && physical > 0 && expected_ == physical;
  }
  bool holding(uint32_t now) const { return pending(now) && phase_ != Phase::VERIFYING; }

  // The actual physical level, after normal limits. Repeating the same decision
  // must not erase a valid read while the other register is still outstanding.
  void expect(int physical) {
    if (phase_ != Phase::VERIFYING) return;
    if (physical <= 0 || physical > 20) return cancel();
    if (physical == expected_) return;
    expected_ = physical;
    reading_ = confirmed_ = 0;
  }
  // Invalidate only the registers actually sent, including retries and FC16 ranges.
  void poll(uint16_t first, uint16_t count = 1, bool write = false) {
    reading_ = 0;
    if (phase_ != Phase::VERIFYING || !expected_) return;
    const uint32_t end = static_cast<uint32_t>(first) + count;
    const uint8_t mask = (first <= 3999 && end > 3999 ? 1 : 0) | (first <= 1999 && end > 1999 ? 2 : 0);
    if (write)
      confirmed_ &= ~mask;
    else
      reading_ = mask;
  }
  // A POWERON attempt alone does not establish a running cycle. Keep the ordinary
  // startup inhibit until telemetry arrives. Never defer a known run or a planned stop.
  bool awaiting_first_sample(uint32_t now) const {
    return live_ && !actual_mode_.seen && !frequency_.seen && !requested_mode_.seen && !requested_level_.seen &&
           static_cast<uint32_t>(now - started_ms_) < SAFETY_ACQUISITION_MS;
  }
  bool standby(uint32_t now) const {
    return actual_mode_.fresh(now, TELEMETRY_FRESH_MS) && actual_mode_.value == 0 &&
           frequency_.fresh(now, TELEMETRY_FRESH_MS) && frequency_.value == 0;
  }
  bool active() const { return phase_ == Phase::ACQUIRING || initialized(); }
  void cancel() {
    if (active()) phase_ = Phase::STOP_REQUIRED;
  }
  bool pending(uint32_t now) const {
    // An already observed ODU cycle can finish, but cannot extend admission.
    return active() && (within_window_(now) || (proof_ == Proof::ODU && readback_ready(now, true)));
  }
  bool stop_required(uint32_t now) const { return phase_ == Phase::STOP_REQUIRED || (active() && !pending(now)); }
  template <typename Output>
  bool needs_stop(uint32_t now, const Output& out) const {
    // A cold boot without any sample is not evidence of a running compressor.
    return stop_required(now) && !(out.run_state == decltype(out.run_state)::UNKNOWN && awaiting_first_sample(now)) &&
           !(out.passive_standby && standby(now));
  }
  bool readback_ready(uint32_t now, bool cycle = false) const {
    return requested_mode_.fresh(now, TELEMETRY_FRESH_MS) && requested_mode_.value == 2.0f &&
           requested_level_.fresh(now, COMMAND_FRESH_MS) && requested_level_.value >= 1.0f &&
           requested_level_.value <= 20.0f && actual_mode_.fresh(now, TELEMETRY_FRESH_MS) &&
           (actual_mode_.value == 2 || (cycle && actual_mode_.value == 4)) &&
           frequency_.fresh(now, TELEMETRY_FRESH_MS) && (cycle ? frequency_.value >= 0 : frequency_.value > 0.5f);
  }
  int level() const {
    return requested_level_.seen && std::isfinite(requested_level_.value) && requested_level_.value >= 1.0f &&
                   requested_level_.value <= 20.0f
               ? static_cast<int>(requested_level_.value)
               : 0;
  }
  int update(uint32_t now, Safety safety, bool can_apply) {
    if (!pending(now) || (!safety.cycle && !within_window_(now))) {
      cancel();
      return 0;
    }
    const bool ready = safety.ready && readback_ready(now, safety.cycle);
    if (safety.abort || (proof_ != Proof::NONE && !ready) ||
        (proof_ == Proof::NONE && static_cast<uint32_t>(now - started_ms_) >= SAFETY_ACQUISITION_MS)) {
      cancel();
      return 0;
    }
    if (!ready) return 0;
    proof_ = safety.cycle ? Proof::ODU : Proof::HEATING;
    // Early OT recovery restores the ordinary deadline. A later recovery
    // must still allow the normal command and readback inside the original OT window.
    if (static_cast<uint32_t>(now - started_ms_) < INPUT_ACQUISITION_MS) waited_ot_ = safety.wait_ot;
    if (safety.cycle || safety.wait_ot) {
      suspend_();
      return 0;
    }
    if (!can_apply) return 0;
    // The first pass seeds the real cycle. Writes stay blocked until regular dispatch and request have run.
    if (initialized()) {
      phase_ = confirmed_ == 3 && requested_level_.value == expected_ ? Phase::DISABLED : Phase::VERIFYING;
      return 0;
    }
    phase_ = Phase::INITIALIZED;
    return level();
  }

 private:
  void suspend_() {
    if (initialized()) phase_ = Phase::INITIALIZED;
    expected_ = reading_ = confirmed_ = 0;
  }
  Phase phase_{Phase::DISABLED};
  uint8_t reading_{0}, expected_{0}, confirmed_{0};
  bool within_window_(uint32_t now) const {
    return static_cast<uint32_t>(now - started_ms_) < (waited_ot_ ? OT_LIMIT_MS : INPUT_ACQUISITION_MS);
  }
  enum class Proof : uint8_t { NONE, HEATING, ODU };
  Proof proof_{Proof::NONE};
  bool live_{false}, waited_ot_{false};
  uint32_t started_ms_{0};
  Sample requested_mode_, requested_level_, actual_mode_, frequency_;
};
}  // namespace oq_boot_resume
