#pragma once

#include <cmath>
#include <cstdint>

namespace oq_boot_resume {
// These are controller deadlines, independent of the ODU's nominal 120 s
// watchdog: successful Modbus reads also feed that watchdog.
constexpr uint32_t SAFETY_ACQUISITION_MS = 45000U;
constexpr uint32_t INPUT_ACQUISITION_MS = 120000U;
constexpr uint32_t LIVE_RECOVERY_LIMIT_MS = 300000U;
constexpr uint32_t TELEMETRY_FRESH_MS = 15000U;
constexpr uint32_t COMMAND_FRESH_MS = 45000U;  // Existing slow polling: 30 s.

enum class Phase : uint8_t { DISABLED, ACQUIRING, RESUMED, RELEASED, STOP_REQUIRED };
enum class Trigger : uint8_t { PLANNED, CONTROLLER_DIP };
enum class Demand : uint8_t { WAIT_OT, WAIT_COMMAND, HEAT, STOP };
enum class Input : uint8_t { BLOCKED, OT_MISSING, READY };
enum class Cycle : uint8_t { UNAVAILABLE, HEATING, PROTECTION, TRANSITION, STANDBY };
enum class ProvisionalAction : uint8_t { STOP, HOLD, REGULAR };

inline ProvisionalAction provisional_action(Cycle cycle, bool interval_open, bool independent_safety_stop, bool ready,
                                            bool protection_ready) {
  if (independent_safety_stop || cycle == Cycle::STANDBY) return ProvisionalAction::STOP;
  // ODU safety cycles aren't regular heat demand and may outlast the handoff.
  if (cycle == Cycle::PROTECTION) return protection_ready ? ProvisionalAction::HOLD : ProvisionalAction::STOP;
  if (!interval_open) return ProvisionalAction::STOP;
  if (cycle == Cycle::TRANSITION) return protection_ready ? ProvisionalAction::HOLD : ProvisionalAction::STOP;
  return cycle == Cycle::HEATING && ready ? ProvisionalAction::REGULAR : ProvisionalAction::STOP;
}

// The regular strategy must publish again after all its inputs return.
class FreshDemand {
 public:
  bool ready(Input input, uint32_t strategy_ms, bool valid) {
    if (!ready_seen_ || input != Input::READY) {
      ready_seen_ = input == Input::READY;
      old_strategy_ms_ = strategy_ms;
      return false;
    }
    return valid && strategy_ms != old_strategy_ms_;
  }

