#pragma once

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>

#include "PsramBuffer.h"
#include "esphome/components/openquatt_weather/OpenQuattWeatherHttp.h"
#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esphome/core/log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/ip4_addr.h"
#include "lwip/tcpip.h"
#include "oq_electricity_tariff_forecast.h"
#include "oq_electricity_tariff_json.h"
#include "oq_market_preview.h"

namespace oq_electricity_tariffs {

class Runtime {
 public:
  void cancel_market_preview() {
    const std::lock_guard lock(forecast_mutex_);
    if (preview_.clear()) cancel_.store(true, std::memory_order_release);
  }

  void poll(bool allowed, bool online, Window window, uint32_t epoch) {
    const uint64_t now_ms = monotonic_ms_();
    const Storage* finished = nullptr;
    bool queued;
    {
      const std::lock_guard lock(forecast_mutex_);
      if (preview_.observe(allowed, online, window, epoch, now_ms)) cancel_.store(true, std::memory_order_release);
      if (phase_.load(std::memory_order_acquire) == Phase::DONE) {
        auto& state = storage_[0];
        if (state.retry_after_seconds != 0) provider_retry_at_ms_ = now_ms + retry_delay_ms(state.retry_after_seconds);
        if (preview_.finish(state.window.first, state.valid, now_ms)) state.published = state.candidate;
        finished = &state;
        phase_.store(Phase::IDLE, std::memory_order_release);
      }
      queued = preview_.queued(now_ms) && now_ms >= provider_retry_at_ms_ &&
               phase_.load(std::memory_order_acquire) == Phase::IDLE;
    }
    if (finished) log_memory_(*finished);
    if (!queued) return;

    if (!storage_) {
      if (!storage_.allocate()) {
        defer_request_(now_ms);
        return;
      }
      forecast_storage_.store(&storage_[0], std::memory_order_release);
    }
    if (!esphome::openquatt_weather::https_slot.try_acquire_weather()) return;
    if (!worker_ &&
        xTaskCreate(&Runtime::worker_entry_, "oq_electricity", 6144, this, tskIDLE_PRIORITY + 1, &worker_) != pdPASS) {
      esphome::openquatt_weather::https_slot.release();
      defer_request_(now_ms);
      return;
    }
    {
      const std::lock_guard lock(forecast_mutex_);
      const auto started_ms = monotonic_ms_();
      if (!preview_.start(started_ms)) {
        esphome::openquatt_weather::https_slot.release();
        return;
      }
      auto& state = storage_[0];
      state.window = window;
      state.deadline_ms = started_ms + 12000;
      cancel_.store(false, std::memory_order_release);
      phase_.store(Phase::REQUESTED, std::memory_order_release);
    }
    xTaskNotifyGive(worker_);
  }

  bool try_begin_forecast() { return !forecast_request_active_.test_and_set(std::memory_order_acquire); }
  void end_forecast() { forecast_request_active_.clear(std::memory_order_release); }

  PreviewStatus request_market_preview() {
    const std::lock_guard lock(forecast_mutex_);
    return preview_.request(monotonic_ms_());
  }

  struct PreviewRead {
    PreviewStatus status{PreviewStatus::UNAVAILABLE};
    const Schedule* schedule{nullptr};
    uint32_t epoch{0}, valid_seconds{0};
  };

  PreviewRead copy_market_preview() {
    const std::lock_guard lock(forecast_mutex_);
    const auto now_ms = monotonic_ms_();
    const auto status = preview_.status(now_ms);
    if (status != PreviewStatus::READY) return {status};
    auto* storage = forecast_storage_.load(std::memory_order_acquire);
    if (!storage) return {};
    storage->request = storage->published;
    return {status, &storage->request, preview_.epoch(), preview_.valid_seconds(now_ms)};
  }

 private:
  void defer_request_(uint64_t now_ms) {
    const std::lock_guard lock(forecast_mutex_);
    preview_.fail_to_start(now_ms);
  }

  enum class Phase : uint8_t { IDLE, REQUESTED, DONE };
  static constexpr const char* kHostname = "api.energy-charts.info";
  static constexpr uint32_t kInternalHeap = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

  struct HeapSample {
    unsigned free{0}, largest{0};
  };

  struct Storage {
    Schedule published, request, candidate;
    oq_weather::HttpResponse http;
    alignas(std::max_align_t) uint8_t arena[kJsonArenaBytes]{};
    char body[kResponseBytes]{}, buffer[512]{};
    Window window;
    uint64_t deadline_ms{0};
    uint32_t retry_after_seconds{0};
    HeapSample before, after, lowest;
    unsigned boot_min{0}, stack_free{0}, elapsed_ms{0};
    bool valid{false};
  };

  static HeapSample sample_heap_() {
    return {static_cast<unsigned>(heap_caps_get_free_size(kInternalHeap)),
            static_cast<unsigned>(heap_caps_get_largest_free_block(kInternalHeap))};
  }

  static void record_lowest_(Storage& state, HeapSample sample) {
    state.lowest.free = std::min(state.lowest.free, sample.free);
    state.lowest.largest = std::min(state.lowest.largest, sample.largest);
  }

  static void log_memory_(const Storage& state) {
    ESP_LOGI("oq_electricity",
             "Fetch ok=%d ms=%u internal_heap_B free/largest before=%u/%u after=%u/%u low=%u/%u boot_min=%u "
             "stack_hwm_B=%u",
             state.valid, state.elapsed_ms, state.before.free, state.before.largest, state.after.free,
             state.after.largest, state.lowest.free, state.lowest.largest, state.boot_min, state.stack_free);
  }

  static uint64_t monotonic_ms_() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }
  bool cancelled_() const {
    return cancel_.load(std::memory_order_acquire) || monotonic_ms_() >= storage_[0].deadline_ms;
  }

