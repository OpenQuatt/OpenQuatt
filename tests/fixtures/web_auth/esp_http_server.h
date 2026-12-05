#pragma once
#include <cstddef>
#include <functional>
#include <cstdlib>
#include <cstring>
#include "esphome/components/web_server_idf/web_server_idf.h"

using esp_err_t = int;
inline constexpr esp_err_t ESP_ERR_INVALID_ARG = -1;
inline void httpd_resp_set_status(AsyncWebServerRequest& request, const char* status) {
  request.pending_status = std::atoi(status);
}
inline constexpr int ESP_OK = 0;
inline int httpd_req_get_hdr_value_str(httpd_req_t* raw, const char* name, char* out, size_t capacity) {
  const auto value = raw->owner->get_header(name);
  if (!value || value->size() >= capacity) return -1;
  std::memcpy(out, value->c_str(), value->size() + 1);
  return ESP_OK;
}
inline int httpd_resp_set_status(httpd_req_t* raw, const char* status) {
  httpd_resp_set_status(*raw->owner, status);
  return ESP_OK;
}
inline int httpd_resp_set_type(httpd_req_t*, const char*) { return ESP_OK; }
inline int httpd_resp_set_hdr(httpd_req_t* raw, const char* name, const char* value) {
  raw->owner->response_headers[name] = value;
  return ESP_OK;
}
inline int httpd_resp_send(httpd_req_t* raw, const char* body, size_t) {
  raw->owner->send(raw->owner->pending_status, nullptr, body == nullptr ? "" : body);
  return ESP_OK;
}
inline int httpd_req_to_sockfd(httpd_req_t*) { return 1; }
inline bool test_queue_ok = true;
inline bool test_close_ok = true;
inline std::function<void()> test_httpd_work;
inline int httpd_queue_work(void*, void (*callback)(void*), void* argument) {
  if (!test_queue_ok) return -1;
  test_httpd_work = [=]() { callback(argument); };
  return ESP_OK;
}
inline int httpd_get_client_list(void*, size_t* count, int* sockets) {
  if (!test_close_ok) return -1;
  *count = 1;
  sockets[0] = 42;
  return ESP_OK;
}
