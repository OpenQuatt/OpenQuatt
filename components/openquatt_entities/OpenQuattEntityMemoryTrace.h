#pragma once

// HIL-only phase instrumentation for /openquatt/entities.
//
// Define OPENQUATT_ENTITY_MEMORY_TRACE in a dedicated measurement build. The
// normal build compiles the no-op overloads and keeps neither the endpoint nor
// the trace storage. The endpoint is intentionally separate from the product
// routes and must not be included in release firmware.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef OPENQUATT_ENTITY_MEMORY_TRACE

#include "esphome/components/web_server_base/web_server_base.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

namespace esphome::openquatt_entities::hil {

constexpr size_t TRACE_MARK_CAPACITY = 16;
constexpr uint32_t INTERNAL_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr uint32_t PSRAM_CAPS = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;

struct Mark {
  const char* phase{nullptr};
  uint32_t at_us{0};
  uint32_t internal_free{0};
  uint32_t internal_min{0};
  uint32_t internal_largest{0};
  uint32_t psram_free{0};
  uint32_t psram_min{0};
  uint32_t psram_largest{0};
};

struct TraceState {
  bool active{false};
  bool pending{false};
  bool detail_all{false};
  uint32_t started_us{0};
  uint32_t body_chars{0};
  size_t mark_count{0};
  Mark marks[TRACE_MARK_CAPACITY]{};

  uint32_t entity_attempts{0};
  uint32_t entity_ok{0};
  uint32_t entity_missing{0};
  uint32_t entity_errors{0};
  uint32_t entity_build_us{0};
  uint32_t entity_serialize_us{0};
  uint32_t entity_max_json_bytes{0};
  uint32_t entity_min_internal_free{0xFFFFFFFFU};
  uint32_t entity_min_internal_largest{0xFFFFFFFFU};
  uint32_t entity_max_internal_used{0};

  // Free internal heap at the start of the current entity. observe_entity_heap()
  // turns the difference into a per-entity peak; it is not a global watermark.
  uint32_t entity_start_internal_free{0};
  uint32_t entity_build_started_us{0};
  uint32_t entity_serialize_started_us{0};

  void reset_for_capture() {
    *this = TraceState{};
    this->pending = true;
  }

  void begin_request(uint32_t body_chars_, bool detail_all_) {
    *this = TraceState{};
    this->active = true;
    this->detail_all = detail_all_;
    this->body_chars = body_chars_;
    this->started_us = static_cast<uint32_t>(esp_timer_get_time());
  }

  void finish_request() {
    this->active = false;
    this->pending = false;
  }

  void capture(const char* phase) {
    if (!this->active || this->mark_count >= TRACE_MARK_CAPACITY) return;
    Mark& mark = this->marks[this->mark_count++];
    mark.phase = phase;
    mark.at_us = static_cast<uint32_t>(esp_timer_get_time()) - this->started_us;
    mark.internal_free = static_cast<uint32_t>(heap_caps_get_free_size(INTERNAL_CAPS));
    mark.internal_min = static_cast<uint32_t>(heap_caps_get_minimum_free_size(INTERNAL_CAPS));
    mark.internal_largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(INTERNAL_CAPS));
    mark.psram_free = static_cast<uint32_t>(heap_caps_get_free_size(PSRAM_CAPS));
    mark.psram_min = static_cast<uint32_t>(heap_caps_get_minimum_free_size(PSRAM_CAPS));
    mark.psram_largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(PSRAM_CAPS));
  }

  void observe_entity_heap() {
    const uint32_t internal_free = static_cast<uint32_t>(heap_caps_get_free_size(INTERNAL_CAPS));
    const uint32_t internal_largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(INTERNAL_CAPS));
    this->entity_min_internal_free = std::min(this->entity_min_internal_free, internal_free);
    this->entity_min_internal_largest = std::min(this->entity_min_internal_largest, internal_largest);
    if (this->entity_start_internal_free != 0) {
      const uint32_t used =
          this->entity_start_internal_free > internal_free ? this->entity_start_internal_free - internal_free : 0U;
      this->entity_max_internal_used = std::max(this->entity_max_internal_used, used);
    }
  }

  void begin_entity() {
    if (!this->active) return;
    ++this->entity_attempts;
    this->entity_start_internal_free = static_cast<uint32_t>(heap_caps_get_free_size(INTERNAL_CAPS));
    this->entity_build_started_us = static_cast<uint32_t>(esp_timer_get_time());
    this->observe_entity_heap();
  }

  void found_entity() {
    if (!this->active) return;
    ++this->entity_ok;
    this->entity_serialize_started_us = static_cast<uint32_t>(esp_timer_get_time());
    this->observe_entity_heap();
  }

  void built_entity(size_t json_bytes) {
    if (!this->active) return;
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time());
    this->entity_serialize_us += now - this->entity_serialize_started_us;
    this->entity_max_json_bytes = std::max(this->entity_max_json_bytes, static_cast<uint32_t>(json_bytes));
    this->observe_entity_heap();
  }

  void end_entity() {
    if (!this->active) return;
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time());
    this->entity_build_us += now - this->entity_build_started_us;
    this->observe_entity_heap();
  }

  void missing_entity() {
    if (!this->active) return;
    ++this->entity_missing;
  }

  void error_entity() {
    if (!this->active) return;
    ++this->entity_errors;
  }
};

inline TraceState& state() {
  static TraceState value;
  return value;
}

