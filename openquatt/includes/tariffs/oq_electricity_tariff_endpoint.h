#pragma once

#include <cstring>

#include "OpenQuattHttpStatus.h"
#include "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h"
#include "esphome/components/openquatt_weather/WeatherForecastJson.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "oq_electricity_tariff_runtime.h"

namespace oq_electricity_tariffs {

class ForecastHandler : public AsyncWebHandler {
 public:
  ForecastHandler(Runtime& tariffs, esphome::openquatt_web_auth::OpenQuattWebAuth& auth)
      : tariffs_(tariffs), auth_(auth) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    const httpd_req_t* raw = *request;
    if (!raw || !raw->uri) return false;
    const auto method = request->method();
    return (method == HTTP_GET || method == HTTP_POST) && matches_path_(raw->uri, kPreviewPath);
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (!auth_.request_is_authenticated(request)) {
      request->requestAuthentication();
      return;
    }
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

    const auto preview = tariffs_.copy_market_preview();
    if (preview.status != PreviewStatus::READY || !preview.schedule) {
      reply_preview_status_(req, preview.status);
      return;
    }
    esphome::openquatt_weather::ForecastJsonWriter out([req](const char* bytes, size_t size) {
      return httpd_resp_send_chunk(req, bytes, static_cast<ssize_t>(size)) == ESP_OK;
    });
    if (httpd_resp_set_type(req, "application/json") != ESP_OK ||
        httpd_resp_set_hdr(req, "Cache-Control", "no-store") != ESP_OK ||
        !write_market_preview(*preview.schedule, preview.epoch, preview.valid_seconds, out) ||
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
  esphome::openquatt_web_auth::OpenQuattWebAuth& auth_;
};

inline void setup_forecast_endpoint(esphome::openquatt_web_auth::OpenQuattWebAuth& auth) {
  if (auto* server = esphome::web_server_base::global_web_server_base) {
    static ForecastHandler endpoint(runtime(), auth);
    server->add_handler(&endpoint);
  }
}

}  // namespace oq_electricity_tariffs
