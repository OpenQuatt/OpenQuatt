#pragma once

#include "oq_electricity_tariff_schedule.h"

namespace oq_electricity_tariffs {

template <typename Writer>
bool write_market_preview(const Schedule& schedule, uint32_t epoch, uint32_t valid_seconds, Writer& out) {
  auto window = window_for(epoch);
  while (window.until > window.first && !std::isfinite(schedule.market_eur_kwh(window.until - kQuarterSeconds)))
    window.until -= kQuarterSeconds;
  if (window.first == window.until) window = {};
  if (!out.literal("{\"source\":\"market_preview\",\"start_epoch\":") || !out.integer(window.first) ||
      !out.literal(",\"valid_seconds\":") || !out.integer(valid_seconds) || !out.literal(",\"prices\":["))
    return false;
  for (uint32_t slot = window.first; slot < window.until; slot += kQuarterSeconds) {
    if ((slot != window.first && !out.byte(',')) || !out.number(schedule.market_eur_kwh(slot))) return false;
  }
  return out.literal("]}") && out.flush();
}

}  // namespace oq_electricity_tariffs
