#include <cassert>

#include "components/openquatt_energy_history/EnergyHistoryCosts.h"

using namespace esphome::openquatt_energy_history;

int main() {
  constexpr uint32_t first = 1796252400;
  CostLedger ledger;
  ledger.reset(first);
  const CostReading before{first + 890, 300, 879, 100000};
  const CostReading after{first + 910, -100, 879, 120000};
  ledger.remember(before);
  ledger.capture(0, before, 1, after, 200, 2000);
  assert(ledger.hour(0).electricity.milli == 30);
  assert(ledger.hour(1).electricity.milli == -10);
  assert(ledger.day().electricity.milli == 20 && !ledger.day().electricity.partial);
  assert(ledger.day().gas.milli == 200);

  const CostReading missing{first + 925, UNKNOWN_RATE, 879, 135000};
  ledger.capture(1, after, 1, missing, 20, 0);
  assert(ledger.day().electricity.milli == 20 && ledger.day().electricity.partial);
  assert(!ledger.day().gas.partial);
  ledger.capture(1, missing, 1, {first + 930, -120, 879, 140000}, 20, 0);

  HourlyCosts sidecar{};
  assert(ledger.snapshot(sidecar));
  assert(sidecar.electricity_rates[0] == 300 && sidecar.electricity_rates[1] == MIXED_RATE);
  sidecar.checksum = cost_checksum(42, &sidecar, offsetof(HourlyCosts, checksum));
  assert(sidecar.checksum != cost_checksum(43, &sidecar, offsetof(HourlyCosts, checksum)));
  ledger.restore(sidecar);
  assert(ledger.day().electricity.milli == 20 && ledger.day().electricity.partial);
  assert(ledger.day().gas.milli == 200);
  ledger.capture(1, {first + 930, -120, 879, 140000}, 1, {first + 940, -120, 879, 141000}, 30, 0);
  assert(ledger.hour(1).electricity.milli == -10);  // A wall-clock jump did not price this delta.
  assert(ledger.hour(1).electricity.partial);
  assert(ledger.snapshot(sidecar) && sidecar.electricity_rates[1] == MIXED_RATE);

  // Legacy hours may already match the restored daily counters. Their
  // archived Wh still represent an unpriced part of the current day.
  ledger.reset(first);
  ledger.gap(0, 500, 300);
  const CostReading first_priced{first + 3600, 200, 879, 100000};
  const CostReading next_priced{first + 3630, 200, 879, 130000};
  ledger.remember(first_priced);
  ledger.capture(1, first_priced, 1, next_priced, 500, 0);
  assert(ledger.day().electricity.milli == 100 && ledger.day().electricity.partial);
  assert(ledger.day().gas.partial);
  assert(ledger.hour(0).electricity.partial && !ledger.hour(1).electricity.partial);
  assert(ledger.snapshot(sidecar));
  ledger.restore(sidecar);
  assert(ledger.day().electricity.milli == 100 && ledger.day().electricity.partial);

  const CostReading winter{first + 99 * 900, encode_rate(-.021f), 879, 0};
  ledger.reset(first);
  ledger.remember(winter);
  assert(ledger.snapshot(sidecar) && sidecar.electricity_rates[99] == -21);
  assert(encode_rate(40.0f) == UNKNOWN_RATE && encode_rate(NAN) == UNKNOWN_RATE);
  assert(unpack_daily_cost(pack_daily_cost({-20, true})).milli == -20);
  assert(unpack_daily_cost(pack_daily_cost({-20, true})).partial);
  assert(unpack_daily_cost(pack_daily_cost({0, false})).milli == 0);
  assert(unpack_daily_cost(UNKNOWN_COST).milli == UNKNOWN_COST);
}
