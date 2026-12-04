#pragma once

#include "../tariffs/oq_electricity_tariff_schedule.h"
#include "oq_heat_source_cost_logic.h"

namespace oq_heat_source_cost {

inline AllInPrice<ElectricityPriceRange> electricity_price(oq_electricity_tariffs::ResolvedPrice quote, float setting) {
  using oq_electricity_tariffs::PriceSource;
  if (quote.source == PriceSource::UNAVAILABLE) return {};
  return {{static_cast<uint8_t>(quote.source), setting},
          quote.eur_kwh,
          {quote.range.low_eur_kwh, quote.range.high_eur_kwh},
          quote.source == PriceSource::FIXED_CONTRACT ? PriceValidity::FIXED_SETTING : PriceValidity::SOURCE_INTERVAL,
          quote.valid_from,
          quote.valid_until,
          quote.source == PriceSource::DYNAMIC_ESTIMATE};
}

inline AllInPrice<GasPriceRange> fixed_gas_price(float rate) {
  if (!positive(rate) || rate > 25.0f) return {};
  return {{1, rate}, rate, {rate, rate}, PriceValidity::FIXED_SETTING};
}

}  // namespace oq_heat_source_cost
