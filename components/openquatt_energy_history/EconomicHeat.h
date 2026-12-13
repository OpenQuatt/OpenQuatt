#pragma once

#include <algorithm>
#include <cmath>

#include "EnergyHistoryCosts.h"

namespace oq_economic_heat {

namespace costs = esphome::openquatt_energy_history::costs;

inline bool comparable(int32_t electricity, int32_t gas, float cop) {
  return electricity != costs::NO_PRICE && gas != costs::NO_PRICE && std::isfinite(cop) && cop > 1.0f;
}

inline bool prefer_gas(bool using_gas, int32_t electricity, int32_t gas, float cop) {
  if (!comparable(electricity, gas, cop)) return false;
  const float hp_cost = static_cast<float>(electricity) / cop;  // micro-euros per kWh useful heat
  const float gas_cost = static_cast<float>(gas) / costs::GAS_HEAT_KWH_PER_M3;
  if (hp_cost <= 0.0f && gas_cost >= 0.0f) return false;
  const float incumbent = using_gas ? gas_cost : hp_cost;
  const float margin = std::max(15000.0f, 0.1f * std::fabs(incumbent));
  return using_gas ? gas_cost - hp_cost <= margin : hp_cost - gas_cost > margin;
}

// Only an economic preference is held. A safety, source or tariff gate may
// withdraw the effective boiler request immediately.
class SourceChoice {
 public:
  static constexpr uint32_t SWITCH_CONFIRMATION_MS = 30U * 60U * 1000U;

  void reset() { *this = {}; }

  bool block() {
    pending_ = false;
    blocked_ = true;
    return false;
  }

  bool no_demand(bool confirmed) {
    if (!confirmed) return block();
    reset();
    return false;
  }

  bool select(uint32_t now_ms, int32_t electricity, int32_t gas, float cop) {
    if (!comparable(electricity, gas, cop)) return block();
    const bool preferred = prefer_gas(gas_, electricity, gas, cop);
    if (!initialized_ || preferred == gas_ || (pending_ && now_ms - pending_since_ms_ >= SWITCH_CONFIRMATION_MS)) {
      initialized_ = true;
      gas_ = preferred;
      pending_ = false;
      blocked_ = false;
    } else if (!pending_) {
      pending_ = true;
      pending_since_ms_ = now_ms;
    }
    // If normal regulation had to take over, don't re-request gas against
    // the current price signal while a change is being confirmed.
    return !blocked_ && gas_;
  }

 private:
  uint32_t pending_since_ms_{0};
  bool initialized_{false};
  bool gas_{false};
  bool pending_{false};
  bool blocked_{false};
};

}  // namespace oq_economic_heat
