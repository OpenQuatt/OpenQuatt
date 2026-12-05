#include <cassert>
#include <cmath>

#include "includes/tariffs/oq_electricity_tariff_schedule.h"

using namespace oq_electricity_tariffs;

int main() {
  constexpr uint32_t first = 1796252400;
  const auto window = window_for(first + 815);
  assert(window.first == first && window.until == first + 48 * 3600 && window_for(UINT32_MAX).first == 0);
  const auto spring = window_for(1774699200);
  assert(spring.first == 1774652400 && spring.until == 1774821600);
  const auto autumn = window_for(1792843200);
  assert(autumn.first == 1792792800 && autumn.until == 1792969200);
  const auto after_autumn_change = window_for(1792893600);
  assert(after_autumn_change.first == 1792879200 && after_autumn_change.until == 1793055600);
  Schedule schedule;
  schedule.reset(window);
  assert(schedule.append(first, 200));
  assert(schedule.append(first + 900, NAN));  // A published null is a gap.
  assert(schedule.append(first + 2700, -250));
  assert(!schedule.append(first + 2700, 100));  // Reject overlap and descending order.
  assert(!schedule.append(first + 3601, 100));
  assert(!schedule.append(window.until, 100));
  assert(schedule.append(window.until - 900, 0));
  assert(std::isnan(schedule.market_eur_kwh(first - 1)));
  assert(std::fabs(schedule.market_eur_kwh(first + 899) - 0.2f) < 1e-6f);
  assert(std::isnan(schedule.market_eur_kwh(first + 900)) && std::isnan(schedule.market_eur_kwh(first + 1800)));
  assert(schedule.market_eur_kwh(first + 2700) == -0.25f && schedule.market_eur_kwh(window.until - 1) == 0.0f);
  assert(std::isnan(schedule.market_eur_kwh(window.until)));
  assert(retry_delay_ms(0) == 600000 && retry_delay_ms(90) == 600000 && retry_delay_ms(900) == 900000);
  assert(retry_delay_ms(UINT32_MAX) == static_cast<uint64_t>(UINT32_MAX) * 1000);
}
