#pragma once

#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_timer.h>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "EnergyZeroTariffs.h"
#include "esphome/components/openquatt_weather/OpenQuattWeatherJson.h"

namespace esphome::openquatt_energy_history::costs::energyzero {

struct FetchResult {
  size_t count{};
  int status{};
};

// Run in a worker while holding the existing shared HTTPS slot, never in the
// control loop. Scratch is provided from PSRAM; the TLS task stays internal.
inline FetchResult fetch(Carrier carrier, const char* date, int32_t fee_micros, uint8_t* scratch, size_t scratch_bytes,
                         TariffPeriod* output, size_t capacity, const std::atomic<bool>& cancel) {
  if (cancel.load(std::memory_order_acquire) || date == nullptr || std::strlen(date) != 10 || scratch == nullptr)
    return {};
  for (size_t i = 0; i < 10; ++i) {
    if (i == 2 || i == 5) {
      if (date[i] != '-') return {};
    } else if (date[i] < '0' || date[i] > '9') {
      return {};
    }
  }
  char url[170];
  const bool gas = carrier == Carrier::GAS;
  const auto length =
      std::snprintf(url, sizeof(url),
                    "https://public.api.energyzero.nl/v1/prices?date=%s&interval=INTERVAL_%s&energy_type="
                    "ENERGY_TYPE_%s",
                    date, gas ? "DAY" : "QUARTER", gas ? "GAS" : "ELECTRICITY");
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(url)) return {};
  esp_http_client_config_t config{};
  config.url = url;
  config.timeout_ms = 3500;
  config.buffer_size = 1024;
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.disable_auto_redirect = true;
  config.user_agent = "OpenQuatt-energy-tariffs";
  const auto client = esp_http_client_init(&config);
  if (client == nullptr) return {};
  FetchResult result{};
  const auto deadline = esp_timer_get_time() + 15'000'000;
  esp_http_client_set_header(client, "Accept", "application/json");
  esp_http_client_set_header(client, "Accept-Encoding", "identity");
  if (!cancel.load(std::memory_order_acquire) && esp_http_client_open(client, 0) == ESP_OK) {
    const auto content_length = cancel.load(std::memory_order_acquire) ? -1 : esp_http_client_fetch_headers(client);
    result.status = esp_http_client_get_status_code(client);
    if (result.status == 200 && content_length >= 0 && static_cast<uint64_t>(content_length) <= MAX_RESPONSE_BYTES) {
      struct Stream {
        esp_http_client_handle_t client;
        int64_t deadline;
        const std::atomic<bool>& cancel;
      } stream{client, deadline, cancel};
      BodyReader reader(
          [](void* context, char* buffer, size_t capacity) {
            const auto& stream = *static_cast<const Stream*>(context);
            if (stream.cancel.load(std::memory_order_acquire) || esp_timer_get_time() >= stream.deadline) return -1;
            const int bytes = esp_http_client_read(stream.client, buffer, static_cast<int>(capacity));
            if (bytes == 0 && !esp_http_client_is_complete_data_received(stream.client)) return -1;
            return bytes;
          },
          &stream);
      oq_weather::JsonArena arena(scratch, scratch_bytes);
      result.count = parse_periods(reader, arena, carrier, fee_micros, output, capacity);
    }
    esp_http_client_close(client);
  }
  esp_http_client_cleanup(client);
  return cancel.load(std::memory_order_acquire) ? FetchResult{} : result;
}

}  // namespace esphome::openquatt_energy_history::costs::energyzero
