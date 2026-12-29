#include "../../openquatt/includes/service/tasks/oq_flow_calibration_backup.h"

#include <cassert>
#include <cmath>
#include <string>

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

void advances_after_a_fresh_zero_window_at_the_outdoor_unit_poll_rate() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, true, 2000, 0) == Progress::WAITING);
  assert(sweep.sample(17000, true, 17000, 0) == Progress::WAITING);
  assert(sweep.sample(27000, true, 27000, 0) == Progress::WAITING);
  assert(sweep.sample(36000, true, 27000, 0) == Progress::WAITING);
  assert(sweep.sample(37000, true, 37000, 0) == Progress::NEXT);
  assert(sweep.target() == 750);
  assert(sweep.curve().lph[0] == 0);
  assert(plateau(sweep, sweep.step_since(), 300) == Progress::NEXT);
  assert(plateau(sweep, sweep.step_since(), 0) == Progress::IMPLAUSIBLE);
}

void advances_after_three_confirmed_samples_at_the_target_pace() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, false, 2000, 0) == Progress::WAITING);
  assert(sweep.sample(4000, true, 4000, 0) == Progress::WAITING);
  assert(sweep.sample(8000, true, 8000, 0) == Progress::WAITING);
  assert(sweep.sample(10000, true, 10000, 444) == Progress::WAITING);
  assert(sweep.sample(20000, true, 20000, 450) == Progress::WAITING);
  assert(sweep.sample(29000, true, 20000, 450) == Progress::WAITING);
  assert(sweep.sample(30000, true, 30000, 448) == Progress::NEXT);
  assert(sweep.curve().lph[0] == 448);
}

void aggregate_requires_three_pairs_with_both_meters_updated() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, true, 2000, 0) == Progress::WAITING);
  assert(sweep.sample(13000, true, 8000, 440, 13000) == Progress::WAITING);
  assert(sweep.sample(18000, true, 13000, 445, 18000) == Progress::WAITING);
  assert(sweep.sample(23000, true, 18000, 450, 23000) == Progress::WAITING);
  assert(sweep.sample(28000, true, 23000, 447, 28000) == Progress::WAITING);
  assert(sweep.sample(33000, true, 28000, 448, 33000) == Progress::NEXT);
  assert(sweep.curve().lph[0] == 448);
}

void zero_window_restarts_after_invalid_flow_or_lost_pump_confirmation() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.sample(2000, true, 2000, 0) == Progress::WAITING);
  assert(sweep.sample(17000, true, 17000, 0) == Progress::WAITING);
  assert(sweep.sample(22000, true, 22000, NAN) == Progress::WAITING);
  assert(sweep.sample(32000, true, 32000, 0) == Progress::WAITING);
  assert(sweep.sample(38000, false, 38000, 0) == Progress::WAITING);
  assert(sweep.sample(42000, true, 42000, 0) == Progress::WAITING);
  assert(sweep.sample(57000, true, 57000, 0) == Progress::WAITING);
  assert(sweep.sample(67000, true, 67000, 0) == Progress::WAITING);
  assert(sweep.sample(77000, true, 77000, 0) == Progress::NEXT);
}

void estimates_remaining_time_from_completed_steps() {
  Sweep sweep;
  sweep.start(123, 1000);
  assert(sweep.remaining_seconds(1000, 10000) == 315);
  assert(sweep.remaining_seconds(16000, 10000) == 300);
  assert(plateau(sweep, sweep.step_since(), 200) == Progress::NEXT);
  const uint64_t second_step = sweep.step_since();
  assert(sweep.remaining_seconds(second_step, 10000) == 112);
  assert(sweep.remaining_seconds(second_step + 12000, 10000) == 100);
  assert(sweep.remaining_seconds(second_step + 80000, 10000) == 108);
  for (size_t i = 1; i < POINT_COUNT; ++i) {
    assert(plateau(sweep, sweep.step_since(), 200 + 100 * i) ==
           (i + 1 == POINT_COUNT ? Progress::COMPLETE : Progress::NEXT));
  }
  assert(sweep.remaining_seconds(sweep.step_since(), 10000) == 0);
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

void backup_round_trips_exact_flows_and_rejects_bad_input() {
  const Curve original{1, 0x1234abcd, {0, 100.125f, 200.18f, 200.18f, 400, 500.1f, 600, 800, 1000}};
  BackupDeviceId controller{};
  controller.fill('a');
  BackupDeviceId other = controller;
  other.back() = 'b';
  const BackupDeviceId unknown{};
  const std::string encoded(encode_curve_backup(original, controller).data());
  const size_t context_start = BACKUP_VERSION.size() + controller.size();
  const size_t flow_start = context_start + BACKUP_HEX_WIDTH;
  assert(encoded.substr(context_start, BACKUP_HEX_WIDTH) == "1234abcd");
  Curve restored{};
  assert(decode_curve_backup(encoded, other, restored) == BackupDecode::DEVICE_MISMATCH);
  assert(decode_curve_backup(encoded, unknown, restored) == BackupDecode::DEVICE_MISMATCH);
  assert(!restored.valid());
  assert(std::string(encode_curve_backup(original, unknown).data()) == "-");
  assert(decode_curve_backup(encoded, controller, restored) == BackupDecode::VALID);
  assert(restored.context == original.context && restored.lph == original.lph);
  for (const auto& malformed :
       {encoded.substr(1), "1-" + encoded.substr(context_start), "2-" + encoded.substr(context_start), encoded + "0"}) {
    assert(decode_curve_backup(malformed, controller, restored) == BackupDecode::INVALID);
  }
  for (const auto* invalid_flow : {"7fc00000", "447a0000"}) {
    auto invalid = encoded;
    invalid.replace(flow_start, BACKUP_HEX_WIDTH, invalid_flow);
    assert(decode_curve_backup(invalid, controller, restored) == BackupDecode::INVALID);
  }
  auto invalid_context = encoded;
  invalid_context.replace(context_start, BACKUP_HEX_WIDTH, "00000000");
  assert(decode_curve_backup(invalid_context, controller, restored) == BackupDecode::INVALID);
}

}  // namespace

int main() {
  completes_and_interpolates();
  inverse_interpolates_and_refuses_outside_the_curve();
  rejects_missing_command_and_stale_measurements();
  unstable_flow_recovers_only_after_a_fresh_window();
  accepts_fresh_zero_only_before_circulation();
  advances_after_a_fresh_zero_window_at_the_outdoor_unit_poll_rate();
  advances_after_three_confirmed_samples_at_the_target_pace();
  aggregate_requires_three_pairs_with_both_meters_updated();
  zero_window_restarts_after_invalid_flow_or_lost_pump_confirmation();
  estimates_remaining_time_from_completed_steps();
  rejects_falling_and_flat_curves();
  backup_round_trips_exact_flows_and_rejects_bad_input();
}
