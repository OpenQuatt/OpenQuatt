#include "OpenQuattCloud.h"

#include <cstdio>
#include <cstring>

#include "OpenQuattHttpStatus.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/log.h"
#include "lwip/sockets.h"
#include "mbedtls/platform_util.h"

namespace esphome::openquatt_cloud {

namespace {

using openquatt_common::HttpStatus;
using openquatt_common::send_http_status;

bool same_origin(AsyncWebServerRequest* request) {
  const auto host = request->get_header("Host");
  if (!host || host->empty()) return false;
  for (const char* name : {"Origin", "Referer"}) {
    const auto header = request->get_header(name);
    if (!header) continue;
    const auto start = header->find("://");
    if (start == std::string::npos) return false;
    const auto end = header->find_first_of("/?#", start + 3);
    if (header->substr(start + 3, end == std::string::npos ? end : end - start - 3) != *host) return false;
  }
  return true;
}

bool host_allowed(AsyncWebServerRequest* request) {
  const auto host = request->get_header("Host");
  return host && policy::host_header_allowed(host->c_str(), host->size());
}

bool truthy(const std::string& value) { return value == "true" || value == "1" || value == "on"; }

class CloudHandler : public AsyncWebHandler {
 public:
  explicit CloudHandler(OpenQuattCloud* owner) : owner_(owner) {}

  bool canHandle(AsyncWebServerRequest* request) const override { return route_(request) != Route::NONE; }

  void handleRequest(AsyncWebServerRequest* request) override {
    const Route route = route_(request);
    if (!owner_->authenticated(request)) {
      request->requestAuthentication();
      return;
    }
    if (!owner_->available()) {
      send_http_status(*request, HttpStatus::SERVICE_UNAVAILABLE, R"({"ok":false,"error":"unavailable"})");
      return;
    }
    if (route != Route::STATUS) {
      const std::string token = owner_->csrf_token();
      if (!same_origin(request) || token.empty() || request->arg("csrf_token") != token) {
        send_http_status(*request, HttpStatus::FORBIDDEN, R"({"ok":false,"error":"forbidden"})");
        return;
      }
      // Changes and pairing codes need the controller's own address (see host_header_allowed).
      if (!host_allowed(request)) {
        send_http_status(*request, HttpStatus::FORBIDDEN, R"({"ok":false,"error":"host_not_allowed"})");
        return;
      }
    }
    if (!owner_->begin_http()) {
      send_http_status(*request, HttpStatus::TOO_MANY_REQUESTS, R"({"ok":false,"error":"busy"})");
      return;
    }
    struct Lease {
      OpenQuattCloud* owner;
      ~Lease() { owner->end_http(); }
    } lease{owner_};
    switch (route) {
      case Route::STATUS:
        if (!owner_->write_status(*request, host_allowed(request)))
          ESP_LOGW("openquatt.cloud", "Status response interrupted");
        return;
      case Route::SAVE:
        owner_->request_enabled(truthy(request->arg("enabled")));
        send_http_status(*request, HttpStatus::ACCEPTED, R"({"ok":true})");
        return;
      case Route::REMOTE:
        if (owner_->request_remote_control(truthy(request->arg("enabled")))) {
          send_http_status(*request, HttpStatus::ACCEPTED, R"({"ok":true})");
        } else {
          request->send(409, "application/json", R"({"ok":false,"error":"not_registered"})");
        }
        return;
      case Route::PAIR:
        handle_pair_(request);
        return;
      case Route::NONE:
        break;
    }
    request->send(404, "application/json", R"({"ok":false,"error":"not_found"})");
  }

 private:
  enum class Route : uint8_t { NONE, STATUS, SAVE, REMOTE, PAIR };

  // Keep decoded URL scratch out of response generation and mutation call chains.
  __attribute__((noinline)) static Route route_(AsyncWebServerRequest* request) {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    StringRef url = request->url_to(url_buf);
    if (request->method() == HTTP_GET && url == "/openquatt/cloud/status") return Route::STATUS;
    if (request->method() == HTTP_POST && url == "/openquatt/cloud/save") return Route::SAVE;
    if (request->method() == HTTP_POST && url == "/openquatt/cloud/remote") return Route::REMOTE;
    if (request->method() == HTTP_POST && url == "/openquatt/cloud/pair") return Route::PAIR;
    return Route::NONE;
  }

