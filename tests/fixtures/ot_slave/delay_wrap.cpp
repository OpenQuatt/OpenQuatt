// Run the production RX and TX state machine with a deterministic clock and
// probes for RMT, decoding and callback delivery.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "OpenThermResponseTiming.h"

#define OQ_OT_RMT_SUPPORTED 1
#include "production_ot_enums.inc"

namespace response_timing = openquatt_ot_slave::response_timing;
namespace {
constexpr int64_t OT_FRAME_DELAY_US = 100000;
constexpr int64_t OT_TX_IDLE_CHECK_RETRY_US = 1000000;
constexpr int ESP_OK = 0;
constexpr unsigned long ROOM_TEMPERATURE = 0x90181400UL;
constexpr unsigned long ROOM_SETPOINT = 0x10101700UL;
constexpr unsigned long WRITE_ACK = 0x50181400UL;
int64_t clock_us = 0;
int tx_idle_result = ESP_OK;
int64_t esp_timer_get_time() { return clock_us; }
int rmt_tx_wait_all_done(int, int timeout) {
  assert(timeout == 0);
  return tx_idle_result;
}
}  // namespace

class OpenTherm {
 public:
  struct RxFrame {
    int64_t captured_us;
    uint8_t symbol_count;
    unsigned long decoded;
    bool valid = true;
  };
  OpenThermStatus status = OpenThermStatus::READY;
  unsigned long response = 0;
  OpenThermResponseStatus responseStatus = OpenThermResponseStatus::NONE;
  int64_t response_timestamp_us_ = 0;
  int64_t delay_started_us_ = 0;
  int64_t tx_idle_check_us_ = 0;
  unsigned long last_tx_frame_ = 0;
  unsigned long pending_response_ = 0;
  bool edge_overflow_ = false, tx_in_progress_ = false, tx_complete_ = false, tx_rmt_ready_ = true, isSlave = true;
  uint8_t rx_frame_tail_ = 0, rx_frame_head_ = 0;
  int tx_channel_ = 0;
  void (*processResponseCallback)(unsigned long, OpenThermResponseStatus, void*) = nullptr;
  void* pCallbackUser = nullptr;
  std::deque<RxFrame> queued;
  std::vector<unsigned long> sent;
  unsigned idle_calls = 0;
  static constexpr size_t PROCESS_MAX_RX_FRAMES = 2;
  static constexpr uint32_t PROCESS_BUDGET_US = 250;

  bool process();
  bool sendResponse(unsigned long);
  void process_rmt_frame_(const RxFrame&);
  void enqueue(RxFrame frame) {
    if (rx_frame_tail_ == rx_frame_head_) queued.clear();
    queued.push_back(frame);
    ++rx_frame_head_;
  }
  bool pop_rx_frame_(RxFrame& frame) {
    if (rx_frame_tail_ == rx_frame_head_) return false;
    frame = queued.front();
    queued.pop_front();
    ++rx_frame_tail_;
    return true;
  }
  bool decode_rmt_frame_(const RxFrame& frame, unsigned long& decoded, OpenThermDriverError&) {
    decoded = frame.decoded;
    return frame.valid;
  }
  bool isValidParity(unsigned long) { return true; }
  bool isValidRequest(unsigned long frame) { return ((frame >> 28) & 7U) <= 1U; }
  bool isValidResponse(unsigned long frame) { return !isValidRequest(frame); }
  void retry_rmt_receive_() {}
  enum class TxQueueResult { SENT, RX_PENDING, REJECTED };
  TxQueueResult queue_frame_tx_(unsigned long frame) {
    if (edge_overflow_ || rx_frame_tail_ != rx_frame_head_) return TxQueueResult::RX_PENDING;
    sent.push_back(frame);
    last_tx_frame_ = frame;
    tx_in_progress_ = true;
    tx_complete_ = false;
    tx_idle_check_us_ = clock_us + OT_FRAME_DELAY_US;
    return TxQueueResult::SENT;
  }
  void setIdleState() { ++idle_calls; }
};

#define portENTER_CRITICAL(...) ((void)0)
#define portEXIT_CRITICAL(...) ((void)0)
#include "production_ot_process.inc"

