#pragma once

#include <algorithm>
#include <cmath>

#include "EnergyHistoryCosts.h"

namespace oq_economic_heat {

namespace costs = esphome::openquatt_energy_history::costs;

inline bool prefer_gas(bool using_gas, int32_t electricity, int32_t gas, float cop) {
  if (electricity == costs::NO_PRICE || gas == costs::NO_PRICE || !std::isfinite(cop) || cop <= 1.0f) return false;
  const float hp_cost = static_cast<float>(electricity) / cop;  // micro-euros per kWh useful heat
  const float gas_cost = static_cast<float>(gas) / costs::GAS_HEAT_KWH_PER_M3;
  if (hp_cost <= 0.0f && gas_cost >= 0.0f) return false;
  const float incumbent = using_gas ? gas_cost : hp_cost;
  const float margin = std::max(15000.0f, 0.1f * std::fabs(incumbent));
  return using_gas ? gas_cost - hp_cost <= margin : hp_cost - gas_cost > margin;
}

}  // namespace oq_economic_heat
