#pragma once

#include <cstdint>

namespace esphome::openquatt_energy_history::costs {

struct ContractClockSample {
  uint64_t utc_ms{};
  uint64_t monotonic_ms{};  // Uptime extended across native millis() wrap, not wall time.
};

// Evidence for one complete meter interval. A restored activation floor is
// the last confirmed switch boundary for this carrier, not a last-sample time.
// Check the earliest possible meter start, not just the current wall time.
struct ContractClockInterval {
  uint64_t earliest_start_ms{};  // 0 = not proven.
  bool permits(uint32_t activation_floor_utc = 0) const {
    return this->earliest_start_ms != 0 && this->earliest_start_ms >= uint64_t(activation_floor_utc) * 1000U;
  }
};

class ContractTariffClock {
 public:
  // Call ONLY with a fresh, explicitly trusted synchronization snapshot.
  // A valid-shaped timestamp or stable progression is not such evidence.
  void synchronize(ContractClockSample trusted) {
    if (!valid_utc_(trusted.utc_ms) || trusted.monotonic_ms < this->sync_.monotonic_ms ||
        trusted.monotonic_ms < this->last_.monotonic_ms) {
      this->invalidate();
      return;
    }
    // A routine, coherent refresh only moves the trust anchor. Keep the
    // actual meter baseline, so a sync between samples cannot lose/reprice
    // consumption. A first or stepped synchronization needs a new baseline.
    if (this->sync_.utc_ms == 0 || !coherent_(this->sync_, trusted) ||
        (this->last_.utc_ms != 0 && !coherent_(this->last_, trusted))) {
      this->last_ = {};
    }
    this->sync_ = trusted;
  }

  void invalidate() {
    this->sync_ = {};
    this->last_ = {};
  }

  // Settings may validate the clock without advancing the meter baseline.
  bool qualified(ContractClockSample current) const {
    return this->sync_.utc_ms && valid_utc_(current.utc_ms) && coherent_(this->sync_, current) &&
           (!this->last_.utc_ms || coherent_(this->last_, current));
  }

  uint64_t last_sample_ms() const { return last_.utc_ms; }

  // Advance in lockstep with meter samples using their same wall/uptime
  // snapshot. If the caller resets or cannot align baselines, invalidate.
  ContractClockInterval capture(ContractClockSample current) {
    if (this->sync_.utc_ms == 0) return {};
    if (!this->qualified(current)) {
      this->invalidate();
      return {};
    }

    const auto previous = this->last_;
    this->last_ = current;
    // Do not price the interval leading to the first meter sample after
    // initial or discontinuous synchronization. It may include consumption from before trusted time.
    if (previous.utc_ms == 0 || current.utc_ms == previous.utc_ms || current.monotonic_ms == previous.monotonic_ms)
      return {};

    const auto elapsed = current.monotonic_ms - previous.monotonic_ms;
    if (elapsed >= current.utc_ms) return {};
    const auto meter_start = current.utc_ms - elapsed;
    return {meter_start < previous.utc_ms ? meter_start : previous.utc_ms};
  }

 private:
  // This is a conservative discontinuity guard, not a time accuracy promise.
  static constexpr uint64_t TOLERANCE_MS = 2000U;

  static bool valid_utc_(uint64_t utc_ms) { return utc_ms >= 1000U && utc_ms < uint64_t(UINT32_MAX) * 1000U; }

  static bool coherent_(ContractClockSample prior, ContractClockSample current) {
    if (current.utc_ms < prior.utc_ms || current.monotonic_ms < prior.monotonic_ms) return false;
    const auto wall = current.utc_ms - prior.utc_ms;
    const auto elapsed = current.monotonic_ms - prior.monotonic_ms;
    // Compare differences, never add tolerance to a potentially maximal uptime.
    return (wall > elapsed ? wall - elapsed : elapsed - wall) <= TOLERANCE_MS;
  }

  ContractClockSample sync_{};
  ContractClockSample last_{};
};

}  // namespace esphome::openquatt_energy_history::costs
