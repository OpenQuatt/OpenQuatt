#include <array>
#include <cassert>
#include <cstring>

#include "components/openquatt_energy_history/EnergyHistoryBoilerCosts.h"

using namespace esphome::openquatt_energy_history;

int main() {
  BoilerCostDay parsed{};
  uint32_t sequence = 0;
  assert(parse_boiler_cost_target("18|20240229|2147483898", sequence, parsed));
  assert(sequence == 18 && parsed.rate_code == BOILER_ELECTRIC_FLAG + 250);
  assert(!parse_boiler_cost_target("18|20260229|1000", sequence, parsed));
  assert(!parse_boiler_cost_target("18|20261201|4294967295", sequence, parsed));
  assert(!parse_boiler_cost_day("20261201|0|1200", parsed));
  assert(!parse_boiler_cost_day("20261201|-800|1200", parsed));
  assert(!parse_boiler_cost_day("20261201|8790001|1200", parsed));
  assert(parse_boiler_cost_day("20261201|8790|0", parsed));

  using Journal = BoilerCostJournal<4>;
  std::array<uint8_t, 4 * Journal::SLOT_BYTES> flash{};
  flash.fill(0xFF);
  const auto read = [&](size_t offset, void* dest, size_t size) {
    std::memcpy(dest, flash.data() + offset, size);
    return true;
  };
  const auto store = [&](size_t offset, const void* src, size_t size) {
    const auto* data = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < size; ++i) {
      assert((flash[offset + i] & data[i]) == data[i]);
      flash[offset + i] = data[i];
    }
  };

  Journal history;
  assert(history.load(read) && history.ready());
  constexpr BoilerCostDay gas{20261201, 8790, 1517};
  constexpr BoilerCostDay electric{20261202, 2100, BOILER_ELECTRIC_FLAG + 250};
  assert(history.append(gas, read, store) == BoilerCostWrite::WRITTEN);
  assert(history.append(gas, read, store) == BoilerCostWrite::DUPLICATE);
  assert(history.append({gas.date, gas.heat_wh, 1250}, read, store) == BoilerCostWrite::CONFLICT);
  constexpr BoilerCostDay conflicting_electric{gas.date, gas.heat_wh, BOILER_ELECTRIC_FLAG + gas.rate_code};
  assert(history.append(conflicting_electric, read, store) == BoilerCostWrite::SOURCE_CONFLICT);
  assert(history.row(0) == gas && history.available() == 3);

  // A second old slot with a valid checksum cannot replace a day's first estimate on boot.
  auto legacy = flash;
  Journal alternative;
  assert(alternative.load([](size_t, void* dest, size_t size) {
    std::memset(dest, 0xFF, size);
    return true;
  }));
  assert(alternative.append(
             conflicting_electric,
             [&](size_t offset, void* dest, size_t size) {
               std::memcpy(dest, legacy.data() + Journal::SLOT_BYTES + offset, size);
               return true;
             },
             [&](size_t offset, const void* src, size_t size) {
               std::memcpy(legacy.data() + Journal::SLOT_BYTES + offset, src, size);
             }) == BoilerCostWrite::WRITTEN);
  Journal legacy_boot;
  assert(legacy_boot.load([&](size_t offset, void* dest, size_t size) {
    std::memcpy(dest, legacy.data() + offset, size);
    return true;
  }));
  assert(legacy_boot.count() == 1 && legacy_boot.row(0) == gas && legacy_boot.available() == 2);

  const auto torn = [&](size_t offset, const void* src, size_t size) { store(offset, src, size / 2); };
  assert(history.append(electric, read, torn) == BoilerCostWrite::ERROR);
  assert(history.count() == 1 && history.available() == 2);

  Journal restarted;
  assert(restarted.load(read));
  assert(restarted.count() == 1 && restarted.row(0) == gas && restarted.available() == 2);
  assert(restarted.append(electric, read, store) == BoilerCostWrite::WRITTEN);
  const auto read_failed = [](size_t, void*, size_t) { return false; };
  assert(restarted.append(parsed, read_failed, store) == BoilerCostWrite::CONFLICT);
  constexpr BoilerCostDay free{20261130, 600, 0};
  assert(restarted.append(free, read_failed, store) == BoilerCostWrite::ERROR && !restarted.ready());
  assert(restarted.append(free, read, store) == BoilerCostWrite::ERROR && !restarted.ready());
  assert(restarted.load(read) && restarted.count() == 3 && restarted.available() == 0);
  assert(restarted.oldest() == free.date && restarted.newest() == electric.date);
  assert(restarted.append(free, read, store) == BoilerCostWrite::DUPLICATE);
  assert(restarted.append({20261203, 300, 1800}, read, store) == BoilerCostWrite::FULL);
  flash.fill(0xFF);
  assert(restarted.load(read) && restarted.count() == 0 && restarted.available() == 4);
}