 private:
  uint32_t old_strategy_ms_{0};
  bool ready_seen_{false};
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
  void begin(bool eligible, uint32_t now, Trigger trigger = Trigger::PLANNED) {
    *this = {};
    live_ = trigger == Trigger::CONTROLLER_DIP;
    phase_ = eligible ? Phase::ACQUIRING : Phase::DISABLED;
    started_ms_ = now;
  }
  bool observe(uint16_t address, float value, uint32_t now) {
    Sample* sample = address == 3999   ? &requested_mode_
                     : address == 1999 ? &requested_level_
                     : address == 2099 ? &actual_mode_
                     : address == 2103 ? &frequency_
                                       : nullptr;
    if (sample == nullptr) return false;
    sample->observe(value, now);
    if (!owns_acquisition_()) return false;
    if (!provisional() && expire(now)) return true;
    const bool valid =
        std::isfinite(value) && ((address == 3999 || address == 2099) ? value == 2.0f
                                 : address == 1999 ? value >= 1.0f && value <= 20.0f && std::floor(value) == value
                                                   : value > 0.5f);
    // A stopping/stopped ODU must never be restarted by acquiring more inputs.
    if (!valid) {
      if (!provisional()) {
        cancel();
        return true;
      }
      // Mode/frequency can be reported before a defrost or oil-return bit.
      // Revoke any regular write immediately; the combined fresh receipts
      // decide whether the ODU is protecting itself or has truly stopped.
      set_regular_level(0);
      return false;
    }
    // A selected value in the controller is not a write acknowledgement.
    // Wait for this unit to report the actual regular setpoint, even when
    // it was already at that level and no Modbus write was necessary.
    if (phase_ == Phase::RESUMED && address == 1999) regular_readback_seen_ = regular_level_ && value == regular_level_;
    return !valid;
  }
  void cancel() {
    if (owns_acquisition_()) phase_ = Phase::STOP_REQUIRED;
  }
  bool pending(uint32_t now) const { return phase_ == Phase::ACQUIRING && within_deadline(now); }
  bool expire(uint32_t now) {
    if (!owns_acquisition_() || within_deadline(now)) return false;
    cancel();
    return true;
  }
  bool safety_seen() const { return safety_seen_; }
  bool live() const { return live_; }
  bool observed_standby(uint32_t now) const {
    return actual_mode_.fresh(now, TELEMETRY_FRESH_MS) && actual_mode_.value == 0.0f &&
           frequency_.fresh(now, TELEMETRY_FRESH_MS) && frequency_.value >= 0.0f && frequency_.value <= 0.5f;
  }
  bool live_handoff_complete() const { return live_ && phase_ == Phase::RELEASED; }
  bool provisional() const { return phase_ == Phase::RESUMED; }
  void set_regular_level(int physical_level) {
    if (!provisional()) return;
    if (physical_level != regular_level_) regular_readback_seen_ = false;
    regular_level_ = static_cast<uint8_t>(physical_level > 0 && physical_level <= 20 ? physical_level : 0);
  }
  bool confirm_regular(uint32_t now) {
    if (!protection_hold(now) || !regular_readback_seen_ || !readback_ready(now)) return false;
    phase_ = Phase::RELEASED;
    return true;
  }
  bool allows_regular_command(uint16_t address, int value) const {
    // Includes retries/already queued commands: the retained cycle isn't a
    // licence for a stale standby or a level from another decision.
    // A regular decision cannot overwrite Standby while the compressor winds down.
    return !provisional() || (requested_mode_.value == 2.0f && regular_level_ != 0 &&
                              ((address == 3999 && value == 2) || (address == 1999 && value == regular_level_)));
  }
  bool stop_required(uint32_t now) const {
    return phase_ == Phase::STOP_REQUIRED || (owns_acquisition_() && !within_deadline(now));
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
             Demand demand = Demand::WAIT_COMMAND) {
    if (!pending(now)) {
      expire(now);
      return 0;
    }
    safety_ready = safety_ready && readback_ready(now);
    if (abort || demand == Demand::STOP || (safety_seen_ && !safety_ready) ||
        (!safety_seen_ && (live_ || !safety_ready) &&
         static_cast<uint32_t>(now - started_ms_) >= SAFETY_ACQUISITION_MS)) {
      cancel();
      return 0;
    }
    safety_seen_ = safety_seen_ || safety_ready;
    if (live_ && safety_ready && demand == Demand::WAIT_OT) waited_for_ot_ = true;
    // WAIT_OT is only for missing selected OT data; other faults are a STOP.
    // WAIT_COMMAND is not a new timer: the actuator releases only with a
    // valid regular command calculated from the fresh inputs.
    if (!safety_ready || !inputs_ready || !allow_resume || (live_ && demand != Demand::HEAT)) return 0;
    phase_ = Phase::RESUMED;
    return level();
  }
  bool protection_hold(uint32_t now) const { return provisional() && within_deadline(now); }
  bool retained(uint32_t now) const { return (provisional() || phase_ == Phase::RELEASED) && within_deadline(now); }

 private:
  bool owns_acquisition_() const { return phase_ == Phase::ACQUIRING || provisional(); }
  bool within_deadline(uint32_t now) const {
    return static_cast<uint32_t>(now - started_ms_) < (waited_for_ot_ ? LIVE_RECOVERY_LIMIT_MS : INPUT_ACQUISITION_MS);
  }
  Phase phase_{Phase::DISABLED};
  bool safety_seen_{false};
  bool live_{false};
  bool waited_for_ot_{false};
  bool regular_readback_seen_{false};
  uint8_t regular_level_{0};
  uint32_t started_ms_{0};
  Sample requested_mode_, requested_level_, actual_mode_, frequency_;
};
}  // namespace oq_boot_resume
