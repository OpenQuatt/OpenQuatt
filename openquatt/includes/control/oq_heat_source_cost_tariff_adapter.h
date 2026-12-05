#pragma once

#include "../tariffs/oq_electricity_tariff_schedule.h"
#include "../tariffs/oq_external_tariff_logic.h"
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

template <typename Range>
AllInPrice<Range> external_price(oq_external_tariffs::CurrentPrice quote, oq_external_tariffs::Source selected) {
  using oq_external_tariffs::Source;
  if ((selected != Source::HA && selected != Source::API) || quote.source != selected || !quote.valid()) return {};
  static_assert(static_cast<uint8_t>(Source::HA) >
                static_cast<uint8_t>(oq_electricity_tariffs::PriceSource::DYNAMIC_ESTIMATE));
  // Keep the contract identity stable across renewals from the same source.
  const float rate = static_cast<float>(quote.eur_per_unit);
  return {{static_cast<uint8_t>(selected), 0.0f},
          rate,
          {rate, rate},
          PriceValidity::SOURCE_INTERVAL,
          quote.valid_from,
          quote.valid_until};
}

}  // namespace oq_heat_source_cost
