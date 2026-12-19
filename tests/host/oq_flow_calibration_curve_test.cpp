#include "../../openquatt/includes/service/tasks/oq_flow_calibration_curve.h"

#include <cassert>
#include <cmath>

using namespace oq_flow_calibration;

namespace {

Progress plateau(Sweep& sweep, uint64_t step_start, float flow) {
  const uint64_t confirmed = step_start + 1000;
  assert(sweep.sample(confirmed, true, confirmed, flow) == Progress::WAITING);
  uint64_t now = confirmed + SETTLE_MS;
  for (size_t sample = 0; sample + 1 < SAMPLE_COUNT; ++sample, now += SAMPLE_INTERVAL_MS) {
    assert(sweep.sample(now, true, now, flow) == Progress::WAITING);
    assert(sweep.sample(now + 1000, true, now, flow) == Progress::WAITING);
  }
  return sweep.sample(now, true, now, flow);
}

void completes_and_interpolates() {
  Sweep sweep;
  sweep.start(123, 1000);
  for (size_t i = 0; i < POINT_COUNT; ++i) {
    assert(sweep.point() == i);
    assert(sweep.target() == FIRST_IPWM - static_cast<int>(i) * IPWM_STEP);
    assert(plateau(sweep, sweep.step_since(), 200 + 100 * i) ==
           (i + 1 == POINT_COUNT ? Progress::COMPLETE : Progress::NEXT));
  }
  assert(sweep.curve().valid());
  assert(sweep.curve().context == 123);
  assert(sweep.curve().estimate(850) == 200);
  assert(sweep.curve().estimate(800) == 250);
  assert(sweep.curve().estimate(50) == 1000);
  assert(std::isnan(sweep.curve().estimate(851)));
  assert(std::isnan(sweep.curve().estimate(49)));
}

void inverse_interpolates_and_refuses_outside_the_curve() {
  const Curve curve{1, 123, {0, 100, 200, 200, 400, 500, 600, 800, 1000}};
  assert(curve.valid());
  assert(curve.ipwm_for_flow(50) == 800);
  assert(curve.ipwm_for_flow(200) == 650);
  assert(curve.ipwm_for_flow(300) == 500);
  assert(curve.ipwm_for_flow(1000) == 50);
  assert(curve.ipwm_for_flow(0) == 1000);
  assert(curve.ipwm_for_flow(1001) == 1000);
  assert(curve.ipwm_for_flow(NAN) == 1000);
  const Curve nonzero_start{1, 123, {100, 100, 200, 300, 400, 500, 600, 800, 1000}};
  assert(nonzero_start.ipwm_for_flow(99) == 1000);
  assert(nonzero_start.ipwm_for_flow(100) == 850);
}

void rejects_missing_command_and_stale_measurements() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, false, 2000, 900) == Progress::WAITING);
  for (uint64_t t = 15000; t < 100000; t += SAMPLE_INTERVAL_MS) {
    assert(sweep.sample(t, true, 2000, 900) == Progress::WAITING);
  }
  assert(sweep.point() == 0);
  assert(sweep.sample(101000, true, 101000, 900) == Progress::TIMEOUT);
}

void unstable_flow_recovers_only_after_a_fresh_window() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, true, 2000, 300) == Progress::WAITING);
  uint64_t t = 17000;
  for (size_t i = 0; i < 10; ++i, t += SAMPLE_INTERVAL_MS) {
    assert(sweep.sample(t, true, t, i % 2 ? 600 : 300) == Progress::WAITING);
  }
  assert(sweep.sample(t, true, t, NAN) == Progress::WAITING);
  for (size_t i = 0; i < SAMPLE_COUNT - 1; ++i, t += SAMPLE_INTERVAL_MS) {
    assert(sweep.sample(t, true, t, 300) == Progress::WAITING);
  }
  assert(sweep.sample(t, true, t, 300) == Progress::NEXT);
}

void accepts_fresh_zero_only_before_circulation() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(plateau(sweep, sweep.step_since(), 0) == Progress::NEXT);
  assert(plateau(sweep, sweep.step_since(), 300) == Progress::NEXT);
  assert(plateau(sweep, sweep.step_since(), 0) == Progress::IMPLAUSIBLE);

  sweep.start(123, 1000);
  for (size_t i = 0; i < POINT_COUNT; ++i) {
    assert(plateau(sweep, sweep.step_since(), 0) == (i + 1 == POINT_COUNT ? Progress::IMPLAUSIBLE : Progress::NEXT));
  }

  sweep.start(123, 1000);
  for (size_t i = 0; i < POINT_COUNT; ++i) {
    assert(plateau(sweep, sweep.step_since(), 100 * i) == (i + 1 == POINT_COUNT ? Progress::COMPLETE : Progress::NEXT));
  }
  assert(sweep.curve().estimate(850) == 0);
  assert(sweep.curve().estimate(800) == 50);
}

void rejects_falling_and_flat_curves() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(plateau(sweep, sweep.step_since(), 300) == Progress::NEXT);
  assert(plateau(sweep, sweep.step_since(), 250) == Progress::IMPLAUSIBLE);
  sweep.start(123, 1000);
  for (size_t i = 0; i < POINT_COUNT - 1; ++i) {
    assert(plateau(sweep, sweep.step_since(), 300) == Progress::NEXT);
  }
  assert(plateau(sweep, sweep.step_since(), 300) == Progress::IMPLAUSIBLE);
}

}  // namespace

int main() {
  completes_and_interpolates();
  inverse_interpolates_and_refuses_outside_the_curve();
  rejects_missing_command_and_stale_measurements();
  unstable_flow_recovers_only_after_a_fresh_window();
  accepts_fresh_zero_only_before_circulation();
  rejects_falling_and_flat_curves();
}
