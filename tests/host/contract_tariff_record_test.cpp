#include <cassert>
#include <cstring>

#include "../../components/openquatt_energy_history/ContractTariffRecord.h"
#include "../../components/openquatt_energy_history/EnergyZeroContractFee.h"

using namespace esphome::openquatt_energy_history::costs;

static void book_planned_switches() {
  constexpr std::string_view zone = "Europe/Amsterdam";
  constexpr uint32_t edge = 1798758000U;  // 1 January 2027, local midnight in Amsterdam.
  constexpr auto day_start = edge - 86400U;
  const uint64_t edge_ms = uint64_t(edge) * 1000;
  ContractTariffCatalog catalog, staged;
  for (size_t i = 0; i < 2; ++i) {
    auto& record = catalog.records[i];
    FixedContract entries[3] = {{day_start, edge + 86400U, i ? 1'240'000 : 250'000},
                                {edge, 0, i ? 90'000 : 310'000},
                                {edge + 172800U, 0, 100000}};
    entries[1].type = i ? ContractType::ENERGYZERO : ContractType::DUAL_DAILY;
    if (!i) {
      entries[1].off_price = 190'000;
      entries[1].off_start = 23;
      entries[1].off_end = 7;
    }
    assert(stage_contract_edit({}, 0, day_start - 1, zone, entries, 3, record, edge));
    catalog.use[i] = {day_start + 1U, 0, 0};
    assert(record.entries[1].scheduled() && !record.entries[2].scheduled());
  }
  assert(catalog.valid(zone));
  const auto before = ContractClockInterval{edge_ms - 20000U};
  assert(!stage_contract_switches(catalog, edge_ms - 1, before, staged));
  assert(!stage_contract_switches(catalog, edge_ms + 10000U, {}, staged));

  Meter meter;
  meter.configure(0, NO_PRICE, NO_PRICE, Auxiliary::GAS);
  TariffPeriod old_electricity{day_start, edge, 250000}, old_gas{day_start, edge, 1240000};
  const TariffSchedule old_e{&old_electricity, 1}, old_g{&old_gas, 1};
  meter.capture(20261231, 10000, edge - 20, 0, 0, edge_ms - 20000, &old_e, &old_g, 86380000);
  meter.capture(20261231, 20000, edge - 10, 1000, 8790, edge_ms - 10000, &old_e, &old_g, 86390000);
  const auto december = meter.day;
  assert(december.electricity_pico == 250'000'000LL && december.gas_pico == 1'240'000'000LL);

  assert(stage_contract_switches(catalog, edge_ms + 10000, before, staged));
  assert(staged.valid(zone) && staged.revision() == catalog.revision() + 1);
  for (size_t i = 0; i < 2; ++i) {
    assert(staged.use[i].since == edge && staged.records[i].entries[0].ends_at == edge);
    assert(staged.use[i].selected(staged.records[i], edge_ms + 10000)->scheduled());
    assert(!staged.use[i].selected(staged.records[i], edge_ms - 1));
  }
  assert(!stage_contract_switches(staged, edge_ms + 11000, before, catalog));  // same selection after reload
  assert(staged.records[0].at(edge)->rates().at(edge + 8U * 3600U) == 310'000);

  TariffPeriod electricity[2]{}, gas{edge - 18U * 3600U, edge + 6U * 3600U, 1'140'000};
  const auto count =
      FixedElectricityTariff::periods_for(staged.records[0].at(edge)->rates(), edge - 25, edge + 10, electricity);
  assert(count && energyzero::reprice_contract_fee(&gas, 1, 0, 90'000));
  assert(!energyzero::reprice_contract_fee(&gas, 1, 90'000, MAX_PRICE));
  assert(gas.price == 1'230'000);
  const TariffSchedule next_e{electricity, count, edge_ms}, next_g{&gas, 1, edge_ms};
  HourBooking first_hour{}, yesterday{};
  meter.capture(20270101, 40000, edge + 10, 3000, 17580, edge_ms + 10000, &next_e, &next_g, 10000, &first_hour,
                &yesterday);
  assert(meter.day.electricity_pico == 570'000'000LL && meter.day.gas_pico == 2'460'000'000LL);
  assert(meter.day.unpriced_electricity == 0 && meter.day.unpriced_gas == 0);
  assert(december.electricity_pico == 250'000'000LL && december.gas_pico == 1'240'000'000LL);
  assert(!yesterday.flags);

  const TariffSchedule unavailable{};
  meter.capture(20270101, 50000, edge + 20, 3000, 26370, edge_ms + 20000, &next_e, &unavailable, 20000);
  assert(meter.day.gas_pico == 2'460'000'000LL && meter.day.unpriced_gas == 1000);
  assert(stage_contract_switches(staged, edge_ms + 172801000, {edge_ms + 172800001}, catalog));
  assert(catalog.use[0].expired && catalog.use[1].expired);  // unarmed period stays historical
}

static void preserve_existing_plans() {
  constexpr std::string_view zone = "Europe/Amsterdam";
  constexpr uint32_t edge = 1798758000U;
  const FixedContract rows[]{{edge - 86400U, edge, 250000}, {edge, edge + 86400U, 270000}};
  ContractTariffCatalog catalog, next;
  assert(stage_contract_edit({}, 0, edge - 3600U, zone, rows, 2, catalog.records[0]));
  assert(stage_contract_edit({}, 0, edge - 3600U, zone, rows, 2, catalog.records[1]));
  catalog.use[0] = {edge - 17200U, 0, 0, 1};
  catalog.version = 3;
  assert(migrate_contract_catalog_v3(catalog) && catalog.valid(zone));
  assert(catalog.records[0].entries[1].scheduled() && !catalog.records[1].entries[1].scheduled());
  const auto late = 1000ULL * (edge + 86401U);
  assert(stage_contract_switches(catalog, late, {late - 1000}, next));
  assert(next.use[0].since == edge && next.use[0].expired && !next.use[1].since);
  assert(next.valid(zone));

  auto replacement = rows[1];
  replacement.price++;
  const FixedContract edited[]{rows[0], replacement};
  assert(stage_contract_edit(catalog.records[0], 1, edge - 3600, zone, edited, 2, next.records[0]));
  assert(!next.records[0].entries[1].scheduled());
  assert(stage_contract_removal(catalog.records[0], edge, next.records[0]));
  assert(next.records[0].count == 1 && next.records[0].entries[0].ends_at == edge);
}

static void edit_at_capacity() {
  constexpr std::string_view zone = "Europe/Amsterdam";
  constexpr uint32_t first = 1798758000U;
  constexpr size_t capacity = ContractTariffRecord::CAPACITY;
  FixedContract rows[capacity + 1]{};
  for (size_t i = 0; i <= capacity; ++i) rows[i] = {first + static_cast<uint32_t>(i) * 86400U, 0, 250000};
  ContractTariffRecord full, edited;
  assert(stage_contract_edit({}, 0, first - 1, zone, rows, capacity, full, rows[1].starts_at));
  assert(!stage_contract_edit(full, full.revision, first - 1, zone, rows, capacity + 1, edited));
  rows[capacity - 1] = rows[capacity];
  assert(stage_contract_edit(full, full.revision, first - 1, zone, rows, capacity, edited));
  assert(edited.count == capacity && edited.entries[1].scheduled());
  assert(edited.entries[capacity - 1].starts_at == rows[capacity].starts_at &&
         !edited.entries[capacity - 1].scheduled());
}

int main() {
  book_planned_switches();
  preserve_existing_plans();
  edit_at_capacity();
  constexpr std::string_view zone("Europe/Amsterdam");
  constexpr uint32_t old_start = 1798671600U;
  constexpr uint32_t new_start = 1798758000U;
  const FixedContract open{old_start, 0, 300'000};
  const FixedContract succession[]{open, {new_start, 0, -25'000}};

  ContractTariffRecord blank, record, candidate;
  assert(stage_contract_edit(blank, 0, old_start - 1, zone, succession, 2, record));
  assert(record.count == 2 && record.revision == 1 && record.floor == 0);
  {
    FixedContract adjusted[]{{old_start - 86400U, 0, 180000}, succession[1]};
    assert(stage_contract_row_edit(record, old_start, new_start, adjusted, 2, candidate, true));
    assert(candidate.entries[0].history_only && candidate.entries[0].price == 180000);
    assert(!stage_contract_row_edit(record, old_start, new_start - 1, adjusted, 2, candidate, true));
    assert(!stage_contract_row_edit(record, old_start, new_start, adjusted, 1, candidate, true));
    assert(!stage_contract_row_edit(record, new_start, new_start, adjusted, 2, candidate, true));
    adjusted[0].ends_at = new_start + 10;
    assert(!stage_contract_row_edit(record, old_start, new_start, adjusted, 2, candidate, true));
    adjusted[0].ends_at = new_start;
    adjusted[1].price++;
    assert(!stage_contract_row_edit(record, old_start, new_start, adjusted, 2, candidate, true));
  }
  assert(!stage_contract_edit(record, 0, old_start + 1, zone, &open, 1, candidate));
  assert(!stage_contract_edit(record, 1, new_start, zone, &open, 1, candidate));
  assert(stage_contract_edit(blank, 0, old_start, zone, &open, 1, candidate));
  assert(candidate.entries[0].history_only == 1 && !candidate.entries[0].scheduled());
  assert(!stage_contract_edit(record, 1, old_start + 1, "Europe/Dublin", &open, 1, candidate));
  // Keep the boundary of a migrated record on subsequent edits.
  record.floor = old_start;

  // Cancel an unstarted successor; the original ongoing contract never had
  // its end date changed by planning it.
  assert(stage_contract_edit(record, 1, old_start + 1, zone, &open, 1, candidate));
  assert(candidate.revision == 2 && candidate.entries[0].ends_at == 0 && candidate.floor == old_start);
  record = candidate;
  TariffPeriod periods[ContractTariffRecord::CAPACITY];
  assert(valid_contract_record(record, zone, periods) && periods[0].ends_at == UINT32_MAX);

  // The user can set a future end explicitly, but not silently change the
  // current price or erase the activation floor on a subsequent edit.
  const FixedContract changed[]{{old_start, new_start, 300'000}};
  const FixedContract backdated[]{{old_start, old_start + 1, 300'000}};
  const FixedContract repriced[]{{old_start, 0, 200'000}};
  assert(stage_contract_edit(record, 2, old_start + 2, zone, changed, 1, candidate));
  assert(!stage_contract_edit(record, 2, old_start + 2, zone, backdated, 1, candidate));
  assert(!stage_contract_edit(record, 2, old_start + 2, zone, repriced, 1, candidate));
  assert(!stage_contract_edit(record, 2, old_start - 1, zone, &open, 1, candidate));
  assert(candidate.revision == 3 && candidate.floor == old_start);
  assert(!stage_contract_edit(candidate, 3, new_start + 1, zone, &open, 1, record));
  assert(!valid_contract_record(candidate, "Europe/Dublin", periods));
  const auto original = candidate;
  candidate.version++;
  assert(!valid_contract_record(candidate, zone, periods));
  candidate = original;
  candidate.count = ContractTariffRecord::CAPACITY + 1;
  assert(!valid_contract_record(candidate, zone, periods));
  candidate = original;
  candidate.floor = UINT32_MAX;
  assert(!valid_contract_record(candidate, zone, periods));
}
