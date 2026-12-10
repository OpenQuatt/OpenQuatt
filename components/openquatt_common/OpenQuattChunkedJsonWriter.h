#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "esp_http_server.h"

namespace esphome::openquatt_common {

// String escaping differs per status route. Quotes and backslashes are always
// escaped. OMIT_CONTROLS drops newlines and every other control character
// below 0x20. ESCAPE_NEWLINE writes \n for a newline and drops the other
// control characters. FULL also writes \r and \t short escapes and \u%04X
// for the remaining control characters.
enum class JsonStringEscape { OMIT_CONTROLS, ESCAPE_NEWLINE, FULL };

// Small allocation-free JSON writer for chunked HTTP responses. The buffer is
// per request on the stack; no mutable state is shared between requests. The
// buffer size is the chunk size: 256 bytes for the ODU status routes, 512
// bytes for the EEPROM dump responses.
template <size_t BufferSize = 256U>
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
  bool write_uint64(uint64_t value) {
    char buffer[24];
    const int written = std::snprintf(buffer, sizeof(buffer), "%llu", static_cast<unsigned long long>(value));
    return written > 0 && this->write_bytes_(buffer, static_cast<size_t>(written));
  }
  bool write_hex16(uint16_t value) {
    char buffer[7];
    const int written = std::snprintf(buffer, sizeof(buffer), "0x%04X", static_cast<unsigned>(value));
    return written > 0 && this->write_string(buffer, JsonStringEscape::FULL);
  }
  bool write_bool(bool value) { return this->write_literal(value ? "true" : "false"); }
  bool write_string(const char* value, JsonStringEscape escape) {
    if (!this->write_char('"')) return false;
    if (value != nullptr) {
      for (const unsigned char* cursor = reinterpret_cast<const unsigned char*>(value); *cursor != '\0'; ++cursor) {
        if (*cursor == '"' || *cursor == '\\') {
          if (!this->write_char('\\') || !this->write_char(static_cast<char>(*cursor))) return false;
        } else if (*cursor == '\n') {
          if (escape != JsonStringEscape::OMIT_CONTROLS && !this->write_literal("\\n")) return false;
        } else if (*cursor == '\r') {
          if (escape == JsonStringEscape::FULL && !this->write_literal("\\r")) return false;
        } else if (*cursor == '\t') {
          if (escape == JsonStringEscape::FULL && !this->write_literal("\\t")) return false;
        } else if (*cursor < 0x20U) {
          if (escape == JsonStringEscape::FULL) {
            char escaped[7];
            const int written = std::snprintf(escaped, sizeof(escaped), "\\u%04X", *cursor);
            if (written <= 0 || !this->write_bytes_(escaped, static_cast<size_t>(written))) return false;
          }
        } else if (!this->write_char(static_cast<char>(*cursor))) {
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
  static constexpr size_t BUFFER_SIZE = BufferSize;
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
