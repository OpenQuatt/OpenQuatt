#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace oq_electricity_tariffs {

inline constexpr uint32_t kQuarterSeconds = 15 * 60;
inline constexpr size_t kSlots = 192;
inline constexpr uint32_t kWindowSeconds = kSlots * kQuarterSeconds;
inline constexpr uint64_t kRefreshMs = 60 * 60 * 1000;
inline constexpr uint64_t kRetryMs = 10 * 60 * 1000;

struct Window {
  uint32_t first{0};
  uint32_t until{0};
};

inline Window window_for(uint32_t epoch) {
  const uint32_t first = epoch - epoch % kQuarterSeconds;
  if (first == 0 || first > UINT32_MAX - kWindowSeconds) return {};
  return {first, first + kWindowSeconds};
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

inline float dutch_import_eur_kwh(float market_eur_kwh, float extras_incl_vat_eur_kwh) {
  // The added per-kWh contract costs are entered inclusive of VAT. The
  // wholesale price excludes VAT and can be zero or negative.
  if (!std::isfinite(market_eur_kwh) || !std::isfinite(extras_incl_vat_eur_kwh) || extras_incl_vat_eur_kwh <= 0.0f)
    return NAN;
  const float price = market_eur_kwh * 1.21f + extras_incl_vat_eur_kwh;
  return std::isfinite(price) ? price : NAN;
}

}  // namespace oq_electricity_tariffs
