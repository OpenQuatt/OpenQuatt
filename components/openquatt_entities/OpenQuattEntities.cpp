#include "OpenQuattEntities.h"

#include "OpenQuattChunkedJsonWriter.h"
#include "OpenQuattHttpStatus.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "esphome/core/application.h"
#include "esphome/core/log.h"

namespace esphome {
namespace openquatt_entities {

using openquatt_common::PsramBuffer;
using EntityJsonGenerator = void (*)(web_server::WebServer*, void*, json::JsonBuilder&);

static const char* const TAG = "openquatt.entities";

namespace {

bool url_path_matches(const char* url, const char* path) {
  if (url == nullptr || path == nullptr) {
    return false;
  }
  const size_t path_len = std::strlen(path);
  return std::strncmp(url, path, path_len) == 0 && (url[path_len] == '\0' || url[path_len] == '?');
}

bool header_matches_host(const std::string& value, const std::string& host) {
  if (value.empty() || host.empty()) return false;
  size_t start = 0U;
  const size_t scheme = value.find("://");
  if (scheme != std::string::npos) start = scheme + 3U;
  const size_t end = value.find_first_of("/?#", start);
  return value.substr(start, end == std::string::npos ? std::string::npos : end - start) == host;
}

bool passes_same_origin(AsyncWebServerRequest* request) {
  const auto host = request->get_header("Host");
  if (!host.has_value() || host->empty()) return false;
  const auto origin = request->get_header("Origin");
  if (origin.has_value() && !header_matches_host(origin.value(), host.value())) return false;
  const auto referer = request->get_header("Referer");
  return !referer.has_value() || header_matches_host(referer.value(), host.value());
}

bool parse_curve_value(const std::string& raw, float* value) {
  if (value == nullptr || raw.empty() || raw.size() > 8U) return false;
  char* end = nullptr;
  errno = 0;
  const float parsed = std::strtof(raw.c_str(), &end);
  if (errno != 0 || end != raw.c_str() + raw.size() || !std::isfinite(parsed) || parsed < 20.0f || parsed > 70.0f ||
      std::round(parsed * 2.0f) != parsed * 2.0f) {
    return false;
  }
  *value = parsed;
  return true;
}

// Match JsonBuilder::serialize()'s maximum supported document size.
constexpr size_t ENTITY_JSON_BUFFER_SIZE = 5120;

struct RequestedEntity {
  std::string_view key;
  std::string_view domain;
  std::string_view name;
};

struct EntityPayload {
  void* source{nullptr};
  EntityJsonGenerator state_generator{nullptr};
  EntityJsonGenerator all_generator{nullptr};
};

template <typename EntitiesT>
EntityPayload find_entity_in(const EntitiesT& entities, std::string_view name, EntityJsonGenerator state_generator,
                             EntityJsonGenerator all_generator, bool include_internal) {
  for (auto* entity : entities) {
    if (entity == nullptr || (!include_internal && entity->is_internal()) ||
        !entity->name_equals(StringRef(name.data(), name.size()))) {
      continue;
    }
    return EntityPayload{entity, state_generator, all_generator};
  }
  return EntityPayload{};
}

EntityPayload find_entity_payload(const RequestedEntity& entity, bool include_internal) {
#ifdef USE_SENSOR
  if (entity.domain == "sensor") {
    return find_entity_in(App.get_sensors(), entity.name, web_server::WebServer::sensor_state_json_generator,
                          web_server::WebServer::sensor_all_json_generator, include_internal);
  }
#endif
#ifdef USE_BINARY_SENSOR
  if (entity.domain == "binary_sensor") {
    return find_entity_in(App.get_binary_sensors(), entity.name,
                          web_server::WebServer::binary_sensor_state_json_generator,
                          web_server::WebServer::binary_sensor_all_json_generator, include_internal);
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (entity.domain == "text_sensor") {
    return find_entity_in(App.get_text_sensors(), entity.name, web_server::WebServer::text_sensor_state_json_generator,
                          web_server::WebServer::text_sensor_all_json_generator, include_internal);
  }
#endif
#ifdef USE_SWITCH
  if (entity.domain == "switch") {
    return find_entity_in(App.get_switches(), entity.name, web_server::WebServer::switch_state_json_generator,
                          web_server::WebServer::switch_all_json_generator, include_internal);
  }
#endif
#ifdef USE_SELECT
  if (entity.domain == "select") {
    return find_entity_in(App.get_selects(), entity.name, web_server::WebServer::select_state_json_generator,
                          web_server::WebServer::select_all_json_generator, include_internal);
  }
#endif
#ifdef USE_NUMBER
  if (entity.domain == "number") {
    return find_entity_in(App.get_numbers(), entity.name, web_server::WebServer::number_state_json_generator,
                          web_server::WebServer::number_all_json_generator, include_internal);
  }
#endif
#ifdef USE_TEXT
  if (entity.domain == "text") {
    return find_entity_in(App.get_texts(), entity.name, web_server::WebServer::text_state_json_generator,
                          web_server::WebServer::text_all_json_generator, include_internal);
  }
#endif
#ifdef USE_DATETIME_TIME
  if (entity.domain == "time") {
    return find_entity_in(App.get_times(), entity.name, web_server::WebServer::time_state_json_generator,
                          web_server::WebServer::time_all_json_generator, include_internal);
  }
#endif
#ifdef USE_DATETIME_DATETIME
  if (entity.domain == "datetime") {
    return find_entity_in(App.get_datetimes(), entity.name, web_server::WebServer::datetime_state_json_generator,
                          web_server::WebServer::datetime_all_json_generator, include_internal);
  }
#endif
#ifdef USE_DATETIME_DATE
  if (entity.domain == "date") {
    return find_entity_in(App.get_dates(), entity.name, web_server::WebServer::date_state_json_generator,
                          web_server::WebServer::date_all_json_generator, include_internal);
  }
#endif
#ifdef USE_UPDATE
  if (entity.domain == "update") {
    return find_entity_in(App.get_updates(), entity.name, web_server::WebServer::update_state_json_generator,
                          web_server::WebServer::update_all_json_generator, include_internal);
  }
#endif
#ifdef USE_BUTTON
  if (entity.domain == "button") {
    return find_entity_in(App.get_buttons(), entity.name, web_server::WebServer::button_all_json_generator,
                          web_server::WebServer::button_all_json_generator, include_internal);
  }
#endif
  return EntityPayload{};
}

bool parse_entity_line(std::string_view line, RequestedEntity* entity) {
  if (entity == nullptr || line.empty()) {
    return false;
  }

  const size_t first_tab = line.find('\t');
  if (first_tab == std::string_view::npos) {
    return false;
  }
  const size_t second_tab = line.find('\t', first_tab + 1);
  if (second_tab == std::string_view::npos) {
    return false;
  }

  entity->key = line.substr(0, first_tab);
  entity->domain = line.substr(first_tab + 1, second_tab - first_tab - 1);
  entity->name = line.substr(second_tab + 1);
  return !entity->key.empty() && !entity->domain.empty() && !entity->name.empty();
}

class OpenQuattEntitiesRequestHandler : public AsyncWebHandler {
 public:
  explicit OpenQuattEntitiesRequestHandler(OpenQuattEntities* parent) : parent_(parent) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    request->url_to(url_buf);
    return url_path_matches(url_buf, "/openquatt/entities") && request->method() == HTTP_POST;
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    const std::string entities = request->arg("entities");
    if (entities.empty()) {
      request->send(409, "application/json", R"({"ok":false,"error":"missing_entities"})");
      return;
    }

    httpd_req_t* req = *request;
    httpd_resp_set_status(req, HTTPD_200);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    this->parent_->write_entities(req, request->arg("detail"), entities);
  }

 protected:
  OpenQuattEntities* parent_;
};

class PowerHouseRequestSnapshotHandler : public AsyncWebHandler {
 public:
  explicit PowerHouseRequestSnapshotHandler(OpenQuattEntities* parent) : parent_(parent) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    request->url_to(url_buf);
    return url_path_matches(url_buf, "/openquatt/power-house/snapshot") && request->method() == HTTP_GET;
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (!this->parent_->request_is_authenticated(request)) {
      request->requestAuthentication();
      return;
    }
    if (!passes_same_origin(request)) {
      request->send(409, "application/json", R"({"ok":false,"error":"forbidden"})");
      return;
    }
    const auto snapshot = this->parent_->get_power_house_snapshot();
    char intermediate_c[24];
    char warmup_extra_w[24];
    char memory_max_c[24];
    if (std::isfinite(snapshot.warmup_intermediate_c))
      std::snprintf(intermediate_c, sizeof(intermediate_c), "%.3f", snapshot.warmup_intermediate_c);
    else
      std::snprintf(intermediate_c, sizeof(intermediate_c), "null");
    if (std::isfinite(snapshot.warmup_extra_w))
      std::snprintf(warmup_extra_w, sizeof(warmup_extra_w), "%.3f", snapshot.warmup_extra_w);
    else
      std::snprintf(warmup_extra_w, sizeof(warmup_extra_w), "null");
    if (std::isfinite(snapshot.memory_max_c))
      std::snprintf(memory_max_c, sizeof(memory_max_c), "%.3f", snapshot.memory_max_c);
    else
      std::snprintf(memory_max_c, sizeof(memory_max_c), "null");

