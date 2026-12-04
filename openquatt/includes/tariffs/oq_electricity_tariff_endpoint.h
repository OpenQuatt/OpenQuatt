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
    if (!raw || !raw->uri) return false;
    const auto method = request->method();
    return (method == HTTP_GET && matches_path_(raw->uri, "/openquatt/electricity/forecast")) ||
           ((method == HTTP_GET || method == HTTP_POST) && matches_path_(raw->uri, kPreviewPath));
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    httpd_req_t* req = *request;
    if (request->method() == HTTP_POST) {
      request_preview_(request, req);
      return;
    }
    if (!tariffs_.try_begin_forecast()) {
      esphome::openquatt_common::send_http_status(req, esphome::openquatt_common::HttpStatus::TOO_MANY_REQUESTS);
      return;
    }
    struct EndRequest {
      Runtime& tariffs;
      ~EndRequest() { tariffs.end_forecast(); }
    } end{tariffs_};

    const bool display_only = matches_path_(req->uri, kPreviewPath);
    Runtime::PreviewRead preview;
    if (display_only) {
      preview = tariffs_.copy_market_preview();
      if (preview.status != PreviewStatus::READY || !preview.schedule) {
        reply_preview_status_(req, preview.status);
        return;
      }
    }
    const auto* snapshot = display_only ? nullptr : tariffs_.copy_forecast();
    const auto now_ms = static_cast<uint64_t>(esp_timer_get_time()) / 1000;
    esphome::openquatt_weather::ForecastJsonWriter out([req](const char* bytes, size_t size) {
      return httpd_resp_send_chunk(req, bytes, static_cast<ssize_t>(size)) == ESP_OK;
    });
    if (httpd_resp_set_type(req, "application/json") != ESP_OK ||
        httpd_resp_set_hdr(req, "Cache-Control", "no-store") != ESP_OK ||
        !(display_only ? write_market_preview(*preview.schedule, preview.epoch, preview.valid_seconds, out)
                       : write_tariff_forecast(snapshot, now_ms, out)) ||
        httpd_resp_send_chunk(req, nullptr, 0) != ESP_OK)
      shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
  }

 private:
  static constexpr const char* kPreviewPath = "/openquatt/electricity/market-preview";

  static bool matches_path_(const char* uri, const char* path) {
    const size_t length = std::strlen(path);
    return std::strncmp(uri, path, length) == 0 && (uri[length] == '\0' || uri[length] == '?');
  }

  static void reply_preview_status_(httpd_req_t* req, PreviewStatus status) {
    using esphome::openquatt_common::HttpStatus;
    esphome::openquatt_common::send_http_status(
        req, status == PreviewStatus::UNAVAILABLE ? HttpStatus::SERVICE_UNAVAILABLE : HttpStatus::ACCEPTED);
  }

  void request_preview_(AsyncWebServerRequest* request, httpd_req_t* req) {
    const auto origin = request->get_header("Origin");
    const auto host = request->get_header("Host");
    const auto intent = request->get_header("X-OpenQuatt-Market-Preview");
    if (!origin || !host || !intent || !market_preview_origin(*origin, *host, *intent)) {
      esphome::openquatt_common::send_http_status(req, esphome::openquatt_common::HttpStatus::FORBIDDEN);
      return;
    }
    reply_preview_status_(req, tariffs_.request_market_preview());
  }

  Runtime& tariffs_;
};

inline void setup_forecast_endpoint() {
  if (auto* server = esphome::web_server_base::global_web_server_base) {
    static ForecastHandler endpoint(runtime());
    server->add_handler(&endpoint);
  }
}

}  // namespace oq_electricity_tariffs
