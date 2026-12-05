#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <map>
#include <optional>
#include <cstdarg>
#include <cstdio>
#include <functional>

using StringRef = std::string;
static constexpr int HTTP_GET = 1;
static constexpr int HTTP_POST = 2;

class AsyncResponseStream {
 public:
  std::string body;
  std::map<std::string, std::string> headers;
  void addHeader(const char* key, const char* value) { headers[key] = value; }
  void printf(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    body = buffer;
  }
};

class AsyncWebServerRequest;
struct httpd_req_t {
  AsyncWebServerRequest* owner;
  const char* uri;
  size_t content_len;
};

class AsyncWebServerRequest {
 public:
  std::string username;
  std::string password;
  bool challenged{false};
  bool paired_only{false};
  static constexpr size_t URL_BUF_SIZE = 256;
  std::string url{"/auth/status"};
  size_t content_length{0};
  httpd_req_t raw{};
  operator httpd_req_t*() {
    raw = {this, url.c_str(), content_length};
    return &raw;
  }
  int verb{HTTP_GET};
  int response_code{0};
  int pending_status{200};
  std::map<std::string, std::string> response_headers;
  std::string response_body;
  std::function<void()> before_send;
  std::map<std::string, std::string> headers;
  std::map<std::string, std::string> arguments;
  std::optional<std::string> get_header(const char* name) const {
    auto it = headers.find(name);
    return it == headers.end() ? std::nullopt : std::optional<std::string>(it->second);
  }
  std::string arg(const char* name) const {
    auto it = arguments.find(name);
    return it == arguments.end() ? "" : it->second;
  }
  int method() const { return verb; }
  StringRef url_to(char*) const { return url; }
  AsyncResponseStream* beginResponseStream(const char*) { return new AsyncResponseStream; }
  AsyncResponseStream* beginResponse(int code, const char*, const char* body) {
    pending_status = code;
    auto* response = new AsyncResponseStream;
    response->body = body;
    return response;
  }
  void send(AsyncResponseStream* stream) {
    if (before_send) before_send();
    response_code = pending_status;
    response_headers = stream->headers;
    response_body = stream->body;
    delete stream;
  }
  void send(int code, const char* = nullptr, const char* body = "") {
    if (before_send) before_send();
    response_code = code;
    response_body = body;
  }
  bool authenticate(const char* user, const char* pass) {
    if (paired_only) return std::string(user) == pass;
    return username == user && password == pass;
  }
  void requestAuthentication() { challenged = true; }
};

class AsyncWebHandler {
 public:
  // Track stack and heap handlers; stack instances leave this registry before
  // WebServerLifetime releases the firmware-lifetime heap handlers.
  inline static std::vector<AsyncWebHandler*> live_handlers;
  AsyncWebHandler() { live_handlers.push_back(this); }
  virtual ~AsyncWebHandler() {
    live_handlers.erase(std::remove(live_handlers.begin(), live_handlers.end(), this), live_handlers.end());
  }
  virtual bool canHandle(AsyncWebServerRequest*) const { return true; }
  virtual void handleRequest(AsyncWebServerRequest*) {}
  virtual void handleUpload(AsyncWebServerRequest*, const std::string&, size_t, uint8_t*, size_t, bool) {}
  virtual void handleBody(AsyncWebServerRequest*, uint8_t*, size_t, size_t, size_t) {}
  virtual bool isRequestHandlerTrivial() const { return false; }
};

class AsyncWebServer {
 public:
  inline static size_t live_servers{0};
  explicit AsyncWebServer(uint16_t) { ++live_servers; }
  ~AsyncWebServer() { --live_servers; }
  void begin() {}
  void end() {}
  void* get_server() { return this; }
  void addHandler(AsyncWebHandler* handler) { handlers.push_back(handler); }
  std::vector<AsyncWebHandler*> handlers;
};

class DefaultHeaders {
 public:
  static DefaultHeaders& Instance() {
    static DefaultHeaders headers;
    return headers;
  }
  void addHeader(const char*, const char*) {}
};
