#include <cassert>

#include "../../components/openquatt_energy_history/EnergyHistoryCorrection.h"

namespace costs = esphome::openquatt_energy_history::costs;
using namespace esphome::openquatt_energy_history::correction;

int main() {
  constexpr uint32_t today = 20270101;
  constexpr Rule electricity{20261229, today, 250000, Carrier::ELECTRICITY, true, Method::REPRICE_FIXED};
  constexpr Rule gas{20261229, today, 1200000, Carrier::GAS, true, Method::REPRICE_FIXED};
  static_assert(1000LL * 1000 * 250000 == 250000000000LL);
  assert(electricity.valid(today));
  assert(!electricity.valid(20261231));
  assert(!day_number(20260229) && !day_number(65656215) && !day_number(20261032));
  assert(*day_number(20240301) - *day_number(20240228) == 2);
  assert(*day_number(20260330) - *day_number(20260328) == 2);
  assert(*day_number(20261026) - *day_number(20261024) == 2);
  assert(*day_number(21000101) - *day_number(20991231) == 1);
  assert((Rule{20240101, 20250101, -1, Carrier::ELECTRICITY, false, Method::AVERAGE}.valid(today)));
  assert((!Rule{20240101, 20250102, 0, Carrier::ELECTRICITY, false, Method::AVERAGE}.valid(today)));
  assert((!Rule{20261229, today, costs::NO_PRICE, Carrier::ELECTRICITY, false, Method::AVERAGE}.valid(today)));
  assert((!Rule{20261229, today, 1, static_cast<Carrier>(2), false, Method::AVERAGE}.valid(today)));

  constexpr uint32_t d29 = 20261229, d30 = 20261230, d31 = 20261231;
  costs::DayCosts data{};
  data.flags = costs::ELECTRICITY_SEEN | costs::ELECTRIC_AUX_ESTIMATE | costs::GAS_SEEN | costs::GAS_ESTIMATE;
  data.electricity_pico = 3600000000000;
  data.electric_aux = 2000000;  // 2 kWh estimated in addition to measured WP
  data.gas_pico = 5000000000000;
  data.gas = 5000000;  // 5 m3 already estimated upstream, never inferred here
  auto companion = costs::pack(data, 10, 123, d29);
  Candidate row{d29, 10, 123, true, false, 18000, &companion};
  const auto project = [&](const Rule& rule) { return project_day(rule, today, d29, &row, 1); };
  {
    constexpr Rule fill{d29, d30, 300000, Carrier::ELECTRICITY, true, Method::FILL};
    constexpr Rule avg{d29, d30, 300000, Carrier::ELECTRICITY, true, Method::AVERAGE};
    constexpr Rule dual{d29, d30, 300000, Carrier::ELECTRICITY,         true, Method::DAILY,
                        23,  7,   200000, DualBasis::HOURLY_OR_ESTIMATE};
    constexpr Rule reprice{d29, d30, 300000, Carrier::ELECTRICITY, true, Method::REPRICE_FIXED};
    constexpr Rule average{d29, d30, 300000, Carrier::ELECTRICITY, true, Method::REPRICE_AVERAGE};
    for (auto rule : {reprice, average}) {
      assert(rule.valid(today) && rule.reprice() && !rule.dual());
      rule.from_contract = false;
      assert(!rule.valid(today));
    }
    assert((!Rule{d29, d30, 0, Carrier::ELECTRICITY, true, static_cast<Method>(8)}.valid(today)));
    costs::DayCosts partial{};
    partial.flags = costs::ELECTRICITY_SEEN;
    partial.electricity_pico = 1440000000000LL;
    partial.unpriced_electricity = 4000000;
    auto record = costs::pack(partial, 42, 4, d29);
    Candidate sample{d29, 42, 4, true, false, 10000, &record, true, 266667};
    const auto price = [&](Rule mode) { return project_day(mode, today, d29, &sample, 1); };
    auto p = price(fill);
    assert(p.original == partial.electricity_pico && p.corrected == 1200000000000LL && !p.difference);
    assert(p.measured && p.measured->units == 4000000 && !p.estimated);
    assert(price(avg).estimated && price(avg).corrected == p.corrected);
    assert(!price(dual).corrected);
    // 6 kWh geboekt voor € 1,44 en 4 kWh zonder prijs. Vervangen geeft € 3 voor alle 10 kWh.
    const auto all = price(reprice);
    assert(all.original == p.original && all.corrected == 3000000000000LL && !all.difference);
    assert(all.measured->units == 10000000 && !all.estimated && price(average).estimated);
    for (const auto& day : {p, all, price(average)}) {
      assert(day.priced_units == 6000000 && day.unpriced_units == 4000000 && day.applied_rate == 300000);
    }
    auto period = reprice;
    period.until = d31;
    Projection preview(period, today);
    Day day;
    assert(preview.add(d29, &sample, 1, day) && preview.add(d30, nullptr, 0, day));
    assert(!day.corrected && day.coverage_gap && day.applied_rate == costs::NO_PRICE);
    assert(preview.covered() == 1 && preview.priced_units == 6000000 && preview.unpriced_units == 4000000);
    assert(preview.original.pico == p.original && preview.corrected.pico == all.corrected && !preview.difference());
    for (auto booked : {0LL, -250000000000LL}) {
      partial.electricity_pico = booked;
      record = costs::pack(partial, 42, 4, d29);
      assert(price(fill).original == booked && price(fill).corrected == p.corrected);
    }
    partial.unpriced_electricity = 0;
    record = costs::pack(partial, 42, 4, d29);
    assert(!price(fill).corrected && !price(fill).coverage_gap);
    assert(price(fill).priced_units == 10000000 && price(fill).applied_rate == costs::NO_PRICE);
    assert(price(reprice).corrected == 3000000000000LL && price(reprice).difference == 3250000000000LL);
    for (int32_t rate : {0, -300000}) {
      auto signed_rate = reprice;
      signed_rate.rate = rate;
      assert(price(signed_rate).corrected == 10000000LL * rate && price(signed_rate).applied_rate == rate);
    }
    auto dual_replace = dual;
    dual_replace.method = Method::REPRICE_DAILY;
    dual_replace.basis = DualBasis::HOURLY;
    sample.day_rate = costs::NO_PRICE;
    assert(dual_replace.valid(today) && dual_replace.reprice() && dual_replace.dual());
    assert(!price(dual_replace).corrected && price(dual_replace).coverage_gap);
    sample.hourly_pico = 2350000000000LL;
    auto repriced = price(dual_replace);
    assert(repriced.original == partial.electricity_pico && repriced.corrected == sample.hourly_pico);
    assert(repriced.priced_units == 10000000 && repriced.difference == 2600000000000LL && !repriced.estimated);
    partial.unpriced_electricity = 4000000;
    record = costs::pack(partial, 42, 4, d29);
    repriced = price(dual_replace);
    assert(repriced.priced_units == 6000000 && repriced.unpriced_units == 4000000);
    assert(repriced.corrected == sample.hourly_pico && !repriced.difference);
    sample.hourly_pico.reset();
    dual_replace.basis = DualBasis::HOURLY_OR_ESTIMATE;
    sample.day_rate = 266667;
    assert(price(dual_replace).estimated && price(dual_replace).corrected == 2666670000000LL);
    record.checksum ^= 1U;
    assert(!price(fill).corrected && !price(fill).original);
    assert(!price(reprice).corrected && !price(average).corrected && price(reprice).coverage_gap);
    sample.companion = nullptr;
    assert(!price(fill).corrected);
    assert(!price(reprice).corrected);
    sample.cost_expected = false;
    assert(price(reprice).corrected == all.corrected && price(reprice).unpriced_units == 10000000);
    assert(price(dual).applied_rate == sample.day_rate);
    assert(price(fill).corrected == 3000000000000LL);
    assert(price(dual).estimated && price(dual).corrected == 2666670000000LL);
    auto hourly = dual;
    hourly.basis = DualBasis::HOURLY;
    sample.day_rate = costs::NO_PRICE;
    assert(!price(hourly).corrected && price(hourly).coverage_gap);
    sample.hourly_pico = 2350000000000LL;
    assert(price(hourly).corrected == sample.hourly_pico && !price(hourly).estimated);
    assert(price(hourly).measured->units == 10000000 && price(hourly).applied_rate == 235000);
    hourly.basis = DualBasis::HOURLY_OR_ESTIMATE;
    sample.day_rate = 266667;
    assert(price(hourly).corrected == sample.hourly_pico && !price(hourly).estimated);
    sample.hourly_pico.reset();
    assert(price(hourly).corrected == 2666670000000LL && price(hourly).estimated);
    hourly.method = Method::FILL;
    assert(!hourly.valid(today));

    sample.companion = &record;
    partial = {};
    partial.unpriced_electricity = 10000400;
    record = costs::pack(partial, 42, 4, d29);
    assert(price(fill).corrected == 3000120000000LL);
    assert(price(reprice).corrected == price(fill).corrected && !price(reprice).priced_units);
    partial.flags = costs::ELECTRICITY_GAP;
    record = costs::pack(partial, 42, 4, d29);
    assert(!price(fill).corrected);
    assert(!price(reprice).corrected && !price(reprice).unpriced_units && !price(reprice).priced_units);
    partial = {};
    partial.flags = costs::GAS_ESTIMATE | costs::GAS_SEEN;
    partial.gas = 5000000;
    partial.unpriced_gas = 1000000;
    partial.gas_pico = 5000000000000LL;
    record = costs::pack(partial, 42, 4, d29);
    auto gas_fill = gas;
    gas_fill.method = Method::AVERAGE;
    assert(price(gas_fill).corrected == 1200000000000LL && price(gas_fill).estimated);
    constexpr Rule gas_all{d29, d30, 1200000, Carrier::GAS, true, Method::REPRICE_FIXED};
    auto gas_result = price(gas_all);
    assert(gas_result.estimated && gas_result.corrected == 6000000000000LL && !gas_result.difference);
    assert(gas_result.priced_units == 4000000 && gas_result.unpriced_units == 1000000);
    partial.flags |= costs::GAS_GAP;
    record = costs::pack(partial, 42, 4, d29);
    assert(!price(gas_all).corrected && price(gas_all).coverage_gap);
  }
  auto e = project(electricity);
  assert(e.electric_aux_estimate && e.electric_aux_estimate->units == 20000000);
  assert(e.original == 3600000000000 && e.corrected == 5000000000000 && e.difference == 1400000000000);
  const auto g = project(gas);
  assert(g.gas_estimate && g.gas_estimate->units == 5000000 && g.corrected == 6000000000000);
  row.cost_expected = true;
  companion.checksum ^= 1U;
  assert(!project(electricity).corrected && !project(gas).corrected);
  companion = costs::pack(data, 10, 999, d29);
  assert(!project(electricity).corrected);
  row.companion = nullptr;
  assert(!project(electricity).corrected);
  row.cost_expected = false;
  assert(project(electricity).corrected == 4500000000000 && !project(electricity).original);
  row.partial = true;
  assert(!project(electricity).corrected);
  row.partial = false;
  row.heatpump_wh = 0;
  assert(!project(electricity).corrected && !project(electricity).coverage_gap);
  row.heatpump_wh = UINT32_MAX;
  assert(!project(electricity).corrected);
  row.heatpump_wh = 18000;
  Candidate corrupt{d29, 11, 124, false, false, 44000, nullptr};
  const Candidate newest_bad[] = {corrupt, row};
  assert(!project_day(electricity, today, d29, newest_bad, 2).corrected);
  corrupt.valid_energy = true;
  const Candidate newest_valid[] = {row, corrupt};
  assert(project_day(electricity, today, d29, newest_valid, 2).corrected == 11000000000000);
  const Candidate duplicate[] = {row, row};
  assert(!project_day(electricity, today, d29, duplicate, 2).corrected);

  Projection multi(electricity, today);
  assert(multi.expected() == 3 && !multi.corrected.pico);
  assert(multi.add(d29, &row, 1, e));
  assert(!multi.add(d29, &row, 1, e));  // exact replay cannot count twice
  assert(!multi.add(d30, nullptr, 1, e));
  row.date = d31;
  assert(multi.add(d31, &row, 1, e));
  assert(!multi.add(d30, &row, 1, e));
  assert(multi.covered() == 2 && multi.corrected.days == 2 && multi.corrected.pico == 9000000000000 &&
         !multi.difference());

  Projection comparable(electricity, today);
  for (uint32_t date : {d29, d30, d31}) {
    costs::DayCosts booked{};
    booked.electricity_pico = 300000000000;
    booked.flags = costs::ELECTRICITY_SEEN;
    const auto exact = costs::pack(booked, 99, 34, date);
    Candidate exact_row{date, 99, 34, true, false, 1000, &exact};
    assert(comparable.add(date, &exact_row, 1, e));
    assert(e.difference == -50000000000);
  }
  assert(comparable.covered() == 3 && comparable.difference() == -150000000000);

  for (const int64_t value : {INT64_MIN, INT64_MAX}) {
    Sum limit;
    limit.add(value);
    limit.add(value);
    assert(limit.overflow && !limit.pico && limit.days == 2);
  }
  const Candidate too_large{d29, 1, 0, true, false, UINT32_MAX - 1U, nullptr};
  assert(!project_day(electricity, today, d29, &too_large, 1).corrected);
}
