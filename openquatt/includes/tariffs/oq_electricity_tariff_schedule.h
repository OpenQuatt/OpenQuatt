#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>

namespace oq_electricity_tariffs {

inline constexpr uint32_t kQuarterSeconds = 15 * 60;
inline constexpr size_t kSlots = 196;  // 48 hours plus the repeated autumn hour.
inline constexpr uint32_t kDaySeconds = 24 * 60 * 60;
inline constexpr uint64_t kRefreshMs = 60 * 60 * 1000;
inline constexpr uint64_t kRetryMs = 10 * 60 * 1000;

struct Window {
  uint32_t first{0};
  uint32_t until{0};
};

// Energy-Charts NL follows Amsterdam time, independently of the configured controller timezone.
inline uint32_t amsterdam_offset(uint32_t epoch) {
  const auto timestamp = static_cast<std::time_t>(epoch);
  std::tm utc{};
  if (!gmtime_r(&timestamp, &utc)) return 0;
  constexpr uint32_t hour = 3600;
  if (utc.tm_mon < 2 || utc.tm_mon > 9) return hour;
  if (utc.tm_mon > 2 && utc.tm_mon < 9) return 2 * hour;
  // The changeover in March and October is at 01:00 UTC on the last Sunday.
  const int sunday = 31 - (utc.tm_wday + 31 - utc.tm_mday) % 7;
  const bool after_change = utc.tm_mday > sunday || (utc.tm_mday == sunday && utc.tm_hour >= 1);
  return (after_change == (utc.tm_mon == 2) ? 2 : 1) * hour;
}

inline Window window_for(uint32_t epoch) {
  if (epoch < kDaySeconds || epoch > UINT32_MAX - 3 * kDaySeconds) return {};
  const auto offset = amsterdam_offset(epoch);
  if (!offset) return {};
  const auto local_midnight = (epoch + offset) / kDaySeconds * kDaySeconds;
  // 23:00 UTC on the previous date is on the same side of any transition as this midnight.
  const uint32_t last_midnight = local_midnight + 2 * kDaySeconds;
  const auto first_offset = amsterdam_offset(local_midnight - 3600);
  const auto last_offset = amsterdam_offset(last_midnight - 3600);
  if (!first_offset || !last_offset) return {};
  return {local_midnight - first_offset, last_midnight - last_offset};
}

inline uint64_t retry_delay_ms(uint32_t retry_after_seconds) {
  const uint64_t server_delay_ms = static_cast<uint64_t>(retry_after_seconds) * 1000;
  return server_delay_ms > kRetryMs ? server_delay_ms : kRetryMs;
}

// Quarter-hour start times are UTC. Each price expires at that quarter's
// boundary, also when the next slot is missing or the local day has 23/25 hours.
class Schedule {
 public:
  void reset(Window window = {}) {
    first_ = window.first;
    next_ = first_;
    until_ = window.until;
    euros_per_kwh_.fill(NAN);
  }

  bool append(uint32_t timestamp, float eur_mwh) {
    if (first_ == 0 || timestamp < next_ || timestamp >= until_ || timestamp % kQuarterSeconds != 0 ||
        std::isinf(eur_mwh))
      return false;
    const size_t index = (timestamp - first_) / kQuarterSeconds;
    if (index >= kSlots) return false;
    euros_per_kwh_[index] = eur_mwh / 1000.0f;
    next_ = timestamp + kQuarterSeconds;
    return true;
  }

  float market_eur_kwh(uint32_t epoch) const {
    if (first_ == 0 || epoch < first_ || epoch >= until_) return NAN;
    const size_t index = (epoch - first_) / kQuarterSeconds;
    return index < kSlots ? euros_per_kwh_[index] : NAN;
  }

 private:
  std::array<float, kSlots> euros_per_kwh_{};
  uint32_t first_{0}, next_{0}, until_{0};
};

}  // namespace oq_electricity_tariffs
