#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace oq_flow_calibration {

constexpr int FIRST_IPWM = 850;
constexpr int LAST_IPWM = 50;
constexpr int IPWM_STEP = 100;
constexpr size_t POINT_COUNT = (FIRST_IPWM - LAST_IPWM) / IPWM_STEP + 1;
constexpr uint64_t SETTLE_MS = 15000;
constexpr uint64_t SAMPLE_INTERVAL_MS = 4000;
constexpr uint64_t STEP_TIMEOUT_MS = 100000;
constexpr size_t SAMPLE_COUNT = 5;

struct Curve {
  uint32_t version = 1;
  uint32_t context = 0;
  std::array<float, POINT_COUNT> lph{};

  bool valid() const {
    if (version != 1 || !context || lph.back() - lph.front() < 50.0f) return false;
    for (size_t i = 0; i < lph.size(); ++i) {
      if (!std::isfinite(lph[i]) || lph[i] < 0.0f || (i && lph[i] < lph[i - 1])) return false;
    }
    return true;
  }

  // Positive setpoints use the first (slowest) match on a plateau.
  int ipwm_for_flow(float target_lph) const {
    if (!std::isfinite(target_lph) || target_lph <= 0.0f || target_lph < lph.front() || target_lph > lph.back())
      return 1000;
    for (size_t i = 0; i < lph.size(); ++i) {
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
    if (!remainder) return lph[lower];
    return lph[lower] + (lph[lower + 1] - lph[lower]) * remainder / IPWM_STEP;
  }
};
static_assert(sizeof(Curve) == 44, "Unexpected NVS flow curve layout");

enum class Progress { WAITING, NEXT, COMPLETE, TIMEOUT, IMPLAUSIBLE };

class Sweep {
 public:
  void start(uint32_t context, uint64_t now) {
    *this = {};
    curve_.context = context;
    step_since_ = now;
  }

  int target() const { return FIRST_IPWM - static_cast<int>(point_) * IPWM_STEP; }
  size_t point() const { return point_; }
  uint64_t step_since() const { return step_since_; }
  const Curve& curve() const { return curve_; }

  Progress sample(uint64_t now, bool pumps_confirmed, uint64_t received, float lph) {
    if (point_ == POINT_COUNT) return Progress::COMPLETE;
    if (now - step_since_ >= STEP_TIMEOUT_MS) return Progress::TIMEOUT;
    if (!pumps_confirmed) {
      confirmed_since_ = 0;
      count_ = 0;
      return Progress::WAITING;
    }
    if (!confirmed_since_) confirmed_since_ = now;
    if (!std::isfinite(lph) || lph < 0.0f) {
      count_ = 0;
      return Progress::WAITING;
    }
    if (received < confirmed_since_ + SETTLE_MS || received > now) return Progress::WAITING;
    if (count_ && received < last_sample_ + SAMPLE_INTERVAL_MS) return Progress::WAITING;
    last_sample_ = received;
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

    const float previous = point_ ? curve_.lph[point_ - 1] : 0.0f;
    // A verified zero can be normal at the low-drive end. Losing flow after
    // it has been established invalidates the run.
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
  uint64_t step_since_ = 0;
  uint64_t confirmed_since_ = 0;
  uint64_t last_sample_ = 0;
};

}  // namespace oq_flow_calibration
