#include <cassert>

#include "../../components/openquatt_energy_history/ContractTariffs.h"

#ifdef OPENQUATT_TEST_CONTRACT_TIME
#include "../../components/openquatt_energy_history/ContractTariffTime.h"
#include "esphome/components/time/posix_tz.h"
namespace oq_time = esphome::time;
#endif

using namespace esphome::openquatt_energy_history::costs;

int main() {
  // 1 Jan 2027 at 00:00 in Amsterdam, verified with real ESPHome when enabled.
  constexpr uint32_t boundary = 1798758000;
#ifdef OPENQUATT_TEST_CONTRACT_TIME
#include "Amsterdam.inc"
  assert(contract_midnight(2027, 1, 1) == boundary);
  assert(contract_midnight(2027, 2, 29) == 0);
  assert(contract_midnight(2027, 1, 257) == 0);
  assert(contract_midnight(2028, 2, 29) != 0);
  assert(contract_midnight(2027, 3, 29) - contract_midnight(2027, 3, 28) == 23 * 3600);
  assert(contract_midnight(2027, 11, 1) - contract_midnight(2027, 10, 31) == 25 * 3600);
  assert(contract_date_boundary(20270101) == boundary);
  assert(contract_date_boundary(20261231, true) == boundary);
  assert(contract_date_boundary(20270328, true) - contract_date_boundary(20270328) == 23 * 3600);
  assert(contract_date_boundary(20271031, true) - contract_date_boundary(20271031) == 25 * 3600);
  assert(contract_date_boundary(20280229, true) == contract_date_boundary(20280301));
  assert(contract_date_boundary(20270229, true) == 0);
  assert(contract_date_boundary(0, true) == 0);
  FixedContract decoded[2]{};
  size_t decoded_count = 0;
  assert(parse_fixed_contract_rows("20261231,20261231,300000;20270101,0,-20000", decoded, 2, decoded_count));
  assert(decoded_count == 2 && decoded[0].ends_at == boundary && decoded[1].starts_at == boundary);
  assert(decoded[1].ends_at == 0 && decoded[1].price == -20000);
  assert(parse_fixed_contract_rows("20270328,20270328,0", decoded, 2, decoded_count));
  assert(decoded_count == 1 && decoded[0].ends_at - decoded[0].starts_at == 23 * 3600 && decoded[0].price == 0);
  assert(parse_fixed_contract_rows("", decoded, 2, decoded_count) && decoded_count == 0);
  for (const auto invalid :
       {"20270229,0,20", "20270101,20261231,20", "20270101,0,25000001", "20270101,0,1e2", "20270101,0,20;",
        "20270101,0,20,data", "20270101,,20", "20270101,00000001,0", "20270101,00000000,0"})
    assert(!parse_fixed_contract_rows(invalid, decoded, 2, decoded_count));
  assert(!parse_fixed_contract_rows("20270101,0,20;20270102,0,10", decoded, 1, decoded_count) && decoded_count == 0);
#endif
  const auto old_price = price_micros(0.30);
  const auto new_price = price_micros(0.20);
  const uint64_t edge = static_cast<uint64_t>(boundary) * 1000;
  FixedContract inputs[] = {{boundary - 86400, 0, old_price}, {boundary, 0, new_price}};
  TariffPeriod periods[2]{};
  const TariffSchedule timeline{periods, 2};
  assert(compile_fixed_contracts(inputs, 2, periods, 2));
  assert(valid_tariff_periods(periods, 2));
  assert(periods[0].ends_at == boundary && periods[1].ends_at == UINT32_MAX);
  assert(tariff_span(periods, 2, edge, 1000).price_ms == 300'000'000);
  assert(tariff_span(periods, 2, edge + 1000, 1000).price_ms == 200'000'000);
  const auto straddle = tariff_span(periods, 2, edge + 10'000, 20'000);
  assert(straddle.mixed_rates && straddle.priced_ms == 20'000 && straddle.price_ms == 5'000'000'000LL);

  // The actual meter uses the new price for only the new day's counter delta.
  Meter meter;
  meter.configure(0, NO_PRICE, NO_PRICE, Auxiliary::NONE);
  meter.capture(20261231, 30'000, boundary - 10, 10'000'000, 30'000'000, edge - 10'000, &timeline, nullptr, 86'390'000);
  meter.capture(20270101, 50'000, boundary + 10, 10'000, 30'000, edge + 10'000, &timeline, nullptr, 10'000);
  assert(meter.day.electricity_pico == 2'000'000'000LL && meter.day.unpriced_electricity == 0);

  // Gas has an independent boundary and cannot inherit the electricity contract.
  const FixedContract gas_inputs[] = {{boundary - 86400, 0, 900'000}, {boundary + 86400, 0, 1'300'000}};
  TariffPeriod gas_periods[2]{};
  const TariffSchedule gas_timeline{gas_periods, 2};
  assert(compile_fixed_contracts(gas_inputs, 2, gas_periods, 2));
  Meter both;
  both.configure(0, NO_PRICE, NO_PRICE, Auxiliary::GAS);
  both.capture(20270101, 30'000, boundary + 30, 0, 0, edge + 30'000, &timeline, &gas_timeline);
  both.capture(20270101, 31'000, boundary + 31, 10'000, 87'900, edge + 31'000, &timeline, &gas_timeline);
  assert(both.day.electricity_pico == 2'000'000'000LL && both.day.gas_pico == 9'000'000'000LL);
  assert(both.day.flags & GAS_ESTIMATE);

  const TariffSchedule legacy{periods, 1};
  const TariffSchedule empty{};
  assert(select_contract_schedule(empty, nullptr, 0, {}).schedule == nullptr);
  assert(select_contract_schedule(empty, &legacy, 0, {}).schedule == &legacy);
  const ContractClockInterval interval{edge - 10'000};
  auto active = select_contract_schedule(timeline, &legacy, edge + 1000, interval);
  assert(active.schedule == &timeline && active.boundary == boundary);
  const auto unpriced = select_contract_schedule(timeline, &legacy, edge + 1000, {}).schedule;
  assert(unpriced && unpriced->count == 0);
  assert(tariff_span(unpriced->periods, unpriced->count, edge + 1000, 1000).priced_ms == 0);
  meter.capture(20270101, 51'000, boundary + 11, 11'000, 30'000, edge + 11'000, unpriced, nullptr, 11'000);
  assert(meter.day.electricity_pico == 2'000'000'000LL && meter.day.unpriced_electricity == 1000);

  // The existing flat-rate entry point remains in use up to the exact first
  // local midnight. Only the new day's counter delta is priced at the new rate.
  TariffPeriod future_periods[1]{};
  const TariffSchedule future{future_periods, 1};
  assert(compile_fixed_contracts(inputs + 1, 1, future_periods, 1));
  auto tomorrow = select_contract_schedule(future, nullptr, edge - 10'000, {edge - 20'000});
  assert(tomorrow.schedule == nullptr && tomorrow.boundary == 0);
  const auto midnight = select_contract_schedule(future, nullptr, edge + 10'000, interval);
  assert(midnight.schedule == &future && midnight.boundary == boundary);
  Meter switching;
  switching.configure(0, old_price, NO_PRICE, Auxiliary::NONE);
  switching.capture(20261231, 28'000, boundary - 12, 0, 0, edge - 12'000, nullptr, nullptr, 86'388'000);
  switching.capture(20261231, 30'000, boundary - 10, 10'000, 0, edge - 10'000, tomorrow.schedule, nullptr, 86'390'000);
  assert(switching.day.electricity_pico == 3'000'000'000LL);
  switching.capture(20270101, 50'000, boundary + 10, 10'000, 0, edge + 10'000, midnight.schedule, nullptr, 10'000);
  assert(switching.day.electricity_pico == 2'000'000'000LL && switching.day.unpriced_electricity == 0);
  const auto regressed = select_contract_schedule(future, &legacy, edge - 1000, interval, boundary);
  assert(regressed.schedule == unpriced && regressed.boundary == boundary);
  const auto recovered = select_contract_schedule(future, &legacy, edge + 3000, {edge + 2000}, boundary);
  assert(recovered.schedule == &future && recovered.boundary == boundary);

  // Cancel the future row: nothing in the predecessor needs to be restored.
  assert(compile_fixed_contracts(inputs, 1, periods, 2));
  assert(inputs[0].ends_at == 0);
  assert(periods[0].ends_at == UINT32_MAX);
  assert(tariff_span(periods, 1, edge + 1000, 1000).price_ms == 300'000'000);

  inputs[0].ends_at = boundary + 1;
  assert(!compile_fixed_contracts(inputs, 2, periods, 2));
  assert(periods[0].ends_at == UINT32_MAX);
  inputs[0].ends_at = boundary;
  assert(compile_fixed_contracts(inputs, 2, periods, 2));
  inputs[0].ends_at = boundary - 10;
  assert(compile_fixed_contracts(inputs, 2, periods, 2));
  const auto gap = select_contract_schedule(timeline, &legacy, edge - 1000, interval);
  assert(gap.schedule == &timeline && gap.boundary == boundary - 10);
  assert(tariff_span(gap.schedule->periods, gap.schedule->count, edge - 1000, 1000).priced_ms == 0);
  assert(!compile_fixed_contracts(inputs, 2, periods, 1));
  inputs[0].ends_at = inputs[0].starts_at;
  assert(!compile_fixed_contracts(inputs, 2, periods, 2));
  inputs[0].ends_at = 0;
  inputs[1].starts_at = inputs[0].starts_at;
  assert(!compile_fixed_contracts(inputs, 2, periods, 2));
}
