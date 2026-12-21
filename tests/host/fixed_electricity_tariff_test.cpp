#include <cassert>
#include <cstdlib>
#include <ctime>
#include <initializer_list>
#include "../../components/openquatt_energy_history/FixedElectricityTariff.h"

using namespace esphome::openquatt_energy_history::costs;

static uint32_t local(int year, int month, int day, int hour, int minute = 0, int dst = -1) {
  std::tm t{};
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = day;
  t.tm_hour = hour;
  t.tm_min = minute;
  t.tm_isdst = dst;
  return static_cast<uint32_t>(std::mktime(&t));
}

int main() {
  setenv("TZ", "Europe/Amsterdam", 1);
  tzset();
  constexpr int32_t normal = 300000, off_peak = 200000;
  FixedElectricityRates rates{normal, off_peak, FixedElectricityPlan::DUAL_DAILY, 23, 7};
  assert(rates.day_average(local(2026, 3, 29, 0), local(2026, 3, 30, 0)) == 269565);
  assert(rates.day_average(local(2026, 10, 25, 0), local(2026, 10, 26, 0)) == 264000);
  assert(rates.day_average(local(2026, 10, 26, 0), local(2026, 10, 27, 0)) == 266667);
  assert(rates.day_average(0, 0) == NO_PRICE);
  const auto morning = local(2026, 12, 8, 7), evening = local(2026, 12, 8, 23);
  assert(rates.at(morning - 1) == off_peak && rates.at(morning) == normal);
  assert(rates.at(evening - 1) == normal && rates.at(evening) == off_peak);
  assert(rates.at(local(2026, 12, 12, 12)) == normal);  // Saturday, daily plan.
  rates.plan = FixedElectricityPlan::DUAL_NL;
  assert(rates.at(local(2026, 12, 12, 12)) == off_peak);
  assert(rates.at(local(2026, 1, 1, 12)) == off_peak);
  assert(rates.at(local(2026, 4, 6, 12)) == off_peak);   // Easter Monday.
  assert(rates.at(local(2026, 4, 27, 12)) == off_peak);  // King's Day.
  assert(rates.at(local(2026, 5, 14, 12)) == off_peak);  // Ascension.
  assert(rates.at(local(2026, 5, 25, 12)) == off_peak);  // Whit Monday.
  assert(rates.at(local(2026, 12, 25, 12)) == off_peak);
  assert(rates.at(local(2026, 4, 7, 12)) == normal);
  assert(rates.at(local(2026, 5, 5, 12)) == normal);
  assert(rates.at(local(2028, 4, 17, 12)) == off_peak);  // Leap year, Easter Monday.

  // Both occurrences of 02:30 are priced using local hours. The normal rate
  // starts at 07:00 local in both seasons, not at a fixed UTC hour.
  rates.plan = FixedElectricityPlan::DUAL_DAILY;
  const auto summer = local(2026, 3, 29, 7), winter = local(2026, 10, 25, 7);
  assert(summer % 86400 == 5 * 3600 && winter % 86400 == 6 * 3600);
  assert(rates.at(summer - 1) == off_peak && rates.at(summer) == normal);
  assert(rates.at(winter - 1) == off_peak && rates.at(winter) == normal);
  const auto first_0230 = local(2026, 10, 25, 2, 30, 1), second_0230 = local(2026, 10, 25, 2, 30, 0);
  assert(second_0230 - first_0230 == 3600);
  assert(rates.at(first_0230) == off_peak && rates.at(second_0230) == off_peak);

  rates.start_hour = 21;
  assert(rates.at(local(2026, 12, 8, 21)) == off_peak);
  rates.start_hour = 11;
  rates.end_hour = 14;
  assert(rates.at(local(2026, 12, 8, 11) - 1) == normal && rates.at(local(2026, 12, 8, 11)) == off_peak);
  assert(rates.at(local(2026, 12, 8, 14) - 1) == off_peak && rates.at(local(2026, 12, 8, 14)) == normal);
  rates.end_hour = 11;
  assert(rates.at(morning) == NO_PRICE);
  rates.end_hour = 7;
  rates.start_hour = 23;

  for (const auto edge : {morning, evening}) {
    FixedElectricityTariff fixed;
    fixed.configure(rates, 0);
    TariffPeriod periods[2];
    const uint64_t end = (edge + 10ULL) * 1000;
    const auto count = fixed.periods(end, 50000, periods);
    assert(count == 2 && valid_tariff_periods(periods, count));
    assert(periods[0].ends_at == edge && periods[1].starts_at == edge);
    TariffSchedule schedule{periods, count};
    const auto span = tariff_span(periods, count, end, 20000);
    assert(span.priced_ms == 20000 && span.price_ms == (normal + off_peak) * 10000LL);
    // 10 Wh heat pump + 10 Wh e-CV; shared tariff and both hour bookings.
    Meter meter;
    meter.configure(0, NO_PRICE, NO_PRICE, Auxiliary::ELECTRIC);
    meter.capture(20261208, 30000, edge - 10, 0, 0);
    HourBooking current{}, previous{};
    meter.capture(20261208, 50000, edge + 10, 10000, 10000, end, &schedule, nullptr, 10000, &current, &previous);
    assert(previous.electricity == 10000LL * (edge == morning ? off_peak : normal));
    assert(current.electricity == 10000LL * (edge == morning ? normal : off_peak));
    assert(meter.day.electricity_pico == 5000000000LL);
    assert(meter.day.electric_aux == 10000 && meter.day.unpriced_electricity == 0);
  }

  FixedElectricityTariff fixed;
  TariffPeriod periods[2];
  const uint64_t end = (evening + 20ULL) * 1000;
  fixed.configure(rates, 10000);
  assert(fixed.periods(end, 10000, periods) == 0);
  auto count = fixed.periods(end, 20000, periods);
  assert(count == 1 && periods[0].starts_at == evening + 10);
  assert(tariff_span(periods, count, end, 20000).priced_ms == 10000);

  rates.off_peak = NO_PRICE;
  fixed.configure(rates, 0);
  count = fixed.periods(end, 60000, periods);
  assert(count == 1 && tariff_span(periods, count, end, 30000).priced_ms == 10000);
  rates.off_peak = 0;
  fixed.configure(rates, 0);
  count = fixed.periods(end, 60000, periods);
  assert(count == 2 && tariff_span(periods, count, end, 20000).priced_ms == 20000);
}
