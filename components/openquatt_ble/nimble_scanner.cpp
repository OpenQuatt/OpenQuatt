#include "nimble_scanner.h"
#include "xiaomi_client.h"

#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

extern "C" {
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
}

namespace esphome::openquatt_ble {
namespace {
constexpr char TAG[] = "oq_nimble";
// Listen for almost half the interval. Keep a gap for Wi-Fi and avoid a
// scan period that divides the common 30 s and 60 s advertising periods.
constexpr uint16_t SCAN_INTERVAL = 496;  // 310 ms in 0.625 ms units.
constexpr uint16_t SCAN_WINDOW = 240;    // 150 ms in 0.625 ms units.
// Even if explicit cancellation fails, NimBLE can end an active scan itself.
// The loop renews the lease only while responses are still needed.
constexpr int32_t ACTIVE_SCAN_MS = 15000;
}  // namespace

NimbleScanner* NimbleScanner::instance_{};

void NimbleScanner::set_enabled(bool enabled) {
  if (!enabled) {
    // Keep the host and controller allocated until shutdown. After Wi-Fi/TLS
    // activity a new contiguous DMA block may no longer fit.
    enabled_ = false;
    // A reset and resync can invalidate the token while ble_gap_disc() is
    // still returning success. Cancel on a synced host even without a token.
    const bool active = active_scan_.exchange(0) != 0;
    if (started_ && !failed_ && (active || synced_)) {
      const int result = ble_gap_disc_cancel();
      if (result != 0 && result != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "NimBLE scan did not stop (%d)", result);
        // A stalled host can block nimble_port_stop() indefinitely. Ignore
        // late packets and leave the failed host allocated until reboot.
        failed_ = true;
      }
    }
    std::lock_guard guard(queue_lock_);
    head_ = count_ = 0;
    return;
  }
  if (failed_) return;
  if (started_) {
    enabled_ = true;
    last_scan_attempt_ = millis() - 1000;
    return;
  }
  if (!queue_.allocate()) {
    ESP_LOGE(TAG, "Could not allocate advertisement queue in PSRAM");
    failed_ = true;
    return;
  }
  if (const auto error = nimble_port_init(); error != ESP_OK) {
    ESP_LOGE(TAG, "NimBLE init failed (%s)", esp_err_to_name(error));
    failed_ = true;
    return;
  }
  instance_ = this;
  ble_hs_cfg.sync_cb = on_sync_;
  ble_hs_cfg.reset_cb = on_reset_;
  enabled_ = true;
  if (const auto error = esp_nimble_enable(reinterpret_cast<void*>(host_task_)); error != ESP_OK) {
    ESP_LOGE(TAG, "NimBLE host task failed to start (%s)", esp_err_to_name(error));
    enabled_ = false;
    nimble_port_deinit();
    failed_ = true;
    return;
  }
  started_ = true;
  last_scan_attempt_ = millis() - 1000;
}

bool NimbleScanner::pause_scan() {
  if (!ready() || XiaomiClient::busy() || ble_gap_disc_cancel() != 0) return false;
  active_scan_ = 0;
  last_scan_attempt_ = millis() - 1000;
  return true;
}

void NimbleScanner::shutdown() {
  enabled_ = false;
  active_scan_ = 0;
  if (!started_ || failed_) return;
  const int result = nimble_port_stop();
  if (result != 0) {
    ESP_LOGE(TAG, "NimBLE host did not stop (%d)", result);
    failed_ = true;
    return;
  }
  esp_nimble_disable();
  XiaomiClient::reset();
  started_ = false;
  synced_ = false;
  if (const auto error = nimble_port_deinit(); error != ESP_OK) {
    ESP_LOGE(TAG, "NimBLE deinit failed (%s)", esp_err_to_name(error));
    failed_ = true;
  }
}

