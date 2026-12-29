#include "../../openquatt/includes/service/tasks/oq_flow_calibration_backup.h"
#include "../../openquatt/includes/service/tasks/oq_flow_calibration_input.h"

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

void verify_short_curve(Sweep& sweep) {
  assert(sweep.target() == 750 && sweep.completed() == 0 && sweep.total() == 8);
  assert(sweep.remaining_seconds(sweep.step_since(), 10000) == 280);
  assert(!sweep.curve().valid());
  for (size_t i = 1; i < POINT_COUNT; ++i) {
    assert(plateau(sweep, sweep.step_since(), 100 * i) == (i + 1 == POINT_COUNT ? Progress::COMPLETE : Progress::NEXT));
  }
  const auto& curve = sweep.curve();
  assert(curve.valid() && curve.minimum() == 100);
  assert(std::isnan(curve.estimate(850)) && std::isnan(curve.estimate(751)));
  assert(curve.estimate(750) == 100 && curve.estimate(700) == 150);
  assert(curve.ipwm_for_flow(99) == 1000 && curve.ipwm_for_flow(100) == 750 && curve.ipwm_for_flow(150) == 700);
  BackupDeviceId controller{};
  controller.fill('a');
  Curve restored{};
  assert(decode_curve_backup(encode_curve_backup(curve, controller).data(), controller, restored) ==
         BackupDecode::VALID);
  assert(restored.lph == curve.lph && restored.first() == 1);
  restored.lph[1] = SKIPPED;
  assert(!restored.valid());
  restored.lph.fill(200);
  restored.lph[0] = SKIPPED;
  assert(!restored.valid());
  sweep.start(123, 2000000);
  assert(sweep.target() == 850 && sweep.total() == 9);
}

void retries_one_silent_controller_zero_without_inventing_a_sample() {
  using namespace oq_input_source;
  constexpr auto controller = static_cast<uint8_t>(FlowRoute::CONTROLLER);
  oq_sources::RawFloatReceipt raw;
  assert(!silent_controller_meter(controller, false, raw, 100000));
  raw.observe(0, 10000, true);
  assert(!silent_controller_meter(controller, false, raw, 25000));
  assert(silent_controller_meter(controller, true, raw, 3600000));
  assert(silent_controller_meter(V1_AGGREGATE_ROUTE, false, raw, 3600000));
  assert(!silent_controller_meter(V1_AGGREGATE_ROUTE, true, raw, 3600000));
  assert(!silent_controller_meter(static_cast<uint8_t>(FlowRoute::AGGREGATE), false, raw, 3600000));
  Sweep sweep;
  sweep.start(123, 1000);
  for (uint64_t t = 1000; t <= 101000; t += 1000) {
    const bool silent = silent_controller_meter(controller, false, raw, t);
    const auto progress = sweep.sample(t, true, 10000, t >= 10000 && !silent ? 0 : NAN, 0, Feedback::RUNNING, silent);
    assert(progress == (t == 101000 ? Progress::NEXT : Progress::WAITING));
  }
  verify_short_curve(sweep);
}

void retries_low_feedback_only_once_and_only_with_confirmed_command() {
  assert(pump_feedback(40, 1000, 1000) == Feedback::RUNNING);
  assert(pump_feedback(39, 1000, 16001) == Feedback::UNAVAILABLE);
  assert(pump_feedback(20, 1000, 1000) == Feedback::UNAVAILABLE);
  for (int fault : {0, 800, 850, 950, 1000}) assert(pump_feedback(fault, 1000, 1000) == Feedback::FAULT);
  Sweep sweep;
  sweep.start(123, 1000);
  for (uint32_t t = 1000; t <= 101000; t += 1000) {
    const auto feedback = pump_feedback(39, t, t);
    assert(feedback == Feedback::BELOW_RANGE);
    const auto progress = sweep.sample(t, true, t, 80, 0, feedback);
    assert(progress == (t == 101000 ? Progress::NEXT : Progress::WAITING));
  }
  auto retry = sweep;
  verify_short_curve(sweep);
  for (uint64_t t = 102000; t <= 201000; t += 1000) {
    const auto progress = retry.sample(t, true, t, 120, 0, Feedback::BELOW_RANGE);
    assert(progress == (t == 201000 ? Progress::TIMEOUT : Progress::WAITING));
  }
  for (auto feedback : {Feedback::UNAVAILABLE, Feedback::BELOW_RANGE, Feedback::RUNNING}) {
    sweep.start(123, 1000);
    for (uint64_t t = 1000; t <= 101000; t += 1000) {
      // A late loss of command confirmation must cancel a pending retry.
      const bool command = feedback == Feedback::UNAVAILABLE || t != 97000;
      const auto progress = sweep.sample(t, command, 10000, NAN, 0, feedback, true);
      assert(progress == (t == 101000 ? Progress::TIMEOUT : Progress::WAITING));
    }
  }
}

void pump_fault_requires_a_new_poll_after_command_confirmation() {
  Sweep sweep;
  sweep.start(123, 1000);
  const auto tick = [&](uint32_t now, bool command, int raw, uint32_t updated) {
    const auto feedback = pump_feedback(raw, updated, now, sweep.command_age_ms(now));
    return sweep.sample(now, command, now, 300, 0, feedback);
  };
  // Relay off at startup, then R2015 matches while R2137 is still cached.
  assert(sweep.sample(1500, false, 1500, 0, 0, Feedback::FAULT) == Progress::WAITING);
  assert(tick(2000, false, 0, 2000) == Progress::WAITING);
  assert(tick(3000, true, 0, 2000) == Progress::WAITING);
  assert(tick(4000, true, 0, 2000) == Progress::WAITING);
  assert(plateau(sweep, 4000, 300) == Progress::NEXT);
  assert(sweep.target() == 750);
  assert(tick(19000, true, 800, 17000) == Progress::WAITING);
  assert(tick(20000, false, 800, 20000) == Progress::WAITING);
  assert(tick(21000, true, 800, 20000) == Progress::WAITING);
  assert(tick(22000, true, 800, 22000) == Progress::PUMP_FAULT);
  assert(sweep.target() == 750 && !sweep.curve().valid());

  sweep.start(123, 30000);
  assert(tick(31000, false, 1000, 31000) == Progress::WAITING);
  assert(tick(130000, false, 1000, 130000) == Progress::TIMEOUT);
  assert(sweep.target() == 850);
}

void duo_fault_waits_for_both_pumps_to_confirm() {
  Sweep sweep;
  sweep.start(123, 1000);
  const auto tick = [&](uint32_t now, bool both_confirmed, uint32_t hp1_updated) {
    const auto age = sweep.command_age_ms(now);
    const auto feedback = std::min(pump_feedback(950, hp1_updated, now, age), pump_feedback(50, now, now, age));
    return sweep.sample(now, both_confirmed, now, NAN, 0, feedback, true);
  };
  assert(tick(2000, false, 2000) == Progress::WAITING);
  assert(tick(3000, true, 2000) == Progress::WAITING);
  // A new reading from HP2 cannot refresh HP1's old fault.
  assert(tick(4000, true, 2000) == Progress::WAITING);
  assert(tick(5000, true, 5000) == Progress::PUMP_FAULT);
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
  retries_one_silent_controller_zero_without_inventing_a_sample();
  retries_low_feedback_only_once_and_only_with_confirmed_command();
  inverse_interpolates_and_refuses_outside_the_curve();
  pump_fault_requires_a_new_poll_after_command_confirmation();
  duo_fault_waits_for_both_pumps_to_confirm();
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
