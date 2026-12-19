#pragma once

#include <stdint.h>
#include "OpenThermRmtDecoder.h"

namespace openquatt_ot_slave::response_timing {

constexpr int64_t RX_IDLE_US = 2500;
constexpr int64_t MIN_TURNAROUND_US = 20000;
constexpr int64_t MAX_TURNAROUND_US = 800000;
constexpr int64_t TIMESTAMP_QUANTIZATION_US = 2;

// RMT ends reception after RX_IDLE_US without an edge. The validated final
// edge is in the middle of the stop bit. Its remaining half bit is idle, so
// use the decoder's half-bit bounds to account for the unobservable frame end.
constexpr int64_t EARLIEST_TX_AFTER_CAPTURE_US =
    MIN_TURNAROUND_US + rmt_decoder::BOUNDARY_INTERVAL_MAX_US - RX_IDLE_US + TIMESTAMP_QUANTIZATION_US;
// Reserve time for RX interrupt service latency and starting the idle RMT TX.
constexpr int64_t TX_START_MARGIN_US = 10000;
constexpr int64_t LATEST_TX_AFTER_CAPTURE_US = MAX_TURNAROUND_US + rmt_decoder::BOUNDARY_INTERVAL_MIN_US - RX_IDLE_US -
                                               TIMESTAMP_QUANTIZATION_US - TX_START_MARGIN_US;

enum class Action { WAIT, SEND, EXPIRE };

constexpr Action action(int64_t captured_us, int64_t now_us) {
  const int64_t elapsed_us = now_us - captured_us;
  if (elapsed_us < EARLIEST_TX_AFTER_CAPTURE_US) {
    return Action::WAIT;
  }
  if (elapsed_us > LATEST_TX_AFTER_CAPTURE_US) {
    return Action::EXPIRE;
  }
  return Action::SEND;
}

}  // namespace openquatt_ot_slave::response_timing
