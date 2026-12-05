#include <cassert>

#include "components/openquatt_energy_history/EnergyHistoryCosts.h"

using namespace esphome::openquatt_energy_history;

int main() {
  constexpr uint32_t first = 1796252400;
  CostLedger ledger;
  ledger.reset(first);
  const CostReading before{first + 890, 300, 100000};
  const CostReading after{first + 910, -100, 120000};
  ledger.remember(before);
  ledger.capture(0, before, 1, after, 200);
  assert(ledger.hour(0).milli == 30);
  assert(ledger.hour(1).milli == -10);
  assert(ledger.day().milli == 20 && !ledger.day().partial);

  const CostReading missing{first + 925, UNKNOWN_RATE, 135000};
  ledger.capture(1, after, 1, missing, 20);
  assert(ledger.day().milli == 20 && ledger.day().partial);
  ledger.capture(1, missing, 1, {first + 930, -120, 140000}, 20);

  HourlyCosts sidecar{};
  assert(ledger.snapshot(sidecar));
  assert(sidecar.electricity_rates[0] == 300 && sidecar.electricity_rates[1] == MIXED_RATE);
  sidecar.checksum = cost_checksum(42, &sidecar, offsetof(HourlyCosts, checksum));
  assert(sidecar.checksum != cost_checksum(43, &sidecar, offsetof(HourlyCosts, checksum)));
  ledger.restore(sidecar);
  assert(ledger.day().milli == 20 && ledger.day().partial);
  ledger.capture(1, {first + 930, -120, 140000}, 1, {first + 940, -120, 141000}, 30);
  assert(ledger.hour(1).milli == -10);  // A wall-clock jump did not price this delta.
  assert(ledger.hour(1).partial);
  assert(ledger.snapshot(sidecar) && sidecar.electricity_rates[1] == MIXED_RATE);

  // Legacy hours may already match the restored daily counters. Their
  // archived Wh still represent an unpriced part of the current day.
  ledger.reset(first);
  ledger.gap(0, 500);
  const CostReading first_priced{first + 3600, 200, 100000};
  const CostReading next_priced{first + 3630, 200, 130000};
  ledger.remember(first_priced);
  ledger.capture(1, first_priced, 1, next_priced, 500);
  assert(ledger.day().milli == 100 && ledger.day().partial);
  assert(ledger.hour(0).partial && !ledger.hour(1).partial);
  assert(ledger.snapshot(sidecar));
  ledger.restore(sidecar);
  assert(ledger.day().milli == 100 && ledger.day().partial);

  ledger.reset(first);
  for (uint32_t slot = 0; slot < 4; ++slot) {
    const auto epoch = first + 900 * slot;
    const int16_t rate = slot % 2 == 0 ? 200 : 400;
    const CostReading start{epoch, rate, slot * 900000};
    const CostReading end{epoch + 30, rate, start.sampled_ms + 30000};
    ledger.capture(0, start, 0, end, slot % 2 == 0 ? 500 : 0);
  }
  assert(ledger.day().milli == 200 && !ledger.day().partial);

  const CostReading winter{first + 99 * 900, encode_rate(-.021f), 0};
  ledger.reset(first);
  ledger.remember(winter);
  assert(ledger.snapshot(sidecar) && sidecar.electricity_rates[99] == -21);
  assert(encode_rate(40.0f) == UNKNOWN_RATE && encode_rate(NAN) == UNKNOWN_RATE);
  assert(unpack_daily_cost(pack_daily_cost({-20, true})).milli == -20);
  assert(unpack_daily_cost(pack_daily_cost({-20, true})).partial);
  assert(unpack_daily_cost(pack_daily_cost({0, false})).milli == 0);
  assert(unpack_daily_cost(UNKNOWN_COST).milli == UNKNOWN_COST);
}