    constexpr size_t SNAPSHOT_JSON_BUFFER_SIZE = 1024;
    PsramBuffer<char> serialized;
    if (!serialized.allocate_external(SNAPSHOT_JSON_BUFFER_SIZE)) {
      openquatt_common::send_http_status(*request, openquatt_common::HttpStatus::SERVICE_UNAVAILABLE,
                                         R"({"ok":false,"error":"serialization_unavailable"})");
      return;
    }
    char* const body = serialized.data();
    int body_length = 0;
    if (!snapshot.available) {
      body_length = std::snprintf(body, SNAPSHOT_JSON_BUFFER_SIZE, R"({"ok":true,"available":false})");
    } else {
      const uint32_t age_ms = static_cast<uint32_t>(millis() - snapshot.captured_ms);
      body_length = std::snprintf(
          body, SNAPSHOT_JSON_BUFFER_SIZE,
          R"({"ok":true,"available":true,"snapshot":{"sample_id":%lu,"age_ms":%lu,"demand_source":"%s","warmup_active":%s,"outside_c":%.3f,"room_c":%.3f,"setpoint_c":%.3f,"effective_target_c":%.3f,"comfort_memory_c":%.3f,"kp_w_per_k":%.3f,"memory_max_c":%s,"comfort_below_c":%.3f,"comfort_above_c":%.3f,"modelled_base_w":%.3f,"selected_feedforward_w":%.3f,"room_feedback_w":%.3f,"room_proportional_w":%.3f,"room_integrating_w":%.3f,"adaptive_w":%.3f,"composed_w":%.3f,"requested_w":%.3f,"adjustments":{"warmup_w":%.3f,"envelope_w":%.3f,"slew_w":%.3f,"water_limit_w":%.3f,"recovery_floor_w":%.3f,"run_extension_w":%.3f,"supervisory_limit_w":%.3f},"dispatch_reason_code":%u,"hp1_level":%u,"hp2_level":%u,"warmup_intermediate_c":%s,"warmup_extra_w":%s}})",
          static_cast<unsigned long>(snapshot.sample_id), static_cast<unsigned long>(age_ms),
          snapshot.external ? "external" : "model", snapshot.warmup_active ? "true" : "false", snapshot.outside_c,
          snapshot.room_c, snapshot.setpoint_c, snapshot.effective_target_c, snapshot.comfort_memory_c,
          snapshot.kp_w_per_k, memory_max_c, snapshot.comfort_below_c, snapshot.comfort_above_c,
          snapshot.modelled_base_w, snapshot.selected_feedforward_w, snapshot.room_feedback_w,
          snapshot.room_proportional_w, snapshot.room_integrating_w, snapshot.adaptive_w, snapshot.composed_w,
          snapshot.requested_w, snapshot.warmup_adjustment_w, snapshot.envelope_adjustment_w,
          snapshot.slew_adjustment_w, snapshot.water_limit_adjustment_w, snapshot.recovery_floor_adjustment_w,
          snapshot.run_extension_adjustment_w, snapshot.supervisory_limit_adjustment_w,
          static_cast<unsigned>(snapshot.dispatch_reason_code), static_cast<unsigned>(snapshot.hp1_level),
          static_cast<unsigned>(snapshot.hp2_level), intermediate_c, warmup_extra_w);
    }
    if (body_length < 0 || static_cast<size_t>(body_length) >= SNAPSHOT_JSON_BUFFER_SIZE) {
      openquatt_common::send_http_status(*request, openquatt_common::HttpStatus::SERVICE_UNAVAILABLE,
                                         R"({"ok":false,"error":"snapshot_serialization_failed"})");
      return;
    }
    httpd_req_t* req = *request;
    httpd_resp_set_status(req, HTTPD_200);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, body, body_length);
  }

