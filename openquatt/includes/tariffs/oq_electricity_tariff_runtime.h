#pragma once

#include <atomic>
#include <cstdio>
#include <mutex>

#include "PsramBuffer.h"
#include "esphome/components/openquatt_weather/OpenQuattWeatherHttp.h"
#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_tls.h"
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
  void invalidate() {
    cancel_.store(true, std::memory_order_release);
    ++generation_;
    epoch_ = 0;
    next_fetch_ms_ = 0;
    const std::lock_guard lock(forecast_mutex_);
    preview_.clear();
    if (storage_) {
      storage_[0].published.schedule.reset();
      storage_[0].published.epoch = 0;
    }
  }

  void cancel_market_preview() {
    const std::lock_guard lock(forecast_mutex_);
    if (preview_.clear()) cancel_.store(true, std::memory_order_release);
  }

  void poll(bool enabled, bool preview_allowed, bool online, Window window, uint32_t epoch, float extras) {
    const uint64_t now_ms = monotonic_ms_();
    const bool usable_clock = enabled && window.first != 0;
    if (epoch_ != 0) {
      const auto seconds = static_cast<int64_t>((now_ms - observed_ms_) / 1000);
      const auto shift = static_cast<int64_t>(epoch) - epoch_ - seconds;
      if (!usable_clock || shift < -10 || shift > 10) invalidate();
    }
    if (usable_clock) {
      epoch_ = epoch;
      observed_ms_ = now_ms;
    }

    const bool completed = phase_.load(std::memory_order_acquire) == Phase::DONE;
    bool preview_pending;
    {
      const std::lock_guard lock(forecast_mutex_);
      if (preview_.observe(preview_allowed && !enabled, online, window, epoch, now_ms))
        cancel_.store(true, std::memory_order_release);
      if (storage_) {
        auto& state = storage_[0];
        if (completed) {
          if (state.retry_after_seconds != 0)
            provider_retry_at_ms_ = now_ms + retry_delay_ms(state.retry_after_seconds);
          if (state.market_request) {
            if (preview_.finish(state.window.first, state.valid && state.generation == generation_, now_ms))
              state.market = state.candidate;
          } else if (usable_clock && state.generation == generation_) {
            const bool current = state.valid && std::isfinite(state.candidate.market_eur_kwh(epoch));
            // A gap from the provider does not erase a still-valid cached quarter.
            if (state.valid && (current || !std::isfinite(state.published.schedule.market_eur_kwh(epoch))))
              state.published.schedule = state.candidate;
            next_fetch_ms_ = now_ms + (current ? kRefreshMs : kRetryMs);
          }
          phase_.store(Phase::IDLE, std::memory_order_release);
        }
        state.published.epoch = usable_clock ? epoch : 0U;
        state.published.observed_ms = now_ms;
        state.published.contract_extras = extras;
      }
      preview_pending = preview_.queued(now_ms);
    }

    const bool contract_due = usable_clock && now_ms >= next_fetch_ms_;
    if ((!contract_due && !preview_pending) || !online || now_ms < provider_retry_at_ms_ ||
        now_ms < earliest_request_ms_ || phase_.load(std::memory_order_acquire) != Phase::IDLE)
      return;
    if (!storage_) {
      if (!storage_.allocate()) {
        retry_allocation_(contract_due, now_ms);
        return;
      }
      forecast_storage_.store(&storage_[0], std::memory_order_release);
    }
    if (!esphome::openquatt_weather::https_slot.try_acquire_weather()) return;
    if (!worker_ &&
        xTaskCreate(&Runtime::worker_entry_, "oq_electricity", 6144, this, tskIDLE_PRIORITY + 1, &worker_) != pdPASS) {
      esphome::openquatt_weather::https_slot.release();
      retry_allocation_(contract_due, now_ms);
      return;
    }
    {
      const std::lock_guard lock(forecast_mutex_);
      const auto started_ms = monotonic_ms_();
      if (!contract_due && !preview_.start(started_ms)) {
        esphome::openquatt_weather::https_slot.release();
        return;
      }
      auto& state = storage_[0];
      state.window = window;
      state.generation = generation_;
      state.market_request = !contract_due;
      state.deadline_ms = started_ms + 12000;
      earliest_request_ms_ = started_ms + 60000;
      cancel_.store(false, std::memory_order_release);
      phase_.store(Phase::REQUESTED, std::memory_order_release);
    }
    xTaskNotifyGive(worker_);
  }

  // Main-loop readers only. HTTP readers take an immutable snapshot.
  ResolvedPrice current_price(uint32_t epoch, float contract_extras) const {
    if (!epoch_ || !storage_) return {};
    const uint64_t age_ms = monotonic_ms_() - observed_ms_;
    if (age_ms > 15000 || std::abs(static_cast<int64_t>(epoch) - epoch_ - static_cast<int64_t>(age_ms / 1000)) > 2)
      return {};
    return resolve_dynamic(storage_[0].published.schedule.market_eur_kwh(epoch), epoch, contract_extras);
  }

  void set_contract_extras(float extras) {
    if (!storage_) return;
    const std::lock_guard lock(forecast_mutex_);
    storage_[0].published.contract_extras = extras;
  }

  bool try_begin_forecast() { return !forecast_request_active_.test_and_set(std::memory_order_acquire); }
  void end_forecast() { forecast_request_active_.clear(std::memory_order_release); }

  // The HTTP copy lives in PSRAM and is used only while holding the request slot.
  const ForecastSnapshot* copy_forecast() {
    auto* storage = forecast_storage_.load(std::memory_order_acquire);
    if (!storage) return nullptr;
    const std::lock_guard lock(forecast_mutex_);
    storage->request = storage->published;
    return &storage->request;
  }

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
    storage->request.schedule = storage->market;
    return {status, &storage->request.schedule, preview_.epoch(), preview_.valid_seconds(now_ms)};
  }

 private:
  void retry_allocation_(bool contract, uint64_t now_ms) {
    if (contract) {
      next_fetch_ms_ = now_ms + kRetryMs;
    } else {
      const std::lock_guard lock(forecast_mutex_);
      preview_.fail_to_start(now_ms);
    }
  }

  enum class Phase : uint8_t { IDLE, REQUESTED, DONE };
  static constexpr const char* kHostname = "api.energy-charts.info";

  struct Storage {
    ForecastSnapshot published, request;
    Schedule candidate, market;
    oq_weather::HttpResponse http;
    alignas(std::max_align_t) uint8_t arena[kJsonArenaBytes]{};
    char body[kResponseBytes]{}, buffer[512]{};
    Window window;
    uint64_t deadline_ms{0};
    uint32_t generation{0}, retry_after_seconds{0};
    bool valid{false}, market_request{false};
  };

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
      if (connected == 0) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (connected != 1 || cancelled_()) return false;

    size_t sent = 0;
    while (!cancelled_() && sent < length) {
      const auto count = esp_tls_conn_write(tls, request + sent, length - sent);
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
      state.valid = self->fetch_(state);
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
  uint64_t observed_ms_{0}, next_fetch_ms_{0}, provider_retry_at_ms_{0}, earliest_request_ms_{0};
  uint32_t generation_{0}, epoch_{0};
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_electricity_tariffs
