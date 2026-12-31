#pragma once

#include "../../control/oq_input_source_logic.h"
#include "../../sources/oq_raw_receipt.h"

namespace oq_flow_calibration {

// Only the heat pump may use an estimate. Never mix measured and estimated
// samples in a defrost recovery window or feed an estimate back to the meter.
struct EffectiveFlow {
  float lph;
  bool from_curve;

  const char* curve_route() const { return std::isfinite(lph) ? "Emergency pump curve" : "Emergency unconfirmed"; }
};

inline EffectiveFlow effective_flow(bool commanded, float measured, float confirmed) {
  return commanded ? EffectiveFlow{confirmed, true} : EffectiveFlow{measured, false};
}

// A fresh PWM read alone can still belong to a pump with an old running indication.
inline bool pump_confirmed_since(uint64_t since, uint64_t now, uint64_t pwm_ms, uint64_t status_ms,
                                 uint32_t feedback_age_ms) {
  return pwm_ms > since && status_ms > since && now > since && feedback_age_ms < now - since;
}

// pulse_meter sends zero once when pulses stop.
// Its expired receipt can mark the lower limit. It never counts as a fresh sample.
inline bool silent_controller_meter(uint8_t route, bool duo, const oq_sources::RawFloatReceipt& raw, uint64_t now) {
  const bool local = route == static_cast<uint8_t>(oq_input_source::FlowRoute::CONTROLLER) ||
                     (!duo && route == oq_input_source::V1_AGGREGATE_ROUTE);
  return local && raw.valid && raw.received && raw.value == 0 && now > raw.received_ms + 15000;
}

}  // namespace oq_flow_calibration
