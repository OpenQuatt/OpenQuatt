#include <cassert>
#include <initializer_list>

#include "../../components/openquatt_energy_history/ContractTariffClock.h"
#include "../../components/openquatt_energy_history/ContractTariffs.h"

using namespace esphome::openquatt_energy_history::costs;

int main() {
  constexpr uint32_t boundary = 1798758000U;
  constexpr uint64_t edge = uint64_t(boundary) * 1000U;
  ContractTariffClock clock;
  assert(!clock.capture({edge - 5000, 0}).permits());
  assert(!clock.capture({edge - 4000, 1000}).permits());  // Progress alone does not establish trust.
  clock.synchronize({edge - 3000, 2000});
  assert(!clock.capture({edge - 2000, 3000}).permits());
  const auto across = clock.capture({edge + 1000, 6000});
  assert(across.earliest_start_ms == edge - 2000);
  assert(across.permits() && !across.permits(boundary));
  assert(clock.capture({edge + 2000, 7000}).permits(boundary));

  // A UTC step in either direction remains blocked until an explicit sync.
  for (const int step : {-6000, 6000, 4000}) {
    clock.invalidate();
    clock.synchronize({edge + 10'000, 10'000});
    assert(!clock.capture({edge + 11'000, 11'000}).permits());
    assert(!clock.capture({edge + 12'000 + step, 12'000}).permits());
    assert(!clock.capture({edge + 13'000 + step, 13'000}).permits());
    clock.synchronize({edge + 12'000, 14'000});
    assert(!clock.capture({edge + 13'000, 15'000}).permits());
    assert(clock.capture({edge + 14'000, 16'000}).permits(boundary));
  }

  // Repeated refreshes advance trust without replacing the meter baseline.
  // Cumulative offset exceeds the old anchor tolerance but each reanchor
  // is independently coherent. A rejected/stale callback cannot heal trust.
  ContractTariffClock refreshed;
  refreshed.synchronize({edge, 0});
  assert(!refreshed.capture({edge + 1000, 1000}).permits());
  uint64_t previous_utc = edge + 1000;
  for (uint64_t n = 1; n <= 4; ++n) {
    refreshed.synchronize({edge + n * 1800, n * 1000 + 500});
    const auto now_utc = edge + n * 1800 + 500;
    assert(refreshed.capture({now_utc, n * 1000 + 1000}).earliest_start_ms == previous_utc);
    previous_utc = now_utc;
  }
  refreshed.synchronize({edge + 8000, 3999});
  assert(!refreshed.capture({edge + 8700, 6000}).permits());

  // A discontinuous trusted refresh is sufficient to reacquire the anchor,
  // but cannot retroactively price the interval spanning that refresh.
  for (const int step : {-6000, 6000}) {
    refreshed.synchronize({edge + 10'000, 10'000});
    assert(!refreshed.capture({edge + 11'000, 11'000}).permits());
    refreshed.synchronize({edge + 12'000 + step, 12'000});
    assert(!refreshed.capture({edge + 13'000 + step, 13'000}).permits());
    assert(refreshed.capture({edge + 14'000 + step, 14'000}).earliest_start_ms == edge + 13'000 + step);
    refreshed.invalidate();
    assert(!refreshed.capture({edge + 15'000 + step, 15'000}).permits());
  }

  // Coherence to the prior sync alone is insufficient: this refresh would
  // jump by 2700 ms relative to the most recent meter sample.
  refreshed.synchronize({edge, 0});
  assert(!refreshed.capture({edge + 4500, 3000}).permits());
  refreshed.synchronize({edge + 4800, 6000});
  assert(!refreshed.capture({edge + 5800, 7000}).permits());
  assert(refreshed.capture({edge + 6800, 8000}).earliest_start_ms == edge + 5800);

  // Restored per-carrier floors prevent reopening an earlier contract even
  // if the caller has valid time evidence for a corrected pre-boundary date.
  ContractTariffClock reboot;
  reboot.synchronize({edge - 3000, 0});
  assert(!reboot.capture({edge - 2000, 1000}).permits());
  const auto recovered = reboot.capture({edge - 1000, 2000});
  const TariffPeriod preceding{boundary - 10, UINT32_MAX, 300'000};
  const TariffSchedule legacy{}, planned{&preceding, 1};
  const auto blocked = select_contract_schedule(planned, &legacy, edge - 1000, recovered, boundary);
  assert(blocked.schedule != &planned && blocked.schedule->count == 0 && blocked.boundary == boundary);
  assert(select_contract_schedule(planned, &legacy, edge - 1000, recovered, boundary - 10).schedule == &planned);
  assert(select_contract_schedule({}, &legacy, 0, {}).schedule == &legacy);

  // At the actual meter entrypoint: reconnect/reboot prices neither the
  // unqualified interval nor the interval leading to the new baseline.
  const TariffPeriod period{boundary, UINT32_MAX, 300'000};
  const TariffSchedule rate{&period, 1};
  ContractTariffClock gate;
  Meter meter;
  meter.configure(0, 900'000, NO_PRICE, Auxiliary::NONE);
  for (uint32_t seconds = 0; seconds < 7; ++seconds) {
    const auto now = seconds * 1000U;
    if (seconds == 2) gate.synchronize({edge + now, now});
    if (seconds > 2) gate.synchronize({edge + now - 500, now - 500});
    const auto interval = gate.capture({edge + now, now});
    const auto schedule = select_contract_schedule(rate, nullptr, edge + now, interval, boundary).schedule;
    meter.capture(20270101, now, boundary + seconds, now, 0, edge + now, schedule);
  }
  assert(meter.day.unpriced_electricity == 2000);
  assert(meter.day.electricity_pico == 1'200'000'000);

  // The actual meter starts its window at UTC end minus monotonic elapsed.
  // With tolerated negative drift it may start slightly before the prior UTC.
  reboot.invalidate();
  reboot.synchronize({edge, 5000});
  assert(!reboot.capture({edge, 5000}).permits());
  const auto jitter = reboot.capture({edge + 750, 6000});
  assert(jitter.earliest_start_ms == edge - 250 && !jitter.permits(boundary));
  assert(reboot.capture({edge + 1750, 7000}).permits(boundary));
  assert(!reboot.capture({edge + 1800, 5}).permits());
  assert(!reboot.capture({edge + 2800, 1005}).permits());

  // ESPHome's local spring and autumn jumps do not affect continuous UTC.
  for (const uint64_t transition : {1806195600000ULL, 1824944400000ULL}) {
    clock.invalidate();
    clock.synchronize({transition - 1000, UINT32_MAX - 1000ULL});
    assert(!clock.capture({transition - 500, UINT32_MAX - 500ULL}).permits());
    assert(clock.capture({transition + 500, UINT32_MAX + 500ULL}).permits());
  }

  constexpr uint64_t limit = uint64_t(UINT32_MAX) * 1000U;
  clock.synchronize({limit - 2000, UINT64_MAX - 2000});
  assert(!clock.capture({limit - 1000, UINT64_MAX - 1000}).permits());
  assert(clock.capture({limit - 1, UINT64_MAX - 1}).permits(UINT32_MAX - 1));
  assert(!clock.capture({limit, UINT64_MAX}).permits());
  clock.synchronize({UINT64_MAX, 0});
  assert(!clock.capture({edge, 0}).permits());

  // Even individually small errors cannot accumulate beyond the sync guard.
  clock.synchronize({edge, 0});
  assert(!clock.capture({edge + 1500, 1000}).permits());
  assert(clock.capture({edge + 3000, 2000}).permits());
  assert(clock.capture({edge + 4500, 3000}).permits());
  assert(clock.capture({edge + 6000, 4000}).permits());
  assert(!clock.capture({edge + 7500, 5000}).permits());
}
