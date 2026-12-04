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

inline constexpr float kVatMultiplier = 1.21f;
// A representative variable acquisition fee, inclusive of VAT. See the tariff documentation.
inline constexpr float kIndicativePurchaseFee = 0.020f;
// Start of the tax year in Europe/Amsterdam, expressed as a UTC epoch.
inline constexpr uint32_t kStart2026 = 1767222000;
inline constexpr uint32_t kStart2027 = 1798758000;
inline constexpr uint32_t kStart2028 = 1830294000;

// Observed acquisition fees in a dated sample of Dutch household contracts, VAT included.
// See the settings documentation for coverage and the next known change.
inline constexpr float kObservedPurchaseFeeLow = 0.010f;
inline constexpr float kObservedPurchaseFeeHigh = 0.0339f;
inline constexpr uint32_t kPurchaseFeeSampleFrom = 1796252400;
inline constexpr uint32_t kPurchaseFeeSampleUntil = kStart2027;

enum class PriceSource : uint8_t { UNAVAILABLE, FIXED_CONTRACT, DYNAMIC_CONTRACT, DYNAMIC_ESTIMATE };

struct PriceRange {
  float low_eur_kwh{NAN};
  float high_eur_kwh{NAN};
};

// Prices are per kWh of electricity imported, including VAT. Dynamic quarters
// are half-open UTC intervals. A fixed price has no market interval.
struct ResolvedPrice {
  float eur_kwh{NAN};
  PriceSource source{PriceSource::UNAVAILABLE};
  uint32_t valid_from{0}, valid_until{0};
  PriceRange range{};

  bool valid_at(uint32_t epoch) const {
    return source != PriceSource::UNAVAILABLE &&
           (source == PriceSource::FIXED_CONTRACT || (epoch >= valid_from && epoch < valid_until));
  }

  float contract_eur_kwh() const {
    return source == PriceSource::FIXED_CONTRACT || source == PriceSource::DYNAMIC_CONTRACT ? eur_kwh : NAN;
  }
};

inline bool has_contract_extras(float extras) { return std::isfinite(extras) && extras > 0.0f && extras <= 3.0f; }

inline ResolvedPrice resolve_fixed(float rate) {
  if (!std::isfinite(rate) || rate <= 0.0f || rate > 10.0f) return {};
  return {rate, PriceSource::FIXED_CONTRACT, 0, 0, {rate, rate}};
}

inline float indicative_tax(uint32_t epoch) {
  if (epoch >= kStart2026 && epoch < kStart2027) return 0.09161f;
  if (epoch >= kStart2027 && epoch < kStart2028) return 0.08802f;
  return NAN;
}

inline ResolvedPrice resolve_dynamic(float market_eur_kwh, uint32_t epoch, float contract_extras) {
  const uint32_t first = epoch - epoch % kQuarterSeconds;
  if (!first || first > UINT32_MAX - kQuarterSeconds ||
      (contract_extras != 0.0f && !has_contract_extras(contract_extras)))
    return {};
  const uint32_t until = first + kQuarterSeconds;
  const bool contract = has_contract_extras(contract_extras);
  const float base = (market_eur_kwh + (contract ? 0.0f : indicative_tax(epoch))) * kVatMultiplier;
  const float price = base + (contract ? contract_extras : kIndicativePurchaseFee);
  if (!std::isfinite(price)) return {};
  if (contract) return {price, PriceSource::DYNAMIC_CONTRACT, first, until, {price, price}};

  PriceRange observed;
  if (first >= kPurchaseFeeSampleFrom && until <= kPurchaseFeeSampleUntil) {
    observed = {base + kObservedPurchaseFeeLow, base + kObservedPurchaseFeeHigh};
  }
  return {price, PriceSource::DYNAMIC_ESTIMATE, first, until, observed};
}

}  // namespace oq_electricity_tariffs
