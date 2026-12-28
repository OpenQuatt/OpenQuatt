#include <assert.h>
#include <math.h>

#include "../../openquatt/includes/control/oq_duo_water_order_logic.h"

using namespace oq_duo_water_order;
using oq_hp_operation::Mode;

namespace {

constexpr uint64_t kStepMs = 5000;

void run(Tracker& tracker, const Unit& hp1, const Unit& hp2, uint64_t from_ms, uint64_t to_ms) {
  for (uint64_t now_ms = from_ms; now_ms <= to_ms; now_ms += kStepMs) tracker.observe(hp1, hp2, now_ms);
}

LastUnit settled(const Unit& hp1, const Unit& hp2, LastUnit start = LastUnit::HP2) {
  Tracker tracker;
  if (start == LastUnit::HP1) run(tracker, {42.44f, 46.32f, 50.0f}, {42.66f, 42.71f, 0.0f}, 0, CONFIRM_MS);
  assert(tracker.last_unit() == start);
  run(tracker, hp1, hp2, 1000000, 1000000 + CONFIRM_MS);
  return tracker.last_unit();
}

}  // namespace

int main() {
  // Medians measured on a Duo where the water passes HP2 first.
  const Unit solo_hp1_hp1{42.44f, 46.32f, 50.0f}, solo_hp1_hp2{42.66f, 42.71f, 0.0f};
  const Unit solo_hp2_hp1{36.79f, 36.71f, 0.0f}, solo_hp2_hp2{34.42f, 36.69f, 30.0f};
  const Unit both_hp1{47.10f, 49.25f, 45.0f}, both_hp2{44.04f, 47.44f, 45.0f};
  assert(settled(solo_hp1_hp1, solo_hp1_hp2) == LastUnit::HP1);
  assert(settled(solo_hp2_hp1, solo_hp2_hp2) == LastUnit::HP1);
  assert(settled(both_hp1, both_hp2) == LastUnit::HP1);

  // The mirrored installation keeps HP2 last and corrects an earlier HP1 result.
  for (const LastUnit start : {LastUnit::HP2, LastUnit::HP1}) {
    assert(settled(solo_hp1_hp2, solo_hp1_hp1, start) == LastUnit::HP2);
    assert(settled(solo_hp2_hp2, solo_hp2_hp1, start) == LastUnit::HP2);
    assert(settled(both_hp2, both_hp1, start) == LastUnit::HP2);
  }

  // Cooling reverses the sign, not the order.
  assert(settled({15.0f, 12.0f, 40.0f}, {15.1f, 15.0f, 0.0f}) == LastUnit::HP1);
  assert(settled({15.0f, 15.1f, 0.0f}, {15.0f, 12.0f, 40.0f}, LastUnit::HP1) == LastUnit::HP2);

  // The change takes five minutes of evidence, and any interruption restarts it.
  Tracker tracker;
  run(tracker, solo_hp1_hp1, solo_hp1_hp2, 0, CONFIRM_MS - kStepMs);
  assert(tracker.last_unit() == LastUnit::HP2);
  tracker.observe({NAN, 46.32f, 50.0f}, solo_hp1_hp2, CONFIRM_MS);
  run(tracker, solo_hp1_hp1, solo_hp1_hp2, CONFIRM_MS + kStepMs, 2 * CONFIRM_MS);
  assert(tracker.last_unit() == LastUnit::HP2);
  tracker.observe(solo_hp1_hp1, solo_hp1_hp2, 2 * CONFIRM_MS + kStepMs);
  assert(tracker.last_unit() == LastUnit::HP1);

  // Unclear or missing readings keep the known order.
  for (const LastUnit start : {LastUnit::HP2, LastUnit::HP1}) {
    // No compressor: temperatures of standing water show nothing.
    assert(settled({42.1f, 46.0f, 0.0f}, {42.3f, 42.5f, 0.0f}, start) == start);
    assert(settled({42.1f, 42.7f, 0.0f}, {42.3f, 42.5f, 0.0f}, start) == start);
    // Too little temperature rise.
    assert(settled({35.0f, 36.5f, 30.0f}, {35.0f, 35.0f, 0.0f}, start) == start);
    // Missing receipts of the idle unit.
    assert(settled(solo_hp1_hp1, {NAN, NAN, NAN}, start) == start);
    // One unit defrosts while the other heats: no net rise to assign.
    assert(settled({39.0f, 35.0f, 40.0f}, {35.0f, 39.0f, 40.0f}, start) == start);
  }

  // Uncalibrated sensors on the usual HP1 -> HP2 order, just after a start.
  assert(settled({35.0f, 34.0f, 0.0f}, {36.0f, 35.3f, 40.0f}) == LastUnit::HP2);
  // The same sensor errors must not block the return to HP2 at normal output.
  assert(settled({35.0f, 38.0f, 40.0f}, {40.0f, 43.0f, 40.0f}, LastUnit::HP1) == LastUnit::HP2);

  // A faulty sensor on the usual order must not make HP1 the outlet, whether
  // its unit is idle, has just started or runs at normal output.
  assert(settled({35.0f, 10.0f, 0.0f}, {35.0f, 35.8f, 30.0f}) == LastUnit::HP2);
  assert(settled({35.0f, 10.3f, 40.0f}, {35.3f, 35.3f, 0.0f}) == LastUnit::HP2);
  assert(settled({35.0f, 10.0f, 50.0f}, {38.0f, 38.1f, 0.0f}) == LastUnit::HP2);
  assert(settled({35.0f, 35.0f, 0.0f}, {20.0f, 35.5f, 40.0f}) == LastUnit::HP2);
  // Smaller sensor errors pass the limit per unit but give an impossible share.
  assert(settled({35.0f, 32.0f, 40.0f}, {39.0f, 39.0f, 0.0f}) == LastUnit::HP2);
  assert(settled({35.0f, 29.0f, 40.0f}, {39.0f, 43.0f, 40.0f}) == LastUnit::HP2);
  assert(settled({35.0f, 35.0f, 0.0f}, {43.0f, 39.0f, 40.0f}) == LastUnit::HP2);

  assert(!outlet_is_hp2(Mode::HP1, LastUnit::HP2));
  assert(outlet_is_hp2(Mode::HP2, LastUnit::HP1));
  for (const Mode mode : {Mode::AUTO, Mode::UNAVAILABLE}) {
    assert(outlet_is_hp2(mode, LastUnit::HP2));
    assert(!outlet_is_hp2(mode, LastUnit::HP1));
  }
}
