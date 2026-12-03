#include "web_server_base.h"
#if defined(USE_NETWORK) && !defined(USE_ZEPHYR)

namespace esphome::web_server_base {

WebServerBase* global_web_server_base = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void WebServerBase::add_handler(AsyncWebHandler* handler, bool require_configured_auth) {
#ifdef USE_WEBSERVER_AUTH
  // Registration order must not determine whether future runtime auth is enforced.
  handler = new internal::AuthMiddlewareHandler(handler, &credentials_, require_configured_auth);
#else
  if (require_configured_auth) return;
#endif
  this->add_handler_without_auth(handler);
}

void WebServerBase::add_handler_without_auth(AsyncWebHandler* handler) {
  this->handlers_.push_back(handler);
  if (this->server_ != nullptr) {
    this->server_->addHandler(handler);
  }
}

}  // namespace esphome::web_server_base
#endif
