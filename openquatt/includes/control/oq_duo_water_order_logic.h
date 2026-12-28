#pragma once

#include <math.h>
#include <stdint.h>

#include "oq_hp_operation.h"

namespace oq_duo_water_order {

// A Duo runs both units in series, but no setting tells which unit the water
// passes last. The temperatures do: the total rise lies between the inlet of the
// first unit and the outlet of the last one. The other outlet-inlet pair only
// spans the pipe between the units. Cooling gives the same split with a drop.
enum class LastUnit : uint8_t { HP1 = 1, HP2 = 2 };

// Uncalibrated sensors can differ by more than the rise just after a start.
inline constexpr float TOTAL_DELTA_MIN_C = 2.0f;
// A larger change over one unit points to a faulty sensor.
inline constexpr float UNIT_DELTA_MAX_C = 10.0f;
inline constexpr float IDLE_DELTA_MAX_C = 1.0f;
// Share of the total rise between the HP2 inlet and the HP1 outlet: about 1 when
// HP1 is last, about 0 when HP2 is last. HP2 is the usual order, so leaving it
// takes stronger evidence than returning to it.
inline constexpr float HP1_LAST_SHARE_MIN = 0.8f;
// A share well above 1 is impossible and points to a faulty sensor.
inline constexpr float HP1_LAST_SHARE_MAX = 1.25f;
inline constexpr float HP2_LAST_SHARE_MAX = 0.4f;
inline constexpr uint64_t CONFIRM_MS = 5U * 60U * 1000U;
// Well below CONFIRM_MS, so stopped polling cannot confirm an order.
inline constexpr uint64_t RECEIPT_MAX_AGE_MS = 30000U;

struct Unit {
  float in_c = NAN;
  float out_c = NAN;
  float compressor_hz = NAN;
};

// Returns false when this sample does not show the order clearly.
inline bool sample_order(const Unit& hp1, const Unit& hp2, LastUnit& order) {
  for (const Unit* unit : {&hp1, &hp2}) {
    if (!isfinite(unit->in_c) || !isfinite(unit->out_c) || !isfinite(unit->compressor_hz)) return false;
    const float delta_max_c = unit->compressor_hz > 0.0f ? UNIT_DELTA_MAX_C : IDLE_DELTA_MAX_C;
    if (fabsf(unit->out_c - unit->in_c) > delta_max_c) return false;
  }
  if (hp1.compressor_hz <= 0.0f && hp2.compressor_hz <= 0.0f) return false;

  const float total_delta_c = (hp1.out_c - hp1.in_c) + (hp2.out_c - hp2.in_c);
  if (fabsf(total_delta_c) < TOTAL_DELTA_MIN_C) return false;
  const float hp1_last_share = (hp1.out_c - hp2.in_c) / total_delta_c;
  if (hp1_last_share >= HP1_LAST_SHARE_MIN && hp1_last_share <= HP1_LAST_SHARE_MAX) {
    order = LastUnit::HP1;
    return true;
  }
  if (hp1_last_share <= HP2_LAST_SHARE_MAX) {
    order = LastUnit::HP2;
    return true;
  }
  return false;
}

class Tracker {
 public:
  LastUnit last_unit() const { return this->last_unit_; }

  // The piping does not change while running, so only uninterrupted evidence
  // for the other order may replace the current one.
  void observe(const Unit& hp1, const Unit& hp2, uint64_t now_ms) {
    LastUnit order = this->last_unit_;
    if (!sample_order(hp1, hp2, order) || order == this->last_unit_) {
      this->pending_ = false;
      return;
    }
    if (!this->pending_) {
      this->pending_ = true;
      this->pending_since_ms_ = now_ms;
      return;
    }
    if (now_ms - this->pending_since_ms_ < CONFIRM_MS) return;
    this->last_unit_ = order;
    this->pending_ = false;
  }

 private:
  LastUnit last_unit_ = LastUnit::HP2;
  bool pending_ = false;
  uint64_t pending_since_ms_ = 0;
};

// With a single selected unit only that unit is guaranteed to be connected.
inline bool outlet_is_hp2(oq_hp_operation::Mode mode, LastUnit last_unit) {
  if (mode == oq_hp_operation::Mode::HP1) return false;
  if (mode == oq_hp_operation::Mode::HP2) return true;
  return last_unit == LastUnit::HP2;
}

}  // namespace oq_duo_water_order
