#pragma once

#include "oq_electricity_tariff_schedule.h"

namespace oq_electricity_tariffs {

struct ForecastSnapshot {
  Schedule schedule;
  uint64_t observed_ms{0};
  uint32_t epoch{0};
  float extras{NAN};

  Window coverage(uint64_t now_ms) const {
    if (!epoch || now_ms < observed_ms || now_ms - observed_ms > 15000 ||
        !std::isfinite(dutch_import_eur_kwh(0, extras)))
      return {};
    const auto age_s = static_cast<uint32_t>((now_ms - observed_ms) / 1000);
    if (epoch > UINT32_MAX - age_s) return {};
    auto window = window_for(epoch + age_s);
    // Keep interior gaps but omit the unknown tail after the last published price.
    while (window.until > window.first && !std::isfinite(price(window.until - kQuarterSeconds)))
      window.until -= kQuarterSeconds;
    return window.until > window.first ? window : Window{};
  }

  float price(uint32_t start) const { return dutch_import_eur_kwh(schedule.market_eur_kwh(start), extras); }
};

template <typename Writer>
bool write_tariff_forecast(const ForecastSnapshot* snapshot, uint64_t now_ms, Writer& out) {
  const auto window = snapshot ? snapshot->coverage(now_ms) : Window{};
  if (!out.literal("{\"start_epoch\":") || !out.integer(window.first) || !out.literal(",\"extras_eur_kwh\":") ||
      !out.number(window.first ? snapshot->extras : NAN) || !out.literal(",\"prices\":["))
    return false;
  for (uint32_t slot = window.first; slot < window.until; slot += kQuarterSeconds) {
    if ((slot != window.first && !out.byte(',')) || !out.number(snapshot->price(slot))) return false;
  }
  return out.literal("]}") && out.flush();
}

}  // namespace oq_electricity_tariffs
