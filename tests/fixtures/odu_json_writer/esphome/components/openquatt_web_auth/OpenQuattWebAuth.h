#pragma once

#include <string>

class AsyncWebServerRequest;

namespace esphome::openquatt_web_auth {

class OpenQuattWebAuth {
 public:
  std::string token_;
  std::string get_csrf_token() const { return this->token_; }
  bool request_is_authenticated(AsyncWebServerRequest*) const { return true; }
};

}  // namespace esphome::openquatt_web_auth
