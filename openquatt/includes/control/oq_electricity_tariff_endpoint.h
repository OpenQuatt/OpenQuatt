#pragma once

#include <cstring>

#include "OpenQuattHttpStatus.h"
#include "esphome/components/openquatt_weather/WeatherForecastJson.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "oq_electricity_tariff_runtime.h"

namespace oq_electricity_tariffs {

class ForecastHandler : public AsyncWebHandler {
 public:
  explicit ForecastHandler(Runtime& tariffs) : tariffs_(tariffs) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    const httpd_req_t* raw = *request;
    constexpr char path[] = "/openquatt/electricity/forecast";
    constexpr size_t length = sizeof(path) - 1;
    return request->method() == HTTP_GET && raw && raw->uri && std::strncmp(raw->uri, path, length) == 0 &&
           (raw->uri[length] == '\0' || raw->uri[length] == '?');
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    httpd_req_t* req = *request;
    if (!tariffs_.try_begin_forecast()) {
      esphome::openquatt_common::send_http_status(req, esphome::openquatt_common::HttpStatus::TOO_MANY_REQUESTS);
      return;
    }
    struct EndRequest {
      Runtime& tariffs;
      ~EndRequest() { tariffs.end_forecast(); }
    } end{tariffs_};

    const auto* snapshot = tariffs_.copy_forecast();
    const auto now_ms = static_cast<uint64_t>(esp_timer_get_time()) / 1000;
    esphome::openquatt_weather::ForecastJsonWriter out([req](const char* bytes, size_t size) {
      return httpd_resp_send_chunk(req, bytes, static_cast<ssize_t>(size)) == ESP_OK;
    });
    if (httpd_resp_set_type(req, "application/json") != ESP_OK ||
        httpd_resp_set_hdr(req, "Cache-Control", "no-store") != ESP_OK ||
        !write_tariff_forecast(snapshot, now_ms, out) || httpd_resp_send_chunk(req, nullptr, 0) != ESP_OK)
      shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
  }

 private:
  Runtime& tariffs_;
};

inline void setup_forecast_endpoint() {
  if (auto* server = esphome::web_server_base::global_web_server_base) {
    static ForecastHandler endpoint(runtime());
    server->add_handler(&endpoint);
  }
}

}  // namespace oq_electricity_tariffs