  static void dns_complete_(const char*, const ip_addr_t* address, void* context) {
    auto* self = static_cast<Runtime*>(context);
    self->dns_address_.store(address && IP_IS_V4(address) ? ip_2_ip4(address)->addr : 0, std::memory_order_relaxed);
    self->dns_done_.store(true, std::memory_order_release);
  }

  static void dns_start_(void* context) {
    ip_addr_t address{};
    const auto rc = dns_gethostbyname_addrtype(kHostname, &address, dns_complete_, context, LWIP_DNS_ADDRTYPE_IPV4);
    if (rc == ERR_OK)
      dns_complete_(kHostname, &address, context);
    else if (rc != ERR_INPROGRESS)
      dns_complete_(kHostname, nullptr, context);
  }

  bool resolve_(char (&address)[16]) {
    // Keep the callback target valid even if DNS completes after cancellation.
    if (!dns_done_.load(std::memory_order_acquire)) return false;
    dns_done_.store(false, std::memory_order_release);
    if (tcpip_try_callback(dns_start_, this) != ERR_OK) {
      dns_done_.store(true, std::memory_order_release);
      return false;
    }
    while (!dns_done_.load(std::memory_order_acquire)) {
      if (cancelled_()) return false;
      vTaskDelay(pdMS_TO_TICKS(10));
    }
    ip4_addr_t ipv4{dns_address_.load(std::memory_order_relaxed)};
    return !cancelled_() && ipv4.addr != 0 && ip4addr_ntoa_r(&ipv4, address, sizeof(address));
  }

  bool transfer_(esp_tls_t* tls, const char* address, const char* request, size_t length, Storage& state) {
    esp_tls_cfg_t config{};
    config.non_block = true;
    config.timeout_ms = 50;
    // Use the resolved address for the socket. TLS still verifies the provider hostname.
    config.common_name = kHostname;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    int connected = 0;
    while (!cancelled_() && connected == 0) {
      connected = esp_tls_conn_new_async(address, std::strlen(address), 443, &config, tls);
      record_lowest_(state, sample_heap_());
      if (connected == 0) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (connected != 1 || cancelled_()) return false;

    size_t sent = 0;
    while (!cancelled_() && sent < length) {
      const auto count = esp_tls_conn_write(tls, request + sent, length - sent);
      record_lowest_(state, sample_heap_());
      if (count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      if (count <= 0) return false;
      sent += count;
    }
    state.http.reset(state.body, sizeof(state.body), true);
    while (!cancelled_() && !state.http.done()) {
      const auto count = esp_tls_conn_read(tls, state.buffer, sizeof(state.buffer));
      record_lowest_(state, sample_heap_());
      if (count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      if (count < 0 || (count > 0 && !state.http.feed(state.buffer, count))) return false;
      if (count == 0) break;
    }
    return !cancelled_() && state.http.finish();
  }

  bool fetch_(Storage& state) {
    state.retry_after_seconds = 0;
    char address[16];
    if (cancelled_() || !resolve_(address)) return false;
    char request[256];
    const int length = std::snprintf(
        request, sizeof(request),
        "GET /price?bzn=NL&start=%lu&end=%lu HTTP/1.1\r\nHost: %s\r\nAccept: application/json\r\n"
        "Accept-Encoding: identity\r\nConnection: close\r\nUser-Agent: OpenQuatt-electricity\r\n\r\n",
        static_cast<unsigned long>(state.window.first), static_cast<unsigned long>(state.window.until - 1), kHostname);
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(request)) return false;
    esp_tls_t* tls = esp_tls_init();
    record_lowest_(state, sample_heap_());
    if (!tls) return false;
    const bool received = transfer_(tls, address, request, length, state);
    esp_tls_conn_destroy(tls);
    if (!received) return false;
    if (state.http.status() == 429) {
      state.retry_after_seconds = state.http.retry_after_seconds();
      return false;
    }
    if (cancelled_()) return false;
    const bool parsed = parse_price_series(state.body, state.http.size(), state.arena, sizeof(state.arena),
                                           state.window, state.candidate);
    return parsed && !cancelled_();
  }

  static void worker_entry_(void* argument) {
    auto* self = static_cast<Runtime*>(argument);
    for (;;) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      if (self->phase_.load(std::memory_order_acquire) != Phase::REQUESTED) continue;
      auto& state = self->storage_[0];
      const auto started = monotonic_ms_();
      state.before = state.lowest = sample_heap_();
      state.valid = self->fetch_(state);
      state.after = sample_heap_();
      record_lowest_(state, state.after);
      state.boot_min = heap_caps_get_minimum_free_size(kInternalHeap);
      // The ESP-IDF Xtensa port uses a byte-sized StackType_t.
      state.stack_free = uxTaskGetStackHighWaterMark(nullptr);
      state.elapsed_ms = static_cast<unsigned>(monotonic_ms_() - started);
      // The worker has closed the socket before giving the slot back to OTA/weather.
      esphome::openquatt_weather::https_slot.release();
      self->phase_.store(Phase::DONE, std::memory_order_release);
    }
  }

  esphome::openquatt_common::PsramObjectArray<Storage, 1> storage_;
  std::atomic<Storage*> forecast_storage_{nullptr};
  std::atomic_flag forecast_request_active_ = ATOMIC_FLAG_INIT;
  std::mutex forecast_mutex_;
  MarketPreview preview_;
  TaskHandle_t worker_{nullptr};
  std::atomic<Phase> phase_{Phase::IDLE};
  std::atomic<bool> cancel_{true}, dns_done_{true};
  std::atomic<uint32_t> dns_address_{0};
  uint64_t provider_retry_at_ms_{0};
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_electricity_tariffs
