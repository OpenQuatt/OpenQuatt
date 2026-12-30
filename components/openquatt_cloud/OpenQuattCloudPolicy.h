#pragma once

#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

// Header-only policy for the OpenQuatt Cloud client: persisted record layout, input validation,
// HTTP request building and response parsing, and a bounded JSON reader. No ESPHome or IDF
// dependencies, so host tests can include it.
namespace esphome::openquatt_cloud::policy {

constexpr size_t kDeviceIdLength = 36;  // Canonical UUID.
constexpr size_t kSecretMin = 32;
constexpr size_t kSecretMax = 64;
constexpr size_t kHostMax = 64;
constexpr size_t kPairCodeLength = 9;           // XXXX-XXXX.
constexpr uint32_t kRecordMagic = 0x4F51434CU;  // "OQCL"
constexpr uint16_t kRecordVersion = 1;
// The cloud issues codes for ten minutes; the device stops offering one a little earlier.
constexpr uint32_t kPairCodeLifetimeMs = 600000U;
constexpr uint32_t kPairCodeMarginMs = 30000U;

// Persisted in NVS namespace "oq_cloud". Fixed layout: changing it needs a new version.
struct Record {
  uint32_t magic;
  uint16_t version;
  uint8_t enabled;
  uint8_t remote_control;  // 1: commands from the cloud are carried out. Was reserved, so 0 in older records.
  char device_id[40];
  char secret[68];
  char mqtt_host[68];
  uint16_t mqtt_port;
  uint16_t reserved1;
};
static_assert(sizeof(Record) == 188, "cloud record layout is persisted");

// ---------------------------------------------------------------------------
// Bounded text buffer
// ---------------------------------------------------------------------------

class Buffer {
 public:
  Buffer(char* data, size_t capacity) : data_(data), capacity_(capacity) {
    if (capacity_ > 0) data_[0] = '\0';
  }

  void append(const char* text) { append(text, std::strlen(text)); }

  void append(const char* text, size_t length) {
    if (!ok_ || length >= capacity_ - length_) {
      ok_ = false;
      return;
    }
    std::memcpy(data_ + length_, text, length);
    length_ += length;
    data_[length_] = '\0';
  }

  void append_char(char value) { append(&value, 1); }

  void fail() { ok_ = false; }

  void appendf(const char* format, ...) __attribute__((format(printf, 2, 3))) {
    if (!ok_) return;
    va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(data_ + length_, capacity_ - length_, format, args);
    va_end(args);
    if (written < 0 || static_cast<size_t>(written) >= capacity_ - length_) {
      ok_ = false;
      data_[length_] = '\0';
      return;
    }
    length_ += static_cast<size_t>(written);
  }

  bool ok() const { return ok_; }
  size_t length() const { return length_; }
  const char* c_str() const { return data_; }

  // For a writer that copies straight in after the text: `space()` bytes, its NUL included. commit()
  // then adds what it wrote.
  char* end() { return data_ + length_; }
  size_t space() const { return ok_ ? capacity_ - length_ : 0; }
  void commit(size_t written) {
    if (!ok_ || written >= capacity_ - length_) {
      ok_ = false;
      return;
    }
    length_ += written;
    data_[length_] = '\0';
  }

