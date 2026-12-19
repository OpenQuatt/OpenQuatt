#include <cassert>
#include <cstdint>

#include "../../components/openquatt_ot_slave/OpenThermResponseTiming.h"

int main() {
  using namespace openquatt_ot_slave::response_timing;
  // A capture with the latest allowed half-bit gives the shortest physical
  // turnaround. The earliest half-bit gives the tightest send deadline.
  constexpr int64_t stop_edge_us = (int64_t{1} << 32) - 10000;
  constexpr int64_t captured_us = stop_edge_us + RX_IDLE_US;
  constexpr int64_t first_submit_us = stop_edge_us + 620 + 20000 + TIMESTAMP_QUANTIZATION_US;
  constexpr int64_t last_submit_us = stop_edge_us + 380 + 800000 - TIMESTAMP_QUANTIZATION_US - TX_START_MARGIN_US;

  assert(action(captured_us, captured_us) == Action::WAIT);
  assert(action(captured_us, first_submit_us - 1) == Action::WAIT);
  assert(action(captured_us, first_submit_us) == Action::SEND);
  assert(action(captured_us, last_submit_us) == Action::SEND);
  assert(action(captured_us, last_submit_us + 1) == Action::EXPIRE);
  assert(action(captured_us, captured_us + 850000) == Action::EXPIRE);
  assert(action(captured_us, captured_us + (int64_t{1} << 32)) == Action::EXPIRE);
}
