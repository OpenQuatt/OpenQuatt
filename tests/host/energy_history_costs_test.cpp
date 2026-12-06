#include <cassert>
#include <cstring>

#include "../../components/openquatt_energy_history/EnergyHistoryCosts.h"

using namespace esphome::openquatt_energy_history::costs;

int main() {
  assert(price_micros(-0.012345) == -12345);
  assert(price_micros(0) == 0);
  assert(price_micros(INFINITY) == NO_PRICE);
  assert(price_micros(26) == NO_PRICE);

  PriceWindow tariff;
  DayCosts day;
  tariff.reset(100, NO_PRICE);
  assert(day.add(8'000'000, tariff.take(1'100)));
  tariff.change(1'100, price_micros(0.30));
  assert(day.add(12'000'000, tariff.take(2'100)));
  assert(day.unpriced_electricity == 8'000'000);
  assert(day.electricity_pico == 3'600'000'000'000LL);
  assert(day.electricity_pico + static_cast<int64_t>(day.unpriced_electricity) * price_micros(0.25) ==
         5'600'000'000'000LL);

  // The same day can accumulate an electric auxiliary and gas without
  // interpreting one as the other when the installation setting changes.
  tariff.reset(0, price_micros(0.20));
  assert(day.add(1'000'000, tariff.take(1000), Auxiliary::ELECTRIC));
  assert(day.electric_aux == 1'000'000);
  assert(day.electricity_pico == 3'800'000'000'000LL);
  tariff.change(1000, price_micros(1));
  assert(day.add(1'000'000, tariff.take(2000), Auxiliary::GAS));
  tariff.change(2000, price_micros(2));
  assert(day.add(2'000'000, tariff.take(3000), Auxiliary::GAS));
  assert(day.gas == 3'000'000);
  assert(day.gas_pico == 5'000'000'000'000LL);

  // Real zero and negative prices, with no sample-level cent rounding.
  DayCosts zeros;
  tariff.reset(0, 0);
  assert(zeros.add(42, tariff.take(1)));
  assert(zeros.electricity_pico == 0 && zeros.unpriced_electricity == 0);
  assert(zeros.flags & ELECTRICITY_SEEN);
  tariff.change(1, -12345);
  for (uint32_t ms = 2; ms <= 1001; ++ms) {
    assert(zeros.add(1'000, tariff.take(ms)));
  }
  assert(zeros.electricity_pico == -12'345'000'000LL);

  // Changing twice between counter readings freezes the correct weighted exposure.
  DayCosts split;
  tariff.reset(UINT32_MAX - 100, NO_PRICE);
  tariff.change(UINT32_MAX, price_micros(0.2));
  tariff.change(99, price_micros(0.4));
  assert(split.add(300, tariff.take(199)));
  assert(split.unpriced_electricity == 100);
  assert(split.electricity_pico == 60'000'000LL);
  assert(split.flags & SPLIT_ESTIMATE);

  // A stale price interval can leave known quantity for later backfill, but
  // never book that quantity to whatever rate is active when sampling resumes.
  assert(split.add(100, tariff.take(199 + MAX_SAMPLE_MS + 1U)));
  assert(split.unpriced_electricity == 200);
  assert(split.electricity_pico == 60'000'000LL);

  // First valid sample after enabling costs midday: keep known compressor input
  // available for backfill, but do not assume the previous auxiliary fuel.
  Meter midday;
  midday.configure(9000, price_micros(0.30), price_micros(1), Auxiliary::GAS);
  midday.capture(20261205, 10000, 100, 8'000'000, 8'790'000);
  assert(midday.day.unpriced_electricity == 8'000'000 && midday.day.electricity_pico == 0);
  assert(midday.day.gas == 0 && (midday.day.flags & GAS_GAP) != 0U);
  midday.capture(20261205, 20000, 110, 20'000'000, 8'790'000);
  assert(midday.day.unpriced_electricity == 8'000'000 && midday.day.electricity_pico == 3'600'000'000'000LL);
  // Ten Wh straddle the quarter: five Wh at each real price.
  const TariffPeriod quarters[] = {{0, 900, 200'000}, {900, 1800, 400'000}};
  assert(valid_tariff_periods(quarters, 2));
  DayCosts dynamic;
  assert(dynamic.add(10'000, tariff_span(quarters, 2, 905'000, 10'000)));
  assert(dynamic.electricity_pico == 3'000'000'000LL && dynamic.unpriced_electricity == 0);
  assert(dynamic.flags & SPLIT_ESTIMATE);
  const TariffPeriod unchanged[] = {{0, 900, 200'000}, {900, 1800, 200'000}};
  DayCosts flat;
  assert(flat.add(10'000, tariff_span(unchanged, 2, 905'000, 10'000)));
  assert(!(flat.flags & SPLIT_ESTIMATE));
  DayCosts missing;
  assert(missing.add(10'000, tariff_span(quarters, 1, 905'000, 10'000)));
  assert(missing.electricity_pico == 1'000'000'000LL && missing.unpriced_electricity == 5000);
  assert(missing.add(1000, tariff_span(quarters, 2, 905'000, MAX_SAMPLE_MS + 1U)));
  assert(missing.unpriced_electricity == 6000);

  const TariffPeriod gas_days[] = {{0, 21'600, 1'000'000}, {21'600, 108'000, 2'000'000}};
  assert(valid_tariff_periods(gas_days, 2));
  assert(dynamic.add(1'000'000, tariff_span(gas_days, 2, 21'600'000, 1000), Auxiliary::GAS));
  assert(dynamic.add(2'000'000, tariff_span(gas_days, 2, 21'601'000, 1000), Auxiliary::GAS));
  assert(dynamic.gas_pico == 5'000'000'000'000LL);
  const TariffPeriod overlaps[] = {{0, 900, 0}, {899, 1800, 1}};
  assert(!valid_tariff_periods(overlaps, 2));
  const TariffPeriod negative[] = {{0, 900, -20'000}, {1800, 2700, 0}};
  assert(valid_tariff_periods(negative, 2));
  assert(tariff_span(negative, 2, 1800'500, 1000).priced_ms == 500);
  assert(tariff_span(negative, 2, 899'500, 1000).price_ms == -20'000'000);

  // The actual meter accounts for schedule overlap through the same totals.
  const TariffSchedule electricity_schedule{quarters, 2};
  const TariffSchedule no_gas_yet{};
  Meter timeline;
  timeline.configure(10'000, price_micros(0.90), price_micros(3), Auxiliary::GAS);
  timeline.capture(20261206, 10'000, 895, 0, 0, 895'000, &electricity_schedule, &no_gas_yet);
  timeline.capture(20261206, 20'000, 905, 10'000, 8'790'000, 905'000, &electricity_schedule, &no_gas_yet);
  assert(timeline.day.electricity_pico == 3'000'000'000LL);
  assert(timeline.day.gas_pico == 0 && timeline.day.unpriced_gas == 1'000'000);
  // A stale realtime reading must not get combined with a fresh monotonic span.
  timeline.capture(20261206, 30'000, 915, 20'000, 8'790'000, 913'999, &electricity_schedule, &no_gas_yet);
  assert(timeline.day.electricity_pico == 3'000'000'000LL && timeline.day.unpriced_electricity == 10'000);

  // Dutch winter midnight is 23:00 UTC. New counters contain only the
  // 20 seconds after midnight, even with 30 elapsed seconds between reads.
  constexpr uint32_t midnight = 23U * 3600U;
  const TariffPeriod midnight_rates[] = {{midnight - 900, midnight, 100'000}, {midnight, midnight + 900, 400'000}};
  const TariffSchedule rollover_electricity{midnight_rates, 2};
  const TariffPeriod midnight_gas[] = {{midnight - 900, midnight, 1'000'000}, {midnight, midnight + 900, 2'000'000}};
  const TariffSchedule rollover_gas{midnight_gas, 2};
  Meter rollover;
  rollover.configure(10'000, NO_PRICE, NO_PRICE, Auxiliary::GAS);
  rollover.capture(20261206, 10'000, midnight - 10, 0, 0, (midnight - 10ULL) * 1000, &rollover_electricity,
                   &rollover_gas);
  rollover.capture(20261207, 40'000, midnight + 20, 100'000, 8'790'000, (midnight + 20ULL) * 1000,
                   &rollover_electricity, &rollover_gas, 20'000);
  assert(rollover.day.electricity_pico == 40'000'000'000LL && rollover.day.unpriced_electricity == 0);
  assert(rollover.day.gas_pico == 2'000'000'000'000LL && rollover.day.unpriced_gas == 0);
  assert(!(rollover.day.flags & SPLIT_ESTIMATE));

  // If the previous day has no forecast, it still cannot mark a genuinely
  // covered new-day interval as partially unpriced.
  const TariffSchedule today_only{midnight_rates + 1, 1};
  Meter late;
  late.capture(20261206, 10'000, midnight - 10, 0, 0, (midnight - 10ULL) * 1000, &today_only);
  late.capture(20261207, 40'000, midnight + 20, 100'000, 0, (midnight + 20ULL) * 1000, &today_only, nullptr, 20'000);
  assert(late.day.electricity_pico == 40'000'000'000LL && late.day.unpriced_electricity == 0);
  late.capture(20261208, 70'000, midnight + 50, 100'000, 0, (midnight + 50ULL) * 1000, &today_only, nullptr, 60'000);
  assert(late.day.electricity_pico == 0 && late.day.unpriced_electricity == 100'000);

  Meter meter;
  meter.configure(9000, NO_PRICE, price_micros(1), Auxiliary::GAS);
  meter.capture(20261205, 10000, 100, 0, 0);
  meter.capture(20261205, 20000, 110, 8'000'000, 8'790'000);
  meter.configure(20000, price_micros(0.30), price_micros(2), Auxiliary::GAS);
  meter.capture(20261205, 30000, 120, 20'000'000, 26'370'000);
  assert(meter.day.unpriced_electricity == 8'000'000 && meter.day.electricity_pico == 3'600'000'000'000LL);
  assert(meter.day.gas == 3'000'000 && meter.day.gas_pico == 5'000'000'000'000LL);

  meter.auxiliary_quality(false);
  meter.capture(20261205, 40000, 130, 20'000'000, 35'160'000);
  assert(meter.day.flags & GAS_GAP);
  assert(meter.day.gas == 3'000'000 && meter.day.gas_pico == 5'000'000'000'000LL);
  meter.electricity_quality(false);
  meter.capture(20261205, 50000, 140, 21'000'000, 35'160'000);
  assert(meter.day.flags & ELECTRICITY_GAP);
  assert(meter.day.electricity_pico == 3'600'000'000'000LL);

  Meter restored;
  restored.configure(100, price_micros(0.10), NO_PRICE, Auxiliary::ELECTRIC);
  restored.restore(20261205, meter.day, 21'000'000, 22'000'000);
  restored.capture(20261205, 1000, 101, 22'000'000, 34'000'000);
  restored.capture(20261205, 11000, 111, 23'000'000, 35'000'000);
  assert(restored.day.unpriced_electricity == 9'000'000);
  assert(restored.day.electric_aux == 1'000'000);
  assert(restored.day.electricity_pico == 3'800'000'000'000LL);
  restored.capture(20261206, 21000, 121, 500'000, 1'000'000);
  assert(restored.day.gas_pico == 0 && restored.day.electricity_pico == 150'000'000'000LL);

  const auto record = pack(day, 65, 123, 20261205);
  assert(valid(record, 65, 123, 20261205));
  assert(!valid(record, 65, 124, 20261205));
  assert(!valid(record, 66, 123, 20261205));
  assert(!valid(record, 65, 123, 20261206));
  assert(unpack(record).gas_pico == day.gas_pico);
  assert(unpack(record).electric_aux == day.electric_aux);
  for (size_t i = 0; i < offsetof(CostRecord, checksum); ++i) {
    auto torn = record;
    reinterpret_cast<uint8_t*>(&torn)[i] ^= 0x20;
    assert(!valid(torn, 65, 123, 20261205));
  }
}