  // The pairing code is only ever returned here, to a same-origin POST with the CSRF token:
  // the web server allows cross-origin reads of every response.
  __attribute__((noinline)) void handle_pair_(AsyncWebServerRequest* request) {
    char code[12] = {};
    uint32_t remaining_s = 0;
    const char* error = nullptr;
    const auto result =
        owner_->request_pair_code(truthy(request->arg("fresh")), code, sizeof(code), remaining_s, error);
    char body[96];
    switch (result) {
      case OpenQuattCloud::PairResult::READY:
        std::snprintf(body, sizeof(body), R"({"ok":true,"code":"%s","expires_in_s":%u})", code,
                      static_cast<unsigned>(remaining_s));
        mbedtls_platform_zeroize(code, sizeof(code));
        request->send(200, "application/json", body);
        mbedtls_platform_zeroize(body, sizeof(body));
        return;
      case OpenQuattCloud::PairResult::PENDING:
        send_http_status(*request, HttpStatus::ACCEPTED, R"({"ok":true,"pending":true})");
        return;
      case OpenQuattCloud::PairResult::NOT_REGISTERED:
        request->send(409, "application/json", R"({"ok":false,"error":"not_registered"})");
        return;
      case OpenQuattCloud::PairResult::FAILED:
        std::snprintf(body, sizeof(body), R"({"ok":false,"error":"%s"})", error != nullptr ? error : "failed");
        request->send(409, "application/json", body);
        return;
      case OpenQuattCloud::PairResult::UNAVAILABLE:
        send_http_status(*request, HttpStatus::SERVICE_UNAVAILABLE, R"({"ok":false,"error":"unavailable"})");
        return;
    }
  }

  OpenQuattCloud* owner_;
};

const char* state_key(OpenQuattCloud::State state) {
  switch (state) {
    case OpenQuattCloud::State::OFF:
      return "off";
    case OpenQuattCloud::State::REGISTERING:
      return "registering";
    case OpenQuattCloud::State::REGISTERED:
      return "registered";
    case OpenQuattCloud::State::UNREGISTERING:
      return "unregistering";
  }
  return "off";
}

}  // namespace

void register_http_handler(OpenQuattCloud* owner) {
  if (web_server_base::global_web_server_base != nullptr)
    web_server_base::global_web_server_base->add_handler(new CloudHandler(owner));
}

// No secret and no pairing code: any website can read this response while web authentication
// is off.
bool OpenQuattCloud::write_status(httpd_req_t* req, bool host_allowed) {
  auto& state = storage_[0];
  Published snapshot;
  bool switching = false;
  bool switching_to = false;
  bool remote_switching = false;
  bool remote_control = false;
  {
    xSemaphoreTake(lock_, portMAX_DELAY);
    snapshot = published_;
    switching = inbox_.enabled_pending;
    switching_to = inbox_.enabled;
    remote_switching = inbox_.remote_pending;
    remote_control = remote_switching ? inbox_.remote_control : snapshot.remote_control;
    xSemaphoreGive(lock_);
  }
  mbedtls_platform_zeroize(snapshot.code, sizeof(snapshot.code));
  const std::string csrf = csrf_token();

  policy::Buffer out(state.status_json, sizeof(state.status_json));
  out.append(R"({"enabled":)");
  const bool enabled = switching ? switching_to : snapshot.registered || snapshot.state == State::REGISTERING;
  out.append(enabled ? "true" : "false");
  out.append(R"(,"state":)");
  policy::append_json_string(out, state_key(snapshot.state));
  out.append(R"(,"connected":)");
  out.append(snapshot.connected ? "true" : "false");
  out.append(R"(,"error":)");
  policy::append_json_string(out, snapshot.error);
  out.append(R"(,"switching":)");
  out.append(switching ? "true" : "false");
  // Missing in firmware without commands, so the web app only shows the switch where it works.
  if (chill_command_handler_) {
    out.append(R"(,"remote_control":)");
    out.append(remote_control ? "true" : "false");
    out.append(R"(,"remote_switching":)");
    out.append(remote_switching ? "true" : "false");
  }
  out.append(R"(,"pair_pending":)");
  out.append(snapshot.pair_pending ? "true" : "false");
  out.append(R"(,"auth_enabled":)");
  out.append(auth_enabled() ? "true" : "false");
  out.append(R"(,"host_allowed":)");
  out.append(host_allowed ? "true" : "false");
  out.append(R"(,"host":)");
  policy::append_json_string(out, host_);
  out.append(R"(,"csrf_token":)");
  policy::append_json_string(out, csrf.c_str());
  // Memory watermarks of the shared HTTPS worker for diagnostics; 0 until the first job.
  out.appendf(R"(,"worker_stack_min":%u,"internal_block_min":%u)", static_cast<unsigned>(snapshot.worker_stack_min),
              static_cast<unsigned>(snapshot.internal_block_min));
  out.append_char('}');
  if (!out.ok()) {
    send_http_status(req, HttpStatus::SERVICE_UNAVAILABLE, R"({"ok":false,"error":"status_too_large"})");
    return false;
  }
  const bool sent = httpd_resp_set_type(req, "application/json; charset=utf-8") == ESP_OK &&
                    httpd_resp_set_hdr(req, "Cache-Control", "no-store") == ESP_OK &&
                    httpd_resp_send(req, state.status_json, static_cast<ssize_t>(out.length())) == ESP_OK;
  if (!sent) shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
  return sent;
}

}  // namespace esphome::openquatt_cloud
