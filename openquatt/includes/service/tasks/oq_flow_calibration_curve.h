#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "../../control/oq_input_source_logic.h"
#include "../../diagnostics/oq_pump_ipwm_feedback.h"
#include "../../sources/oq_raw_receipt.h"

namespace oq_flow_calibration {

constexpr int FIRST_IPWM = 850;
constexpr int LAST_IPWM = 50;
constexpr int IPWM_STEP = 100;
constexpr size_t POINT_COUNT = (FIRST_IPWM - LAST_IPWM) / IPWM_STEP + 1;
constexpr uint64_t SETTLE_MS = 5000;
constexpr uint64_t SAMPLE_INTERVAL_MS = 4000;
constexpr uint64_t STEP_TIMEOUT_MS = 100000;
constexpr size_t SAMPLE_COUNT = 3;

// Only the first slot may be absent. Keep the NVS and backup layouts unchanged.
// Older firmware rejects the negative value instead of extrapolating from it.
constexpr float SKIPPED = -1.0f;

struct Curve {
  uint32_t version = 1;
  uint32_t context = 0;
  std::array<float, POINT_COUNT> lph{};

  size_t first() const { return lph.front() == SKIPPED ? 1 : 0; }
  float minimum() const { return lph[first()]; }

  bool valid() const {
    if (version != 1 || !context || lph.back() - minimum() < 50.0f) return false;
    for (size_t i = first(); i < lph.size(); ++i) {
      if (!std::isfinite(lph[i]) || lph[i] < 0.0f || (i && lph[i] < lph[i - 1])) return false;
    }
    return true;
  }

  // Positive setpoints use the first (slowest) match on a plateau.
  int ipwm_for_flow(float target_lph) const {
    if (!std::isfinite(target_lph) || target_lph <= 0.0f || target_lph < minimum() || target_lph > lph.back())
      return 1000;
    for (size_t i = first(); i < lph.size(); ++i) {
      const int pwm = FIRST_IPWM - static_cast<int>(i) * IPWM_STEP;
      if (target_lph == lph[i]) return pwm;
      if (target_lph < lph[i]) {
        const float fraction = (lph[i] - target_lph) / (lph[i] - lph[i - 1]);
        return pwm + static_cast<int>(std::lround(fraction * IPWM_STEP));
      }
    }
    return 1000;
  }

  float estimate(int ipwm) const {
    if (ipwm < LAST_IPWM || ipwm > FIRST_IPWM) return NAN;
    const int distance = FIRST_IPWM - ipwm;
    const size_t lower = distance / IPWM_STEP;
    const int remainder = distance % IPWM_STEP;
    if (lower < first()) return NAN;
    if (!remainder) return lph[lower];
    return lph[lower] + (lph[lower + 1] - lph[lower]) * remainder / IPWM_STEP;
  }
};
static_assert(sizeof(Curve) == 44, "Unexpected NVS flow curve layout");

// pulse_meter sends zero once when pulses stop, possibly before the run.
// Its expired receipt only permits a retry. It never counts as a fresh sample.
inline bool silent_controller_meter(uint8_t route, bool duo, const oq_sources::RawFloatReceipt& raw, uint64_t now) {
  const bool local = route == static_cast<uint8_t>(oq_input_source::FlowRoute::CONTROLLER) ||
                     (!duo && route == oq_input_source::V1_AGGREGATE_ROUTE);
  return local && raw.valid && raw.received && raw.value == 0 && now > raw.received_ms + 15000;
}

// For Duo the most restrictive feedback wins.
enum class Feedback { FAULT, UNAVAILABLE, BELOW_RANGE, RUNNING };

inline Feedback pump_feedback(float raw, uint32_t updated_ms, uint32_t now_ms) {
  if (!updated_ms || now_ms - updated_ms > 15000 || !std::isfinite(raw) || raw < 0 || raw > 1000)
    return Feedback::UNAVAILABLE;
  using oq_pump_ipwm::Status;
  const auto status = oq_pump_ipwm::decode(static_cast<uint16_t>(raw)).status;
  if (status == Status::RUNNING) return Feedback::RUNNING;
  // Between standby and the running band. Never confirms circulation.
  if (raw > 20 && raw < 40) return Feedback::BELOW_RANGE;
  if (status == Status::STANDBY || status == Status::UNKNOWN) return Feedback::UNAVAILABLE;
  return Feedback::FAULT;
}

enum class Progress { WAITING, NEXT, COMPLETE, TIMEOUT, IMPLAUSIBLE };

class Sweep {
 public:
  void start(uint32_t context, uint64_t now) {
    *this = {};
    curve_.context = context;
    started_at_ = now;
    step_since_ = now;
  }