namespace {
bool poll(OpenTherm& ot, int64_t time_us) {
  clock_us = time_us;
  return ot.process();
}

struct Events {
  OpenTherm* ot;
  std::vector<std::pair<unsigned long, OpenThermResponseStatus>> received;
  bool respond = true;
  static void record(unsigned long request, OpenThermResponseStatus status, void* context) {
    auto& events = *static_cast<Events*>(context);
    events.received.emplace_back(request, status);
    if (events.respond && status == OpenThermResponseStatus::SUCCESS) assert(events.ot->sendResponse(WRITE_ACK));
  }
  explicit Events(OpenTherm& transport) : ot(&transport) {
    ot->processResponseCallback = record;
    ot->pCallbackUser = this;
  }
};

void boundary(int64_t start) {
  OpenTherm ot;
  ot.enqueue({start, 1, ROOM_TEMPERATURE});
  poll(ot, start);
  for (int64_t elapsed : {int64_t{0}, int64_t{1}, OT_FRAME_DELAY_US - 1, OT_FRAME_DELAY_US}) {
    poll(ot, start + elapsed);
    assert(ot.status == OpenThermStatus::DELAY);
  }
  poll(ot, start + OT_FRAME_DELAY_US + 1);
  assert(ot.status == OpenThermStatus::READY);
}

void rx_overwrite() {
  OpenTherm ot;
  Events events(ot);
  events.respond = false;
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  ot.enqueue({1000, 1, ROOM_SETPOINT});
  assert(poll(ot, 1000));
  assert(events.received.size() == 2 && events.received.back().first == ROOM_SETPOINT);
  poll(ot, OT_FRAME_DELAY_US + 1);
  assert(ot.status == OpenThermStatus::DELAY);
  poll(ot, OT_FRAME_DELAY_US + 1001);
  assert(ot.status == OpenThermStatus::READY);
}

void turnaround() {
  OpenTherm ot;
  Events events(ot);
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  ot.enqueue({5000, 1, 0, false});
  assert(!poll(ot, response_timing::EARLIEST_TX_AFTER_CAPTURE_US - 1));
  assert(ot.status == OpenThermStatus::RESPONSE_PENDING && ot.sent.empty());
  assert(!poll(ot, response_timing::EARLIEST_TX_AFTER_CAPTURE_US));
  assert(ot.status == OpenThermStatus::REQUEST_SENDING && ot.sent.size() == 1 && events.received.size() == 1);
}

void expiry() {
  OpenTherm ot;
  Events events(ot);
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  poll(ot, response_timing::LATEST_TX_AFTER_CAPTURE_US + 1);
  assert(ot.status == OpenThermStatus::READY && ot.sent.empty() && events.received.size() == 1);
}

void echo_after_tx() {
  OpenTherm ot;
  Events events(ot);
  constexpr int64_t tx_start_us = response_timing::EARLIEST_TX_AFTER_CAPTURE_US;
  constexpr int64_t tx_end_us = tx_start_us + 34000;
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  poll(ot, tx_start_us);
  ot.tx_complete_ = true;
  poll(ot, tx_end_us);
  assert(ot.status == OpenThermStatus::READY && ot.idle_calls == 1);
  for (int64_t delay_us : {2000, 40000}) {
    ot.enqueue({tx_end_us + delay_us, 1, WRITE_ACK});
    assert(!poll(ot, tx_end_us + delay_us));
    assert(ot.status == OpenThermStatus::READY && events.received.size() == 1);
  }
  ot.enqueue({tx_end_us + 50000, 1, ROOM_SETPOINT});
  assert(poll(ot, tx_end_us + 50000));
  assert(ot.status == OpenThermStatus::RESPONSE_PENDING && events.received.size() == 2);
}

void overflow() {
  OpenTherm ot;
  Events events(ot);
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  ot.enqueue({4000, 1, 0, false});
  ot.enqueue({8000, 1, 0, false});
  ot.enqueue({12000, 1, ROOM_SETPOINT});
  ot.edge_overflow_ = true;
  assert(poll(ot, 25000));
  assert(ot.status == OpenThermStatus::READY && ot.pending_response_ == 0 && ot.sent.empty());
  assert(events.received.size() == 2 && events.received.back().first == 0 &&
         events.received.back().second == OpenThermResponseStatus::INVALID);
  ot.enqueue({100000, 1, ROOM_SETPOINT});
  assert(poll(ot, 100000));
  poll(ot, 100000 + response_timing::EARLIEST_TX_AFTER_CAPTURE_US);
  assert(ot.sent.size() == 1 && events.received.size() == 3);
  ot.edge_overflow_ = true;
  assert(poll(ot, 130000));
  assert(ot.status == OpenThermStatus::REQUEST_SENDING && ot.tx_in_progress_ && ot.idle_calls == 0);
  assert(events.received.size() == 4 && events.received.back().first == 0 &&
         events.received.back().second == OpenThermResponseStatus::INVALID);
  ot.tx_complete_ = true;
  assert(!poll(ot, 160000));
  assert(ot.status == OpenThermStatus::READY && ot.idle_calls == 1);
}

void lost_tx_callback() {
  OpenTherm ot;
  Events events(ot);
  ot.enqueue({0, 1, ROOM_TEMPERATURE});
  assert(poll(ot, 0));
  poll(ot, response_timing::EARLIEST_TX_AFTER_CAPTURE_US);
  const int64_t idle_check = ot.tx_idle_check_us_;
  tx_idle_result = 1;
  poll(ot, idle_check);
  assert(ot.tx_in_progress_ && ot.idle_calls == 0);
  tx_idle_result = ESP_OK;
  poll(ot, ot.tx_idle_check_us_ - 1);
  assert(ot.tx_in_progress_ && ot.idle_calls == 0);
  poll(ot, ot.tx_idle_check_us_);
  assert(!ot.tx_in_progress_ && ot.idle_calls == 1);
}
}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string scenario = argv[1];
  if (scenario == "normal")
    boundary(500000);
  else if (scenario == "past_cycle_wrap")
    boundary(17850000);
  else if (scenario == "zero_start")
    boundary(0);
  else if (scenario == "rx_overwrite")
    rx_overwrite();
  else if (scenario == "turnaround")
    turnaround();
  else if (scenario == "expiry")
    expiry();
  else if (scenario == "echo_after_tx")
    echo_after_tx();
  else if (scenario == "overflow")
    overflow();
  else if (scenario == "lost_tx_callback")
    lost_tx_callback();
  else
    assert(false);
}
