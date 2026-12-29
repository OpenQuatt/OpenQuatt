#pragma once

#include "EnergyHistoryCosts.h"

namespace esphome::openquatt_energy_history::costs::energyzero {

// A planned switch can reuse published market prices with the new fee.
inline bool reprice_contract_fee(TariffPeriod* periods, size_t count, int32_t old_fee, int32_t new_fee) {
  if (old_fee < 0 || old_fee > MAX_PRICE || new_fee < 0 || new_fee > MAX_PRICE) return false;
  const auto delta = new_fee - old_fee;
  for (size_t i = 0; i < count; ++i) {
    const auto price = periods[i].price;
    if (price < -MAX_PRICE || price > MAX_PRICE || price + delta < -MAX_PRICE || price + delta > MAX_PRICE)
      return false;
  }
  for (size_t i = 0; i < count; ++i) periods[i].price += delta;
  return true;
}

}  // namespace esphome::openquatt_energy_history::costs::energyzero
