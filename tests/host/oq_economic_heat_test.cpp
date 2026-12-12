#include <cassert>
#include "../../components/openquatt_energy_history/EconomicHeat.h"

int main() {
  using oq_economic_heat::prefer_gas;
  namespace costs = oq_economic_heat::costs;

  assert(!prefer_gas(false, 300000, 1200000, 3.0f));
  assert(prefer_gas(false, 600000, 1200000, 3.0f));
  // Neutral band around the same €0.137/kWh of useful heat.
  assert(!prefer_gas(false, 420000, 1200000, 3.0f));
  assert(prefer_gas(true, 420000, 1200000, 3.0f));
  assert(!prefer_gas(true, 300000, 1200000, 3.0f));
  assert(!prefer_gas(true, 0, 0, 3.0f));
  assert(!prefer_gas(true, -20000, 0, 3.0f));
  assert(prefer_gas(false, 300000, 0, 3.0f));
  assert(!prefer_gas(true, costs::NO_PRICE, 1200000, 3.0f));
  assert(!prefer_gas(true, 600000, costs::NO_PRICE, 3.0f));
  assert(!prefer_gas(true, 600000, 1200000, NAN));

  const costs::TariffPeriod quarter[] = {{100, 1000, 0}, {1000, 1900, -18000}, {2800, 3700, 600000}};
  assert(costs::valid_tariff_periods(quarter, 3));
  assert(costs::tariff_at({}, 1000) == costs::NO_PRICE);
  assert(costs::tariff_at({quarter, 3}, 99) == costs::NO_PRICE);
  assert(costs::tariff_at({quarter, 3}, 100) == 0);
  assert(costs::tariff_at({quarter, 3}, 999) == 0);
  assert(costs::tariff_at({quarter, 3}, 1000) == -18000);
  assert(costs::tariff_at({quarter, 3}, 1900) == costs::NO_PRICE);
  assert(costs::tariff_at({quarter, 3}, 2800) == 600000);
  assert(costs::tariff_at({quarter, 3}, 3700) == costs::NO_PRICE);
}
