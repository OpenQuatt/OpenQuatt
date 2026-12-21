#include <cassert>
#include <cstring>
#include <initializer_list>

#include "../../components/openquatt_energy_history/EnergyHistoryCosts.h"

using namespace esphome::openquatt_energy_history::costs;

static void book_last_dynamic_rate() {
  // A real quote always wins, including after a long gap and at zero or a negative price.
  constexpr TariffPeriod quarters[]{{100, 200, 200000}, {3800, 4000, -10000}, {4000, 4100, 0}};
  const TariffCarry hold{nullptr, 100000, true};
  const TariffSchedule surge{quarters, 3, 100000, hold};
  auto book = [&](uint64_t end, uint32_t elapsed, TariffCarry carry) {
    return tariff_span(surge.periods, surge.count, end, elapsed, surge.valid_from_ms, carry);
  };
  const auto held = book(3799000, 10000, hold);
  assert(held.carried_rate && held.priced_ms == 10000 && held.price_ms == 2'000'000'000LL);
  const auto recovery = book(3805000, 10000, hold);
  assert(recovery.carried_rate && recovery.mixed_rates && recovery.priced_ms == 10000 &&
         recovery.price_ms == 950'000'000LL);
  assert(!book(3810000, 5000, hold).carried_rate && book(3810000, 5000, hold).price_ms < 0);
  assert(book(4110000, 5000, hold).carried_rate && book(4110000, 5000, hold).price_ms == 0);
  assert(book(90000, 5000, hold).priced_ms == 0);
  assert(book(250000, 5000, {nullptr, 200000, true}).priced_ms == 0);  // different contract
  assert(book(250000, 5000, {}).priced_ms == 0);                       // source disallows continuation
  assert(book(250000, MAX_SAMPLE_MS + 1, hold).priced_ms == 0);
  const TariffPeriod confirmed{200, 300, 240000};
  const TariffSchedule refreshed{quarters + 1, 2, 300000, {&confirmed, 100000, true}};
  const auto after_refresh =
      tariff_span(refreshed.periods, refreshed.count, 310000, 10000, refreshed.valid_from_ms, refreshed.carry);
  assert(after_refresh.carried_rate && after_refresh.price_ms == 2'400'000'000LL);
  assert(tariff_span(refreshed.periods, refreshed.count, 300000, 10000, refreshed.valid_from_ms, refreshed.carry)
             .priced_ms == 0);
  assert(tariff_at(refreshed, 310) == NO_PRICE);  // never used to choose the heating source

  DayCosts day;
  HourBooking hour;
  assert(day.add(1'000'000, held, Auxiliary::NONE, &hour));
  assert(day.add(1'000'000, after_refresh, Auxiliary::GAS, &hour));
  assert(day.electricity_pico == 200'000'000'000LL && day.gas_pico == 240'000'000'000LL);
  assert(day.unpriced_electricity == 0 && day.unpriced_gas == 0);
  assert((hour.flags & (ELECTRICITY_GAP | GAS_GAP)) == 0 && (hour.flags & SPLIT_ESTIMATE));
  assert(day.flags & SPLIT_ESTIMATE);
}

static void continue_dynamic_costs_after_midnight() {
  constexpr uint32_t edge = 1798758000;
  const auto utc_ms = tariff_ms(edge);
  const TariffPeriod quarter{edge - 915, edge - 15, 250000};
  const TariffPeriod gas_day{edge - 18U * 3600U, edge - 15, 1240000};
  const TariffSchedule electricity{&quarter, 1, 0, {nullptr, 0, true}};
  const TariffSchedule gas{&gas_day, 1, 0, {nullptr, 0, true}};
  Meter meter;
  meter.configure(0, NO_PRICE, NO_PRICE, Auxiliary::GAS);
  meter.capture(20261231, 10000, edge - 20, 0, 0, utc_ms - 20000, &electricity, &gas, 86380000);
  meter.capture(20261231, 20000, edge - 10, 1000, 8790, utc_ms - 10000, &electricity, &gas, 86390000);
  const auto december = meter.day;
  HourBooking january, prior_hour;
  meter.capture(20270101, 40000, edge + 10, 3000, 17580, utc_ms + 10000, &electricity, &gas, 10000, &january,
                &prior_hour);
  assert(meter.day.electricity_pico == 750'000'000LL && meter.day.gas_pico == 2'480'000'000LL);
  assert(meter.day.unpriced_electricity == 0 && meter.day.unpriced_gas == 0);
  assert((january.flags & (ELECTRICITY_GAP | GAS_GAP)) == 0 && (january.flags & SPLIT_ESTIMATE));
  assert(december.electricity_pico == 250'000'000LL && december.gas_pico == 1'240'000'000LL);
  assert(prior_hour.flags == 0);
}

int main() {
  book_last_dynamic_rate();
  continue_dynamic_costs_after_midnight();
  TariffWarmup warmup{UINT32_MAX - MAX_SAMPLE_MS / 2, false};
  const uint32_t start_ms = warmup.first_ready_ms;
  assert(!warmup.ready(start_ms + MAX_SAMPLE_MS - 1));
  assert(warmup.ready(start_ms + MAX_SAMPLE_MS));
  assert(warmup.ready(start_ms));  // The same millis() value one full wrap later.
  warmup = {42, false};            // First fetch of a newly configured contract.
  assert(!warmup.ready(42) && warmup.ready(42 + MAX_SAMPLE_MS));

  assert(price_micros(-0.012345) == -12345);
  assert(price_micros(0) == 0);
  assert(price_micros(INFINITY) == NO_PRICE);
  assert(price_micros(26) == NO_PRICE);

  // Settle the same 1 kWh and estimated 1 m3 over four quarter-hour
  // windows. Hour detail must be the sum of the actual signed bookings.
  for (const bool dynamic : {false, true}) {
    constexpr uint32_t start = 1800000000U;
    const TariffPeriod rates[] = {{start, start + 900, -200000},
                                  {start + 900, start + 1800, 0},
                                  {start + 1800, start + 2700, 400000},
                                  {start + 2700, start + 3600, 800000}};
    const TariffSchedule schedule{rates, 4};
    Meter meter;
    meter.configure(0, 300000, 1000000, Auxiliary::GAS);
    HourBooking sample{}, hour{};
    for (unsigned n = 0; n <= 120; ++n) {
      meter.capture(20261207, 30000 * n, start + 30 * n, 10000 * n, 87900 * n, (start + 30ULL * n) * 1000,
                    dynamic ? &schedule : nullptr, nullptr, 0, &sample);
      if (n) hour.accumulate(sample);
      if (dynamic && n == 30) assert(hour.electricity == -60000000000LL);
    }
    assert(hour.electricity == (dynamic ? 300000000000LL : 360000000000LL));
    assert(hour.gas == 1200000000000LL);
    assert(hour.gas == meter.day.gas_pico && hour.electricity == meter.day.electricity_pico);
    auto packed = StoredHour::pack(hour);
    assert(packed.gas == 1200 && packed.flags & GAS_ESTIMATE);
    HourCostExtension tail{};
    assert(!tail.valid(123));
    tail.hours[1] = packed;
    tail.seal(123);
    assert(tail.valid(123) && !tail.valid(124));
    tail.hours[1].gas ^= 1;
    assert(!tail.valid(123));
    meter.restore(20261207, meter.day, 1200000, 2200000);
    Meter rebooted;
    rebooted.restore(20261207, meter.day, 2200000, 2200000);
    rebooted.capture(20261207, 9, start + 3610, 2200000, 0, 0, nullptr, nullptr, 0, &sample);
    assert(sample.electricity == 0 && !(sample.flags & ELECTRICITY_SEEN));
    assert(rebooted.day.electricity_pico == hour.electricity);
  }
  // Same hour, one unverified off sample between known positive boiler energy.
  // An off sample adds zero to the right-hand daily integrator, so it must
  // not throw away the costs of the 1.6 kWh that was measured separately.
  enum class GasCase { FIXED, DYNAMIC, NO_TARIFF, INVALID_POSITIVE };
  for (const auto scenario : {GasCase::FIXED, GasCase::DYNAMIC, GasCase::NO_TARIFF, GasCase::INVALID_POSITIVE}) {
    Meter meter;
    constexpr uint32_t first = 1800000000U;
    const TariffPeriod gas_period{first, first + 3600, 1500000};
    const TariffSchedule forecast{&gas_period, 1};
    const TariffSchedule missing_price{};
    const auto* schedule = scenario == GasCase::DYNAMIC     ? &forecast
                           : scenario == GasCase::NO_TARIFF ? &missing_price
                                                            : nullptr;
    meter.configure(0, 300000, 1500000, Auxiliary::GAS);
    HourBooking sample{}, hour{};
    for (unsigned n = 0; n <= 3; ++n) {
      if (n == 3) {
        meter.auxiliary_quality(true, 4000.0f);
        meter.auxiliary_quality(false, scenario == GasCase::INVALID_POSITIVE ? 4000.0f : 0.0f);
      }
      const uint32_t epoch = first + 30 * n;
      meter.capture(20261211, 30000 * n, epoch, 0, n == 3 ? 1600000 : 0, epoch * 1000ULL, nullptr, schedule,
                    6 * 3600000 + 30000 * n, &sample);
      hour.accumulate(sample);
    }
    const auto stored = StoredHour::pack(hour);
    assert(stored.flags & GAS_GAP);
    const auto gas_before = meter.day.gas_pico;
    meter.auxiliary_quality(false, 0.0f);
    meter.capture(20261211, 120000, first + 120, 0, 1600000, (first + 120ULL) * 1000, nullptr, schedule,
                  6 * 3600000 + 120000, &sample);
    assert(sample.gas == 0 && (sample.flags & GAS_GAP) && !(sample.flags & GAS_SEEN));
    assert(meter.day.gas_pico == gas_before);
    if (scenario == GasCase::INVALID_POSITIVE) {
      assert(meter.day.gas == 0U && meter.day.gas_pico == 0);
    } else {
      constexpr uint32_t gas = 182025U;
      assert(meter.day.gas == gas);
      if (scenario == GasCase::NO_TARIFF) {
        assert(meter.day.unpriced_gas == gas && meter.day.gas_pico == 0 && stored.gas == 0);
      } else {
        assert(meter.day.gas_pico == 273037500000LL && meter.day.unpriced_gas == 0U);
        assert(stored.gas == 273);
      }
    }
  }

  // A 20 s interval straddles a real clock-hour and tariff change. Each
  // side receives 5 Wh, settled against its own actual price.
  for (bool dynamic : {false, true}) {
    Meter meter;
    constexpr uint32_t boundary = 1800000000;
    TariffPeriod periods[] = {{boundary - 900, boundary, 200000}, {boundary, boundary + 900, 600000}};
    TariffSchedule prices{periods, 2};
    HourBooking current{}, previous{};
    meter.configure(0, 200000, 200000, Auxiliary::GAS);
    meter.capture(20261207, 0, boundary - 10, 0, 0);
    if (!dynamic) meter.configure(10000, 600000, 600000, Auxiliary::GAS);
    meter.capture(20261207, 20000, boundary + 10, 10000, 87900, (boundary + 10ULL) * 1000, dynamic ? &prices : nullptr,
                  dynamic ? &prices : nullptr, 6 * 3600000 + 10000, &current, &previous);
    assert(previous.electricity == 1000000000 && current.electricity == 3000000000);
    assert(previous.gas == 1000000000 && current.gas == 3000000000);
    assert(meter.day.electricity_pico == 4000000000 && meter.day.gas_pico == 4000000000);
    assert((previous.flags & SPLIT_ESTIMATE) && (current.flags & SPLIT_ESTIMATE));
  }
  HourBooking tiny{};
  for (unsigned n = 0; n < 100; ++n) tiny.accumulate({-6000000, 0, ELECTRICITY_SEEN});
  assert(StoredHour::pack(tiny).electricity == -1);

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

  DayCosts fixed_change;
  tariff.reset(0, price_micros(0.20));
  tariff.change(10000, price_micros(0.60));
  assert(fixed_change.add(10000, tariff.take(20000)));
  assert(fixed_change.electricity_pico == 4000000000LL && (fixed_change.flags & SPLIT_ESTIMATE));
  tariff.change(20000, price_micros(0.80));
  assert(!tariff.take(30000).mixed_rates);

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

  // Replacing prices while a measured interval is open: settle with the
  // old table first. A failed sample must not use the replacement backwards.
  const TariffPeriod old_prices[] = {{800, 1000, 200'000}};
  const TariffPeriod new_prices[] = {{800, 1000, 400'000}};
  const TariffSchedule old_table{old_prices, 1};
  const TariffSchedule new_table{new_prices, 1, 900'000};
  for (const bool sampled_at_publication : {false, true}) {
    Meter refresh;
    refresh.capture(20261206, 10'000, 890, 0, 0, 890'000, &old_table);
    if (sampled_at_publication) refresh.capture(20261206, 20'000, 900, 10'000, 0, 900'000, &old_table);
    refresh.capture(20261206, 30'000, 910, 20'000, 0, 910'000, &new_table);
    assert(refresh.day.electricity_pico == (sampled_at_publication ? 6'000'000'000LL : 4'000'000'000LL));
    assert(refresh.day.unpriced_electricity == (sampled_at_publication ? 0U : 10'000U));
  }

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
  HourBooking electric_aux_hour{};
  restored.capture(20261205, 11000, 111, 23'000'000, 35'000'000, 0, nullptr, nullptr, 11000, &electric_aux_hour);
  assert(electric_aux_hour.electricity == 200000000000LL && electric_aux_hour.gas == 0);
  assert(electric_aux_hour.flags & ELECTRIC_AUX_ESTIMATE);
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
