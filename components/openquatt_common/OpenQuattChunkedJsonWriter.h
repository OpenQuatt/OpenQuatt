#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "esp_http_server.h"

namespace esphome::openquatt_common {

// Newlines differ per status route: settings omits them, runtime frequency
// emits the JSON escape. Every other control character below 0x20 is omitted
// by both routes.
enum class JsonNewline { OMIT, ESCAPE };
// Small allocation-free JSON writer for chunked HTTP responses. The buffer is
// per request on the stack; no mutable state is shared between requests.
class ChunkedJsonWriter {
 public:
  explicit ChunkedJsonWriter(httpd_req_t* req) : req_(req) {}
  bool write_char(char value) { return this->write_bytes_(&value, 1U); }
  bool write_literal(const char* value) { return value == nullptr || this->write_bytes_(value, std::strlen(value)); }
  bool write_int(int32_t value) {
    char buffer[16];
    const int written = std::snprintf(buffer, sizeof(buffer), "%ld", static_cast<long>(value));
    return written > 0 && this->write_bytes_(buffer, static_cast<size_t>(written));
  }
  bool write_uint(uint32_t value) {
    char buffer[16];
    const int written = std::snprintf(buffer, sizeof(buffer), "%u", static_cast<unsigned>(value));
    return written > 0 && this->write_bytes_(buffer, static_cast<size_t>(written));
  }
  bool write_bool(bool value) { return this->write_literal(value ? "true" : "false"); }
  bool write_string(const char* value, JsonNewline newline) {
    if (!this->write_char('"')) return false;
    if (value != nullptr) {
      for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(value); *cursor != '\0'; ++cursor) {
        if (*cursor == '"' || *cursor == '\\') {
          if (!this->write_char('\\') || !this->write_char(static_cast<char>(*cursor))) return false;
        } else if (*cursor == '\n') {
          if (newline == JsonNewline::ESCAPE && !this->write_literal("\\n")) return false;
        } else if (*cursor >= 0x20U && !this->write_char(static_cast<char>(*cursor))) {
          return false;
        }
      }
    }
    return this->write_char('"');
  }
  bool finish() {
    const bool flushed = this->flush_();
    if (!this->failed_) httpd_resp_send_chunk(this->req_, nullptr, 0);
    return flushed;
  }

 private:
  static constexpr size_t BUFFER_SIZE = 256U;
  bool write_bytes_(const char* data, size_t length) {
    while (!this->failed_ && length > 0U) {
      if (this->used_ == BUFFER_SIZE && !this->flush_()) return false;
      const size_t count = std::min(BUFFER_SIZE - this->used_, length);
      std::memcpy(this->buffer_.data() + this->used_, data, count);
      this->used_ += count;
      data += count;
      length -= count;
    }
    return !this->failed_;
  }
  bool flush_() {
    if (this->failed_) return false;
    if (this->used_ == 0U) return true;
    if (httpd_resp_send_chunk(this->req_, this->buffer_.data(), static_cast<ssize_t>(this->used_)) != ESP_OK) {
      this->failed_ = true;
      this->used_ = 0U;
      return false;
    }
    this->used_ = 0U;
    return true;
  }

  httpd_req_t* req_;
  std::array<char, BUFFER_SIZE> buffer_{};
  size_t used_{0U};
  bool failed_{false};
};
}  // namespace esphome::openquatt_common
