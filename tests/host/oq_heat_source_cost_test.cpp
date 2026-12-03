#include <cassert>
#include <cmath>
#include <string_view>

#include "includes/control/oq_heat_source_cost_logic.h"

using namespace oq_heat_source_cost;
using namespace std::string_view_literals;

int main() {
  assert(std::fabs(feasible_cop(4200, 4200, 1400) - 3.0f) < 0.0001f);
  assert(std::isnan(feasible_cop(6000, 4200, 1400)));
  assert(std::isnan(feasible_cop(1800, 4200, 1400)));
  assert(std::isnan(feasible_cop(4200, 4200, 0)));

  Selector ratio;
  const Inputs example{0, 0.443f, 1.30f, 3.0f};
  const auto costs = ratio.evaluate(example);
  assert(std::fabs(costs.heat_pump_eur_kwh - 0.14766667f) < 0.00001f);
  assert(std::fabs(costs.boiler_eur_kwh - 0.14789534f) < 0.00001f);
  assert(std::fabs(costs.break_even_cop - 2.995362f) < 0.00001f);
  auto negative = example;
  negative.electricity_eur_kwh = -0.05f;
  const auto negative_price = ratio.evaluate(negative);
  assert(negative_price.heat_pump_eur_kwh < 0 && std::isnan(negative_price.break_even_cop));

  Advisory advisory;
  AdvisoryInputs in{0, false, true, true, true, true, 4200, 6000, 0.0f, 1.30f, 3.0f};
  assert(advisory.update(in) == "disabled"sv);
  in.enabled = true;
  assert(advisory.update(in) == "configure_tariffs"sv);
  in.electricity_eur_kwh = 0.443f;
  for (int tick = 0; tick < 360; ++tick) {
    in.expected_cop = tick % 2 == 0 ? 2.92f : 3.08f;
    assert(advisory.update(in) == "heat_pump"sv);
    in.now_ms += 5000;
  }
  in.expected_cop = 3.0f;
  in.electricity_eur_kwh = 0.60f;
  for (int tick = 0; tick < 96; ++tick) {
    assert(advisory.update(in) == "checking"sv);
    in.now_ms += 5000;
  }
  assert(advisory.update(in) == "boiler"sv);
  in.fresh = false;
  assert(advisory.update(in) == "waiting_prediction"sv);
  in.fresh = true;
  in.electricity_eur_kwh = 0.443f;
  assert(advisory.update(in) == "boiler"sv);

  in.electricity_eur_kwh = 0.25f;
  for (int tick = 0; tick < 360; ++tick) {
    assert(advisory.update(in) == "boiler"sv);
    in.now_ms += 5000;
  }
  assert(advisory.update(in) == "heat_pump"sv);
  in.boiler_capacity_w = 3000;
  assert(advisory.update(in) == "waiting_prediction"sv);
  in.boiler_capacity_w = 6000;
  in.power_house = false;
  assert(advisory.update(in) == "power_house_required"sv);
  in.power_house = true;
  in.boiler_available = false;
  assert(advisory.update(in) == "no_boiler"sv);
  in.boiler_available = true;
  in.electricity_eur_kwh = 0.60f;
  assert(advisory.update(in) == "checking"sv);
  in.now_ms += 600000;
  assert(advisory.update(in) == "checking"sv);
  in.enabled = false;
  assert(advisory.update(in) == "disabled"sv);
  in.enabled = true;
  in.heat_demand = false;
  assert(advisory.update(in) == "idle"sv);

  Advisory dynamic;
  in.heat_demand = true;
  in.dynamic_electricity = true;
  in.electricity_eur_kwh = NAN;
  assert(dynamic.update(in) == "waiting_tariff"sv);
  in.electricity_configured = false;
  assert(dynamic.update(in) == "configure_tariffs"sv);
  in.electricity_configured = true;
  in.electricity_eur_kwh = 0;
  assert(dynamic.update(in) == "heat_pump"sv);
  in.electricity_eur_kwh = -0.02f;
  assert(dynamic.update(in) == "heat_pump"sv);
  in.electricity_eur_kwh = 1.0f;
  assert(dynamic.update(in) == "checking"sv);
  for (int tick = 0; tick < 95; ++tick) {
    in.now_ms += 5000;
    assert(dynamic.update(in) == "checking"sv);
  }
  in.now_ms += 5000;
  in.dynamic_electricity = false;
  assert(dynamic.update(in) == "checking"sv);  // Manual prices get a new confirmation window.
}