  int target() const { return FIRST_IPWM - static_cast<int>(point_) * IPWM_STEP; }
  size_t point() const { return point_; }
  size_t completed() const { return point_ - curve_.first(); }
  size_t total() const { return POINT_COUNT - curve_.first(); }
  uint64_t step_since() const { return step_since_; }
  const Curve& curve() const { return curve_; }

  uint64_t remaining_seconds(uint64_t now, uint64_t poll_ms) const {
    if (point_ == POINT_COUNT) return 0;
    const uint64_t default_step = std::min(SETTLE_MS + SAMPLE_COUNT * poll_ms, STEP_TIMEOUT_MS);
    const uint64_t expected_step = completed() ? (step_since_ - started_at_) / completed() : default_step;
    const uint64_t elapsed = std::min(now - step_since_, STEP_TIMEOUT_MS);
    const uint64_t current_remaining =
        elapsed < expected_step ? expected_step - elapsed : std::min(poll_ms, STEP_TIMEOUT_MS - elapsed);
    const uint64_t remaining = current_remaining + (POINT_COUNT - point_ - 1) * expected_step;
    return (remaining + 999) / 1000;
  }

  Progress sample(uint64_t now, bool command_confirmed, uint64_t received, float lph, uint64_t newest_received = 0,
                  Feedback feedback = Feedback::RUNNING, bool silent_local_meter = false) {
    if (point_ == POINT_COUNT) return Progress::COMPLETE;
    // Only skip 850 at its normal deadline. Require sustained evidence across
    // multiple feedback polls, never a single late reading or a stalled loop.
    const bool retry =
        !point_ && command_confirmed &&
        ((feedback == Feedback::RUNNING && silent_local_meter) ||
         (feedback == Feedback::BELOW_RANGE && (silent_local_meter || (std::isfinite(lph) && lph >= 0))));
    if (!retry || now - last_tick_ > 3000) retry_since_ = 0;
    last_tick_ = now;
    if (retry && !retry_since_) retry_since_ = now;
    if (now - step_since_ >= STEP_TIMEOUT_MS) {
      if (!retry_since_ || now - retry_since_ < 20000) return Progress::TIMEOUT;
      curve_.lph[0] = SKIPPED;
      point_ = 1;
      started_at_ = step_since_ = now;
      confirmed_since_ = 0;
      count_ = 0;
      return Progress::NEXT;
    }
    if (!command_confirmed || feedback != Feedback::RUNNING) {
      confirmed_since_ = 0;
      count_ = 0;
      return Progress::WAITING;
    }
    if (!confirmed_since_) confirmed_since_ = now;
    if (!std::isfinite(lph) || lph < 0.0f) {
      count_ = 0;
      return Progress::WAITING;
    }
    if (received < confirmed_since_ + SETTLE_MS || received > now || newest_received > now) return Progress::WAITING;
    // For an aggregate, both meters must have reported again since the last accepted pair.
    if (count_ && (received < last_sample_ + SAMPLE_INTERVAL_MS || received <= last_sample_newest_))
      return Progress::WAITING;
    last_sample_ = received;
    last_sample_newest_ = std::max(received, newest_received);
    samples_[count_++] = lph;
    if (count_ < SAMPLE_COUNT) return Progress::WAITING;
    auto ordered = samples_;
    std::sort(ordered.begin(), ordered.end());
    const float median = ordered[SAMPLE_COUNT / 2];
    const float tolerance = std::max(20.0f, median * 0.03f);
    if (ordered.back() - ordered.front() > tolerance) {
      for (size_t i = 1; i < samples_.size(); ++i) samples_[i - 1] = samples_[i];
      --count_;
      return Progress::WAITING;
    }

    const float previous = completed() ? curve_.lph[point_ - 1] : 0.0f;
    // A verified zero is valid at low drive before the meter starts reporting flow.
    if ((median == 0.0f && previous > 0.0f) || median + tolerance < previous) return Progress::IMPLAUSIBLE;
    curve_.lph[point_++] = std::max(previous, median);
    if (point_ == POINT_COUNT) return curve_.valid() ? Progress::COMPLETE : Progress::IMPLAUSIBLE;

    step_since_ = now;
    confirmed_since_ = 0;
    count_ = 0;
    return Progress::NEXT;
  }

 private:
  Curve curve_{};
  std::array<float, SAMPLE_COUNT> samples_{};
  size_t point_ = 0;
  size_t count_ = 0;
  uint64_t started_at_ = 0;
  uint64_t step_since_ = 0;
  uint64_t retry_since_ = 0;
  uint64_t last_tick_ = 0;
  uint64_t confirmed_since_ = 0;
  uint64_t last_sample_ = 0;
  uint64_t last_sample_newest_ = 0;
};

}  // namespace oq_flow_calibration