 protected:
  OpenQuattEntities* parent_;
};

class CurveBatchRequestHandler : public AsyncWebHandler {
 public:
  explicit CurveBatchRequestHandler(OpenQuattEntities* parent) : parent_(parent) {}

  bool canHandle(AsyncWebServerRequest* request) const override {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    request->url_to(url_buf);
    return request->method() == HTTP_POST && url_path_matches(url_buf, "/openquatt/curve/apply");
  }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (!this->parent_->request_is_authenticated(request)) {
      request->requestAuthentication();
      return;
    }
    const std::string token = request->arg("csrf_token");
    if (!passes_same_origin(request) || token.empty() || token != this->parent_->get_csrf_token()) {
      request->send(409, "application/json", R"({"ok":false,"error":"forbidden"})");
      return;
    }
    if (!this->parent_->curve_batch_available()) {
      openquatt_common::send_http_status(*request, openquatt_common::HttpStatus::SERVICE_UNAVAILABLE,
                                         R"({"ok":false,"error":"unavailable"})");
      return;
    }

    static constexpr std::array<const char*, 6> KEYS = {"curveM20", "curveM10", "curve0",
                                                        "curve5",   "curve10",  "curve15"};
    std::array<float, 6> values{};
    for (size_t index = 0; index < KEYS.size(); ++index) {
      if (!parse_curve_value(request->arg(KEYS[index]), &values[index])) {
        request->send(409, "application/json", R"({"ok":false,"error":"invalid_curve"})");
        return;
      }
    }
    if (!this->parent_->queue_curve_batch(values)) {
      request->send(409, "application/json", R"({"ok":false,"error":"busy"})");
      return;
    }
    auto* response = request->beginResponse(200, "application/json", R"({"ok":true,"queued":true})");
    // ESPHome 2026.9's numeric status switch does not include 202.
    httpd_resp_set_status(*request, "202 Accepted");
    response->addHeader("Cache-Control", "no-store");
    request->send(response);
  }

