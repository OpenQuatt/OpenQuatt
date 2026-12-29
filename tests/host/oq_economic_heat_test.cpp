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

  using oq_economic_heat::SourceChoice;
  constexpr uint32_t quarter_ms = 15U * 60U * 1000U;
  constexpr auto confirmation = SourceChoice::SWITCH_CONFIRMATION_MS;
  constexpr int32_t cheap_power = 300000, dear_power = 500000, gas_price = 1200000;

  // Real quarter prices clear the price band but must not cycle either source.
  for (bool start_on_gas : {false, true}) {
    SourceChoice choice;
    constexpr uint32_t first_quarter_s = 1000U;
    costs::TariffPeriod quarters[8];
    for (uint32_t i = 0; i < 8; ++i) {
      const uint32_t start = first_quarter_s + i * (quarter_ms / 1000U);
      const auto price = start_on_gas != (i % 2U != 0U) ? dear_power : cheap_power;
      quarters[i] = {start, start + quarter_ms / 1000U, price};
    }
    assert(costs::valid_tariff_periods(quarters, 8));
    for (uint32_t t = 0; t < 8 * quarter_ms; t += 1000U) {
      const auto power = costs::tariff_at({quarters, 8}, first_quarter_s + t / 1000U);
      assert(power != costs::NO_PRICE);
      assert(choice.select(t, power, gas_price, 3.0f) == start_on_gas);
    }
  }

  SourceChoice stable;
  constexpr uint32_t changed = 1000U;
  assert(!stable.select(0, cheap_power, gas_price, 3.0f));
  assert(!stable.select(changed, dear_power, gas_price, 3.0f));
  assert(!stable.select(changed + confirmation - 1U, dear_power, gas_price, 3.0f));
  assert(stable.select(changed + confirmation, dear_power, gas_price, 3.0f));
  constexpr uint32_t cheaper_again = changed + confirmation + 2000U;
  assert(stable.select(cheaper_again, cheap_power, gas_price, 3.0f));
  assert(stable.select(cheaper_again + confirmation - 1U, cheap_power, gas_price, 3.0f));
  assert(!stable.select(cheaper_again + confirmation, cheap_power, gas_price, 3.0f));

  SourceChoice interruption;
  assert(interruption.select(0, dear_power, gas_price, 3.0f));
  assert(interruption.select(quarter_ms, cheap_power, gas_price, 3.0f));
  assert(!interruption.block());  // An OpenTherm/safety gate withdraws the request right away.
  constexpr uint32_t restored = quarter_ms + 1000U;
  // A brief outage doesn't erase the already chosen incumbent in the neutral band.
  assert(interruption.select(restored, 420000, gas_price, 3.0f));
  assert(!interruption.select(restored + 1000U, costs::NO_PRICE, gas_price, 3.0f));
  assert(!interruption.select(restored + 2000U, cheap_power, gas_price, 3.0f));
  assert(!interruption.select(restored + 3000U, dear_power, gas_price, NAN));
  assert(interruption.select(restored + 4000U, dear_power, gas_price, 3.0f));
  interruption.reset();
  assert(!interruption.select(restored + 5000U, 420000, gas_price, 3.0f));

  // The strategy can report false while a sample is invalid. The boiler
  // request must stop, but this is not a new heating cycle.
  SourceChoice same_demand;
  assert(same_demand.select(0, dear_power, gas_price, 3.0f));
  assert(!same_demand.no_demand(false));
  assert(same_demand.select(1000U, 420000, gas_price, 3.0f));
  assert(!same_demand.no_demand(true));
  assert(!same_demand.select(2000U, 420000, gas_price, 3.0f));

  SourceChoice interrupted_change;
  assert(!interrupted_change.select(0, cheap_power, gas_price, 3.0f));
  assert(!interrupted_change.select(1, dear_power, gas_price, 3.0f));
  assert(!interrupted_change.select(confirmation - 1U, dear_power, costs::NO_PRICE, 3.0f));
  assert(!interrupted_change.select(confirmation, dear_power, gas_price, 3.0f));
  assert(!interrupted_change.select(2 * confirmation - 1U, dear_power, gas_price, 3.0f));
  assert(interrupted_change.select(2 * confirmation, dear_power, gas_price, 3.0f));

  SourceChoice during_defrost;
  assert(!during_defrost.select(0, cheap_power, gas_price, 3.0f));
  assert(!during_defrost.select(changed, dear_power, gas_price, 3.0f));
  assert(!during_defrost.select(changed + confirmation - 1U, dear_power, gas_price, 3.0f, true));
  assert(!during_defrost.select(changed + confirmation, dear_power, gas_price, 3.0f, true));
  assert(during_defrost.select(changed + confirmation + 1U, dear_power, gas_price, 3.0f));

  SourceChoice advantage_ends_during_defrost;
  assert(!advantage_ends_during_defrost.select(0, cheap_power, gas_price, 3.0f));
  assert(!advantage_ends_during_defrost.select(changed, dear_power, gas_price, 3.0f, true));
  assert(!advantage_ends_during_defrost.select(changed + confirmation, dear_power, gas_price, 3.0f, true));
  assert(!advantage_ends_during_defrost.select(changed + confirmation + 1U, cheap_power, gas_price, 3.0f, true));
  assert(!advantage_ends_during_defrost.select(changed + confirmation + 2U, dear_power, gas_price, 3.0f));

  SourceChoice gas_during_hot_water;
  assert(gas_during_hot_water.select(0, dear_power, gas_price, 3.0f));
  // With gas already selected the supervisor leaves the source in place.
  // The separate boiler interlock stops central heating during hot water.
  assert(gas_during_hot_water.select(1000U, dear_power, gas_price, 3.0f));
  assert(gas_during_hot_water.select(2000U, dear_power, gas_price, 3.0f));
  assert(!gas_during_hot_water.select(3000U, costs::NO_PRICE, gas_price, 3.0f));

  constexpr auto grace = SourceChoice::MEASUREMENT_GRACE_MS;
  SourceChoice measurement_gap;
  assert(measurement_gap.select(0, dear_power, gas_price, 3.0f));
  assert(!measurement_gap.wait_for_measurement(1U, false));  // No handover on a stale sample.
  assert(measurement_gap.select(2U, dear_power, gas_price, 3.0f));
  assert(measurement_gap.wait_for_measurement(3U, true));
  assert(measurement_gap.wait_for_measurement(3U + grace - 1U, false));
  assert(!measurement_gap.wait_for_measurement(3U + grace, true));
  assert(!measurement_gap.wait_for_measurement(3U + grace + 1U, true));  // Cannot extend an expired grace.
  assert(measurement_gap.select(3U + grace + 2U, dear_power, gas_price, 3.0f));
  assert(measurement_gap.wait_for_measurement(3U + grace + 3U, true));
  assert(measurement_gap.select(3U + grace + 4U, dear_power, gas_price, 3.0f));
  assert(measurement_gap.wait_for_measurement(3U + grace + 5U, true));
  assert(!measurement_gap.block());  // An explicit fault or missing price ends the hold immediately.
  assert(!measurement_gap.wait_for_measurement(3U + grace + 6U, true));

  SourceChoice wrapped;
  assert(!wrapped.select(UINT32_MAX - 100U, cheap_power, gas_price, 3.0f));
  constexpr uint32_t before_wrap = UINT32_MAX - 50U;
  assert(!wrapped.select(before_wrap, dear_power, gas_price, 3.0f));
  assert(!wrapped.select(before_wrap + confirmation - 1U, dear_power, gas_price, 3.0f));
  assert(wrapped.select(before_wrap + confirmation, dear_power, gas_price, 3.0f));
}
