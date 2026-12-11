#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "esp_http_server.h"

namespace esphome::openquatt_common {

// String escaping differs per status route. Quotes and backslashes are always
// escaped. OMIT_CONTROLS drops newlines and every other control character
// below 0x20. ESCAPE_NEWLINE writes \n for a newline and drops the other
// control characters. FULL uses \u%04X for backspace and form feed.
enum class JsonStringEscape { OMIT_CONTROLS, ESCAPE_NEWLINE, FULL, FULL_SHORT_ESCAPES };

struct UnbudgetedJsonChunkCopy {
  void operator()() const {}
};

// Each request owns its buffer. By default it is inline. Routes using
// PsramBuffer choose their existing allocation policy before writing.
template <size_t BufferSize = 256U, typename Buffer = std::array<char, BufferSize>,
          typename BeforeCopy = UnbudgetedJsonChunkCopy>
class ChunkedJsonWriter : private BeforeCopy {
 public:
  explicit ChunkedJsonWriter(httpd_req_t* req, BeforeCopy before_copy = {}) : BeforeCopy(before_copy), req_(req) {}
  bool allocate_buffer() { return this->buffer_.allocate(BufferSize); }
  bool allocate_external_buffer() { return this->buffer_.allocate_external(BufferSize); }
  bool ready() const { return this->buffer_.data() != nullptr; }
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
  bool write_size(size_t value) {
    char buffer[3U * sizeof(size_t) + 1U];
    const int written = std::snprintf(buffer, sizeof(buffer), "%zu", value);
    return written > 0 && this->write_bytes_(buffer, static_cast<size_t>(written));
  }
  bool write_float(float value) {
    if (!std::isfinite(value)) return this->write_literal("null");
    char buffer[24];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.7g", static_cast<double>(value));
    return written > 0 && this->write_bytes_(buffer, static_cast<size_t>(written));
  }
  bool write_hex16(uint16_t value) {
    char buffer[7];
    const int written = std::snprintf(buffer, sizeof(buffer), "0x%04X", static_cast<unsigned>(value));
    return written > 0 && this->write_string(buffer, JsonStringEscape::FULL);
  }
  bool write_bool(bool value) { return this->write_literal(value ? "true" : "false"); }
  bool write_string(const char* value, JsonStringEscape escape = JsonStringEscape::FULL_SHORT_ESCAPES) {
    return this->write_string_(value == nullptr ? std::string_view{} : std::string_view(value), escape);
  }
  bool write_json_string(const char* value, size_t length) {
    return this->write_string_(std::string_view(value, length), JsonStringEscape::FULL_SHORT_ESCAPES);
  }
  bool flush() {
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
  bool finish() {
    const bool flushed = this->flush();
    if (!this->failed_) httpd_resp_send_chunk(this->req_, nullptr, 0);
    return flushed;
  }

 private:
  bool write_string_(std::string_view value, JsonStringEscape escape) {
    if (!this->write_char('"')) return false;
    const bool short_escapes = escape == JsonStringEscape::FULL_SHORT_ESCAPES;
    const bool full = short_escapes || escape == JsonStringEscape::FULL;
    for (const unsigned char c : value) {
      if (c == '"' || c == '\\') {
        // The recorder checks its work budget before each copy.
        if (!this->write_literal(c == '"' ? "\\\"" : "\\\\")) return false;
      } else if (c == '\n') {
        if (escape != JsonStringEscape::OMIT_CONTROLS && !this->write_literal("\\n")) return false;
      } else if (c == '\r') {
        if (full && !this->write_literal("\\r")) return false;
      } else if (c == '\t') {
        if (full && !this->write_literal("\\t")) return false;
      } else if (short_escapes && (c == '\b' || c == '\f')) {
        if (!this->write_literal(c == '\b' ? "\\b" : "\\f")) return false;
      } else if (c < 0x20U) {
        if (full) {
          char escaped[7];
          const int written = std::snprintf(escaped, sizeof(escaped), "\\u%04X", static_cast<unsigned>(c));
          if (written <= 0 || !this->write_bytes_(escaped, static_cast<size_t>(written))) return false;
        }
      } else if (!this->write_char(static_cast<char>(c))) {
        return false;
      }
    }
    return this->write_char('"');
  }

  static_assert(BufferSize > 0U, "A chunk must hold at least one byte");
  bool write_bytes_(const char* data, size_t length) {
    if (!this->ready()) return false;
    while (!this->failed_ && length > 0U) {
      static_cast<BeforeCopy&>(*this)();
      if (this->used_ == BufferSize && !this->flush()) return false;
      const size_t count = std::min(BufferSize - this->used_, length);
      std::memcpy(this->buffer_.data() + this->used_, data, count);
      this->used_ += count;
      data += count;
      length -= count;
    }
    return !this->failed_;
  }
  httpd_req_t* req_;
  Buffer buffer_{};
  size_t used_{0U};
  bool failed_{false};
};
}  // namespace esphome::openquatt_common