void NimbleScanner::service(uint32_t now, bool active) {
  if (!enabled_ || !synced_ || XiaomiClient::busy()) return;
  // Keep passive reception available if the controller refuses active discovery.
  if (retry_passive_) {
    if (now - active_failure_ < 10000)
      active = false;
    else
      retry_passive_ = false;
  }
  if (active_scan_) {
    if (active == requesting_responses_) return;
    // NimBLE only takes scan parameters at discovery start. Leave the host,
    // queue and current readings intact when changing the scan type.
    if (!pause_scan()) {
      if (active_scan_) {
        set_enabled(false);
        if (!failed_) enabled_ = true;
      }
      last_scan_attempt_ = now;
      return;
    }
  } else if (now - last_scan_attempt_ < 1000) {
    return;
  }
  last_scan_attempt_ = now;
  uint8_t own_address_type;
  if (ble_hs_id_infer_auto(0, &own_address_type) != 0) return;
  ble_gap_disc_params params{};
  params.itvl = SCAN_INTERVAL;
  params.window = SCAN_WINDOW;
  params.passive = !active;
  // Some thermometers reuse a MAC for updated readings. Decoders handle duplicate packets.
  params.filter_duplicates = 0;
  // NimBLE passes the opaque callback argument back unchanged. Invalidate
  // late packets and completion events from a previous scan on every restart.
  if (++next_scan_ == 0) ++next_scan_;
  active_scan_ = next_scan_;
  const int result = ble_gap_disc(own_address_type, active ? ACTIVE_SCAN_MS : BLE_HS_FOREVER, &params, on_gap_,
                                  reinterpret_cast<void*>(next_scan_));
  if (result != 0 && active) {
    retry_passive_ = true;
    active_failure_ = now;
  }
  if (result == BLE_HS_EALREADY) {
    // The host still owns a scan with an older callback argument. Drain
    // it and retry with a fresh generation on the next service interval.
    set_enabled(false);
    if (!failed_) enabled_ = true;
  } else if (result != 0) {
    active_scan_ = 0;
    ESP_LOGW(TAG, "NimBLE scan could not start (%d)", result);
  } else if (active_scan_ && requesting_responses_ != active) {
    requesting_responses_ = active;
    ESP_LOGI(TAG, "Scan mode: %s", active ? "active" : "passive");
  }
}

bool NimbleScanner::pop(Packet& packet) {
  std::lock_guard guard(queue_lock_);
  if (count_ == 0) return false;
  packet = queue_[head_];
  head_ = (head_ + 1) % QUEUE_CAPACITY;
  --count_;
  return true;
}

void NimbleScanner::host_task_(void*) {
  nimble_port_run();
  vTaskSuspend(nullptr);
}

void NimbleScanner::on_sync_() { instance_->synced_ = true; }

void NimbleScanner::on_reset_(int reason) {
  auto& scanner = *instance_;
  scanner.synced_ = false;
  scanner.active_scan_ = 0;
  XiaomiClient::reset();
  std::lock_guard guard(scanner.queue_lock_);
  scanner.head_ = scanner.count_ = 0;
  ESP_LOGW(TAG, "NimBLE host reset (%d)", reason);
}

int NimbleScanner::on_gap_(ble_gap_event* event, void* arg) {
  auto& scanner = *instance_;
  auto scan = reinterpret_cast<uintptr_t>(arg);
  if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
    scanner.active_scan_.compare_exchange_strong(scan, 0);
    return 0;
  }
  if (event->type != BLE_GAP_EVENT_DISC || !scanner.enabled_ || !scanner.synced_ || scan != scanner.active_scan_)
    return 0;
  const auto& message = event->disc;
  if (!message.data || message.length_data == 0 || message.length_data > Packet{}.data.size()) return 0;

  // The host only hands off bounded raw packets. All protocol and registry work
  // stays on the ESPHome loop. Skip a packet when the queue is full or contended.
  std::unique_lock guard(scanner.queue_lock_, std::try_to_lock);
  if (!guard || !scanner.enabled_ || scan != scanner.active_scan_ || scanner.count_ == QUEUE_CAPACITY) return 0;
  auto& packet = scanner.queue_[(scanner.head_ + scanner.count_) % QUEUE_CAPACITY];
  packet.address = 0;
  for (size_t i = sizeof(message.addr.val); i > 0; --i)
    packet.address = (packet.address << 8) | message.addr.val[i - 1];
  packet.rssi = message.rssi;
  packet.scan_response = message.event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP;
  packet.connectable_public =
      message.addr.type == BLE_ADDR_PUBLIC && message.event_type == BLE_HCI_ADV_RPT_EVTYPE_ADV_IND;
  packet.received_at = millis();
  packet.length = message.length_data;
  std::memcpy(packet.data.data(), message.data, packet.length);
  ++scanner.count_;
  return 0;
}

}  // namespace esphome::openquatt_ble
