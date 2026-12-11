#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "esp_http_server.h"

constexpr int HTTP_GET = 1;
constexpr int HTTP_POST = 2;

class AsyncWebServerRequest {
 public:
  static constexpr size_t URL_BUF_SIZE = 513;
  httpd_req_t raw_{};

  const char* url_to(char* destination) {
    destination[0] = '\0';
    return destination;
  }
  int method() const { return HTTP_GET; }
  std::optional<std::string> get_header(const char*) const { return std::nullopt; }
  std::string arg(const char*) { return {}; }
  void requestAuthentication() {}
  void send(int, const char*, const char*) {}
  operator httpd_req_t*() { return &this->raw_; }
};

class AsyncWebHandler {
 public:
  virtual ~AsyncWebHandler() = default;
  virtual bool canHandle(AsyncWebServerRequest*) const { return false; }
  virtual void handleRequest(AsyncWebServerRequest*) {}
};

namespace esphome::web_server_base {

class WebServerBase {
 public:
  void add_handler(AsyncWebHandler*) {}
  uint32_t recovery_epoch() const { return 0; }
  bool is_recovery_active() const { return false; }
};

inline WebServerBase* global_web_server_base = nullptr;

}  // namespace esphome::web_server_base