inline void reset_trace() { state().reset_for_capture(); }
inline void begin_request(size_t body_chars, bool detail_all) {
  state().begin_request(static_cast<uint32_t>(body_chars), detail_all);
}
inline void finish_request() { state().finish_request(); }
inline void set_body_chars(size_t body_chars) { state().body_chars = static_cast<uint32_t>(body_chars); }
inline void set_detail(bool detail_all) { state().detail_all = detail_all; }
inline void mark(const char* phase) { state().capture(phase); }
inline void begin_entity() { state().begin_entity(); }
inline void found_entity() { state().found_entity(); }
inline void built_entity(size_t json_bytes) { state().built_entity(json_bytes); }
inline void end_entity() { state().end_entity(); }
inline void missing_entity() { state().missing_entity(); }
inline void error_entity() { state().error_entity(); }

class MemoryTraceHandler final : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest* request) const override {
    if (request->method() != HTTP_GET) return false;
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    request->url_to(url_buf);
    return std::strcmp(url_buf, "/openquatt/hil/entities-memory") == 0;
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (request->arg("reset") == "1") {
      state().reset_for_capture();
    }
    const uint32_t probe_internal = static_cast<uint32_t>(heap_caps_get_free_size(INTERNAL_CAPS));
    const uint32_t probe_largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(INTERNAL_CAPS));
    const uint32_t probe_psram = static_cast<uint32_t>(heap_caps_get_free_size(PSRAM_CAPS));

    httpd_req_t* req = *request;
    httpd_resp_set_status(req, HTTPD_200);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    char line[512];
    int size = std::snprintf(
        line, sizeof(line),
        R"({"ok":true,"probe":{"internal_free":%lu,"internal_largest":%lu,"psram_free":%lu},"active":%s,"pending":%s,"body_chars":%lu,"detail":"%s","marks":[)",
        static_cast<unsigned long>(probe_internal), static_cast<unsigned long>(probe_largest),
        static_cast<unsigned long>(probe_psram), state().active ? "true" : "false", state().pending ? "true" : "false",
        static_cast<unsigned long>(state().body_chars), state().detail_all ? "all" : "state");
    if (size < 0 || static_cast<size_t>(size) >= sizeof(line) || httpd_resp_send_chunk(req, line, size) != ESP_OK) {
      httpd_resp_send_chunk(req, nullptr, 0);
      return;
    }

    for (size_t index = 0; index < state().mark_count; ++index) {
      const Mark& mark = state().marks[index];
      size = std::snprintf(
          line, sizeof(line),
          R"(%s{"phase":"%s","at_us":%lu,"internal_free":%lu,"internal_min":%lu,"internal_largest":%lu,"psram_free":%lu,"psram_min":%lu,"psram_largest":%lu})",
          index == 0 ? "" : ",", mark.phase, static_cast<unsigned long>(mark.at_us),
          static_cast<unsigned long>(mark.internal_free), static_cast<unsigned long>(mark.internal_min),
          static_cast<unsigned long>(mark.internal_largest), static_cast<unsigned long>(mark.psram_free),
          static_cast<unsigned long>(mark.psram_min), static_cast<unsigned long>(mark.psram_largest));
      if (size < 0 || static_cast<size_t>(size) >= sizeof(line) || httpd_resp_send_chunk(req, line, size) != ESP_OK) {
        httpd_resp_send_chunk(req, nullptr, 0);
        return;
      }
    }

    size = std::snprintf(
        line, sizeof(line),
        R"(],"entities":{"attempts":%lu,"ok":%lu,"missing":%lu,"errors":%lu,"build_us":%lu,"serialize_us":%lu,"max_json_bytes":%lu,"min_internal_free":%lu,"min_internal_largest":%lu,"max_internal_used":%lu}})",
        static_cast<unsigned long>(state().entity_attempts), static_cast<unsigned long>(state().entity_ok),
        static_cast<unsigned long>(state().entity_missing), static_cast<unsigned long>(state().entity_errors),
        static_cast<unsigned long>(state().entity_build_us), static_cast<unsigned long>(state().entity_serialize_us),
        static_cast<unsigned long>(state().entity_max_json_bytes),
        static_cast<unsigned long>(state().entity_min_internal_free == 0xFFFFFFFFU ? 0U
                                                                                   : state().entity_min_internal_free),
        static_cast<unsigned long>(
            state().entity_min_internal_largest == 0xFFFFFFFFU ? 0U : state().entity_min_internal_largest),
        static_cast<unsigned long>(state().entity_max_internal_used));
    if (size < 0 || static_cast<size_t>(size) >= sizeof(line) || httpd_resp_send_chunk(req, line, size) != ESP_OK) {
      httpd_resp_send_chunk(req, nullptr, 0);
      return;
    }
    httpd_resp_send_chunk(req, nullptr, 0);
  }
};

inline void register_handler() {
  auto* base = web_server_base::global_web_server_base;
  if (base != nullptr) base->add_handler(new MemoryTraceHandler());  // NOLINT(cppcoreguidelines-owning-memory)
}

}  // namespace esphome::openquatt_entities::hil

#else

namespace esphome::openquatt_entities::hil {

inline void reset_trace() {}
inline void begin_request(size_t, bool) {}
inline void finish_request() {}
inline void set_body_chars(size_t) {}
inline void set_detail(bool) {}
inline void mark(const char*) {}
inline void begin_entity() {}
inline void found_entity() {}
inline void built_entity(size_t) {}
inline void end_entity() {}
inline void missing_entity() {}
inline void error_entity() {}
inline void register_handler() {}

}  // namespace esphome::openquatt_entities::hil

#endif  // OPENQUATT_ENTITY_MEMORY_TRACE
