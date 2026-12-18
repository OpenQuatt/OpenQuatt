#pragma once

#include <ctime>
#include "EnergyHistoryCosts.h"

namespace esphome::openquatt_energy_history::costs {

enum class FixedElectricityPlan : uint8_t { SINGLE, DUAL_DAILY, DUAL_NL };

// Liander double-rate calendar. Sundays (including Easter and Pentecost)
// are already covered by weekends.
inline bool nl_off_peak_day(const std::tm& day) {
  if (day.tm_wday == 0 || day.tm_wday == 6) return true;
  if ((day.tm_mon == 0 && day.tm_mday == 1) || (day.tm_mon == 3 && day.tm_mday == 27) ||
      (day.tm_mon == 11 && (day.tm_mday == 25 || day.tm_mday == 26)))
    return true;
  if (day.tm_mon < 2 || day.tm_mon > 5) return false;
  // Gregorian computus (Meeus/Jones/Butcher); count from March 1 to avoid mktime/DST.
  const int year = day.tm_year + 1900;
  const int a = year % 19, b = year / 100, c = year % 100;
  const int h = (19 * a + b - b / 4 - (b - (b + 8) / 25 + 1) / 3 + 15) % 30;
  const int l = (32 + 2 * (b % 4) + 2 * (c / 4) - h - c % 4) % 7;
  const int easter = h + l - 7 * ((a + 11 * h + 22 * l) / 451) + 22;
  const int leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
  const int after_easter = day.tm_yday - (58 + leap + easter);
  return after_easter == 1 || after_easter == 39 || after_easter == 50;
}

struct FixedElectricityRates {
  int32_t normal{NO_PRICE};
  int32_t off_peak{NO_PRICE};
  FixedElectricityPlan plan{FixedElectricityPlan::SINGLE};
  uint8_t start_hour{23};
  uint8_t end_hour{7};

  bool dual() const { return plan != FixedElectricityPlan::SINGLE; }

  bool operator==(const FixedElectricityRates& other) const {
    return normal == other.normal && off_peak == other.off_peak && plan == other.plan &&
           start_hour == other.start_hour && end_hour == other.end_hour;
  }

  int32_t at(uint32_t seconds) const {
    if (!dual()) return normal;
    if (start_hour == end_hour || start_hour > 23 || end_hour > 23) return NO_PRICE;
    const time_t stamp = seconds;
    std::tm local{};
    if (localtime_r(&stamp, &local) == nullptr) return NO_PRICE;
    const bool off_hours = start_hour < end_hour ? local.tm_hour >= start_hour && local.tm_hour < end_hour
                                                 : local.tm_hour >= start_hour || local.tm_hour < end_hour;
    return off_hours || (plan == FixedElectricityPlan::DUAL_NL && nl_off_peak_day(local)) ? off_peak : normal;
  }
};

class FixedElectricityTariff {
 public:
  bool active() const { return rates_.dual(); }
  int32_t at(uint32_t epoch) const { return rates_.at(epoch); }
  bool differs(const FixedElectricityRates& rates) const { return !(rates_ == rates); }

  void configure(const FixedElectricityRates& rates, uint32_t now_ms) {
    rates_ = rates;
    ready_ = {now_ms, false};
  }

  size_t periods(uint64_t utc_ms, uint32_t now_ms, TariffPeriod (&output)[2]) {
    if (!active() || utc_ms <= MAX_SAMPLE_MS) return 0;
    // Do not apply newly entered settings before they took effect. Settings
    // are settled under the old schedule first; round the new start up to a second.
    const auto age = now_ms - ready_.first_ready_ms;
    const bool ready = ready_.ready(now_ms);
    const auto start = static_cast<uint32_t>((utc_ms - (ready ? MAX_SAMPLE_MS : age) + (ready ? 0U : 999U)) / 1000U);
    const auto end = static_cast<uint32_t>((utc_ms + 999U) / 1000U);
    if (start >= end) return 0;
    const auto first = rates_.at(start);
    const auto last = rates_.at(end - 1U);
    size_t count = 0;
    if (first == last) {
      if (first != NO_PRICE) output[count++] = {start, end, first};
    } else {
      // At most one local tariff boundary in the 35 s sample window.
      uint32_t low = start + 1U, high = end - 1U;
      while (low < high) {
        const auto middle = low + (high - low) / 2U;
        if (rates_.at(middle) == first)
          low = middle + 1U;
        else
          high = middle;
      }
      if (first != NO_PRICE) output[count++] = {start, low, first};
      if (last != NO_PRICE) output[count++] = {low, end, last};
    }
    return count;
  }

 private:
  FixedElectricityRates rates_{};
  TariffWarmup ready_{};
};

}  // namespace esphome::openquatt_energy_history::costs
