#pragma once

#include <array>
#include <cstddef>
#include <cstring>
#include <sys/types.h>

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
constexpr esp_err_t ESP_FAIL = -1;
constexpr esp_err_t ESP_ERR_INVALID_ARG = 0x102;
constexpr const char* HTTPD_200 = "200 OK";

struct httpd_req_t {
  std::array<char, 65536> body{};
  std::size_t size{0};
  std::array<std::size_t, 256> chunk_sizes{};
  std::size_t chunk_count{0};
  int fail_chunk_at{0};
  int chunk_calls{0};
  int terminators{0};
};

inline esp_err_t httpd_resp_set_status(httpd_req_t*, const char*) { return ESP_OK; }
inline esp_err_t httpd_resp_set_type(httpd_req_t*, const char*) { return ESP_OK; }
inline esp_err_t httpd_resp_set_hdr(httpd_req_t*, const char*, const char*) { return ESP_OK; }
inline esp_err_t httpd_resp_send(httpd_req_t*, const char*, std::size_t) { return ESP_OK; }
inline int httpd_req_to_sockfd(httpd_req_t*) { return 7; }

inline esp_err_t httpd_resp_send_chunk(httpd_req_t* req, const char* data, ssize_t length) {
  ++req->chunk_calls;
  if (req->fail_chunk_at == req->chunk_calls) return ESP_FAIL;
  if (data == nullptr) {
    ++req->terminators;
    return ESP_OK;
  }
  if (length < 0 || req->chunk_count == req->chunk_sizes.size() ||
      req->size + static_cast<std::size_t>(length) > req->body.size()) {
    return ESP_FAIL;
  }
  std::memcpy(req->body.data() + req->size, data, static_cast<std::size_t>(length));
  req->size += static_cast<std::size_t>(length);
  req->chunk_sizes[req->chunk_count++] = static_cast<std::size_t>(length);
  return ESP_OK;
}
