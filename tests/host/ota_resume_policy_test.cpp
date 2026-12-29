#include <cassert>
#include <cstdint>
#include <initializer_list>
#include "components/openquatt_incident_manager/OpenQuattRestartHandoffPolicy.h"
using esphome::openquatt_incident_manager::restart_handoff::OtaResumePolicy;
int main() {
  OtaResumePolicy p;
  assert(!p.holding(1, 1, 3));
  assert(!p.owns(42));
  for (auto elapsed : {44999U, 45000U, 45001U, 90000U, 180000U}) {
    for (bool poll : {false, true}) {
      p.begin(42, 100, 3);
      assert(p.owns(42) && !p.owns(43));
      if (poll) assert(p.holding(1, 100 + elapsed, 3) == (elapsed < 45000));
      assert(p.complete(42) == 3);
      assert(p.holding(2, 100 + elapsed, 3) == (elapsed < 45000));
      assert(!p.holding(1, 180100, 3) && p.state.hp_mask == 3);
      assert(!p.holding(0, 180100, 3) && !p.holding(3, 180100, 3));
      p.reset();
    }
  }
  p.begin(42, UINT32_MAX - 100, 1);
  assert(p.holding(1, 200, 1));
  assert(!p.holding(2, 200, 1));
  assert(p.complete(42) == 1);
  assert(!p.holding(1, 400, 0));
  assert(!p.holding(1, 401, 1));  // Permission recovery cannot re-arm.
  p.reset();
  for (uint8_t keep : {1U, 2U}) {
    for (uint8_t first : {1U, 2U}) {
      p.begin(42, 100, 3);
      assert(p.holding(first, 101, keep) == (first == keep));
      assert(p.complete(42) == keep);
      assert(!p.holding(3 - keep, 103, 3));  // A revoked unit cannot rejoin.
      p.reset();
    }
  }
  p.begin(42, 100, 1);
  assert(p.complete(43) == 0);  // Different transport cannot finish this transfer.
  p.reset();
  p.begin(42, 100, 1);
  p.begin(43, 200, 1);
  assert(p.complete(42) == 0);  // Overlap cannot extend the deadline.
  assert(p.complete(43) == 0);
  p.reset();
  p.begin(42, 100, 1);
  p.cancel();
  assert(!p.holding(1, 101, 1));
  assert(p.complete(42) == 0);
  p.reset();
  p.begin(43, 300, 2);
  assert(p.complete(43) == 2);  // A fresh, explicit transaction after abort works.
  assert(p.complete(43) == 0);  // Completion is one-shot.
  assert(!p.holding(2, 303, 3));
  p.reset();
  p.begin(42, 100, 0);
  assert(p.complete(42) == 0);
}
