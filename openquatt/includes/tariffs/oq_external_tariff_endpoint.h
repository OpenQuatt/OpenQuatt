#pragma once

#include "OpenQuattHttpStatus.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "oq_external_tariff_runtime.h"

namespace oq_external_tariffs {

class InputHandler : public AsyncWebHandler {
 public:
  explicit InputHandler(esphome::web_server_base::WebServerBase& server) : server_(server) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    const httpd_req_t* raw = *request;
    if (request->method() != HTTP_POST || !raw || !raw->uri) return false;
    const std::string_view uri{raw->uri};
    const auto path = uri.substr(0, uri.find('?'));
    return path == ELECTRICITY_PATH || path == GAS_PATH;
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    auto* raw = static_cast<httpd_req_t*>(*request);
    // A cross-origin HTML form cannot supply this header.
    char intent[2];
    if (server_.is_recovery_active() ||
        httpd_req_get_hdr_value_str(raw, "X-OpenQuatt-Tariff", intent, sizeof(intent)) != ESP_OK || intent[0] != '1') {
      esphome::openquatt_common::send_http_status(raw, esphome::openquatt_common::HttpStatus::FORBIDDEN);
      return;
    }
    const std::string_view uri{raw->uri};
    const auto separator = uri.find('?');
    const auto query = separator == std::string_view::npos ? std::string_view{} : uri.substr(separator + 1);
    constexpr std::string_view prefix = "quote=";
    if (raw->content_len != 0 || query.substr(0, prefix.size()) != prefix ||
        query.find('&') != std::string_view::npos) {
      request->send(400, "text/plain", "Expected one quote query parameter and an empty body");
      return;
    }
    const auto commodity = uri.substr(0, separator) == ELECTRICITY_PATH ? Commodity::ELECTRICITY : Commodity::GAS;
    switch (runtime().ingest(commodity, Source::API, query.substr(prefix.size()))) {
      case Ingest::ACCEPTED:
        request->send(200, "text/plain", "Accepted");
        break;
      case Ingest::REVOKED:
        request->send(200, "text/plain", "Revoked");
        break;
      case Ingest::NOT_SELECTED:
        request->send(409, "text/plain", "Local API is not the selected tariff source");
        break;
      case Ingest::INVALID:
        request->send(400, "text/plain", "Invalid tariff quote");
        break;
      case Ingest::STALE:
        request->send(409, "text/plain", "Stale or conflicting tariff quote");
        break;
      case Ingest::NO_CLOCK:
        esphome::openquatt_common::send_http_status(raw, esphome::openquatt_common::HttpStatus::SERVICE_UNAVAILABLE);
        break;
    }
  }

 private:
  static constexpr std::string_view ELECTRICITY_PATH = "/openquatt/tariffs/electricity";
  static constexpr std::string_view GAS_PATH = "/openquatt/tariffs/gas";
  esphome::web_server_base::WebServerBase& server_;
};

inline void setup_endpoint() {
  if (auto* server = esphome::web_server_base::global_web_server_base) {
    static InputHandler endpoint(*server);
    server->add_handler(&endpoint, true);
  }
}

}  // namespace oq_external_tariffs
