#pragma once

#include "../../control/oq_input_source_logic.h"
#include "../../sources/oq_raw_receipt.h"

namespace oq_flow_calibration {

// pulse_meter sends zero once when pulses stop, possibly before the run.
// Its expired receipt only permits a retry. It never counts as a fresh sample.
inline bool silent_controller_meter(uint8_t route, bool duo, const oq_sources::RawFloatReceipt& raw, uint64_t now) {
  const bool local = route == static_cast<uint8_t>(oq_input_source::FlowRoute::CONTROLLER) ||
                     (!duo && route == oq_input_source::V1_AGGREGATE_ROUTE);
  return local && raw.valid && raw.received && raw.value == 0 && now > raw.received_ms + 15000;
}

}  // namespace oq_flow_calibration