 protected:
  OpenQuattEntities* parent_;
};

}  // namespace

float OpenQuattEntities::get_setup_priority() const { return setup_priority::WIFI; }

void OpenQuattEntities::setup() {
  if (web_server_base::global_web_server_base == nullptr) {
    ESP_LOGW(TAG, "web_server_base is not available; bulk entity endpoint disabled");
    return;
  }
  web_server_base::global_web_server_base->add_handler(new OpenQuattEntitiesRequestHandler(this));
  web_server_base::global_web_server_base->add_handler(new PowerHouseRequestSnapshotHandler(this));
  if (this->curve_batch_available()) {
    web_server_base::global_web_server_base->add_handler(new CurveBatchRequestHandler(this));
  }
}

void OpenQuattEntities::dump_config() {
  ESP_LOGCONFIG(TAG, "OpenQuatt bulk entities endpoint:");
  ESP_LOGCONFIG(TAG, "  Web server: %s", this->web_server_ != nullptr ? "configured" : "missing");
  ESP_LOGCONFIG(TAG, "  Curve batch: %s", YESNO(this->curve_batch_available()));
}

bool OpenQuattEntities::curve_batch_available() const {
  return this->web_auth_ != nullptr && std::all_of(this->curve_points_.begin(), this->curve_points_.end(),
                                                   [](number::Number* point) { return point != nullptr; });
}

void OpenQuattEntities::publish_power_house_snapshot(PowerHouseRequestSnapshot snapshot) {
  portENTER_CRITICAL(&this->power_house_snapshot_mux_);
  snapshot.sample_id = ++this->power_house_snapshot_id_;
  snapshot.available = true;
  this->power_house_snapshot_ = snapshot;
  portEXIT_CRITICAL(&this->power_house_snapshot_mux_);
}

void OpenQuattEntities::clear_power_house_snapshot() {
  portENTER_CRITICAL(&this->power_house_snapshot_mux_);
  this->power_house_snapshot_.available = false;
  portEXIT_CRITICAL(&this->power_house_snapshot_mux_);
}

PowerHouseRequestSnapshot OpenQuattEntities::get_power_house_snapshot() const {
  portENTER_CRITICAL(&this->power_house_snapshot_mux_);
  const auto snapshot = this->power_house_snapshot_;
  portEXIT_CRITICAL(&this->power_house_snapshot_mux_);
  return snapshot;
}

bool OpenQuattEntities::request_is_authenticated(AsyncWebServerRequest* request) const {
  return this->web_auth_ != nullptr && this->web_auth_->request_is_authenticated(request);
}

std::string OpenQuattEntities::get_csrf_token() const {
  return this->web_auth_ == nullptr ? "" : this->web_auth_->get_csrf_token();
}