 private:
  char* data_;
  size_t capacity_;
  size_t length_{0};
  bool ok_{true};
};

inline void append_json_string(Buffer& out, const char* value) {
  out.append_char('"');
  for (const char* cursor = value; *cursor != '\0'; ++cursor) {
    const auto c = static_cast<unsigned char>(*cursor);
    if (c == '"' || c == '\\') {
      out.append_char('\\');
      out.append_char(static_cast<char>(c));
    } else if (c < 0x20) {
      out.appendf("\\u%04x", c);
    } else {
      out.append_char(static_cast<char>(c));
    }
  }
  out.append_char('"');
}

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

inline bool is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

// The cloud only accepts its canonical, lower-case UUID form.
inline bool valid_device_id(const char* value) {
  if (std::strlen(value) != kDeviceIdLength) return false;
  for (size_t index = 0; index < kDeviceIdLength; ++index) {
    const char c = value[index];
    if (index == 8 || index == 13 || index == 18 || index == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

// Printable ASCII without characters that would need escaping in JSON or Basic auth.
inline bool valid_secret(const char* value) {
  const size_t length = std::strlen(value);
  if (length < kSecretMin || length > kSecretMax) return false;
  for (size_t index = 0; index < length; ++index) {
    const char c = value[index];
    if (c <= ' ' || c > '~' || c == '"' || c == '\\' || c == ':') return false;
  }
  return true;
}

inline bool in_pair_alphabet(char c) {
  return (c >= '2' && c <= '9') || (c >= 'A' && c <= 'Z' && c != 'I' && c != 'O');
}

inline bool valid_pair_code(const char* value) {
  if (std::strlen(value) != kPairCodeLength || value[4] != '-') return false;
  for (size_t index = 0; index < kPairCodeLength; ++index) {
    if (index != 4 && !in_pair_alphabet(value[index])) return false;
  }
  return true;
}

inline bool valid_hostname(const char* value) {
  const size_t length = std::strlen(value);
  if (length == 0 || length > kHostMax || value[0] == '.' || value[0] == '-' || value[length - 1] == '.') return false;
  for (size_t index = 0; index < length; ++index) {
    const char c = value[index];
    const bool allowed =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
    if (!allowed) return false;
  }
  return true;
}

inline bool valid_record(const Record& record) {
  if (record.magic != kRecordMagic || record.version != kRecordVersion) return false;
  if (record.device_id[sizeof(record.device_id) - 1] != '\0' || record.secret[sizeof(record.secret) - 1] != '\0' ||
      record.mqtt_host[sizeof(record.mqtt_host) - 1] != '\0') {
    return false;
  }
  return record.enabled <= 1U && valid_device_id(record.device_id) && valid_secret(record.secret) &&
         valid_hostname(record.mqtt_host) && record.mqtt_port != 0U;
}

// Local web requests that change cloud state must name the controller by IP address, an mDNS
// name (*.local) or a single-label name. A browser page served from another domain that rebinds
// its DNS to the controller's address keeps that domain in the Host header, so it cannot read a
// pairing code or switch the cloud on, even while web authentication is off.
inline bool host_header_allowed(const char* host, size_t length) {
  if (length == 0 || length > 255) return false;
  if (host[0] == '[') {
    // IPv6 literal, optionally with a port.
    const char* end = static_cast<const char*>(std::memchr(host, ']', length));
    if (end == nullptr || end == host + 1) return false;
    for (const char* cursor = host + 1; cursor < end; ++cursor) {
      if (!is_hex(*cursor) && *cursor != ':' && *cursor != '.') return false;
    }
    const size_t rest = length - static_cast<size_t>(end - host) - 1;
    if (rest == 0) return true;
    if (end[1] != ':' || rest < 2) return false;
    for (size_t index = 2; index <= rest; ++index) {
      if (end[index] < '0' || end[index] > '9') return false;
    }
    return true;
  }
  size_t name_length = length;
  const char* colon = static_cast<const char*>(std::memchr(host, ':', length));
  if (colon != nullptr) {
    name_length = static_cast<size_t>(colon - host);
    if (name_length == 0 || name_length + 1 == length) return false;
    for (const char* cursor = colon + 1; cursor < host + length; ++cursor) {
      if (*cursor < '0' || *cursor > '9') return false;
    }
  }
  bool digits_and_dots = true;
  size_t dots = 0;
  for (size_t index = 0; index < name_length; ++index) {
    const char c = host[index];
    const bool label = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    if (c == '.') {
      ++dots;
      if (index == 0 || index + 1 == name_length || host[index - 1] == '.') return false;
    } else if (!label) {
      return false;
    }
    if (c != '.' && (c < '0' || c > '9')) digits_and_dots = false;
  }
  if (digits_and_dots) return dots == 3;  // IPv4 literal.
  if (dots == 0) return true;             // Single-label name, e.g. via the router's DNS.
  constexpr const char kLocal[] = ".local";
  constexpr size_t kLocalLength = sizeof(kLocal) - 1;
  if (name_length <= kLocalLength) return false;
  for (size_t index = 0; index < kLocalLength; ++index) {
    char c = host[name_length - kLocalLength + index];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != kLocal[index]) return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// HTTP
// ---------------------------------------------------------------------------

inline void append_base64(Buffer& out, const uint8_t* data, size_t length) {
  static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  for (size_t index = 0; index < length; index += 3) {
    const uint32_t a = data[index];
    const uint32_t b = index + 1 < length ? data[index + 1] : 0U;
    const uint32_t c = index + 2 < length ? data[index + 2] : 0U;
    const uint32_t triple = (a << 16) | (b << 8) | c;
    out.append_char(kAlphabet[(triple >> 18) & 0x3F]);
    out.append_char(kAlphabet[(triple >> 12) & 0x3F]);
    out.append_char(index + 1 < length ? kAlphabet[(triple >> 6) & 0x3F] : '=');
    out.append_char(index + 2 < length ? kAlphabet[triple & 0x3F] : '=');
  }
}

struct RequestTarget {
  const char* method;
  const char* path;
};

constexpr RequestTarget kRegister{"POST", "/api/v1/device/registration"};
constexpr RequestTarget kUnregister{"DELETE", "/api/v1/device/registration"};
constexpr RequestTarget kPairingCode{"POST", "/api/v1/device/pairing-code"};
constexpr RequestTarget kCheckIn{"POST", "/api/v1/device/check-in"};
constexpr RequestTarget kLearning{"POST", "/api/v1/device/learning"};

// The request line and headers of one HTTP/1.1 request; the body follows separately. With a
// device ID and secret it adds HTTP Basic authentication; the caller wipes the buffer afterwards.
inline bool build_request_head(Buffer& out, const RequestTarget& target, const char* host, const char* firmware_version,
                               size_t body_length, const char* device_id, const char* secret, bool keep_alive) {
  out.appendf("%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: OpenQuatt/%s\r\nAccept: application/json\r\n", target.method,
              target.path, host, firmware_version);
  if (device_id != nullptr && secret != nullptr) {
    char credentials[kDeviceIdLength + 1 + kSecretMax + 1];
    const int length = std::snprintf(credentials, sizeof(credentials), "%s:%s", device_id, secret);
    out.append("Authorization: Basic ");
    if (length > 0 && static_cast<size_t>(length) < sizeof(credentials)) {
      append_base64(out, reinterpret_cast<const uint8_t*>(credentials), static_cast<size_t>(length));
    } else {
      out.fail();
    }
    // Wipe through a volatile pointer so the compiler keeps the stores.
    volatile char* wipe = credentials;
    for (size_t index = 0; index < sizeof(credentials); ++index) wipe[index] = 0;
    out.append("\r\n");
  }
  if (body_length > 0) out.append("Content-Type: application/json\r\n");
  out.appendf("Content-Length: %u\r\nConnection: %s\r\n\r\n", static_cast<unsigned>(body_length),
              keep_alive ? "keep-alive" : "close");
  return out.ok();
}

// One HTTP/1.1 request with Connection: close, body included.
inline bool build_request(Buffer& out, const RequestTarget& target, const char* host, const char* firmware_version,
                          const char* body, const char* device_id = nullptr, const char* secret = nullptr) {
  const size_t body_length = body != nullptr ? std::strlen(body) : 0;
  if (!build_request_head(out, target, host, firmware_version, body_length, device_id, secret, false)) return false;
  if (body_length > 0) out.append(body, body_length);
  return out.ok();
}

// The body of a JSON response, after headers and any chunked transfer encoding.
struct HttpResponse {
  int status{0};
  const char* body{nullptr};
  size_t body_length{0};
};

inline bool header_name_is(const char* line, size_t length, const char* name) {
  const size_t name_length = std::strlen(name);
  if (length <= name_length || line[name_length] != ':') return false;
  for (size_t index = 0; index < name_length; ++index) {
    char c = line[index];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != name[index]) return false;
  }
  return true;
}

inline bool header_value_contains(const char* line, size_t length, const char* needle) {
  const size_t needle_length = std::strlen(needle);
  for (size_t start = 0; start + needle_length <= length; ++start) {
    bool match = true;
    for (size_t index = 0; index < needle_length && match; ++index) {
      char c = line[start + index];
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      match = c == needle[index];
    }
    if (match) return true;
  }
  return false;
}

// The server asked to close the connection after this response.
inline bool response_closes(const char* data, size_t length) {
  size_t cursor = 0;
  while (cursor + 1 < length && !(data[cursor] == '\r' && data[cursor + 1] == '\n')) ++cursor;
  cursor += 2;
  while (cursor + 1 < length) {
    size_t end = cursor;
    while (end + 1 < length && !(data[end] == '\r' && data[end + 1] == '\n')) ++end;
    if (end == cursor || end + 1 >= length) return false;
    if (header_name_is(data + cursor, end - cursor, "connection") &&
        header_value_contains(data + cursor, end - cursor, "close")) {
      return true;
    }
    cursor = end + 2;
  }
  return false;
}

// True once `data` holds a whole response: headers plus Content-Length bytes, or the last
// chunk of a chunked body. Without either, only the server closing the connection ends it.
inline bool response_complete(const char* data, size_t length) {
  size_t header_end = 0;
  for (size_t index = 0; index + 3 < length; ++index) {
    if (data[index] == '\r' && data[index + 1] == '\n' && data[index + 2] == '\r' && data[index + 3] == '\n') {
      header_end = index + 4;
      break;
    }
  }
  if (header_end == 0) return false;
  size_t cursor = 0;
  while (cursor + 1 < header_end && !(data[cursor] == '\r' && data[cursor + 1] == '\n')) ++cursor;
  cursor += 2;
  while (cursor + 2 < header_end) {
    size_t end = cursor;
    while (end + 1 < header_end && !(data[end] == '\r' && data[end + 1] == '\n')) ++end;
    const char* line = data + cursor;
    const size_t line_length = end - cursor;
    if (header_name_is(line, line_length, "transfer-encoding") && header_value_contains(line, line_length, "chunked")) {
      return length - header_end >= 5 && std::memcmp(data + length - 5, "0\r\n\r\n", 5) == 0 &&
             (length - header_end == 5 || data[length - 6] == '\n');
    }
    if (header_name_is(line, line_length, "content-length")) {
      size_t value = 0;
      for (size_t index = 15; index < line_length; ++index) {
        const char c = line[index];
        if (c >= '0' && c <= '9') value = value * 10 + static_cast<size_t>(c - '0');
        if (value > 1000000U) return false;
      }
      return length - header_end >= value;
    }
    cursor = end + 2;
  }
  // 204 and 304 never carry a body.
  return length >= 12 && (std::memcmp(data + 9, "204", 3) == 0 || std::memcmp(data + 9, "304", 3) == 0);
}

// Parses a complete response held in `data` (read until the server closed the connection).
// Chunked bodies are decoded in place. Returns false for anything malformed or truncated.
inline bool parse_response(char* data, size_t length, HttpResponse& response) {
  response = HttpResponse{};
  if (length < 12 || std::memcmp(data, "HTTP/1.", 7) != 0 || data[8] != ' ') return false;
  int status = 0;
  for (size_t index = 9; index < 12; ++index) {
    if (data[index] < '0' || data[index] > '9') return false;
    status = status * 10 + (data[index] - '0');
  }
  bool chunked = false;
  bool has_length = false;
  size_t content_length = 0;
  size_t cursor = 0;
  // Skip the status line.
  while (cursor + 1 < length && !(data[cursor] == '\r' && data[cursor + 1] == '\n')) ++cursor;
  if (cursor + 1 >= length) return false;
  cursor += 2;
  for (;;) {
    size_t end = cursor;
    while (end + 1 < length && !(data[end] == '\r' && data[end + 1] == '\n')) ++end;
    if (end + 1 >= length) return false;  // Headers never finished.
    if (end == cursor) {
      cursor += 2;
      break;
    }
    const char* line = data + cursor;
    const size_t line_length = end - cursor;
    if (header_name_is(line, line_length, "transfer-encoding") && header_value_contains(line, line_length, "chunked")) {
      chunked = true;
    } else if (header_name_is(line, line_length, "content-length")) {
      size_t value = 0;
      bool digits = false;
      for (size_t index = 15; index < line_length; ++index) {
        const char c = line[index];
        if (c == ' ' || c == '\t') continue;
        if (c < '0' || c > '9' || value > 1000000U) return false;
        value = value * 10 + static_cast<size_t>(c - '0');
        digits = true;
      }
      if (!digits) return false;
      has_length = true;
      content_length = value;
    }
    cursor = end + 2;
  }
  char* body = data + cursor;
  size_t available = length - cursor;
  if (chunked) {
    size_t read = 0;
    size_t written = 0;
    for (;;) {
      size_t size = 0;
      bool digits = false;
      while (read < available && is_hex(body[read])) {
        const char c = body[read++];
        const size_t digit = c <= '9' ? static_cast<size_t>(c - '0') : static_cast<size_t>((c | 0x20) - 'a' + 10);
        if (size > 0xFFFFFU) return false;
        size = size * 16 + digit;
        digits = true;
      }
      if (!digits) return false;
      while (read + 1 < available && !(body[read] == '\r' && body[read + 1] == '\n')) ++read;  // Extensions.
      if (read + 1 >= available) return false;
      read += 2;
      if (size == 0) break;
      if (size > available - read || available - read - size < 2) return false;
      std::memmove(body + written, body + read, size);
      written += size;
      read += size;
      if (body[read] != '\r' || body[read + 1] != '\n') return false;
      read += 2;
    }
    available = written;
  } else if (has_length) {
    if (content_length > available) return false;
    available = content_length;
  }
  response.status = status;
  response.body = body;
  response.body_length = available;
  return true;
}

// ---------------------------------------------------------------------------
// Bounded JSON reader
// ---------------------------------------------------------------------------

struct JsonValue {
  enum class Type : uint8_t { NONE, STRING, NUMBER, LITERAL, OBJECT, ARRAY };
  Type type{Type::NONE};
  const char* start{nullptr};  // Strings: without quotes, escapes kept.
  size_t length{0};
};

class JsonReader {
 public:
  JsonReader(const char* data, size_t length) : data_(data), length_(length) {}

  // Finds item `index` of the array at a dotted object path. Values inside the item stay opaque:
  // read them with a reader over the item.
  bool find_item(const char* path, size_t index, JsonValue& out) {
    JsonValue array;
    if (!find(path, array) || array.type != JsonValue::Type::ARRAY) return false;
    pos_ = static_cast<size_t>(array.start - data_) + 1;
    found_ = false;
    out_ = &out;
    std::memset(path_depth_ok_, 0, sizeof(path_depth_ok_));
    for (size_t item = 0;; ++item) {
      skip_ws_();
      if (pos_ >= length_ || data_[pos_] == ']') return false;
      if (!value_(1, item == index)) return false;
      if (found_) return true;
      skip_ws_();
      if (pos_ >= length_ || data_[pos_] != ',') return false;
      ++pos_;
    }
  }

  // Finds a value by a dotted object path such as "mqtt.host". Arrays are skipped.
  bool find(const char* path, JsonValue& out) {
    pos_ = 0;
    path_ = path;
    found_ = false;
    out_ = &out;
    std::memset(path_depth_ok_, 0, sizeof(path_depth_ok_));
    skip_ws_();
    if (!value_(0, path_matches_root_())) return false;
    skip_ws_();
    return pos_ == length_ && found_;
  }

 private:
  static constexpr int kMaxDepth = 8;

  bool path_matches_root_() const { return path_[0] == '\0'; }

  void skip_ws_() {
    while (pos_ < length_ && (data_[pos_] == ' ' || data_[pos_] == '\t' || data_[pos_] == '\r' || data_[pos_] == '\n'))
      ++pos_;
  }

  // Parses one value. `target` is true when this value sits at the requested path.
  bool value_(int depth, bool target) {
    if (depth > kMaxDepth || pos_ >= length_) return false;
    const size_t start = pos_;
    const char c = data_[pos_];
    JsonValue value;
    if (c == '{') {
      if (!object_(depth)) return false;
      value.type = JsonValue::Type::OBJECT;
    } else if (c == '[') {
      if (!array_(depth)) return false;
      value.type = JsonValue::Type::ARRAY;
    } else if (c == '"') {
      size_t string_start = 0;
      size_t string_length = 0;
      if (!string_(string_start, string_length)) return false;
      value.type = JsonValue::Type::STRING;
      value.start = data_ + string_start;
      value.length = string_length;
    } else if (c == '-' || (c >= '0' && c <= '9')) {
      while (pos_ < length_ && (data_[pos_] == '-' || data_[pos_] == '+' || data_[pos_] == '.' || data_[pos_] == 'e' ||
                                data_[pos_] == 'E' || (data_[pos_] >= '0' && data_[pos_] <= '9')))
        ++pos_;
      value.type = JsonValue::Type::NUMBER;
    } else if (literal_("true") || literal_("false") || literal_("null")) {
      value.type = JsonValue::Type::LITERAL;
    } else {
      return false;
    }
    if (value.type != JsonValue::Type::STRING) {
      value.start = data_ + start;
      value.length = pos_ - start;
    }
    if (target && !found_) {
      *out_ = value;
      found_ = true;
    }
    return true;
  }

  bool literal_(const char* word) {
    const size_t length = std::strlen(word);
    if (length_ - pos_ < length || std::memcmp(data_ + pos_, word, length) != 0) return false;
    pos_ += length;
    return true;
  }

  bool string_(size_t& start, size_t& length) {
    ++pos_;  // Opening quote.
    start = pos_;
    while (pos_ < length_) {
      const char c = data_[pos_];
      if (c == '"') {
        length = pos_ - start;
        ++pos_;
        return true;
      }
      if (static_cast<unsigned char>(c) < 0x20) return false;
      if (c == '\\') {
        if (pos_ + 1 >= length_) return false;
        pos_ += 2;
        continue;
      }
      ++pos_;
    }
    return false;
  }

  // The path segment this object's members are compared with, or null when off the path.
  bool object_(int depth) {
    ++pos_;  // '{'
    skip_ws_();
    if (pos_ < length_ && data_[pos_] == '}') {
      ++pos_;
      return true;
    }
    const char* segment = segment_for_depth_(depth);
    for (;;) {
      skip_ws_();
      if (pos_ >= length_ || data_[pos_] != '"') return false;
      size_t key_start = 0;
      size_t key_length = 0;
      if (!string_(key_start, key_length)) return false;
      skip_ws_();
      if (pos_ >= length_ || data_[pos_] != ':') return false;
      ++pos_;
      skip_ws_();
      bool on_path = false;
      bool target = false;
      if (segment != nullptr) {
        const size_t segment_length = segment_length_(segment);
        on_path = key_length == segment_length && std::memcmp(data_ + key_start, segment, key_length) == 0;
        target = on_path && segment[segment_length] == '\0';
      }
      if (on_path && !target) path_depth_ok_[depth + 1] = true;
      if (!value_(depth + 1, target)) return false;
      path_depth_ok_[depth + 1] = false;
      skip_ws_();
      if (pos_ >= length_) return false;
      if (data_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (data_[pos_] == '}') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  bool array_(int depth) {
    ++pos_;  // '['
    skip_ws_();
    if (pos_ < length_ && data_[pos_] == ']') {
      ++pos_;
      return true;
    }
    for (;;) {
      skip_ws_();
      if (!value_(depth + 1, false)) return false;
      skip_ws_();
      if (pos_ >= length_) return false;
      if (data_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (data_[pos_] == ']') {
        ++pos_;
        return true;
      }
      return false;
    }
  }

  // Segment `depth` of the dotted path, valid only while every parent object was on the path.
  const char* segment_for_depth_(int depth) const {
    if (depth > 0 && !path_depth_ok_[depth]) return nullptr;
    const char* segment = path_;
    for (int index = 0; index < depth; ++index) {
      const char* dot = std::strchr(segment, '.');
      if (dot == nullptr) return nullptr;
      segment = dot + 1;
    }
    return segment;
  }

  static size_t segment_length_(const char* segment) {
    const char* dot = std::strchr(segment, '.');
    return dot == nullptr ? std::strlen(segment) : static_cast<size_t>(dot - segment);
  }

  const char* data_;
  size_t length_;
  size_t pos_{0};
  const char* path_{""};
  bool found_{false};
  JsonValue* out_{nullptr};
  bool path_depth_ok_[kMaxDepth + 2]{};
};

// Copies a JSON string value without escapes. Returns false for escapes, empty or too long
// values: every string this client reads is plain ASCII.
inline bool copy_plain_string(const JsonValue& value, char* out, size_t size) {
  if (value.type != JsonValue::Type::STRING || value.length == 0 || value.length >= size) return false;
  for (size_t index = 0; index < value.length; ++index) {
    if (value.start[index] == '\\') return false;
  }
  std::memcpy(out, value.start, value.length);
  out[value.length] = '\0';
  return true;
}

inline bool read_port(const JsonValue& value, uint16_t& port) {
  if (value.type != JsonValue::Type::NUMBER || value.length == 0 || value.length > 5) return false;
  uint32_t result = 0;
  for (size_t index = 0; index < value.length; ++index) {
    const char c = value.start[index];
    if (c < '0' || c > '9') return false;
    result = result * 10 + static_cast<uint32_t>(c - '0');
  }
  if (result == 0 || result > 65535U) return false;
  port = static_cast<uint16_t>(result);
  return true;
}

// ---------------------------------------------------------------------------
// Cloud responses
// ---------------------------------------------------------------------------

struct Registration {
  char device_id[40];
  char secret[68];
  char mqtt_host[68];
  uint16_t mqtt_port;
  char pairing_code[12];
};

// POST /api/v1/device/registration → 201 with credentials, broker and a first pairing code.
inline bool parse_registration(const char* body, size_t length, Registration& out) {
  std::memset(&out, 0, sizeof(out));
  JsonReader reader(body, length);
  JsonValue value;
  bool ok = reader.find("device_id", value) && copy_plain_string(value, out.device_id, sizeof(out.device_id)) &&
            valid_device_id(out.device_id) && reader.find("secret", value) &&
            copy_plain_string(value, out.secret, sizeof(out.secret)) && valid_secret(out.secret) &&
            reader.find("mqtt.host", value) && copy_plain_string(value, out.mqtt_host, sizeof(out.mqtt_host)) &&
            valid_hostname(out.mqtt_host) && reader.find("mqtt.port", value) && read_port(value, out.mqtt_port);
  // The first code is optional: a new one can always be requested.
  if (ok && reader.find("pairing_code.code", value) &&
      !(copy_plain_string(value, out.pairing_code, sizeof(out.pairing_code)) && valid_pair_code(out.pairing_code))) {
    out.pairing_code[0] = '\0';
  }
  if (!ok) {
    volatile char* wipe = reinterpret_cast<char*>(&out);
    for (size_t index = 0; index < sizeof(out); ++index) wipe[index] = 0;
  }
  return ok;
}

// POST /api/v1/device/pairing-code → 201 {"code": "...", "expires_at": "..."}.
inline bool parse_pairing_code(const char* body, size_t length, char* code, size_t size) {
  JsonReader reader(body, length);
  JsonValue value;
  if (!reader.find("code", value) || !copy_plain_string(value, code, size) || !valid_pair_code(code)) {
    if (size > 0) code[0] = '\0';
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// Check-in (POST /api/v1/device/check-in)
// ---------------------------------------------------------------------------

constexpr uint16_t kCheckInMinS = 5;
constexpr uint16_t kCheckInMaxS = 300;
constexpr uint16_t kCheckInDefaultS = 30;
// Room for a Duo status with its Chills, a history answer and a few incidents in one check-in. When
// the incident list is long as well, the check-in falls back to leaving parts out (see build_check_in_).
constexpr size_t kCheckInBodyMax = 8192;
constexpr size_t kMaxAnswers = 8;         // Requests the client remembers until it has answered them.
constexpr size_t kAnswersPerCheckIn = 4;  // The cloud accepts at most this many per check-in.
constexpr size_t kMaxRequestsScanned = 16;
constexpr size_t kCommandsPerReply = 4;   // The cloud hands out at most this many per check-in.
constexpr size_t kMaxCommandResults = 8;  // Results the client remembers until the cloud has them.
constexpr size_t kResultsPerCheckIn = 4;  // The cloud accepts at most this many per check-in.

// -1 means unknown and becomes null. The details after power_th_w are what the web app's
// technical schematic of an outdoor unit shows.
struct HeatPumpSnapshot {
  int8_t running{-1};
  float compressor_hz{NAN};
  int8_t defrost{-1};
  float power_el_w{NAN};
  float power_th_w{NAN};
  float compressor_hz_demand{NAN};
  float water_in_temp{NAN};
  float water_out_temp{NAN};
  float flow_lph{NAN};
  float outside_temp{NAN};
  float fan_rpm{NAN};
  float condenser_pressure_bar{NAN};
  float evaporator_pressure_bar{NAN};
  float discharge_temp{NAN};
  float suction_temp{NAN};
  float inner_coil_temp{NAN};
  float evaporator_coil_temp{NAN};
  float eev_steps{NAN};
  int8_t four_way_valve{-1};
  int8_t crankcase_heater{-1};
  int8_t bottom_plate_heater{-1};
};

constexpr size_t kChillsMax = 2;      // The Chill slots the firmware has (oq_chill_coordination.yaml).
constexpr size_t kChillNameMax = 24;  // Bytes, as the "Chill N naam" text allows.

// One paired Chill (a slot with a controller id). -1 means unknown and becomes null; names are
// static protocol names from the mappers below, except `name`, the user's label.
struct ChillSnapshot {
  uint8_t slot{0};  // 1-based, stable: the slot a later command would address.
  char name[kChillNameMax + 1]{};
  int8_t enabled{-1};
  int8_t commissioned{-1};
  const char* link{nullptr};
  const char* mode{nullptr};  // What OpenQuatt commands: off, cooling or heating.
  int8_t running{-1};
  const char* manual_mode{nullptr};
  float setpoint{NAN};
  const char* fan{nullptr};
  float room_temp{NAN};
  float humidity{NAN};
  float water_in_temp{NAN};
  float water_out_temp{NAN};
  int8_t flow_ok{-1};
  int8_t fault{-1};
  const char* attention{nullptr};
  int32_t attention_min{-1};
  const char* water_tank{nullptr};
  int8_t hookup_reversed{-1};
  const char* on_mode{nullptr};  // What switching it on gives: cool or heat.
  const char* blocked{nullptr};  // Why OpenQuatt keeps a switched-on unit off.
};

// The values of one `state` message, gathered on the main loop.
struct StateSnapshot {
  const char* mode{nullptr};
  float room_temp{NAN};
  float room_setpoint{NAN};
  float outside_temp{NAN};
  float supply_temp{NAN};
  float return_temp{NAN};
  float flow_lph{NAN};
  float power_el_w{NAN};
  float power_th_w{NAN};
  float cop{NAN};
  int8_t boiler_active{-1};
  int8_t silent_active{-1};
  uint8_t heat_pump_count{0};
  HeatPumpSnapshot heat_pumps[2];
  int16_t incidents_active{-1};  // Current incidents; -1 while unknown.
  // What the controller aims for now.
  float supply_target{NAN};
  float power_demand_w{NAN};
  // `installation`; strings are static protocol names from the mappers below.
  const char* strategy{nullptr};
  const char* boiler{nullptr};
  int8_t cooling_enabled{-1};
  const char* connection{nullptr};
  float wifi_rssi_dbm{NAN};
  // Chills: why the heat pumps run for them, the master switch and every paired unit.
  const char* chill_help{nullptr};
  int8_t chill_support{-1};
  uint8_t chill_count{0};
  ChillSnapshot chills[kChillsMax];
  int8_t remote_control{-1};  // Filled by the component: whether commands are carried out.
};

// Protocol strategy from the "Heating Control Mode" option.
inline const char* strategy_name(const char* option) {
  if (option == nullptr) return nullptr;
  if (std::strcmp(option, "Power House") == 0) return "power_house";
  if (std::strcmp(option, "Water Temperature Control (heating curve)") == 0) return "heating_curve";
  return nullptr;
}

// "none" without an auxiliary heat source, else how the boiler is driven ("Boiler connection").
inline const char* boiler_name(int8_t present, const char* connection_option) {
  if (present < 0) return nullptr;
  if (present == 0) return "none";
  if (connection_option == nullptr) return nullptr;
  if (std::strcmp(connection_option, "OpenTherm") == 0) return "opentherm";
  if (std::strcmp(connection_option, "R1") == 0) return "relay";
  return nullptr;
}

// The active network link as the connection manager reports it.
inline const char* connection_name(const char* active) {
  if (active == nullptr) return nullptr;
  if (std::strcmp(active, "WiFi") == 0) return "wifi";
  if (std::strcmp(active, "Ethernet") == 0) return "ethernet";
  return nullptr;
}

// Protocol name of "Chill warmtepomphulp" (oq_chill::heat_pump_help_name).
inline const char* chill_help_name(const char* published) {
  if (published == nullptr) return nullptr;
  if (std::strcmp(published, "geen") == 0) return "none";
  if (std::strcmp(published, "alleen chill") == 0) return "chill_only";
  if (std::strcmp(published, "met huis") == 0) return "with_house";
  return nullptr;
}

// The command mode a slot gets (0 off, 1 cool, 2 heat, as oq_chill_cmd_mode_N).
inline const char* chill_mode_name(float command_mode) {
  if (!std::isfinite(command_mode)) return nullptr;
  const int mode = static_cast<int>(std::lround(command_mode));
  if (mode == 0) return "off";
  if (mode == 1) return "cooling";
  if (mode == 2) return "heating";
  return nullptr;
}

// The "Chill N handmatige modus" option.
inline const char* chill_manual_mode_name(const char* option) {
  if (option == nullptr) return nullptr;
  if (std::strcmp(option, "auto") == 0) return "auto";
  if (std::strcmp(option, "uit") == 0) return "off";
  if (std::strcmp(option, "koelen") == 0) return "cool";
  if (std::strcmp(option, "verwarmen") == 0) return "heat";
  return nullptr;
}

// The "Chill N blokkade" text.
inline const char* chill_blocked_name(const char* published) {
  if (published == nullptr) return nullptr;
  if (std::strcmp(published, "geen") == 0) return "none";
  if (std::strcmp(published, "niet in bedrijf gesteld") == 0) return "not_commissioned";
  if (std::strcmp(published, "storing") == 0) return "fault";
  if (std::strcmp(published, "water te warm") == 0) return "water_too_warm";
  if (std::strcmp(published, "water te koud") == 0) return "water_too_cold";
  if (std::strcmp(published, "geen watertemp") == 0) return "water_unknown";
  return nullptr;
}

// The "Chill N ventilatorstand" option.
inline const char* chill_fan_name(const char* option) {
  if (option == nullptr) return nullptr;
  if (std::strcmp(option, "laag") == 0) return "low";
  if (std::strcmp(option, "normaal") == 0) return "normal";
  if (std::strcmp(option, "hoog") == 0) return "high";
  return nullptr;
}

// The link state text (oq_chill_link::link_state_name), as a static name.
inline const char* chill_link_name(const char* published) {
  if (published == nullptr) return nullptr;
  static const char* const kNames[] = {"unpaired", "waiting", "auth_failed", "connecting", "connected", "disabled"};
  for (const char* name : kNames) {
    if (std::strcmp(published, name) == 0) return name;
  }
  return nullptr;
}

// The water tank text (oq_chill_link::water_tank_name), as a static name.
inline const char* chill_water_tank_name(const char* published) {
  if (published == nullptr) return nullptr;
  static const char* const kNames[] = {"unknown", "ok", "half", "full", "missing"};
  for (const char* name : kNames) {
    if (std::strcmp(published, name) == 0) return name;
  }
  return nullptr;
}

// Why the controller holds the unit off or it waits (oq_chill_link::Attention). A value this
// version does not know comes from a newer controller: "other".
inline const char* chill_attention_name(uint8_t attention) {
  static const char* const kNames[] = {"none",       "unit_silent", "unit_fault",     "unit_locked",
                                       "frost_wait", "frost_pause", "unit_protection"};
  return attention < sizeof(kNames) / sizeof(kNames[0]) ? kNames[attention] : "other";
}

// Copies the user's label, whole UTF-8 characters only, so a cut or broken label never makes the
// check-in invalid JSON for the cloud.
inline void copy_chill_name(char* out, size_t capacity, const char* in) {
  size_t length = 0;
  if (in != nullptr) {
    const auto* cursor = reinterpret_cast<const unsigned char*>(in);
    while (*cursor != 0) {
      const unsigned char lead = *cursor;
      size_t size = lead < 0x80             ? 1
                    : (lead & 0xE0) == 0xC0 ? 2
                    : (lead & 0xF0) == 0xE0 ? 3
                    : (lead & 0xF8) == 0xF0 ? 4
                                            : 0;
      if (size == 0 || (size == 2 && lead < 0xC2) || (size == 4 && lead > 0xF4)) break;
      bool whole = true;
      for (size_t index = 1; index < size; ++index) whole = whole && (cursor[index] & 0xC0) == 0x80;
      // No overlong forms, surrogates or code points above U+10FFFF: strict JSON parsers refuse them.
      const unsigned char second = size > 1 ? cursor[1] : 0;
      const bool in_range = !(lead == 0xE0 && second < 0xA0) && !(lead == 0xED && second > 0x9F) &&
                            !(lead == 0xF0 && second < 0x90) && !(lead == 0xF4 && second > 0x8F);
      if (!whole || !in_range || length + size >= capacity) break;
      std::memcpy(out + length, cursor, size);
      length += size;
      cursor += size;
    }
  }
  out[length] = '\0';
}

// Like the web app: the 4-way valve reverses during a defrost while the unit reports heating.
inline bool heat_pump_defrosting(bool four_way, const char* working_mode, bool defrost) {
  if (!four_way) return false;
  const bool heating = std::strcmp(working_mode, "Heating") == 0;
  const bool defrosting = std::strcmp(working_mode, "Defrost") == 0;
  const bool cooling = std::strcmp(working_mode, "Cooling") == 0;
  return heating || defrosting || (!cooling && defrost);
}

// Protocol mode from the supervisory control mode code (0..5, 98 frost protection, 100 standby).
inline const char* mode_name(bool enabled, int control_mode, bool any_defrost) {
  if (!enabled) return "standby";
  switch (control_mode) {
    case 0:
    case 1:
      return "idle";
    case 2:
    case 3:
    case 4:
      return any_defrost ? "defrost" : "heating";
    case 5:
      return "cooling";
    case 98:
      return "frost_protection";
    case 100:
      return "standby";
    default:
      return nullptr;
  }
}

inline void append_number(Buffer& out, float value, int decimals) {
  if (!std::isfinite(value)) {
    out.append("null");
    return;
  }
  out.appendf("%.*f", decimals, static_cast<double>(value));
}

// ---------------------------------------------------------------------------
// Learning (POST /api/v1/device/learning)
// ---------------------------------------------------------------------------

// The house learning's status (5 KB) and export (37 KB) buffers plus the envelope.
constexpr size_t kLearningBodyMax = 5U * 1024U + 37U * 1024U + 512U;
// Never closer together than this, whatever changes: 30 an hour at most, the cloud's limit.
constexpr uint32_t kLearningMinGapMs = 120000;
// A refresh for the status even when nothing the fingerprint covers changed, more often while someone
// watches in the app or the panel.
constexpr uint32_t kLearningRefreshMs = 3600000;
constexpr uint32_t kLearningWatchedRefreshMs = 600000;
constexpr uint32_t kLearningRetryMinMs = 60000;
constexpr uint32_t kLearningRetryMaxMs = 3600000;

// What the YAML provider gives for an upload. Main loop.
struct LearningSnapshot {
  bool enabled = false;  // Passive learning is switched on.
  float cold_c = NAN;    // The configured house line, as the web app draws it.
  float zero_c = NAN;
  float rated_w = NAN;
  uint32_t fingerprint = 0;  // Changes when what the cloud shows is out of date.
  // The part of the export to leave out: from `export_cut_from` up to `export_cut_to` (both constant
  // markers of the export; nothing is cut when either is missing).
  const char* export_cut_from = nullptr;
  const char* export_cut_to = nullptr;
};

// What the cloud has. Main loop.
struct LearningSchedule {
  bool sent = false;  // An upload got its answer since boot or registration.
  bool sent_enabled = false;
  uint32_t sent_fingerprint = 0;
  uint32_t sent_ms = 0;
  uint32_t wait_from_ms = 0;  // Backoff after a failure.
  uint32_t wait_ms = 0;
};

// Whether to upload now: once after boot (with learning off too, so the cloud forgets old data), when the
// fingerprint or the switch changed, and as a refresh; never within kLearningMinGapMs of the last one.
inline bool learning_upload_due(const LearningSchedule& schedule, bool enabled, uint32_t fingerprint, bool watched,
                                uint32_t now_ms) {
  if (now_ms - schedule.wait_from_ms < schedule.wait_ms) return false;
  if (!schedule.sent) return true;
  const uint32_t since = now_ms - schedule.sent_ms;
  if (since < kLearningMinGapMs) return false;
  if (enabled != schedule.sent_enabled) return true;
  if (!enabled) return false;
  if (fingerprint != schedule.sent_fingerprint) return true;
  return since >= (watched ? kLearningWatchedRefreshMs : kLearningRefreshMs);
}

// The backoff after the n-th failed upload in a row (n >= 1), with up to a quarter of jitter either way.
inline uint32_t learning_retry_ms(uint8_t failures, uint32_t random) {
  const uint8_t shift = failures > 0 ? static_cast<uint8_t>(failures - 1U) : 0U;
  uint32_t delay = shift >= 6 ? kLearningRetryMaxMs : kLearningRetryMinMs << shift;
  if (delay > kLearningRetryMaxMs) delay = kLearningRetryMaxMs;
  return delay - delay / 4U + random % (delay / 2U + 1U);
}

// The envelope up to the status document: {"v":1,"enabled":true,"configured":{...},"status":
inline void append_learning_prefix(Buffer& out, const LearningSnapshot& snapshot) {
  out.append(R"({"v":1,"enabled":true,"configured":{"cold_c":)");
  append_number(out, snapshot.cold_c, 1);
  out.append(R"(,"zero_c":)");
  append_number(out, snapshot.zero_c, 1);
  out.append(R"(,"rated_w":)");
  append_number(out, snapshot.rated_w, 0);
  out.append(R"(},"status":)");
}

inline const char* find_text(const char* data, size_t length, const char* text, size_t from = 0) {
  const size_t size = std::strlen(text);
  if (size == 0 || from > length || size > length - from) return nullptr;
  for (size_t index = from; index + size <= length; ++index) {
    if (data[index] == text[0] && std::memcmp(data + index, text, size) == 0) return data + index;
  }
  return nullptr;
}

// Removes data from the first `from` up to (not including) the first `to` after it, and returns the new
// length. Leaves the data as it is when either is missing.
inline size_t cut_between(char* data, size_t length, const char* from, const char* to) {
  if (from == nullptr || to == nullptr) return length;
  const char* start = find_text(data, length, from);
  if (start == nullptr) return length;
  const size_t begin = static_cast<size_t>(start - data);
  const char* stop = find_text(data, length, to, begin + std::strlen(from));
  if (stop == nullptr) return length;
  const size_t end = static_cast<size_t>(stop - data);
  std::memmove(data + begin, data + end, length - end);
  const size_t kept = length - (end - begin);
  data[kept] = '\0';
  return kept;
}

inline void append_flag(Buffer& out, int8_t value) { out.append(value < 0 ? "null" : (value != 0 ? "true" : "false")); }

inline void append_name(Buffer& out, const char* value) {
  if (value != nullptr) {
    append_json_string(out, value);
  } else {
    out.append("null");
  }
}

// `,"name":value` after the first member of an object.
inline void append_number_field(Buffer& out, const char* name, float value, int decimals) {
  out.appendf(R"(,"%s":)", name);
  append_number(out, value, decimals);
}

inline void append_flag_field(Buffer& out, const char* name, int8_t value) {
  out.appendf(R"(,"%s":)", name);
  append_flag(out, value);
}

inline void append_name_field(Buffer& out, const char* name, const char* value) {
  out.appendf(R"(,"%s":)", name);
  append_name(out, value);
}

inline void append_state(Buffer& out, const StateSnapshot& state, int64_t ts) {
  out.appendf(R"({"v":1,"ts":%lld,"mode":)", static_cast<long long>(ts));
  append_name(out, state.mode);
  append_number_field(out, "room_temp", state.room_temp, 1);
  append_number_field(out, "room_setpoint", state.room_setpoint, 1);
  append_number_field(out, "outside_temp", state.outside_temp, 1);
  append_number_field(out, "supply_temp", state.supply_temp, 1);
  append_number_field(out, "return_temp", state.return_temp, 1);
  append_number_field(out, "flow_lph", state.flow_lph, 0);
  append_number_field(out, "power_el_w", state.power_el_w, 0);
  append_number_field(out, "power_th_w", state.power_th_w, 0);
  append_number_field(out, "cop", state.cop, 2);
  append_flag_field(out, "boiler_active", state.boiler_active);
  append_flag_field(out, "silent_active", state.silent_active);
  append_flag_field(out, "remote_control", state.remote_control);
  append_number_field(out, "supply_target", state.supply_target, 1);
  append_number_field(out, "power_demand_w", state.power_demand_w, 0);
  const uint8_t count = state.heat_pump_count > 2 ? 2 : state.heat_pump_count;
  out.append(R"(,"installation":{"topology":)");
  append_name(out, count == 2 ? "duo" : (count == 1 ? "single" : nullptr));
  append_name_field(out, "boiler", state.boiler);
  append_flag_field(out, "cooling_enabled", state.cooling_enabled);
  append_name_field(out, "strategy", state.strategy);
  append_name_field(out, "connection", state.connection);
  append_number_field(out, "wifi_rssi_dbm", state.wifi_rssi_dbm, 0);
  append_flag_field(out, "chill_support", state.chill_support);
  out.append(R"(},"chill_help":)");
  append_name(out, state.chill_help);
  out.append(R"(,"heat_pumps":[)");
  for (uint8_t index = 0; index < count; ++index) {
    const auto& pump = state.heat_pumps[index];
    out.appendf(R"(%s{"id":%u,"running":)", index == 0 ? "" : ",", static_cast<unsigned>(index + 1));
    append_flag(out, pump.running);
    append_number_field(out, "compressor_hz", pump.compressor_hz, 0);
    append_flag_field(out, "defrost", pump.defrost);
    append_number_field(out, "power_el_w", pump.power_el_w, 0);
    append_number_field(out, "power_th_w", pump.power_th_w, 0);
    append_number_field(out, "compressor_hz_demand", pump.compressor_hz_demand, 0);
    append_number_field(out, "water_in_temp", pump.water_in_temp, 1);
    append_number_field(out, "water_out_temp", pump.water_out_temp, 1);
    append_number_field(out, "flow_lph", pump.flow_lph, 0);
    append_number_field(out, "outside_temp", pump.outside_temp, 1);
    append_number_field(out, "fan_rpm", pump.fan_rpm, 0);
    append_number_field(out, "condenser_pressure_bar", pump.condenser_pressure_bar, 2);
    append_number_field(out, "evaporator_pressure_bar", pump.evaporator_pressure_bar, 2);
    append_number_field(out, "discharge_temp", pump.discharge_temp, 1);
    append_number_field(out, "suction_temp", pump.suction_temp, 1);
    append_number_field(out, "inner_coil_temp", pump.inner_coil_temp, 1);
    append_number_field(out, "evaporator_coil_temp", pump.evaporator_coil_temp, 1);
    append_number_field(out, "eev_steps", pump.eev_steps, 0);
    append_flag_field(out, "four_way_valve", pump.four_way_valve);
    append_flag_field(out, "crankcase_heater", pump.crankcase_heater);
    append_flag_field(out, "bottom_plate_heater", pump.bottom_plate_heater);
    out.append_char('}');
  }
  out.append(R"(],"chills":[)");
  const uint8_t chill_count = state.chill_count > kChillsMax ? kChillsMax : state.chill_count;
  for (uint8_t index = 0; index < chill_count; ++index) {
    const auto& chill = state.chills[index];
    out.appendf(R"(%s{"slot":%u,"name":)", index == 0 ? "" : ",", static_cast<unsigned>(chill.slot));
    if (chill.name[0] != '\0') {
      append_json_string(out, chill.name);
    } else {
      out.append("null");
    }
    append_flag_field(out, "enabled", chill.enabled);
    append_flag_field(out, "commissioned", chill.commissioned);
    append_name_field(out, "link", chill.link);
    append_name_field(out, "mode", chill.mode);
    append_flag_field(out, "running", chill.running);
    append_name_field(out, "manual_mode", chill.manual_mode);
    append_number_field(out, "setpoint", chill.setpoint, 1);
    append_name_field(out, "fan", chill.fan);
    append_number_field(out, "room_temp", chill.room_temp, 1);
    append_number_field(out, "humidity", chill.humidity, 0);
    append_number_field(out, "water_in_temp", chill.water_in_temp, 1);
    append_number_field(out, "water_out_temp", chill.water_out_temp, 1);
    append_flag_field(out, "flow_ok", chill.flow_ok);
    append_flag_field(out, "fault", chill.fault);
    append_name_field(out, "attention", chill.attention);
    out.append(R"(,"attention_min":)");
    if (chill.attention != nullptr && chill.attention_min >= 0) {
      out.appendf("%ld", static_cast<long>(chill.attention_min));
    } else {
      out.append("null");
    }
    append_name_field(out, "water_tank", chill.water_tank);
    append_flag_field(out, "hookup_reversed", chill.hookup_reversed);
    append_name_field(out, "on_mode", chill.on_mode);
    append_name_field(out, "blocked", chill.blocked);
    out.append_char('}');
  }
  out.append(R"(],"incidents_active":)");
  if (state.incidents_active < 0) {
    out.append("null");
  } else {
    out.appendf("%d", static_cast<int>(state.incidents_active));
  }
  out.append_char('}');
}

// ---------------------------------------------------------------------------
// History (req type "history")
// ---------------------------------------------------------------------------

enum class RequestKind : uint8_t { UNSUPPORTED, HISTORY_DAY, HISTORY_WEEK };

constexpr size_t kHistoryPowerMax = 100;         // Day: 15 min blocks (100 on the 25-hour day); week: 84 of 2 h.
constexpr size_t kHistoryEnergyMax = 25;         // Day: hours (25 on the 25-hour day); week: 7 days.
constexpr size_t kHistoryCopMax = 28;            // Day: hours; week: 6 h blocks.
constexpr size_t kHistoryHoursMax = 7 * 24 + 2;  // Six full days, today and a DST hour.
constexpr uint32_t kCopMinInputWh = 10;

// The answer to one history request, built on the main loop. The controller decides the blocks
// in its own time zone; the cloud only adds totals. Hours are kept per UTC hour first, so a
// value read twice (persisted and live) counts once.
struct HistorySnapshot {
  bool week;
  int64_t from;
  int64_t to;
  uint32_t first_date_key;  // Oldest local date (YYYYMMDD) in the window, for the energy reader.
  int64_t power_start;
  uint32_t power_step;
  uint16_t power_count;
  int64_t energy_start;
  uint32_t energy_step;
  uint16_t energy_count;
  int64_t cop_start;
  uint32_t cop_step;
  uint16_t cop_count;
  int64_t hours_start;
  uint16_t hours_count;
  float power_el[kHistoryPowerMax];  // Filled by the trends reader; NaN for a block without samples.
  float power_th[kHistoryPowerMax];
  uint32_t hour_el_wh[kHistoryHoursMax];
  uint32_t hour_cooling_input_wh[kHistoryHoursMax];
  uint32_t hour_heat_wh[kHistoryHoursMax];
  uint32_t hour_boiler_wh[kHistoryHoursMax];
  bool hour_known[kHistoryHoursMax];
  float energy_el[kHistoryEnergyMax];  // kWh.
  float energy_th[kHistoryEnergyMax];
  float energy_boiler[kHistoryEnergyMax];
  float cop[kHistoryCopMax];  // NaN without enough input.
};

inline uint32_t local_date_key(int64_t at) {
  const time_t when = static_cast<time_t>(at);
  struct tm local{};
  localtime_r(&when, &local);
  return static_cast<uint32_t>(local.tm_year + 1900) * 10000U + static_cast<uint32_t>(local.tm_mon + 1) * 100U +
         static_cast<uint32_t>(local.tm_mday);
}

// Days since 1970-01-01 of a civil date (days_from_civil, H. Hinnant).
inline int64_t days_from_civil(int64_t year, unsigned month, unsigned day) {
  year -= month <= 2 ? 1 : 0;
  const int64_t era = (year >= 0 ? year : year - 399) / 400;
  const auto year_of_era = static_cast<unsigned>(year - era * 400);
  const unsigned day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  const unsigned day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  return era * 146097 + static_cast<int64_t>(day_of_era) - 719468;
}

// A local wall-clock time counted as if the zone were UTC, so local times compare without mktime.
inline int64_t wall_seconds(const struct tm& local) {
  return days_from_civil(local.tm_year + 1900, static_cast<unsigned>(local.tm_mon + 1),
                         static_cast<unsigned>(local.tm_mday)) *
             86400 +
         local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec;
}

// The moment a local date (YYYYMMDD) reaches `hour`:00. Never mktime: on the device ESPHome
// (2026.11) gives localtime_r its own time-zone code and sets no TZ, so mktime there reads local
// time as UTC and every hour lands an hour late. The offset is taken at `near` and corrected once
// for a DST change in between. False for the hour skipped in spring.
inline bool local_hour_start(uint32_t date_key, uint8_t hour, int64_t near, int64_t& out) {
  const auto when = static_cast<time_t>(near);
  struct tm local{};
  localtime_r(&when, &local);
  const int64_t offset = wall_seconds(local) - near;
  const int64_t wall =
      days_from_civil(date_key / 10000U, (date_key / 100U) % 100U, date_key % 100U) * 86400 + hour * 3600;
  static constexpr int64_t kShifts[] = {0, -3600, 3600};
  for (const int64_t shift : kShifts) {
    const int64_t candidate = wall - offset + shift;
    const auto at = static_cast<time_t>(candidate);
    struct tm check{};
    localtime_r(&at, &check);
    if (wall_seconds(check) == wall) {
      out = candidate;
      return true;
    }
  }
  return false;
}

inline uint16_t blocks_since(int64_t start, int64_t now, int64_t step, size_t most) {
  const int64_t blocks = (now > start ? now - start : 0) / step + 1;
  return static_cast<uint16_t>(blocks > static_cast<int64_t>(most) ? static_cast<int64_t>(most) : blocks);
}

// Day: today from local midnight up to the current 15 min block and hour, like the web app's day.
// Week: this week from Monday 00:00 local, like the web app's week. Its blocks cover Monday to
// Sunday; the days still to come stay empty.
inline void begin_history(HistorySnapshot& history, bool week, int64_t now) {
  std::memset(&history, 0, sizeof(history));
  history.week = week;
  history.to = now;
  int64_t midnight = now - now % 3600;
  local_hour_start(local_date_key(now), 0, now, midnight);
  if (!week) {
    history.from = midnight;
    history.power_start = midnight;
    history.power_step = 900;
    history.power_count = blocks_since(midnight, now, 900, kHistoryPowerMax);
    history.energy_start = midnight;
    history.energy_step = 3600;
    history.energy_count = blocks_since(midnight, now, 3600, kHistoryEnergyMax);
    history.cop_start = midnight;
    history.cop_step = 3600;
    history.cop_count = blocks_since(midnight, now, 3600, kHistoryCopMax);
    history.hours_start = midnight;
    history.hours_count = history.energy_count;
  } else {
    const auto when = static_cast<time_t>(now);
    struct tm local{};
    localtime_r(&when, &local);
    const int64_t days_back = (local.tm_wday + 6) % 7;  // Monday 0, Sunday 6.
    // Noon on Monday lies on the right date, also with a DST change in between.
    const int64_t noon_back = midnight - days_back * 86400 + 12 * 3600;
    const uint32_t first_day = local_date_key(noon_back);
    int64_t start = midnight - days_back * 86400;
    local_hour_start(first_day, 0, noon_back, start);
    history.from = start;
    history.power_start = start;
    history.power_step = 7200;
    history.power_count = 84;
    // Day blocks are labelled start + i * 86400. Starting at noon keeps every label on its own
    // date when a 23- or 25-hour day falls in the week.
    int64_t labels = start + 12 * 3600;
    local_hour_start(first_day, 12, noon_back, labels);
    history.energy_start = labels;
    history.energy_step = 86400;
    history.energy_count = 7;
    history.cop_start = start;
    history.cop_step = 21600;
    history.cop_count = 28;
    history.hours_start = start;
    history.hours_count = blocks_since(start, now, 3600, kHistoryHoursMax);
  }
  history.first_date_key = local_date_key(history.from);
  for (size_t index = 0; index < kHistoryPowerMax; ++index) {
    history.power_el[index] = NAN;
    history.power_th[index] = NAN;
  }
}

// One hour of energy, keyed by local date and hour. A later call for the same hour replaces it.
// In the autumn the repeated local hour holds both hours and lands on one of them.
inline void add_history_hour(HistorySnapshot& history, uint32_t date_key, uint8_t hour, uint32_t electrical_wh,
                             uint32_t cooling_input_wh, uint32_t heat_wh, uint32_t boiler_wh) {
  if (hour > 23U || date_key < history.first_date_key) return;
  int64_t at = 0;
  if (!local_hour_start(date_key, hour, history.hours_start, at) || at < history.hours_start) return;
  const int64_t index = (at - history.hours_start) / 3600;
  if (index >= history.hours_count) return;
  history.hour_el_wh[index] = electrical_wh;
  history.hour_cooling_input_wh[index] = cooling_input_wh;
  history.hour_heat_wh[index] = heat_wh;
  history.hour_boiler_wh[index] = boiler_wh;
  history.hour_known[index] = true;
}

// Sums the hours into energy blocks (hours or local days) and COP blocks (hours or 6 h).
// COP is heat over the electricity for heating, like the web app.
inline void finish_history(HistorySnapshot& history) {
  uint32_t cop_heat[kHistoryCopMax] = {};
  uint32_t cop_input[kHistoryCopMax] = {};
  uint32_t day_key = history.first_date_key;
  size_t day = 0;
  for (size_t index = 0; index < history.hours_count; ++index) {
    size_t energy_block = index;
    size_t cop_block = index;
    if (history.week) {
      const uint32_t key = local_date_key(history.hours_start + static_cast<int64_t>(index) * 3600);
      if (key != day_key) {
        day_key = key;
        ++day;
      }
      energy_block = day;
      cop_block = index / 6;
    }
    if (!history.hour_known[index]) continue;
    // A 25-hour day in the week has one hour past the last COP block; it still counts for energy.
    if (energy_block < history.energy_count) {
      history.energy_el[energy_block] += static_cast<float>(history.hour_el_wh[index]) / 1000.0F;
      history.energy_th[energy_block] += static_cast<float>(history.hour_heat_wh[index]) / 1000.0F;
      history.energy_boiler[energy_block] += static_cast<float>(history.hour_boiler_wh[index]) / 1000.0F;
    }
    if (cop_block < history.cop_count) {
      const uint32_t electrical = history.hour_el_wh[index];
      const uint32_t cooling = history.hour_cooling_input_wh[index];
      cop_heat[cop_block] += history.hour_heat_wh[index];
      cop_input[cop_block] += electrical > cooling ? electrical - cooling : 0U;
    }
  }
  for (size_t index = 0; index < history.cop_count; ++index) {
    history.cop[index] = cop_input[index] >= kCopMinInputWh
                             ? static_cast<float>(cop_heat[index]) / static_cast<float>(cop_input[index])
                             : NAN;
  }
}

inline void append_series(Buffer& out, const float* values, size_t count, int decimals, bool nullable) {
  out.append_char('[');
  for (size_t index = 0; index < count; ++index) {
    if (index > 0) out.append_char(',');
    const float value = values[index];
    if (!std::isfinite(value)) {
      out.append(nullable ? "null" : "0");
    } else {
      append_number(out, value < 0.0F ? 0.0F : value, decimals);
    }
  }
  out.append_char(']');
}

// {"v":1,"id":...,"status":"ok","data":{range, from, to, power, energy, cop}} in the protocol's
// compact form: every series has a start and a step in seconds.
inline void append_history_response(Buffer& out, const char* id, const HistorySnapshot& history) {
  out.append(R"({"v":1,"id":)");
  append_json_string(out, id);
  out.appendf(R"(,"status":"ok","data":{"range":"%s","from":%lld,"to":%lld,)", history.week ? "week" : "day",
              static_cast<long long>(history.from), static_cast<long long>(history.to));
  out.appendf(R"("power":{"start":%lld,"step":%u,"el":)", static_cast<long long>(history.power_start),
              static_cast<unsigned>(history.power_step));
  append_series(out, history.power_el, history.power_count, 0, true);
  out.append(R"(,"th":)");
  append_series(out, history.power_th, history.power_count, 0, true);
  out.appendf(R"(},"energy":{"start":%lld,"step":%u,"el":)", static_cast<long long>(history.energy_start),
              static_cast<unsigned>(history.energy_step));
  append_series(out, history.energy_el, history.energy_count, 3, false);
  out.append(R"(,"th":)");
  append_series(out, history.energy_th, history.energy_count, 3, false);
  out.append(R"(,"boiler":)");
  append_series(out, history.energy_boiler, history.energy_count, 3, false);
  out.appendf(R"(},"cop":{"start":%lld,"step":%u,"values":)", static_cast<long long>(history.cop_start),
              static_cast<unsigned>(history.cop_step));
  append_series(out, history.cop, history.cop_count, 2, true);
  out.append("}}}");
}

// One answer in a check-in. A history answer uses `history` when given, else reports an error.
// ---------------------------------------------------------------------------
// Incidents
// ---------------------------------------------------------------------------

constexpr size_t kIncidentsMax = 25;  // As many as the cloud keeps open per controller; it refuses a longer list.
constexpr size_t kIncidentQueueMax = 16;
constexpr size_t kIncidentChangesPerCheckIn = 4;

enum class IncidentSeverity : uint8_t { INFO, WARNING, CRITICAL };

struct Incident {
  const char* key;  // Static storage: a catalogue key of the incident manager, or an `installation.` or `chill_N.` key.
  uint8_t hp;       // 1 or 2; 0 for the installation as a whole and for a Chill.
  IncidentSeverity severity;
};

// The incidents that are current, as the web app lists them.
struct IncidentList {
  Incident items[kIncidentsMax];
  uint8_t count;
  bool complete;  // False when more were current than fit: such a list must not resolve anything.
};

struct IncidentChange {
  Incident incident;
  int64_t ts;  // 0 without a valid clock; the cloud then uses the arrival time.
  uint32_t sequence;
  bool active;
};

// Changes waiting for a check-in, oldest first.
struct IncidentQueue {
  IncidentChange items[kIncidentQueueMax];
  uint8_t count;
  uint32_t last_sequence;
};

// What a check-in reports: the oldest changes and the current list, when it is known and complete.
struct IncidentReport {
  const IncidentChange* changes;
  size_t change_count;
  const IncidentList* list;
};

inline const char* severity_name(IncidentSeverity severity) {
  switch (severity) {
    case IncidentSeverity::INFO:
      return "info";
    case IncidentSeverity::WARNING:
      return "warning";
    case IncidentSeverity::CRITICAL:
      return "critical";
  }
  return "warning";
}

inline bool same_incident(const Incident& a, const Incident& b) {
  return a.hp == b.hp && std::strcmp(a.key, b.key) == 0;
}

inline bool contains_incident(const IncidentList& list, const Incident& incident) {
  for (uint8_t index = 0; index < list.count; ++index) {
    if (same_incident(list.items[index], incident)) return true;
  }
  return false;
}

inline void clear_incidents(IncidentList& list) {
  list.count = 0;
  list.complete = true;
}

// Adds a current incident. The same key on the same heat pump counts once (unclassified fault bits
// share a key); an empty key or a heat pump above 2 is skipped. Heat pump 0 is the installation.
inline void add_incident(IncidentList& list, const char* key, uint8_t hp, IncidentSeverity severity) {
  if (key == nullptr || key[0] == '\0' || hp > 2) return;
  const Incident incident{key, hp, severity};
  if (contains_incident(list, incident)) return;
  if (list.count >= kIncidentsMax) {
    list.complete = false;
    return;
  }
  list.items[list.count++] = incident;
}

// What is wrong with a Chill, as its card in the web app shows it (features/chill-trouble.js and the
// chips beside its name).
enum class ChillProblem : uint8_t {
  NONE,
  NO_CONTACT,
  PAIRING_MISMATCH,
  UNIT_SILENT,
  UNIT_FAULT,
  UNIT_LOCKED,
  FROST_WAIT,
  FROST_WAIT_LONG,
  FROST_PAUSE,
  PROTECTION_LONG,
  TANK_FULL,
  TANK_MISSING,
  HOOKUP_REVERSED,
};

// The web app calls a wait long from here on (CHILL_TROUBLE_ESCALATE_MIN).
constexpr int32_t kChillLongWaitMin = 15;
// A restart or update of the Chill controller, or a WiFi hiccup, is no problem yet. Neither is a fault
// without a reason: controllers before OpenChill 0.4.8 report a short frost protection that way. Nor is a
// water tank that is out: its owner is emptying it.
constexpr uint32_t kChillLongHoldMs = 300000U;
// Long enough for the reason of a new fault to arrive, and for a flickering value to settle.
constexpr uint32_t kChillProblemHoldMs = 30000U;
// A Chill that keeps changing after boot holds the list back no longer than this.
constexpr uint32_t kChillSettleMaxMs = 360000U;

// A problem counts once it lasted its hold time; until then the previous one stays.
struct ChillProblemHold {
  ChillProblem seen{ChillProblem::NONE};
  ChillProblem current{ChillProblem::NONE};
  uint32_t since_ms{0};
  bool started{false};
};

struct ChillProblemMemory {
  ChillProblemHold trouble;
  ChillProblemHold tank;
  uint32_t first_ms{0};
  bool sampled{false};
  bool settled{false};  // False from boot until the first trouble and tank, or none, lasted their hold times.
};

// Returns whether `seen` lasted `hold_ms` by now.
inline bool hold_chill_problem(ChillProblemHold& hold, ChillProblem seen, uint32_t hold_ms, uint32_t now_ms) {
  if (!hold.started || seen != hold.seen) {
    hold.started = true;
    hold.seen = seen;
    hold.since_ms = now_ms;
  }
  if (now_ms - hold.since_ms < hold_ms) return false;
  hold.current = seen;
  return true;
}

inline bool is_name(const char* name, const char* expected) {
  return name != nullptr && std::strcmp(name, expected) == 0;
}

// The trouble on the card: a broken link first (nothing else is current then), then a fault with the
// reason the controller gives, then a unit that was asked to run but keeps holding a protection. A link
// that stays on "connecting" counts as broken too: OpenQuatt can't use that Chill.
inline ChillProblem chill_trouble(const ChillSnapshot& chill) {
  if (is_name(chill.link, "auth_failed")) return ChillProblem::PAIRING_MISMATCH;
  if (!is_name(chill.link, "connected")) return ChillProblem::NO_CONTACT;
  const bool long_wait = chill.attention_min >= kChillLongWaitMin;
  if (chill.fault == 1) {
    if (is_name(chill.attention, "unit_silent")) return ChillProblem::UNIT_SILENT;
    if (is_name(chill.attention, "unit_locked")) return ChillProblem::UNIT_LOCKED;
    if (is_name(chill.attention, "frost_wait"))
      return long_wait ? ChillProblem::FROST_WAIT_LONG : ChillProblem::FROST_WAIT;
    if (is_name(chill.attention, "frost_pause")) return ChillProblem::FROST_PAUSE;
    return ChillProblem::UNIT_FAULT;  // Also without a reason, or with one this version does not know.
  }
  const bool asked_to_run = is_name(chill.mode, "cooling") || is_name(chill.mode, "heating");
  if (asked_to_run && long_wait && is_name(chill.attention, "unit_protection")) return ChillProblem::PROTECTION_LONG;
  return ChillProblem::NONE;
}

inline uint32_t chill_trouble_hold_ms(const ChillSnapshot& chill, ChillProblem trouble) {
  const bool link_problem = trouble == ChillProblem::NO_CONTACT || trouble == ChillProblem::PAIRING_MISMATCH;
  const bool unexplained = trouble == ChillProblem::UNIT_FAULT && chill.attention == nullptr;
  return link_problem || unexplained ? kChillLongHoldMs : kChillProblemHoldMs;
}

// Static storage, because an incident keeps the pointer. The slot is part of the key: the cloud keeps
// one open incident per key.
inline const char* chill_problem_key(uint8_t slot, ChillProblem problem) {
  static const char* const kKeys[][kChillsMax] = {
      {"", ""},
      {"chill_1.no_contact", "chill_2.no_contact"},
      {"chill_1.pairing_mismatch", "chill_2.pairing_mismatch"},
      {"chill_1.unit_silent", "chill_2.unit_silent"},
      {"chill_1.unit_fault", "chill_2.unit_fault"},
      {"chill_1.unit_locked", "chill_2.unit_locked"},
      {"chill_1.frost_wait", "chill_2.frost_wait"},
      {"chill_1.frost_wait_long", "chill_2.frost_wait_long"},
      {"chill_1.frost_pause", "chill_2.frost_pause"},
      {"chill_1.protection_long", "chill_2.protection_long"},
      {"chill_1.water_tank_full", "chill_2.water_tank_full"},
      {"chill_1.water_tank_missing", "chill_2.water_tank_missing"},
      {"chill_1.hookup_reversed", "chill_2.hookup_reversed"},
  };
  static_assert(sizeof(kKeys) / sizeof(kKeys[0]) == static_cast<size_t>(ChillProblem::HOOKUP_REVERSED) + 1);
  const auto index = static_cast<size_t>(problem);
  if (slot < 1 || slot > kChillsMax || index >= sizeof(kKeys) / sizeof(kKeys[0])) return "";
  return kKeys[index][slot - 1];
}

// What is red on the card is critical, so the app gets a push message. A first wait after a frost
// protection is red too, but clears by itself, and so is a tank that is out, but its owner took it.
inline IncidentSeverity chill_problem_severity(ChillProblem problem) {
  switch (problem) {
    case ChillProblem::FROST_WAIT:
    case ChillProblem::PROTECTION_LONG:
    case ChillProblem::TANK_MISSING:
    case ChillProblem::HOOKUP_REVERSED:
      return IncidentSeverity::WARNING;
    default:
      return IncidentSeverity::CRITICAL;
  }
}

// Adds the current problems of one Chill, on heat pump 0. Only for a paired Chill that is enabled and
// commissioned: OpenQuatt does not use any other. Call it with every sample. Until the first sample
// after boot that lasted, the list stays incomplete: the cloud would otherwise resolve a problem that
// is still there and report it (and push it) again. While OpenQuatt itself has no network, a lost link
// says nothing about the Chill: what was current stays, and the hold times start again afterwards.
inline void add_chill_incidents(IncidentList& list, const ChillSnapshot& chill, bool network_up,
                                ChillProblemMemory& memory, uint32_t now_ms) {
  const bool in_use = chill.enabled == 1 && chill.commissioned == 1 && !is_name(chill.link, "unpaired") &&
                      !is_name(chill.link, "disabled");
  if (!in_use) {
    memory = ChillProblemMemory{};
    memory.settled = true;
    return;
  }
  if (!network_up) {
    memory.trouble.started = memory.tank.started = false;
  } else {
    if (!memory.sampled) {
      memory.sampled = true;
      memory.first_ms = now_ms;
    }
    // The tank is only known while connected; a lost link says nothing about it.
    bool tank_lasted = true;
    if (is_name(chill.link, "connected") && chill.water_tank != nullptr && !is_name(chill.water_tank, "unknown")) {
      const ChillProblem tank = is_name(chill.water_tank, "full")      ? ChillProblem::TANK_FULL
                                : is_name(chill.water_tank, "missing") ? ChillProblem::TANK_MISSING
                                                                       : ChillProblem::NONE;
      const uint32_t tank_hold_ms = tank == ChillProblem::TANK_MISSING ? kChillLongHoldMs : kChillProblemHoldMs;
      tank_lasted = hold_chill_problem(memory.tank, tank, tank_hold_ms, now_ms);
    }
    const ChillProblem trouble = chill_trouble(chill);
    const bool lasted = hold_chill_problem(memory.trouble, trouble, chill_trouble_hold_ms(chill, trouble), now_ms);
    if ((lasted && tank_lasted) || now_ms - memory.first_ms >= kChillSettleMaxMs) memory.settled = true;
  }
  if (!memory.settled) list.complete = false;
  const ChillProblem problems[] = {memory.trouble.current, memory.tank.current,
                                   chill.hookup_reversed == 1 ? ChillProblem::HOOKUP_REVERSED : ChillProblem::NONE};
  for (const ChillProblem problem : problems)
    add_incident(list, chill_problem_key(chill.slot, problem), 0, chill_problem_severity(problem));
}

// A full queue drops its oldest change: the list in every check-in still brings the cloud up to date.
inline void push_incident_change(IncidentQueue& queue, const Incident& incident, bool active, int64_t ts) {
  if (queue.count >= kIncidentQueueMax) {
    std::memmove(&queue.items[0], &queue.items[1], sizeof(queue.items[0]) * (kIncidentQueueMax - 1));
    queue.count = kIncidentQueueMax - 1;
  }
  queue.items[queue.count++] = IncidentChange{incident, ts, ++queue.last_sequence, active};
}

// Queues what changed between two samples: what cleared first, then what started. Returns the
// number of changes queued.
inline size_t queue_incident_changes(const IncidentList& before, const IncidentList& after, int64_t ts,
                                     IncidentQueue& queue) {
  size_t queued = 0;
  if (after.complete) {
    for (uint8_t index = 0; index < before.count; ++index) {
      if (contains_incident(after, before.items[index])) continue;
      push_incident_change(queue, before.items[index], false, ts);
      ++queued;
    }
  }
  for (uint8_t index = 0; index < after.count; ++index) {
    if (contains_incident(before, after.items[index])) continue;
    push_incident_change(queue, after.items[index], true, ts);
    ++queued;
  }
  return queued;
}

// Removes the changes up to and including `sequence`, once the cloud has them.
inline void drop_incident_changes(IncidentQueue& queue, uint32_t sequence) {
  uint8_t kept = 0;
  for (uint8_t index = 0; index < queue.count; ++index) {
    if (queue.items[index].sequence <= sequence) continue;
    if (kept != index) queue.items[kept] = queue.items[index];
    ++kept;
  }
  queue.count = kept;
}

inline void append_incident_fields(Buffer& out, const Incident& incident) {
  out.append(R"("id":)");
  append_json_string(out, incident.key);
  out.appendf(R"(,"severity":"%s","hp":%u)", severity_name(incident.severity), static_cast<unsigned>(incident.hp));
}

inline void append_incident_change(Buffer& out, const IncidentChange& change) {
  out.append(R"({"v":1,)");
  if (change.ts > 0) out.appendf(R"("ts":%lld,)", static_cast<long long>(change.ts));
  out.append(R"("type":"incident",)");
  append_incident_fields(out, change.incident);
  out.append(change.active ? R"(,"state":"active"})" : R"(,"state":"resolved"})");
}

inline void append_incident_list(Buffer& out, const IncidentList& list, int64_t ts) {
  out.append(R"({"v":1,)");
  if (ts > 0) out.appendf(R"("ts":%lld,)", static_cast<long long>(ts));
  out.append(R"("type":"incidents","active":[)");
  for (uint8_t index = 0; index < list.count; ++index) {
    if (index > 0) out.append_char(',');
    out.append_char('{');
    append_incident_fields(out, list.items[index]);
    out.append_char('}');
  }
  out.append("]}");
}

struct Answer {
  const char* id;
  RequestKind kind;
};

inline void append_error_response(Buffer& out, const char* id, const char* reason) {
  out.append(R"({"v":1,"id":)");
  append_json_string(out, id);
  out.append(R"(,"status":"error","reason":)");
  append_json_string(out, reason);
  out.append_char('}');
}

// ---------------------------------------------------------------------------
// Commands (cmd and cmd/res)
// ---------------------------------------------------------------------------

enum class CommandKind : uint8_t { UNSUPPORTED, INVALID, SET_CHILL };
enum class ChillCommandMode : uint8_t { KEEP, AUTO, OFF, ON, COOL, HEAT };

// `set_chill`: a mode, a setpoint or both for the Chill in a slot. ON leaves cooling or heating to
// the controller, like the button on the Chill.
struct ChillCommand {
  uint8_t slot{0};  // 1-based, as in the status.
  ChillCommandMode mode{ChillCommandMode::KEEP};
  float setpoint{NAN};  // NAN: keep.
};

struct Command {
  char id[40]{};
  CommandKind kind{CommandKind::UNSUPPORTED};
  int64_t expires_at{0};
  ChillCommand chill;
};

struct CommandResult {
  char id[40]{};
  const char* reason{nullptr};  // Static text; nullptr: applied.
};

// Results waiting for the cloud, oldest first.
struct CommandResults {
  CommandResult items[kMaxCommandResults];
  uint8_t count{0};
};

inline void push_command_result(CommandResults& results, const char* id, const char* reason) {
  if (results.count >= kMaxCommandResults) {
    for (size_t index = 1; index < kMaxCommandResults; ++index) results.items[index - 1] = results.items[index];
    results.count = kMaxCommandResults - 1;
  }
  auto& item = results.items[results.count++];
  std::strncpy(item.id, id, sizeof(item.id) - 1);
  item.id[sizeof(item.id) - 1] = '\0';
  item.reason = reason;
}

inline void drop_command_results(CommandResults& results, uint8_t sent) {
  if (sent > results.count) sent = results.count;
  for (uint8_t index = sent; index < results.count; ++index) results.items[index - sent] = results.items[index];
  results.count = static_cast<uint8_t>(results.count - sent);
}

// Why a command is not carried out, before anything looks at the installation; nullptr when it may be.
// Remote control is a local switch, off by default: the cloud cannot turn it on.
inline const char* command_refusal(const Command& command, bool remote_control, int64_t now) {
  if (!remote_control) return "remote_control_off";
  if (command.kind == CommandKind::UNSUPPORTED) return "unsupported";
  if (command.kind == CommandKind::INVALID) return "invalid";
  if (now > command.expires_at) return "expired";
  return nullptr;
}

// What a command for one Chill runs into: its switches, the options of its manual mode and the range
// of its target temperature.
struct ChillTarget {
  bool paired{false};
  bool active{false};  // Chill support and this Chill are both switched on.
  bool commissioned{false};
  float setpoint_min{NAN};
  float setpoint_max{NAN};
  float setpoint_step{NAN};
};

// Why the installation does not take the command; nullptr when it does. Checked as a whole before
// anything changes, so a command never applies half.
inline const char* chill_command_refusal(const ChillCommand& command, const ChillTarget& target) {
  if (!target.paired) return "unknown_chill";
  if (!target.active) return "chill_off";
  if (!target.commissioned) return "not_commissioned";
  if (std::isnan(command.setpoint)) return nullptr;
  // Written so that an unknown range refuses too.
  if (!(command.setpoint >= target.setpoint_min && command.setpoint <= target.setpoint_max)) return "out_of_range";
  const float steps = (command.setpoint - target.setpoint_min) / target.setpoint_step;
  if (!(std::fabs(steps - std::round(steps)) < 0.01f)) return "out_of_range";
  return nullptr;
}

// The "Chill N handmatige modus" option a command asks for; nullptr leaves it as it is. ON follows the
// button on the Chill: only from "uit", to the mode OpenQuatt publishes for it (`last_mode`).
inline const char* chill_command_option(ChillCommandMode mode, const char* current, const char* last_mode) {
  switch (mode) {
    case ChillCommandMode::KEEP:
      return nullptr;
    case ChillCommandMode::AUTO:
      return "auto";
    case ChillCommandMode::OFF:
      return "uit";
    case ChillCommandMode::COOL:
      return "koelen";
    case ChillCommandMode::HEAT:
      return "verwarmen";
    case ChillCommandMode::ON:
      break;
  }
  if (current != nullptr && std::strcmp(current, "uit") != 0) return nullptr;
  if (last_mode != nullptr && std::strcmp(last_mode, "koelen") == 0) return "koelen";
  if (last_mode != nullptr && std::strcmp(last_mode, "verwarmen") == 0) return "verwarmen";
  return "auto";
}

// Plain decimal digits with at most one point, as the cloud writes its numbers.
inline bool read_decimal(const JsonValue& value, float& out) {
  char text[12];
  if (value.type != JsonValue::Type::NUMBER || value.length == 0 || value.length >= sizeof(text)) return false;
  bool point = false;
  for (size_t index = 0; index < value.length; ++index) {
    const char c = value.start[index];
    if (c == '.' && !point) {
      point = true;
    } else if (c < '0' || c > '9') {
      return false;
    }
    text[index] = c;
  }
  text[value.length] = '\0';
  out = std::strtof(text, nullptr);
  return true;
}

inline bool read_unix_time(const JsonValue& value, int64_t& out) {
  if (value.type != JsonValue::Type::NUMBER || value.length == 0 || value.length > 12) return false;
  int64_t seconds = 0;
  for (size_t index = 0; index < value.length; ++index) {
    const char c = value.start[index];
    if (c < '0' || c > '9') return false;
    seconds = seconds * 10 + (c - '0');
  }
  out = seconds;
  return true;
}

inline bool read_chill_mode(const JsonValue& value, ChillCommandMode& out) {
  char mode[8];
  if (!copy_plain_string(value, mode, sizeof(mode))) return false;
  if (std::strcmp(mode, "auto") == 0) {
    out = ChillCommandMode::AUTO;
  } else if (std::strcmp(mode, "off") == 0) {
    out = ChillCommandMode::OFF;
  } else if (std::strcmp(mode, "on") == 0) {
    out = ChillCommandMode::ON;
  } else if (std::strcmp(mode, "cool") == 0) {
    out = ChillCommandMode::COOL;
  } else if (std::strcmp(mode, "heat") == 0) {
    out = ChillCommandMode::HEAT;
  } else {
    return false;
  }
  return true;
}

// The slot and the values must be readable; the installation's own limits are checked where it runs.
inline bool read_chill_command(JsonReader& command, ChillCommand& out) {
  JsonValue value;
  float slot = 0.0f;
  if (!command.find("params.slot", value) || !read_decimal(value, slot) || slot < 1.0f || slot > 255.0f ||
      slot != std::floor(slot))
    return false;
  out.slot = static_cast<uint8_t>(slot);
  const bool has_mode = command.find("params.mode", value);
  if (has_mode && !read_chill_mode(value, out.mode)) return false;
  const bool has_setpoint = command.find("params.setpoint", value);
  if (has_setpoint && !read_decimal(value, out.setpoint)) return false;
  return has_mode || has_setpoint;
}

inline void append_command_results(Buffer& out, const CommandResults& results) {
  out.append(R"(,"command_results":[)");
  for (size_t index = 0; index < results.count && index < kResultsPerCheckIn; ++index) {
    const auto& item = results.items[index];
    out.append(index == 0 ? R"({"v":1,"id":)" : R"(,{"v":1,"id":)");
    append_json_string(out, item.id);
    if (item.reason == nullptr) {
      out.append(R"(,"status":"applied"})");
    } else {
      out.append(R"(,"status":"rejected","reason":)");
      append_json_string(out, item.reason);
      out.append_char('}');
    }
  }
  out.append_char(']');
}

// The check-in body: the state when given, incident events, plus answers and command results.
inline bool build_check_in_body(Buffer& out, const char* firmware_version, const StateSnapshot* state, int64_t ts,
                                const Answer* answers, size_t answer_count, const HistorySnapshot* history,
                                const IncidentReport* incidents = nullptr, const CommandResults* results = nullptr) {
  out.append(R"({"v":1,"fw":)");
  append_json_string(out, firmware_version);
  if (state != nullptr) {
    out.append(R"(,"state":)");
    append_state(out, *state, ts);
  }
  if (incidents != nullptr && (incidents->change_count > 0 || incidents->list != nullptr)) {
    out.append(R"(,"events":[)");
    size_t written = 0;
    for (size_t index = 0; index < incidents->change_count && index < kIncidentChangesPerCheckIn; ++index) {
      if (written++ > 0) out.append_char(',');
      append_incident_change(out, incidents->changes[index]);
    }
    if (incidents->list != nullptr) {
      if (written > 0) out.append_char(',');
      append_incident_list(out, *incidents->list, ts);
    }
    out.append_char(']');
  }
  if (answer_count > 0) {
    out.append(R"(,"responses":[)");
    for (size_t index = 0; index < answer_count && index < kAnswersPerCheckIn; ++index) {
      if (index > 0) out.append_char(',');
      const Answer& answer = answers[index];
      if (answer.kind == RequestKind::UNSUPPORTED) {
        append_error_response(out, answer.id, "unsupported");
      } else if (history != nullptr && history->week == (answer.kind == RequestKind::HISTORY_WEEK)) {
        append_history_response(out, answer.id, *history);
      } else {
        append_error_response(out, answer.id, "history_unavailable");
      }
    }
    out.append_char(']');
  }
  if (results != nullptr && results->count > 0) append_command_results(out, *results);
  out.append_char('}');
  return out.ok();
}

struct ReplyRequest {
  char id[40];
  RequestKind kind;
};

struct CheckInReply {
  uint16_t next_check_in_s{kCheckInDefaultS};
  char new_secret[68]{};  // Empty when the reply carries no rotate_secret.
  ReplyRequest requests[kMaxAnswers]{};
  uint8_t request_count{0};
  Command commands[kCommandsPerReply]{};
  uint8_t command_count{0};
};

inline void wipe_reply(CheckInReply& reply) {
  volatile char* wipe = reinterpret_cast<char*>(&reply);
  for (size_t index = 0; index < sizeof(reply); ++index) wipe[index] = 0;
  reply.next_check_in_s = kCheckInDefaultS;
}

inline RequestKind request_kind(JsonReader& request, const char* type) {
  if (std::strcmp(type, "history") != 0) return RequestKind::UNSUPPORTED;
  JsonValue value;
  char range[8];
  if (!request.find("params.range", value) || !copy_plain_string(value, range, sizeof(range))) {
    return RequestKind::UNSUPPORTED;
  }
  if (std::strcmp(range, "day") == 0) return RequestKind::HISTORY_DAY;
  if (std::strcmp(range, "week") == 0) return RequestKind::HISTORY_WEEK;
  return RequestKind::UNSUPPORTED;
}

// Commands are optional: a cloud from before remote control sends none. One without a usable ID
// cannot be answered and is skipped; an unreadable one is remembered so it gets rejected.
inline void parse_commands(JsonReader& reader, CheckInReply& out) {
  for (size_t index = 0; index < kCommandsPerReply; ++index) {
    JsonValue item;
    if (!reader.find_item("commands", index, item)) return;
    if (item.type != JsonValue::Type::OBJECT) continue;
    JsonReader command(item.start, item.length);
    JsonValue value;
    char type[24];
    auto& entry = out.commands[out.command_count];
    entry = Command{};
    if (!command.find("id", value) || !copy_plain_string(value, entry.id, sizeof(entry.id)) ||
        !valid_device_id(entry.id))
      continue;
    ++out.command_count;
    if (!command.find("type", value) || !copy_plain_string(value, type, sizeof(type)) ||
        std::strcmp(type, "set_chill") != 0)
      continue;
    const bool readable = command.find("exp", value) && read_unix_time(value, entry.expires_at) &&
                          read_chill_command(command, entry.chill);
    entry.kind = readable ? CommandKind::SET_CHILL : CommandKind::INVALID;
  }
}

// 200 {"v":1,"requests":[...],"commands":[...],"next_check_in_s":30}. A new secret is taken only when
// valid; other requests are remembered by ID and kind so the next check-ins can answer them.
inline bool parse_check_in_reply(const char* body, size_t length, CheckInReply& out) {
  wipe_reply(out);
  JsonReader reader(body, length);
  JsonValue value;
  if (!reader.find("requests", value) || value.type != JsonValue::Type::ARRAY) return false;
  if (reader.find("next_check_in_s", value) && value.type == JsonValue::Type::NUMBER && value.length <= 5) {
    uint32_t seconds = 0;
    bool digits = true;
    for (size_t index = 0; index < value.length; ++index) {
      const char c = value.start[index];
      if (c < '0' || c > '9') digits = false;
      if (digits) seconds = seconds * 10 + static_cast<uint32_t>(c - '0');
    }
    if (digits) {
      out.next_check_in_s = static_cast<uint16_t>(seconds < kCheckInMinS   ? kCheckInMinS
                                                  : seconds > kCheckInMaxS ? kCheckInMaxS
                                                                           : seconds);
    }
  }
  for (size_t index = 0; index < kMaxRequestsScanned; ++index) {
    JsonValue item;
    if (!reader.find_item("requests", index, item)) break;
    if (item.type != JsonValue::Type::OBJECT) continue;
    JsonReader request(item.start, item.length);
    char type[24];
    if (!request.find("type", value) || !copy_plain_string(value, type, sizeof(type))) continue;
    if (std::strcmp(type, "rotate_secret") == 0) {
      // Zeroed: the whole array is copied, and the record check wants the bytes after the NUL zero.
      char secret[sizeof(out.new_secret)] = {};
      if (request.find("params.secret", value) && copy_plain_string(value, secret, sizeof(secret)) &&
          valid_secret(secret)) {
        std::memcpy(out.new_secret, secret, sizeof(secret));
      }
      volatile char* wipe = secret;
      for (size_t at = 0; at < sizeof(secret); ++at) wipe[at] = 0;
      continue;
    }
    char id[40] = {};
    if (out.request_count < kMaxAnswers && request.find("id", value) && copy_plain_string(value, id, sizeof(id)) &&
        valid_device_id(id)) {
      auto& entry = out.requests[out.request_count++];
      std::memcpy(entry.id, id, sizeof(id));
      entry.kind = request_kind(request, type);
    }
  }
  parse_commands(reader, out);
  return true;
}

// Seconds a code is still offered; zero once it is too close to expiry to type it in.
inline uint32_t pair_code_remaining_s(uint32_t issued_ms, uint32_t now_ms) {
  const uint32_t age = now_ms - issued_ms;
  constexpr uint32_t usable = kPairCodeLifetimeMs - kPairCodeMarginMs;
  return age >= usable ? 0U : (usable - age) / 1000U;
}

}  // namespace esphome::openquatt_cloud::policy