bool OpenQuattEntities::queue_curve_batch(const std::array<float, 6>& values) {
  auto* base = web_server_base::global_web_server_base;
  if (!this->curve_batch_available() || base == nullptr || base->is_recovery_active()) return false;
  bool expected = false;
  if (!this->curve_batch_pending_.compare_exchange_strong(expected, true)) return false;
  const uint32_t epoch = base->recovery_epoch();
  this->defer([this, values, epoch]() {
    auto* current_base = web_server_base::global_web_server_base;
    if (current_base != nullptr && !current_base->is_recovery_active() && epoch == current_base->recovery_epoch()) {
      for (size_t index = 0; index < values.size(); ++index) {
        if (this->curve_points_[index]->state == values[index]) continue;
        auto call = this->curve_points_[index]->make_call();
        call.set_value(values[index]);
        call.perform();
      }
    }
    this->curve_batch_pending_.store(false);
  });
  return true;
}

void OpenQuattEntities::write_entities(httpd_req_t* req, const std::string& detail, const std::string& entities) const {
  PsramBuffer<char> serialized;
  openquatt_common::ChunkedJsonWriter<512, PsramBuffer<char>> writer(req);
  const bool writer_ready = writer.allocate_buffer();
  if (!serialized.allocate_external(ENTITY_JSON_BUFFER_SIZE) || !writer_ready) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_send(req, R"({"ok":false,"error":"serialization_unavailable"})", HTTPD_RESP_USE_STRLEN);
    return;
  }
  const bool detail_all = detail == "all";
  // Mirror ESPHome's direct entity endpoints: an explicitly requested internal entity is returned,
  // even when internal entities are not listed in the web UI.
  const bool include_internal = true;
  // The handler owns the decoded string until this response has been sent.
  const std::string_view raw(entities);
  std::vector<std::string_view> missing;
  std::vector<std::string_view> errors;

  if (!writer.write_literal(R"({"ok":true,"detail":)") ||
      !writer.write_json_string(detail_all ? "all" : "state", detail_all ? 3 : 5) ||
      !writer.write_literal(R"(,"entities":{)")) {
    httpd_resp_send_chunk(req, nullptr, 0);
    return;
  }

  bool first_entity = true;
  for (size_t start = 0; start < raw.size();) {
    const size_t end = raw.find('\n', start);
    const std::string_view line = raw.substr(start, end == std::string_view::npos ? end : end - start);
    start = end == std::string_view::npos ? raw.size() : end + 1;
    RequestedEntity entity;
    if (!parse_entity_line(line, &entity)) {
      continue;
    }
    const EntityPayload payload = find_entity_payload(entity, include_internal);
    if (payload.source == nullptr || payload.all_generator == nullptr) {
      missing.push_back(entity.key);
      continue;
    }

    const EntityJsonGenerator generator =
        detail_all || payload.state_generator == nullptr ? payload.all_generator : payload.state_generator;
    size_t serialized_size;
    {
      json::JsonBuilder builder;
      generator(this->web_server_, payload.source, builder);
      serialized_size = builder.serialize_to(serialized.data(), serialized.size());
    }
    // serialize_to() returns the buffer capacity on truncation. Do not emit
    // an entity key or any of its JSON until the complete document fits.
    if (serialized_size >= serialized.size()) {
      errors.push_back(entity.key);
      continue;
    }

    if (!first_entity && !writer.write_char(',')) {
      break;
    }
    first_entity = false;
    if (!writer.write_json_string(entity.key.data(), entity.key.size()) || !writer.write_char(':') ||
        !writer.write_literal(serialized.data())) {
      break;
    }
  }

  if (!writer.write_literal(R"(},"missing":[)")) {
    httpd_resp_send_chunk(req, nullptr, 0);
    return;
  }
  for (size_t index = 0; index < missing.size(); ++index) {
    if ((index > 0 && !writer.write_char(',')) ||
        !writer.write_json_string(missing[index].data(), missing[index].size())) {
      break;
    }
  }

  if (!writer.write_literal(R"(],"errors":[)")) {
    httpd_resp_send_chunk(req, nullptr, 0);
    return;
  }
  for (size_t index = 0; index < errors.size(); ++index) {
    if ((index > 0 && !writer.write_char(',')) ||
        !writer.write_json_string(errors[index].data(), errors[index].size())) {
      break;
    }
  }

  writer.write_literal("]}");
  writer.flush();
  httpd_resp_send_chunk(req, nullptr, 0);
}

}  // namespace openquatt_entities
}  // namespace esphome
