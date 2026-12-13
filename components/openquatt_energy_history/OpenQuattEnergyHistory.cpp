#include "OpenQuattEnergyHistory.h"

#include "OpenQuattHttpStatus.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "esp_random.h"
#include "esp_system.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "esphome/core/log.h"
#include <sys/time.h>
#include <ctime>
#ifdef USE_OPENQUATT_WEATHER
#include "esphome/components/network/util.h"
#endif

namespace esphome {
namespace openquatt_energy_history {

static const char* const TAG = "openquatt.energy_history";

namespace {

constexpr uint32_t SHUTDOWN_LOCK_TIMEOUT_MS = 200U;
// The NVS key is stable across OTA images regardless of their linker layout.
constexpr char SHUTDOWN_NAMESPACE[] = "oq_energy";
constexpr char CLEAN_SHUTDOWN_KEY[] = "clean_shutdown";
constexpr char COST_CHECKPOINT_KEY[] = "costs_v1";
constexpr uint32_t COST_CHECKPOINT_MS = 240000U;  // 4 min + bounded capture interval.

constexpr uint8_t CLEAN_SHUTDOWN_VERSION = 1U;

bool consume_clean_shutdown_marker(bool& stale_marker) {
  stale_marker = true;
  nvs_handle_t handle;
  if (nvs_open(SHUTDOWN_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    return false;
  }
  uint8_t marker = 0;
  const bool read = nvs_get_u8(handle, CLEAN_SHUTDOWN_KEY, &marker) == ESP_OK;
  const esp_err_t erase_result = nvs_erase_key(handle, CLEAN_SHUTDOWN_KEY);
  const bool erased = erase_result == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  stale_marker = !erased && erase_result != ESP_ERR_NVS_NOT_FOUND;
  return read && erased && marker == CLEAN_SHUTDOWN_VERSION && esp_reset_reason() == ESP_RST_SW;
}

bool save_clean_shutdown_marker() {
  nvs_handle_t handle;
  if (nvs_open(SHUTDOWN_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
    return false;
  }
  const bool saved =
      nvs_set_u8(handle, CLEAN_SHUTDOWN_KEY, CLEAN_SHUTDOWN_VERSION) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return saved;
}

class HourStateLock {
 public:
  explicit HourStateLock(SemaphoreHandle_t mutex, TickType_t timeout = portMAX_DELAY)
      : mutex_(xSemaphoreTake(mutex, timeout) == pdTRUE ? mutex : nullptr) {}
  ~HourStateLock() {
    if (this->mutex_ != nullptr) {
      xSemaphoreGive(this->mutex_);
    }
  }
  explicit operator bool() const { return this->mutex_ != nullptr; }
  HourStateLock(const HourStateLock&) = delete;
  HourStateLock& operator=(const HourStateLock&) = delete;

 private:
  SemaphoreHandle_t mutex_;
};

static std::string base64_encode_bytes_(const uint8_t* data, size_t length) {
  static constexpr char TABLE[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((length + 2U) / 3U) * 4U);

  for (size_t i = 0; i < length; i += 3U) {
    const uint32_t byte_a = data[i];
    const uint32_t byte_b = i + 1U < length ? data[i + 1U] : 0U;
    const uint32_t byte_c = i + 2U < length ? data[i + 2U] : 0U;
    const uint32_t triple = (byte_a << 16U) | (byte_b << 8U) | byte_c;

    out.push_back(TABLE[(triple >> 18U) & 0x3FU]);
    out.push_back(TABLE[(triple >> 12U) & 0x3FU]);
    out.push_back(i + 1U < length ? TABLE[(triple >> 6U) & 0x3FU] : '=');
    out.push_back(i + 2U < length ? TABLE[triple & 0x3FU] : '=');
  }

  return out;
}

static void fill_random_token_(std::array<uint8_t, 32>* key) {
  if (key == nullptr) {
    return;
  }
  for (size_t i = 0; i < key->size(); i += sizeof(uint32_t)) {
    const uint32_t rnd = esp_random();
    for (size_t byte_index = 0; byte_index < sizeof(uint32_t) && i + byte_index < key->size(); ++byte_index) {
      (*key)[i + byte_index] = static_cast<uint8_t>(rnd >> (byte_index * 8U));
    }
  }
}

static bool header_matches_host_(const std::string& header_value, const std::string& host) {
  if (host.empty() || header_value.empty()) {
    return false;
  }

  size_t authority_start = 0;
  const size_t scheme_pos = header_value.find("://");
  if (scheme_pos != std::string::npos) {
    authority_start = scheme_pos + 3U;
  }
  const size_t authority_end = header_value.find_first_of("/?#", authority_start);
  const std::string authority = header_value.substr(
      authority_start, authority_end == std::string::npos ? std::string::npos : authority_end - authority_start);
  return authority == host;
}

static bool url_path_matches(const char* url, const char* path) {
  if (url == nullptr || path == nullptr) {
    return false;
  }
  const size_t path_len = std::strlen(path);
  return std::strncmp(url, path, path_len) == 0 && (url[path_len] == '\0' || url[path_len] == '?');
}

static bool read_query_value(httpd_req_t* req, const char* key, char* value, size_t value_size) {
  if (req == nullptr || key == nullptr || value == nullptr || value_size == 0U) {
    return false;
  }
  const size_t query_len = httpd_req_get_url_query_len(req);
  if (query_len == 0U || query_len >= 192U) {
    return false;
  }
  char query[192];
  if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
    return false;
  }
  return httpd_query_key_value(query, key, value, value_size) == ESP_OK;
}

static uint32_t read_query_date_key(httpd_req_t* req, const char* key) {
  char value[16];
  if (!read_query_value(req, key, value, sizeof(value))) {
    return 0;
  }
  char* end = nullptr;
  const unsigned long parsed = std::strtoul(value, &end, 10);
  if (end == value || *end != '\0' || parsed < 20200101UL || parsed > 20991231UL) {
    return 0;
  }
  return static_cast<uint32_t>(parsed);
}

static bool read_query_flag(httpd_req_t* req, const char* key, bool default_value = false) {
  char value[8];
  if (!read_query_value(req, key, value, sizeof(value))) {
    return default_value;
  }
  return std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0 || std::strcmp(value, "yes") == 0;
}

enum class EnergyHistoryExportMode : uint8_t {
  DAYS,
  DAYS_AND_HOURS,
  HOURS,
};

static EnergyHistoryExportMode read_export_mode(httpd_req_t* req) {
  char value[24];
  if (!read_query_value(req, "mode", value, sizeof(value))) {
    return EnergyHistoryExportMode::DAYS_AND_HOURS;
  }
  if (std::strcmp(value, "days") == 0 || std::strcmp(value, "daily") == 0) {
    return EnergyHistoryExportMode::DAYS;
  }
  if (std::strcmp(value, "hours") == 0 || std::strcmp(value, "hourly") == 0) {
    return EnergyHistoryExportMode::HOURS;
  }
  return EnergyHistoryExportMode::DAYS_AND_HOURS;
}

static const char* export_mode_id(EnergyHistoryExportMode mode) {
  switch (mode) {
    case EnergyHistoryExportMode::DAYS:
      return "days";
    case EnergyHistoryExportMode::HOURS:
      return "hours";
    case EnergyHistoryExportMode::DAYS_AND_HOURS:
    default:
      return "days_and_hours";
  }
}

static bool export_mode_includes_days(EnergyHistoryExportMode mode) {
  return mode == EnergyHistoryExportMode::DAYS || mode == EnergyHistoryExportMode::DAYS_AND_HOURS;
}

static bool export_mode_includes_hours(EnergyHistoryExportMode mode) {
  return mode == EnergyHistoryExportMode::HOURS || mode == EnergyHistoryExportMode::DAYS_AND_HOURS;
}

static std::string trim_copy(const std::string& value) {
  size_t first = 0;
  while (first < value.size() && std::isspace(static_cast<unsigned char>(value[first]))) {
    ++first;
  }
  size_t last = value.size();
  while (last > first && std::isspace(static_cast<unsigned char>(value[last - 1U]))) {
    --last;
  }
  return value.substr(first, last - first);
}

}  // namespace

class ChunkedTextWriter {
 public:
  explicit ChunkedTextWriter(httpd_req_t* req) : req_(req) {}

  bool begin_response(const char* content_type, bool download = false, bool buffered = false) {
    // Merge the tiny per-field writes of a JSON download into bounded PSRAM chunks.
    if (!this->scratch_.allocate_external((download || buffered) ? kDownloadBufferBytes : kFormatBytes)) {
      httpd_resp_set_status(this->req_, "503 Service Unavailable");
      httpd_resp_set_type(this->req_, "application/json");
      httpd_resp_set_hdr(this->req_, "Cache-Control", "no-store");
      httpd_resp_send(this->req_, R"({"ok":false,"error":"serialization_unavailable"})", HTTPD_RESP_USE_STRLEN);
      return false;
    }
    httpd_resp_set_status(this->req_, HTTPD_200);
    httpd_resp_set_type(this->req_, content_type);
    httpd_resp_set_hdr(this->req_, "Cache-Control", "no-store");
    if (download) {
      httpd_resp_set_hdr(this->req_, "Content-Disposition", "attachment; filename=\"openquatt-energy-history.json\"");
    }
    return true;
  }

  bool printf(const char* format, ...) {
    if (!this->scratch_ || this->failed_) {
      return false;
    }
    if (this->scratch_.size() - this->used_ < kFormatBytes && !this->flush_()) return false;
    va_list args;
    va_start(args, format);
    const int written = std::vsnprintf(this->scratch_.data() + this->used_, kFormatBytes, format, args);
    va_end(args);
    if (written < 0 || static_cast<size_t>(written) >= kFormatBytes) {
      return this->abort();
    }
    this->used_ += static_cast<size_t>(written);
    return this->scratch_.size() > kFormatBytes || this->flush_();
  }

  bool finish() {
    if (!this->flush_()) return false;
    return httpd_resp_send_chunk(this->req_, nullptr, 0) == ESP_OK || this->abort();
  }

  bool abort() {
    this->failed_ = true;
    // Abort this active request synchronously; HTTPD retains descriptor ownership.
    shutdown(httpd_req_to_sockfd(this->req_), SHUT_RDWR);
    return false;
  }

 private:
  bool flush_() {
    if (this->failed_) return false;
    if (this->used_ && httpd_resp_send_chunk(this->req_, this->scratch_.data(), this->used_) != ESP_OK) {
      return this->abort();
    }
    this->used_ = 0;
    return true;
  }

  static constexpr size_t kFormatBytes = 192U;
  static constexpr size_t kDownloadBufferBytes = 2048U;
  httpd_req_t* req_;
  openquatt_common::PsramBuffer<char> scratch_;
  size_t used_{0};
  bool failed_{false};
};

class OpenQuattEnergyHistoryRequestHandler : public AsyncWebHandler {
 public:
  explicit OpenQuattEnergyHistoryRequestHandler(OpenQuattEnergyHistory* parent) : parent_(parent) {}

  bool passes_same_origin_(AsyncWebServerRequest* request) const {
    const auto host = request->get_header("Host");
    if (!host.has_value() || host->empty()) {
      return false;
    }

    const auto origin = request->get_header("Origin");
    if (origin.has_value() && !header_matches_host_(origin.value(), host.value())) {
      return false;
    }

    const auto referer = request->get_header("Referer");
    if (referer.has_value() && !header_matches_host_(referer.value(), host.value())) {
      return false;
    }

    return true;
  }

  bool canHandle(AsyncWebServerRequest* request) const override { return route_(request) != Route::NOT_FOUND; }

  void handleRequest(AsyncWebServerRequest* request) override {
    if (!this->parent_->runtime_storage_ready()) {
      openquatt_common::send_http_status(*request, openquatt_common::HttpStatus::SERVICE_UNAVAILABLE,
                                         R"({"ok":false,"error":"psram_unavailable"})");
      return;
    }
    switch (route_(request)) {
      case Route::IMPORT:
        this->handle_import_(request);
        return;
      case Route::EXPORT:
        this->parent_->write_history_export(*request);
        return;
      case Route::HISTORY:
        this->parent_->write_history(*request);
        return;
      case Route::TARIFFS:
#ifdef USE_OPENQUATT_WEATHER
        this->parent_->write_tariff_forecast(*request);
#else
        request->send(404);
#endif
        return;
      case Route::NOT_FOUND:
        request->send(404);
        return;
    }
  }

 protected:
  enum class Route : uint8_t { NOT_FOUND, IMPORT, EXPORT, HISTORY, TARIFFS };

  __attribute__((noinline)) static Route route_(AsyncWebServerRequest* request) {
    char url_buf[AsyncWebServerRequest::URL_BUF_SIZE];
    request->url_to(url_buf);
    if (url_path_matches(url_buf, "/energy/history/import") && request->method() == HTTP_POST) {
      return Route::IMPORT;
    }
    if (url_path_matches(url_buf, "/energy/history/export") && request->method() == HTTP_GET) {
      return Route::EXPORT;
    }
#ifdef USE_OPENQUATT_WEATHER
    if (url_path_matches(url_buf, "/energy/tariffs") && request->method() == HTTP_GET) return Route::TARIFFS;
#endif
    if (url_path_matches(url_buf, "/energy/history") && request->method() == HTTP_GET) {
      return Route::HISTORY;
    }
    return Route::NOT_FOUND;
  }

  __attribute__((noinline)) void handle_import_(AsyncWebServerRequest* request) {
    uint32_t clear_generation = 0;
    if (!this->passes_same_origin_(request) ||
        !this->parent_->parse_import_csrf_token(request->arg("csrf_token"), &clear_generation)) {
      request->send(409, "application/json", R"({"ok":false,"error":"forbidden"})");
      return;
    }
    const std::string response = this->parent_->import_history_records(request->arg("records"), clear_generation,
                                                                       request->arg("preserve") == "1");
    request->send(200, "application/json", response.c_str());
  }

  OpenQuattEnergyHistory* parent_;
};

void OpenQuattEnergyHistory::setup() {
  this->mark_boot_recovery_ = !consume_clean_shutdown_marker(this->stale_shutdown_marker_);
  this->hour_state_mutex_ = xSemaphoreCreateMutexStatic(&this->hour_state_mutex_storage_);
  if (this->hour_state_mutex_ == nullptr) {
    ESP_LOGE(TAG, "Could not initialize the energy history mutex");
    this->mark_failed();
    return;
  }
  this->rotate_csrf_token_();

  if (!this->external_state_storage_.allocate()) {
    ESP_LOGE(TAG, "Could not allocate %u-byte energy history state in PSRAM",
             static_cast<unsigned>(sizeof(ExternalState)));
    this->mark_failed();
    if (web_server_base::global_web_server_base != nullptr) {
      web_server_base::global_web_server_base->add_handler(new OpenQuattEnergyHistoryRequestHandler(this));
    }
    return;
  }

  if (web_server_base::global_web_server_base == nullptr) {
    ESP_LOGE(TAG, "global_web_server_base is unavailable");
    return;
  }

  this->flash_partition_ =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "openquatt_data");
  if (this->flash_partition_ == nullptr) {
    ESP_LOGW(TAG, "Energy history flash partition 'openquatt_data' not found");
  } else {
    const size_t available_bytes =
        this->flash_partition_->size > BASE_OFFSET ? this->flash_partition_->size - BASE_OFFSET : 0U;
    const size_t sector_count = std::min(MAX_FLASH_SECTOR_COUNT, available_bytes / FLASH_SECTOR_SIZE);
    if (sector_count == 0U) {
      ESP_LOGW(TAG, "Energy history flash window does not fit in 'openquatt_data' (partition=%u, base=%u)",
               static_cast<unsigned>(this->flash_partition_->size), static_cast<unsigned>(BASE_OFFSET));
    } else {
      this->flash_sector_count_ = sector_count;
      this->flash_slot_count_ = (FLASH_SECTOR_SIZE / FLASH_SLOT_SIZE) * this->flash_sector_count_;
      this->flash_total_bytes_ = FLASH_SECTOR_SIZE * this->flash_sector_count_;
      this->partition_available_ = true;
      this->scan_archive_();
      this->configure_hour_flash_window_();
      this->scan_hour_archive_();
    }
  }

#ifdef USE_OPENQUATT_WEATHER
  if (this->tariff_pause_sensor_ != nullptr) {
    this->state_()->dynamic_tariffs.set_ota_paused(this->tariff_pause_sensor_->state);
    this->tariff_pause_sensor_->add_on_state_callback(
        [this](bool paused) { this->state_()->dynamic_tariffs.set_ota_paused(paused); });
  }
#endif
  this->setup_daily_counters_();
  this->load_cost_checkpoint_();
  web_server_base::global_web_server_base->add_handler(new OpenQuattEnergyHistoryRequestHandler(this));
}

void OpenQuattEnergyHistory::loop() {
  this->service_pending_history_();
#ifdef USE_OPENQUATT_WEATHER
  const auto ms = millis();
  if (this->state_() != nullptr &&
      (this->state_()->dynamic_tariffs.active() || this->state_()->dynamic_tariffs.busy()) && this->clock_ != nullptr &&
      ms - this->state_()->last_tariff_poll_ms >= 1000U) {
    this->state_()->last_tariff_poll_ms = ms;
    const auto now = this->clock_->now();
    char date[11];
    const auto size = std::snprintf(date, sizeof(date), "%02u-%02u-%04u", static_cast<unsigned>(now.day_of_month),
                                    static_cast<unsigned>(now.month), static_cast<unsigned>(now.year));
    const bool ready = now.is_valid() && size == 10 && network::is_connected();
    this->state_()->dynamic_tariffs.poll(ready ? date : nullptr, ms, static_cast<uint32_t>(now.timestamp), ready);
  }
#endif
}

void OpenQuattEnergyHistory::rotate_csrf_token_() {
  std::array<uint8_t, 32> token_bytes{};
  fill_random_token_(&token_bytes);
  this->csrf_token_ = base64_encode_bytes_(token_bytes.data(), token_bytes.size());
}

void OpenQuattEnergyHistory::on_shutdown() {
  if (!this->runtime_storage_ready()) {
    return;
  }
  if (this->stale_shutdown_marker_) {
    consume_clean_shutdown_marker(this->stale_shutdown_marker_);
  }
  {
    const HourStateLock lock(this->hour_state_mutex_, pdMS_TO_TICKS(SHUTDOWN_LOCK_TIMEOUT_MS));
    if (!lock) {
      ESP_LOGW(TAG, "Energy history busy at shutdown; could not flush pending samples");
      return;
    }
    this->flush_requested_ = true;
    if (!this->process_pending_history_locked_(true)) {
      return;
    }
  }
  if (!save_clean_shutdown_marker()) {
    ESP_LOGW(TAG, "Could not save energy history shutdown marker");
  }
}

bool OpenQuattEnergyHistory::force_flush() {
  if (!this->runtime_storage_ready()) {
    return false;
  }
  this->flush_requested_ = true;
  return this->service_pending_history_();
}

bool OpenQuattEnergyHistory::flush_current_day_locked_(bool require_complete_flush) {
  if (!this->enabled_() || !this->has_current_day_ || !record_has_values_(this->current_values_)) {
    return false;
  }
  const auto* day_costs = this->current_costs_tracked_ ? &this->current_costs_ : nullptr;
  if (day_costs != nullptr) this->checkpoint_costs_(this->state_()->last_cost_sample, true);
  const bool day_written =
      this->write_record_(this->active_date_key_, this->current_values_, true, true, true, false, day_costs);
  const bool hours_written = this->write_hour_day_record_(this->active_date_key_, true);
  return require_complete_flush ? (day_written && hours_written) : (day_written || hours_written);
}

void OpenQuattEnergyHistory::refresh_hourly_retention() {
  if (!this->runtime_storage_ready()) {
    return;
  }
  this->retention_refresh_requested_ = true;
  this->service_pending_history_();
}

bool OpenQuattEnergyHistory::service_pending_history_() {
  const bool can_apply_samples = this->pending_sample_count_ > 0 && this->enabled_();
  if (!can_apply_samples && !this->clear_requested_ && !this->retention_refresh_requested_ && !this->flush_requested_) {
    return false;
  }
  // HTTP imports can hold the mutex across a flash erase and archive scan.
  const HourStateLock lock(this->hour_state_mutex_, 0);
  return lock && this->process_pending_history_locked_();
}

bool OpenQuattEnergyHistory::process_pending_history_locked_(bool require_complete_flush) {
  if (this->clear_requested_) {
    this->clear_requested_ = false;
    this->clear_history_locked_();
  }
  if (this->retention_refresh_requested_) {
    this->retention_refresh_requested_ = false;
    this->configure_hour_flash_window_();
    this->scan_hour_archive_();
  }
  // Keep queued samples while disabled: rollover would otherwise advance the
  // active date while flash writers reject the old day's snapshot.
  if (this->enabled_()) {
    auto* pending = this->state_()->pending_samples;
    size_t applied = 0;
    while (applied < this->pending_sample_count_ && this->apply_sample_locked_(pending[applied])) ++applied;
    this->pending_sample_count_ -= applied;
    if (applied > 0) std::memmove(pending, pending + applied, this->pending_sample_count_ * sizeof(*pending));
  }
  if (!this->flush_requested_) {
    return false;
  }
  this->flush_requested_ = false;
  return this->flush_current_day_locked_(require_complete_flush);
}

void OpenQuattEnergyHistory::dump_config() {
  ESP_LOGCONFIG(TAG, "OpenQuatt energy history");
  ESP_LOGCONFIG(TAG, "  Clock: %s", this->clock_ == nullptr ? "<missing>" : "configured");
  ESP_LOGCONFIG(TAG, "  Enabled switch: %s", this->enabled_switch_ == nullptr ? "<missing>" : "configured");
  ESP_LOGCONFIG(TAG, "  Runtime state: %s (%u bytes)", this->runtime_storage_ready() ? "PSRAM" : "<allocation failed>",
                static_cast<unsigned>(sizeof(ExternalState)));
  ESP_LOGCONFIG(TAG, "  Flash partition: %s", this->is_partition_ready_() ? "configured" : "<missing>");
  ESP_LOGCONFIG(TAG, "  Flash window: %u KiB / %u slots", static_cast<unsigned>(this->flash_total_bytes_ / 1024U),
                static_cast<unsigned>(this->flash_slot_count_));
  if (!this->runtime_storage_ready()) {
    return;
  }
  const HourStateLock lock(this->hour_state_mutex_, 0);
  if (!lock) {
    return;
  }
  ESP_LOGCONFIG(TAG, "  Hour detail window: %u KiB / %u days / requested %u days",
                static_cast<unsigned>(this->hour_flash_total_bytes_ / 1024U),
                static_cast<unsigned>(this->hour_flash_slot_count_),
                static_cast<unsigned>(this->hour_flash_requested_retention_days_));
  ESP_LOGCONFIG(TAG, "  Records: %u / days: %u", static_cast<unsigned>(this->record_count_),
                static_cast<unsigned>(this->stored_day_count_));
  ESP_LOGCONFIG(TAG, "  Hour records: %u / %u", static_cast<unsigned>(this->get_hour_record_count_()),
                static_cast<unsigned>(HOURLY_SLOT_COUNT));
  ESP_LOGCONFIG(TAG, "  Hour detail flash records: %u / days: %u",
                static_cast<unsigned>(this->hour_flash_record_count_),
                static_cast<unsigned>(this->hour_flash_stored_day_count_));
}

float OpenQuattEnergyHistory::get_setup_priority() const { return setup_priority::WIFI; }

bool OpenQuattEnergyHistory::enabled_() const {
  return this->enabled_switch_ != nullptr && this->enabled_switch_->state;
}

bool OpenQuattEnergyHistory::time_is_valid_() const {
  return this->clock_ != nullptr && this->clock_->now().is_valid();
}

uint64_t OpenQuattEnergyHistory::current_time_ms_() const {
  if (this->time_is_valid_()) {
    const auto now = this->clock_->now();
    return static_cast<uint64_t>(now.timestamp) * 1000ULL;
  }
  return static_cast<uint64_t>(millis());
}

bool OpenQuattEnergyHistory::is_partition_ready_() const {
  return this->runtime_storage_ready() && this->partition_available_ && this->flash_partition_ != nullptr;
}

uint32_t OpenQuattEnergyHistory::encode_kwh_(float value) {
  if (!std::isfinite(value) || value < 0.0f) {
    return UNKNOWN_WH;
  }
  const float wh = value * 1000.0f;
  if (wh >= static_cast<float>(UNKNOWN_WH - 1U)) {
    return UNKNOWN_WH - 1U;
  }
  return static_cast<uint32_t>(std::round(wh));
}

int32_t OpenQuattEnergyHistory::printable_wh_(uint32_t value) {
  return value == UNKNOWN_WH ? -1 : static_cast<int32_t>(value);
}

uint32_t OpenQuattEnergyHistory::fnv1a_hash_(const uint8_t* data, size_t len) {
  uint32_t hash = 2166136261UL;
  for (size_t index = 0; index < len; ++index) {
    hash ^= data[index];
    hash *= 16777619UL;
  }
  return hash;
}

uint32_t OpenQuattEnergyHistory::record_crc_(const EnergyHistoryRecord& record) {
  return fnv1a_hash_(reinterpret_cast<const uint8_t*>(&record), offsetof(EnergyHistoryRecord, crc32));
}

uint32_t OpenQuattEnergyHistory::hour_day_record_crc_(const EnergyHistoryHourDayRecord& record) {
  return fnv1a_hash_(reinterpret_cast<const uint8_t*>(&record), offsetof(EnergyHistoryHourDayRecord, crc32));
}

uint32_t OpenQuattEnergyHistory::hour_day_recovery_crc_(const EnergyHistoryHourDayRecord& record) {
  return fnv1a_hash_(reinterpret_cast<const uint8_t*>(&record) + offsetof(EnergyHistoryHourDayRecord, crc32),
                     sizeof(record.crc32) + sizeof(record.recovered_hour_mask));
}

uint32_t OpenQuattEnergyHistory::recovered_hour_mask_(const EnergyHistoryHourDayRecord& record) {
  if (record.recovered_hour_mask == 0U || (record.recovered_hour_mask & ~record.hour_mask) != 0U ||
      record.recovery_crc32 != hour_day_recovery_crc_(record)) {
    return 0U;
  }
  return record.recovered_hour_mask;
}

bool OpenQuattEnergyHistory::record_has_values_(const EnergyHistoryValues& values) {
  return values.electrical_input_wh != UNKNOWN_WH || values.heating_input_wh != UNKNOWN_WH ||
         values.cooling_input_wh != UNKNOWN_WH || values.heatpump_heat_output_wh != UNKNOWN_WH ||
         values.heatpump_cooling_output_wh != UNKNOWN_WH || values.boiler_heat_output_wh != UNKNOWN_WH ||
         values.system_heat_output_wh != UNKNOWN_WH;
}

bool OpenQuattEnergyHistory::date_key_valid_(uint32_t date_key) {
  const uint16_t year = static_cast<uint16_t>(date_key / 10000U);
  const uint8_t month = static_cast<uint8_t>((date_key / 100U) % 100U);
  const uint8_t day = static_cast<uint8_t>(date_key % 100U);
  if (year < MIN_DATE_YEAR || year > MAX_DATE_YEAR || month < 1U || month > 12U || day < 1U) {
    return false;
  }

  static constexpr uint8_t days_per_month[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  uint8_t max_day = days_per_month[month - 1U];
  const bool leap_year = (year % 4U == 0U && year % 100U != 0U) || (year % 400U == 0U);
  if (month == 2U && leap_year) {
    max_day = 29U;
  }
  return day <= max_day;
}

bool OpenQuattEnergyHistory::date_bitmap_index_(uint32_t date_key, size_t* byte_index, uint8_t* bit_mask) {
  if (byte_index == nullptr || bit_mask == nullptr || !date_key_valid_(date_key)) {
    return false;
  }
  const uint16_t year = static_cast<uint16_t>(date_key / 10000U);
  const uint8_t month = static_cast<uint8_t>((date_key / 100U) % 100U);
  const uint8_t day = static_cast<uint8_t>(date_key % 100U);
  const size_t date_index =
      ((static_cast<size_t>(year - MIN_DATE_YEAR) * 12U) + static_cast<size_t>(month - 1U)) * 31U +
      static_cast<size_t>(day - 1U);
  *byte_index = date_index / 8U;
  *bit_mask = static_cast<uint8_t>(1U << (date_index % 8U));
  return *byte_index < DATE_BITMAP_BYTES;
}

bool OpenQuattEnergyHistory::date_bitmap_get_(const uint8_t* bitmap, uint32_t date_key) {
  if (bitmap == nullptr) {
    return false;
  }
  size_t byte_index = 0;
  uint8_t bit_mask = 0;
  return date_bitmap_index_(date_key, &byte_index, &bit_mask) && (bitmap[byte_index] & bit_mask) != 0U;
}

void OpenQuattEnergyHistory::date_bitmap_set_(uint8_t* bitmap, uint32_t date_key) {
  if (bitmap == nullptr) {
    return;
  }
  size_t byte_index = 0;
  uint8_t bit_mask = 0;
  if (date_bitmap_index_(date_key, &byte_index, &bit_mask)) {
    bitmap[byte_index] |= bit_mask;
  }
}

bool OpenQuattEnergyHistory::parse_import_uint32_(const std::string& value, uint32_t* out) {
  if (out == nullptr) {
    return false;
  }
  const std::string trimmed = trim_copy(value);
  if (trimmed.empty() || trimmed[0] == '-') {
    return false;
  }
  char* end = nullptr;
  const unsigned long parsed = std::strtoul(trimmed.c_str(), &end, 10);
  if (end == trimmed.c_str() || *end != '\0' || parsed >= UNKNOWN_WH) {
    return false;
  }
  *out = static_cast<uint32_t>(parsed);
  return true;
}

std::vector<std::string> OpenQuattEnergyHistory::split_import_fields_(const std::string& line) {
  std::vector<std::string> fields;
  size_t start = 0;
  while (start <= line.size()) {
    const size_t separator = line.find('|', start);
    const size_t end = separator == std::string::npos ? line.size() : separator;
    fields.push_back(trim_copy(line.substr(start, end - start)));
    if (separator == std::string::npos) {
      break;
    }
    start = separator + 1U;
  }
  return fields;
}

uint32_t OpenQuattEnergyHistory::add_wh_(uint32_t base, uint32_t delta) {
  if (delta == UNKNOWN_WH) {
    return base;
  }
  if (base == UNKNOWN_WH) {
    return delta;
  }
  if (base >= UNKNOWN_WH - delta) {
    return UNKNOWN_WH - 1U;
  }
  return base + delta;
}

uint32_t OpenQuattEnergyHistory::delta_wh_(uint32_t current, uint32_t previous) {
  if (current == UNKNOWN_WH || previous == UNKNOWN_WH || current < previous) {
    return UNKNOWN_WH;
  }
  return current - previous;
}

std::string OpenQuattEnergyHistory::format_date_key_(uint32_t date_key) {
  if (date_key == 0) {
    return "Geen data";
  }
  const uint32_t year = date_key / 10000U;
  const uint32_t month = (date_key / 100U) % 100U;
  const uint32_t day = date_key % 100U;
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%02u-%02u-%04u", static_cast<unsigned>(day), static_cast<unsigned>(month),
                static_cast<unsigned>(year));
  return buffer;
}

std::string OpenQuattEnergyHistory::format_date_key_iso_(uint32_t date_key) {
  if (date_key == 0) {
    return "";
  }
  const uint32_t year = date_key / 10000U;
  const uint32_t month = (date_key / 100U) % 100U;
  const uint32_t day = date_key % 100U;
  char buffer[16];
  std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u", static_cast<unsigned>(year), static_cast<unsigned>(month),
                static_cast<unsigned>(day));
  return buffer;
}

bool OpenQuattEnergyHistory::write_export_wh_field_(ChunkedTextWriter* writer, const char* field, uint32_t value) {
  if (value == UNKNOWN_WH) {
    return true;
  }
  if (writer == nullptr || field == nullptr) {
    return false;
  }
  return writer->printf(",\"%s\":%u", field, static_cast<unsigned>(value));
}

bool OpenQuattEnergyHistory::date_key_in_range_(uint32_t date_key, uint32_t from_date_key, uint32_t to_date_key) {
  return date_key != 0U && (from_date_key == 0U || date_key >= from_date_key) &&
         (to_date_key == 0U || date_key <= to_date_key);
}

uint16_t OpenQuattEnergyHistory::parse_hourly_retention_days_(const std::string& option) {
  if (option.find("365") != std::string::npos) {
    return 365;
  }
  if (option.find("180") != std::string::npos) {
    return 180;
  }
  if (option.find("90") != std::string::npos) {
    return 90;
  }
  if (option.find("30") != std::string::npos) {
    return 30;
  }
  return DEFAULT_FLASH_HOURLY_RETENTION_DAYS;
}

OpenQuattEnergyHistory::EnergyHistoryValues OpenQuattEnergyHistory::pack_values_(
    float electrical_input_kwh, float heating_input_kwh, float cooling_input_kwh, float heatpump_heat_output_kwh,
    float heatpump_cooling_output_kwh, float boiler_heat_output_kwh, float system_heat_output_kwh) const {
  return EnergyHistoryValues{
      encode_kwh_(electrical_input_kwh),        encode_kwh_(heating_input_kwh),
      encode_kwh_(cooling_input_kwh),           encode_kwh_(heatpump_heat_output_kwh),
      encode_kwh_(heatpump_cooling_output_kwh), encode_kwh_(boiler_heat_output_kwh),
      encode_kwh_(system_heat_output_kwh),
  };
}

bool OpenQuattEnergyHistory::read_record_(uint32_t slot_index, EnergyHistoryRecord* record) const {
  if (record == nullptr || !this->is_partition_ready_() || slot_index >= this->flash_slot_count_) {
    return false;
  }
  const uint32_t slot_offset = BASE_OFFSET + (slot_index * FLASH_SLOT_SIZE);
  const esp_err_t result = esp_partition_read(this->flash_partition_, slot_offset, record, sizeof(*record));
  return result == ESP_OK;
}

bool OpenQuattEnergyHistory::record_valid_(const EnergyHistoryRecord& record) const {
  return record.magic == RECORD_MAGIC && record.version == RECORD_VERSION && date_key_valid_(record.date_key) &&
         record.crc32 == record_crc_(record);
}

bool OpenQuattEnergyHistory::cost_storage_ready_() const {
  return this->is_partition_ready_() && this->flash_partition_->size >= OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
}

bool OpenQuattEnergyHistory::read_cost_record_(const EnergyHistoryRecord& energy, costs::CostRecord* out) const {
  if ((energy.flags & FLAG_COSTS) == 0U || !this->cost_storage_ready_() || out == nullptr) {
    return false;
  }
  const uint32_t index = energy.sequence % this->flash_slot_count_;
  const uint32_t offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + index * FLASH_SLOT_SIZE;
  return esp_partition_read(this->flash_partition_, offset, out, sizeof(*out)) == ESP_OK &&
         costs::valid(*out, energy.sequence, energy.crc32, energy.date_key);
}

OpenQuattEnergyHistory::CostPreviewStatus OpenQuattEnergyHistory::start_cost_preview_(CostPreview& preview,
                                                                                      uint32_t date_key,
                                                                                      int32_t rate_micros) {
  preview = {};
  if (!date_key_valid_(date_key) || rate_micros < -costs::MAX_PRICE || rate_micros > costs::MAX_PRICE)
    return preview.status;
  const HourStateLock lock(this->hour_state_mutex_, 0);
  if (!lock) return preview.status = CostPreviewStatus::BUSY;
  if (!this->runtime_storage_ready() || !this->cost_storage_ready_() || !this->day_archive_index_complete_ ||
      this->flash_slot_count_ == 0U || !this->time_is_valid_())
    return preview.status = CostPreviewStatus::UNAVAILABLE;
  const auto current = this->clock_->now();
  if (!current.is_valid()) return preview.status = CostPreviewStatus::UNAVAILABLE;
  preview.today = static_cast<uint32_t>(current.year * 10000 + current.month * 100 + current.day_of_month);
  if (date_key >= preview.today) return preview.status;
  preview.date_key = date_key;
  preview.active_day = this->has_current_day_ ? this->active_date_key_ : 0U;
  preview.rate_micros = rate_micros;
  preview.generation = this->archive_clear_generation_;
  preview.cost_revision = this->cost_archive_revision_;
  preview.next = this->next_sequence_;
  preview.cursor = preview.next;
  preview.floor = preview.next > this->flash_slot_count_ ? preview.next - this->flash_slot_count_ : 0U;
  if (date_key == preview.active_day) {
    preview.coverage = CostPreviewCoverage::NOT_CLOSED;
    return preview.status = CostPreviewStatus::DONE;
  }
  // An up-to-date index proves absence, not that a companion still matches.
  return preview.status = date_bitmap_get_(this->state_()->stored_day_bitmap, date_key) ? CostPreviewStatus::MORE
                                                                                        : CostPreviewStatus::DONE;
}

OpenQuattEnergyHistory::CostPreviewStatus OpenQuattEnergyHistory::advance_cost_preview_(CostPreview& preview,
                                                                                        uint8_t slot_limit) {
  if (preview.status != CostPreviewStatus::MORE && preview.status != CostPreviewStatus::DONE) return preview.status;
  const HourStateLock lock(this->hour_state_mutex_, 0);
  if (!lock) return CostPreviewStatus::BUSY;
  if (!this->day_archive_index_complete_ || !this->time_is_valid_()) return preview.status = CostPreviewStatus::STALE;
  const auto current = this->clock_->now();
  const auto today = static_cast<uint32_t>(current.year * 10000 + current.month * 100 + current.day_of_month);
  const auto active_day = this->has_current_day_ ? this->active_date_key_ : 0U;
  if (!current.is_valid() || today != preview.today || active_day != preview.active_day ||
      this->next_sequence_ != preview.next || this->archive_clear_generation_ != preview.generation ||
      this->cost_archive_revision_ != preview.cost_revision)
    return preview.status = CostPreviewStatus::STALE;
  if (preview.status == CostPreviewStatus::DONE) return preview.status;

  // Imports need not be date-ordered. Consume the newest valid energy row
  // even when it is partial or lacks its own exact cost companion.
  for (uint8_t remaining = std::clamp<uint8_t>(slot_limit, 1, 16); remaining && preview.cursor > preview.floor;
       --remaining) {
    const uint32_t sequence = --preview.cursor;
    EnergyHistoryRecord record{};
    if (!this->read_record_(sequence % this->flash_slot_count_, &record))
      return preview.status = CostPreviewStatus::UNAVAILABLE;
    if (record.magic != RECORD_MAGIC || record.version != RECORD_VERSION || record.sequence != sequence ||
        record.date_key != preview.date_key)
      continue;
    // Do not fall back to an older snapshot for this day if the newest identifiable record was torn.
    if (!this->record_valid_(record)) return preview.status = CostPreviewStatus::UNAVAILABLE;
    if ((record.flags & FLAG_PARTIAL) != 0U) {
      preview.coverage = CostPreviewCoverage::NOT_CLOSED;
      return preview.status = CostPreviewStatus::DONE;
    }
    costs::CostRecord packed{};
    if (!this->read_cost_record_(record, &packed)) {
      preview.coverage = CostPreviewCoverage::NO_EXACT_COST;
      return preview.status = CostPreviewStatus::DONE;
    }
    const auto day = costs::unpack(packed);
    // The stored unpriced bucket does not separate metered electricity from e-boiler estimates.
    if ((day.flags & costs::ELECTRIC_AUX_ESTIMATE) != 0U) {
      preview.coverage = CostPreviewCoverage::UNAVAILABLE;
      return preview.status = CostPreviewStatus::DONE;
    }
    preview.flags = day.flags;
    preview.booked_pico = day.electricity_pico;
    preview.quantity = day.unpriced_electricity;
    const bool seen = (day.flags & costs::ELECTRICITY_SEEN) != 0U;
    preview.coverage = CostPreviewCoverage::UNAVAILABLE;
    if (seen || preview.booked_pico == 0LL) {
      if (const auto extra = costs::preview_fixed_electricity(day, preview.rate_micros)) {
        preview.additional_pico = *extra;
        preview.coverage = CostPreviewCoverage::ESTIMATE;
      } else if (preview.quantity == 0U && seen) {
        preview.coverage = CostPreviewCoverage::NO_UNPRICED;
      }
    }
    return preview.status = CostPreviewStatus::DONE;
  }
  if (preview.cursor == preview.floor) preview.status = CostPreviewStatus::DONE;
  return preview.status;
}

void OpenQuattEnergyHistory::load_cost_checkpoint_() {
  if (!this->cost_storage_ready_()) return;
  auto& checkpoint = this->state_()->cost_checkpoint;
  nvs_handle_t handle;
  if (nvs_open(SHUTDOWN_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) return;
  size_t size = sizeof(checkpoint);
  const bool read =
      nvs_get_blob(handle, COST_CHECKPOINT_KEY, &checkpoint, &size) == ESP_OK && size == sizeof(checkpoint);
  nvs_close(handle);
  const uint32_t fingerprint =
      fnv1a_hash_(reinterpret_cast<const uint8_t*>(&checkpoint), offsetof(CostCheckpoint, checksum));
  if (!read || checkpoint.checksum != fingerprint ||
      !costs::valid(checkpoint.costs, 0U, 0U, checkpoint.costs.date_key) ||
      !date_key_valid_(checkpoint.costs.date_key)) {
    checkpoint = {};
  }
}

bool OpenQuattEnergyHistory::checkpoint_costs_(const PendingSample& sample, bool force) {
  if (!sample.track_costs) return true;
  const uint32_t now_ms = millis();
  auto& last = this->state_()->cost_checkpoint;
  if (!force && now_ms - this->state_()->cost_checkpoint_ms < COST_CHECKPOINT_MS) return true;
  const uint32_t before = static_cast<uint32_t>(this->current_time_ms_() / 1000ULL);
  CostCheckpoint checkpoint{costs::pack(sample.daily_costs, 0U, 0U, sample.date_key),
                            sample.values,
                            sample.raw_values,
                            before,
                            sample.raw_electricity,
                            0U};
  checkpoint.checksum = fnv1a_hash_(reinterpret_cast<const uint8_t*>(&checkpoint), offsetof(CostCheckpoint, checksum));
  this->state_()->cost_checkpoint_ms = now_ms;
  if (checkpoint.costs.checksum == last.costs.checksum &&
      std::memcmp(&checkpoint.values, &last.values, sizeof(checkpoint.values)) == 0 &&
      std::memcmp(&checkpoint.raw_values, &last.raw_values, sizeof(checkpoint.raw_values)) == 0 &&
      checkpoint.raw_electricity == last.raw_electricity) {
    return true;  // Avoid a flash update while the measured values have not moved.
  }
  nvs_handle_t handle;
  if (nvs_open(SHUTDOWN_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
    const bool saved = nvs_set_blob(handle, COST_CHECKPOINT_KEY, &checkpoint, sizeof(checkpoint)) == ESP_OK &&
                       nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    if (saved) {
      last = checkpoint;
      return true;
    }
  }
  ESP_LOGW(TAG, "Could not checkpoint energy costs");
  return false;
}

bool OpenQuattEnergyHistory::find_day_costs_(uint32_t date_key, EnergyHistoryRecord* energy,
                                             costs::CostRecord* cost) const {
  const auto* days = cost == nullptr ? this->state_()->stored_day_bitmap : this->state_()->stored_cost_day_bitmap;
  if (!this->cost_storage_ready_() || !date_bitmap_get_(days, date_key)) return false;
  const uint32_t count = this->flash_slot_count_;
  const uint32_t lo = this->next_sequence_ > count ? this->next_sequence_ - count : 0U;
  for (uint32_t next = this->next_sequence_; next > lo; --next) {
    const uint32_t sequence = next - 1U;
    if (this->read_record_(sequence % count, energy) && energy->sequence == sequence && energy->date_key == date_key &&
        this->record_valid_(*energy) && (cost == nullptr || this->read_cost_record_(*energy, cost)))
      return true;
  }
  return false;
}

OpenQuattEnergyHistory::EnergyHistoryValues OpenQuattEnergyHistory::apply_checkpoint_offset_(
    const EnergyHistoryValues& raw) const {
  const auto& o = this->checkpoint_offset_;
  const auto carry = [](uint32_t value, uint32_t offset) {
    return value == UNKNOWN_WH ? UNKNOWN_WH : add_wh_(value, offset);
  };
  return {carry(raw.electrical_input_wh, o.electrical_input_wh),
          carry(raw.heating_input_wh, o.heating_input_wh),
          carry(raw.cooling_input_wh, o.cooling_input_wh),
          carry(raw.heatpump_heat_output_wh, o.heatpump_heat_output_wh),
          carry(raw.heatpump_cooling_output_wh, o.heatpump_cooling_output_wh),
          carry(raw.boiler_heat_output_wh, o.boiler_heat_output_wh),
          carry(raw.system_heat_output_wh, o.system_heat_output_wh)};
}

void OpenQuattEnergyHistory::restore_costs_(uint32_t date_key, uint32_t raw_electricity,
                                            const EnergyHistoryValues& raw) {
  if (!this->restore_costs_pending_) return;
  this->restore_costs_pending_ = false;
  const auto& checkpoint = this->state_()->cost_checkpoint;
  EnergyHistoryRecord energy{};
  costs::CostRecord cost{};
  const bool archived = this->find_day_costs_(date_key, &energy, &cost);
  const bool checkpoint_today = checkpoint.costs.date_key == date_key;
  const bool use_checkpoint = checkpoint_today && (!archived || checkpoint.saved_at >= energy.write_timestamp_s);
  if (!archived && !use_checkpoint) return;
  this->track_costs_ = true;
  const auto expected = use_checkpoint ? checkpoint.values : energy.values;
  const auto previous_raw = use_checkpoint ? checkpoint.raw_values : energy.values;
  const auto offset = [](uint32_t preserved, uint32_t baseline, uint32_t now) -> uint32_t {
    if (now == UNKNOWN_WH || baseline == UNKNOWN_WH || preserved == UNKNOWN_WH) return 0U;
    const auto overlap = std::min(baseline, now);
    return preserved > overlap ? preserved - overlap : 0U;
  };
  this->checkpoint_offset_ = {
      offset(expected.electrical_input_wh, previous_raw.electrical_input_wh, raw.electrical_input_wh),
      offset(expected.heating_input_wh, previous_raw.heating_input_wh, raw.heating_input_wh),
      offset(expected.cooling_input_wh, previous_raw.cooling_input_wh, raw.cooling_input_wh),
      offset(expected.heatpump_heat_output_wh, previous_raw.heatpump_heat_output_wh, raw.heatpump_heat_output_wh),
      offset(expected.heatpump_cooling_output_wh, previous_raw.heatpump_cooling_output_wh,
             raw.heatpump_cooling_output_wh),
      offset(expected.boiler_heat_output_wh, previous_raw.boiler_heat_output_wh, raw.boiler_heat_output_wh),
      offset(expected.system_heat_output_wh, previous_raw.system_heat_output_wh, raw.system_heat_output_wh),
  };
  this->checkpoint_offset_date_ = date_key;
  const uint32_t archived_electricity = energy.values.electrical_input_wh >= costs::UNKNOWN_QUANTITY / 1000U
                                            ? costs::UNKNOWN_QUANTITY
                                            : energy.values.electrical_input_wh * 1000U;
  this->cost_meter_.restore(date_key, costs::unpack(use_checkpoint ? checkpoint.costs : cost),
                            use_checkpoint ? checkpoint.raw_electricity : archived_electricity, raw_electricity);
}

bool OpenQuattEnergyHistory::write_cost_record_(EnergyHistoryRecord& energy, const costs::DayCosts& day,
                                                bool preserve) {
  const uint32_t index = energy.sequence % this->flash_slot_count_;
  const uint32_t offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + index * FLASH_SLOT_SIZE;
  // A boot close/retry can change a companion without advancing the energy ring.
  ++this->cost_archive_revision_;
  auto record = costs::pack(day, energy.sequence, energy.crc32, energy.date_key);
  // A stale companion (e.g. after running older firmware) must not be overwritten in place.
  costs::CostRecord existing;
  if (esp_partition_read(this->flash_partition_, offset, &existing, sizeof(existing)) != ESP_OK) {
    return false;
  }
  if (preserve) {
    // Keep the original write time beside the companion so a retry can reproduce
    // the same energy fingerprint after an interruption. This fits the existing slot.
    static_assert(sizeof(record) + sizeof(energy.write_timestamp_s) <= FLASH_SLOT_SIZE);
    uint32_t previous_time;
    if (esp_partition_read(this->flash_partition_, offset + sizeof(record), &previous_time, sizeof(previous_time)) !=
        ESP_OK) {
      return false;
    }
    if (std::memcmp(&existing, &record, sizeof(record)) == 0) return true;
    if (previous_time != UINT32_MAX) {
      auto retry_energy = energy;
      retry_energy.write_timestamp_s = previous_time;
      retry_energy.crc32 = record_crc_(retry_energy);
      const auto retry_cost = costs::pack(day, retry_energy.sequence, retry_energy.crc32, retry_energy.date_key);
      if (std::memcmp(&existing, &retry_cost, sizeof(existing)) != 0) return false;
      energy = retry_energy;
      return true;
    }
  }
  const auto* bytes = reinterpret_cast<const uint8_t*>(&existing);
  if (!preserve) {
    const auto* wanted = reinterpret_cast<const uint8_t*>(&record);
    // Retry an interrupted write only if all previously programmed bits agree.
    bool compatible = true;
    for (size_t i = 0; i < sizeof(record); ++i) compatible &= (bytes[i] & wanted[i]) == wanted[i];
    if (compatible) {
      return std::memcmp(&existing, &record, sizeof(record)) == 0 ||
             esp_partition_write(this->flash_partition_, offset, &record, sizeof(record)) == ESP_OK;
    }
  }
  if (!std::all_of(bytes, bytes + sizeof(existing), [](uint8_t b) { return b == 0xffU; })) {
    if (preserve) return false;  // A preserve import must never erase the paired sector.
    // Older firmware may already have reused part of this energy sector.
    // Reclaim its paired sector only if no live energy record still owns costs there.
    constexpr uint32_t slots_per_sector = FLASH_SECTOR_SIZE / FLASH_SLOT_SIZE;
    const uint32_t first = index - index % slots_per_sector;
    for (uint32_t i = first; i < first + slots_per_sector; ++i) {
      EnergyHistoryRecord candidate{};
      costs::CostRecord companion{};
      if (!this->read_record_(i, &candidate)) return false;
      if ((candidate.flags & FLAG_COSTS) == 0U || !this->record_valid_(candidate) ||
          candidate.sequence % this->flash_slot_count_ != i)
        continue;
      const uint32_t candidate_offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + i * FLASH_SLOT_SIZE;
      if (esp_partition_read(this->flash_partition_, candidate_offset, &companion, sizeof(companion)) != ESP_OK ||
          costs::valid(companion, candidate.sequence, candidate.crc32, candidate.date_key))
        return false;
    }
    const uint32_t first_offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + first * FLASH_SLOT_SIZE;
    if (esp_partition_erase_range(this->flash_partition_, first_offset, FLASH_SECTOR_SIZE) != ESP_OK) return false;
  }
  if (!preserve) return esp_partition_write(this->flash_partition_, offset, &record, sizeof(record)) == ESP_OK;
  uint8_t payload[sizeof(record) + sizeof(energy.write_timestamp_s)];
  std::memcpy(payload, &record, sizeof(record));
  std::memcpy(payload + sizeof(record), &energy.write_timestamp_s, sizeof(energy.write_timestamp_s));
  return esp_partition_write(this->flash_partition_, offset, payload, sizeof(payload)) == ESP_OK &&
         this->verify_import_write_(offset, payload, sizeof(payload));
}

uint16_t OpenQuattEnergyHistory::requested_flash_hourly_retention_days_() const {
  if (this->hourly_retention_select_ != nullptr) {
    return parse_hourly_retention_days_(this->hourly_retention_select_->current_option());
  }
  return DEFAULT_FLASH_HOURLY_RETENTION_DAYS;
}

size_t OpenQuattEnergyHistory::max_hour_flash_total_bytes_() const {
  if (this->flash_partition_ == nullptr || this->flash_partition_->size <= HOUR_FLASH_BASE_OFFSET) {
    return 0U;
  }

  const size_t available_bytes = this->flash_partition_->size - HOUR_FLASH_BASE_OFFSET;
  const size_t available_sectors = available_bytes / FLASH_SECTOR_SIZE;
  const size_t slots_per_sector = FLASH_SECTOR_SIZE / HOUR_FLASH_SLOT_SIZE;
  const size_t max_requested_sectors =
      (static_cast<size_t>(MAX_FLASH_HOURLY_RETENTION_DAYS) + slots_per_sector - 1U) / slots_per_sector;
  return std::min(max_requested_sectors, available_sectors) * FLASH_SECTOR_SIZE;
}

void OpenQuattEnergyHistory::configure_hour_flash_window_() {
  this->hour_flash_requested_retention_days_ = this->requested_flash_hourly_retention_days_();
  this->hour_partition_available_ = false;
  this->hour_flash_sector_count_ = 0;
  this->hour_flash_slot_count_ = 0;
  this->hour_flash_total_bytes_ = 0;

  if (this->flash_partition_ == nullptr || this->flash_partition_->size <= HOUR_FLASH_BASE_OFFSET) {
    return;
  }

  const size_t available_bytes = this->flash_partition_->size - HOUR_FLASH_BASE_OFFSET;
  const size_t requested_slots = std::min(static_cast<size_t>(this->hour_flash_requested_retention_days_),
                                          static_cast<size_t>(MAX_FLASH_HOURLY_RETENTION_DAYS));
  const size_t requested_sectors =
      (requested_slots + (FLASH_SECTOR_SIZE / HOUR_FLASH_SLOT_SIZE) - 1U) / (FLASH_SECTOR_SIZE / HOUR_FLASH_SLOT_SIZE);
  const size_t available_sectors = available_bytes / FLASH_SECTOR_SIZE;
  const size_t sector_count = std::min(requested_sectors, available_sectors);
  if (sector_count == 0U) {
    return;
  }

  this->hour_flash_sector_count_ = sector_count;
  this->hour_flash_slot_count_ =
      std::min(requested_slots, this->hour_flash_sector_count_ * (FLASH_SECTOR_SIZE / HOUR_FLASH_SLOT_SIZE));
  this->hour_flash_total_bytes_ = this->hour_flash_sector_count_ * FLASH_SECTOR_SIZE;
  this->hour_partition_available_ = this->hour_flash_slot_count_ > 0U;
}

bool OpenQuattEnergyHistory::is_hour_partition_ready_() const {
  return this->runtime_storage_ready() && this->hour_partition_available_ && this->flash_partition_ != nullptr &&
         this->hour_flash_slot_count_ > 0U;
}

bool OpenQuattEnergyHistory::read_hour_day_record_(uint32_t slot_index, EnergyHistoryHourDayRecord* record) const {
  if (record == nullptr || !this->is_hour_partition_ready_() || slot_index >= this->hour_flash_slot_count_) {
    return false;
  }
  const uint32_t slot_offset = HOUR_FLASH_BASE_OFFSET + (slot_index * HOUR_FLASH_SLOT_SIZE);
  const esp_err_t result = esp_partition_read(this->flash_partition_, slot_offset, record, sizeof(*record));
  return result == ESP_OK;
}

bool OpenQuattEnergyHistory::read_http_hour_day_record_(uint32_t slot_index) {
  const HourStateLock lock(this->hour_state_mutex_);
  if (!lock) {
    return false;
  }
  auto& buffer = this->hour_flash_slot_buffer_.record;
  if (!this->read_hour_day_record_(slot_index, &buffer)) {
    return false;
  }
  this->state_()->http_hour_record = buffer;
  return true;
}

bool OpenQuattEnergyHistory::visit_recent_hours(uint32_t from_date_key,
                                                const std::function<void(const HourEnergy&)>& visit) {
  if (!visit || !this->runtime_storage_ready()) {
    return false;
  }
  // Never wait: HTTP imports can hold the mutex across a flash erase and archive scan.
  const HourStateLock lock(this->hour_state_mutex_, 0);
  if (!lock) {
    return false;
  }
  const auto known = [](uint32_t wh) { return wh == UNKNOWN_WH ? 0U : wh; };
  const auto emit = [&](uint32_t date_key, uint8_t hour, const EnergyHistoryValues& values) {
    visit(HourEnergy{date_key, hour, known(values.electrical_input_wh), known(values.cooling_input_wh),
                     known(values.heatpump_heat_output_wh), known(values.boiler_heat_output_wh)});
  };

  // After a restart only today is restored into the live hours; earlier days come from flash. A day
  // can be stored several times (partial flushes), so read oldest first and let newer records win.
  static constexpr uint32_t RECENT_HOUR_DAY_RECORDS = 32;
  if (this->is_hour_partition_ready_() && this->next_hour_flash_sequence_ > 0U) {
    const uint32_t slots = static_cast<uint32_t>(this->hour_flash_slot_count_);
    const uint32_t newest = this->next_hour_flash_sequence_;
    const uint32_t scan = std::min({slots, newest, RECENT_HOUR_DAY_RECORDS});
    auto& record = this->hour_flash_slot_buffer_.record;
    for (uint32_t sequence = newest - scan; sequence < newest; ++sequence) {
      if (!this->read_hour_day_record_(sequence % slots, &record) || !this->hour_day_record_valid_(record) ||
          record.sequence != sequence || record.date_key < from_date_key) {
        continue;
      }
      for (uint8_t hour = 0; hour < 24U; ++hour) {
        if ((record.hour_mask & (1UL << hour)) != 0U && record_has_values_(record.hours[hour])) {
          emit(record.date_key, hour, record.hours[hour]);
        }
      }
    }
  }

  for (const auto& record : this->state_()->hour_records) {
    if (record.valid && record.date_key >= from_date_key && record.hour <= 23U && record_has_values_(record.values)) {
      emit(record.date_key, record.hour, record.values);
    }
  }
  return true;
}

OpenQuattEnergyHistory::EnergyHistoryHourRecord OpenQuattEnergyHistory::copy_live_hour_record_(size_t slot_index) {
  const HourStateLock lock(this->hour_state_mutex_);
  return lock ? this->state_()->hour_records[slot_index] : EnergyHistoryHourRecord{};
}

bool OpenQuattEnergyHistory::hour_day_record_valid_(const EnergyHistoryHourDayRecord& record) const {
  return record.magic == HOUR_DAY_RECORD_MAGIC && record.version == HOUR_DAY_RECORD_VERSION &&
         date_key_valid_(record.date_key) && record.hour_mask != 0U && record.crc32 == hour_day_record_crc_(record);
}

bool OpenQuattEnergyHistory::scan_archive_() {
  this->day_archive_index_complete_ = false;
  if (!this->runtime_storage_ready()) {
    return false;
  }
  std::memset(this->state_()->stored_day_bitmap, 0, sizeof(this->state_()->stored_day_bitmap));
  std::memset(this->state_()->stored_cost_day_bitmap, 0, sizeof(this->state_()->stored_cost_day_bitmap));
  if (!this->is_partition_ready_()) {
    this->record_count_ = 0;
    this->stored_day_count_ = 0;
    this->next_sequence_ = 0;
    this->oldest_date_key_ = 0;
    this->newest_date_key_ = 0;
    this->last_write_timestamp_s_ = 0;
    return false;
  }

  bool found = false;
  uint32_t min_sequence = 0;
  uint32_t max_sequence = 0;
  uint32_t count = 0;
  uint32_t stored_day_count = 0;
  uint32_t oldest_date = 0;
  uint32_t newest_date = 0;
  uint32_t newest_write_ts = 0;

  bool scan_complete = true;
  for (uint32_t slot_index = 0; slot_index < this->flash_slot_count_; ++slot_index) {
    EnergyHistoryRecord record{};
    if (!this->read_record_(slot_index, &record)) {
      scan_complete = false;
      continue;
    }
    if (!this->record_valid_(record)) continue;
    if ((record.flags & FLAG_COSTS) != 0U) date_bitmap_set_(this->state_()->stored_cost_day_bitmap, record.date_key);
    if (!date_bitmap_get_(this->state_()->stored_day_bitmap, record.date_key)) {
      date_bitmap_set_(this->state_()->stored_day_bitmap, record.date_key);
      ++stored_day_count;
    }
    if (!found || record.sequence < min_sequence) {
      min_sequence = record.sequence;
    }
    if (!found || record.sequence > max_sequence) {
      max_sequence = record.sequence;
      newest_write_ts = record.write_timestamp_s;
    }
    if (oldest_date == 0 || record.date_key < oldest_date) {
      oldest_date = record.date_key;
    }
    if (newest_date == 0 || record.date_key > newest_date) {
      newest_date = record.date_key;
    }
    found = true;
    ++count;
  }

  this->record_count_ = count;
  this->stored_day_count_ = stored_day_count;
  this->next_sequence_ = found ? max_sequence + 1U : 0U;
  this->oldest_date_key_ = oldest_date;
  this->newest_date_key_ = newest_date;
  this->last_write_timestamp_s_ = newest_write_ts;
  this->day_archive_index_complete_ = scan_complete;
  return scan_complete;
}

bool OpenQuattEnergyHistory::scan_hour_archive_() {
  this->hour_archive_index_complete_ = false;
  if (!this->runtime_storage_ready()) {
    return false;
  }
  std::memset(this->state_()->stored_hour_day_bitmap, 0, sizeof(this->state_()->stored_hour_day_bitmap));
  if (!this->is_hour_partition_ready_()) {
    this->hour_flash_record_count_ = 0;
    this->hour_flash_stored_day_count_ = 0;
    this->next_hour_flash_sequence_ = 0;
    this->hour_flash_oldest_date_key_ = 0;
    this->hour_flash_newest_date_key_ = 0;
    this->hour_flash_last_write_timestamp_s_ = 0;
    return false;
  }

  bool found = false;
  uint32_t max_sequence = 0;
  uint32_t count = 0;
  uint32_t stored_day_count = 0;
  uint32_t oldest_date = 0;
  uint32_t newest_date = 0;
  uint32_t newest_write_ts = 0;

  bool scan_complete = true;
  for (uint32_t slot_index = 0; slot_index < this->hour_flash_slot_count_; ++slot_index) {
    auto& record = this->hour_flash_slot_buffer_.record;
    if (!this->read_hour_day_record_(slot_index, &record)) {
      scan_complete = false;
      continue;
    }
    if (!this->hour_day_record_valid_(record)) continue;
    if (!date_bitmap_get_(this->state_()->stored_hour_day_bitmap, record.date_key)) {
      date_bitmap_set_(this->state_()->stored_hour_day_bitmap, record.date_key);
      ++stored_day_count;
    }
    if (!found || record.sequence > max_sequence) {
      max_sequence = record.sequence;
      newest_write_ts = record.write_timestamp_s;
    }
    if (oldest_date == 0 || record.date_key < oldest_date) {
      oldest_date = record.date_key;
    }
    if (newest_date == 0 || record.date_key > newest_date) {
      newest_date = record.date_key;
    }
    found = true;
    ++count;
  }

  this->hour_flash_record_count_ = count;
  this->hour_flash_stored_day_count_ = stored_day_count;
  this->next_hour_flash_sequence_ = found ? max_sequence + 1U : 0U;
  this->hour_flash_oldest_date_key_ = oldest_date;
  this->hour_flash_newest_date_key_ = newest_date;
  this->hour_flash_last_write_timestamp_s_ = newest_write_ts;
  this->hour_archive_index_complete_ = scan_complete;
  return scan_complete;
}

bool OpenQuattEnergyHistory::write_record_(uint32_t date_key, const EnergyHistoryValues& values, bool partial,
                                           bool rescan, bool require_enabled, bool preserve,
                                           const costs::DayCosts* day_costs) {
  if ((require_enabled && !this->enabled_()) || !this->is_partition_ready_() || this->flash_slot_count_ == 0U ||
      !this->time_is_valid_() || !date_key_valid_(date_key) || !record_has_values_(values)) {
    return false;
  }

  if (!this->day_archive_index_complete_ && !this->scan_archive_()) return false;

  const uint32_t sequence = this->next_sequence_;
  const uint32_t slot_index = sequence % static_cast<uint32_t>(this->flash_slot_count_);
  const uint32_t slot_offset = BASE_OFFSET + (slot_index * FLASH_SLOT_SIZE);
  bool sector_erased = false;
  if (!preserve && (slot_offset - BASE_OFFSET) % FLASH_SECTOR_SIZE == 0) {
    const esp_err_t erase_result = esp_partition_erase_range(this->flash_partition_, slot_offset, FLASH_SECTOR_SIZE);
    if (erase_result != ESP_OK) {
      ESP_LOGW(TAG, "Could not erase energy history sector %u: %s",
               static_cast<unsigned>((slot_offset - BASE_OFFSET) / FLASH_SECTOR_SIZE), esp_err_to_name(erase_result));
      return false;
    }
    sector_erased = true;
  }

  bool write_costs = day_costs != nullptr && this->cost_storage_ready_();
  if (sector_erased && this->cost_storage_ready_()) {
    // At this point no legacy slot in the paired sector is still live.
    const uint32_t offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + slot_index * FLASH_SLOT_SIZE;
    if (esp_partition_erase_range(this->flash_partition_, offset, FLASH_SECTOR_SIZE) != ESP_OK) {
      ESP_LOGW(TAG, "Could not erase paired energy costs sector");
      if (day_costs != nullptr) {
        this->scan_archive_();
        return false;
      }
      write_costs = false;
    }
  }

  EnergyHistoryRecord record{};
  record.magic = RECORD_MAGIC;
  record.version = RECORD_VERSION;
  record.flags = (partial ? FLAG_PARTIAL : 0U) | (write_costs ? FLAG_COSTS : 0U);
  record.sequence = sequence;
  record.date_key = date_key;
  record.write_timestamp_s = static_cast<uint32_t>(this->current_time_ms_() / 1000ULL);
  record.values = values;
  record.crc32 = record_crc_(record);

  // For a restore, confirm the companion before exposing the matching energy day.
  // An interrupted write leaves an orphan, never a restored day with silent cost loss.
  if (preserve && day_costs != nullptr && (!write_costs || !this->write_cost_record_(record, *day_costs, true))) {
    return false;
  }

  uint8_t slot_buffer[FLASH_SLOT_SIZE];
  std::memset(slot_buffer, 0xFF, sizeof(slot_buffer));
  std::memcpy(slot_buffer, &record, sizeof(record));
  const esp_err_t write_result =
      esp_partition_write(this->flash_partition_, slot_offset, slot_buffer, sizeof(slot_buffer));
  if (write_result != ESP_OK ||
      (preserve && !this->verify_import_write_(slot_offset, slot_buffer, sizeof(slot_buffer)))) {
    ESP_LOGW(TAG, "Could not confirm energy history write to slot %u", static_cast<unsigned>(slot_index));
    if (preserve || (sector_erased && !rescan)) {
      this->scan_archive_();
    }
    return false;
  }

  const bool costs_written = !write_costs || preserve || this->write_cost_record_(record, *day_costs);
  if (day_costs != nullptr && (!write_costs || !costs_written)) {
    ESP_LOGW(TAG, "Energy committed without matching costs for day %u", static_cast<unsigned>(date_key));
  }
  if (rescan || sector_erased) {
    this->scan_archive_();
  } else {
    ++this->next_sequence_;
    date_bitmap_set_(this->state_()->stored_day_bitmap, date_key);
    if (write_costs && costs_written) date_bitmap_set_(this->state_()->stored_cost_day_bitmap, date_key);
  }
  return day_costs == nullptr || (write_costs && costs_written);
}

bool OpenQuattEnergyHistory::snapshot_hour_day_values_(uint32_t date_key, EnergyHistoryValues hours[24],
                                                       uint32_t* hour_mask, uint32_t* recovered_hour_mask) const {
  if (!this->runtime_storage_ready() || hours == nullptr || hour_mask == nullptr || recovered_hour_mask == nullptr ||
      date_key == 0U) {
    return false;
  }

  *hour_mask = 0U;
  *recovered_hour_mask = 0U;
  for (uint8_t hour = 0; hour < 24U; ++hour) {
    hours[hour] =
        EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
  }

  for (const auto& record : this->state_()->hour_records) {
    if (!record.valid || record.date_key != date_key || record.hour > 23U || !record_has_values_(record.values)) {
      continue;
    }
    hours[record.hour] = record.values;
    *hour_mask |= (1UL << record.hour);
    if (record.includes_recovered_energy) {
      *recovered_hour_mask |= (1UL << record.hour);
    }
  }

  return *hour_mask != 0U;
}

bool OpenQuattEnergyHistory::write_hour_day_record_(uint32_t date_key, bool partial) {
  if (!this->runtime_storage_ready()) {
    return false;
  }
  if (!this->enabled_() || !this->is_hour_partition_ready_() || !this->time_is_valid_() || date_key == 0U) {
    return false;
  }

  auto* hours = this->state_()->hour_snapshot_values;
  uint32_t hour_mask = 0;
  uint32_t recovered_hour_mask = 0;
  if (!this->snapshot_hour_day_values_(date_key, hours, &hour_mask, &recovered_hour_mask)) {
    return false;
  }

  if (!this->hour_archive_index_complete_ && !this->scan_hour_archive_()) return false;

  const uint32_t sequence = this->next_hour_flash_sequence_;
  const uint32_t slot_index = sequence % static_cast<uint32_t>(this->hour_flash_slot_count_);
  const uint32_t slot_offset = HOUR_FLASH_BASE_OFFSET + (slot_index * HOUR_FLASH_SLOT_SIZE);
  if ((slot_offset - HOUR_FLASH_BASE_OFFSET) % FLASH_SECTOR_SIZE == 0) {
    const esp_err_t erase_result = esp_partition_erase_range(this->flash_partition_, slot_offset, FLASH_SECTOR_SIZE);
    if (erase_result != ESP_OK) {
      ESP_LOGW(TAG, "Could not erase energy hour history sector %u: %s",
               static_cast<unsigned>((slot_offset - HOUR_FLASH_BASE_OFFSET) / FLASH_SECTOR_SIZE),
               esp_err_to_name(erase_result));
      return false;
    }
  }

  auto& record = this->hour_flash_slot_buffer_.record;
  record = EnergyHistoryHourDayRecord{};
  record.magic = HOUR_DAY_RECORD_MAGIC;
  record.version = HOUR_DAY_RECORD_VERSION;
  record.flags = partial ? FLAG_PARTIAL : 0U;
  record.sequence = sequence;
  record.date_key = date_key;
  record.write_timestamp_s = static_cast<uint32_t>(this->current_time_ms_() / 1000ULL);
  record.hour_mask = hour_mask;
  std::memcpy(record.hours, hours, sizeof(record.hours));
  record.crc32 = hour_day_record_crc_(record);
  record.recovered_hour_mask = recovered_hour_mask;
  record.recovery_crc32 = hour_day_recovery_crc_(record);
  bool has_hour_costs = false;
  const auto& last = this->state_()->last_cost_sample;
  const costs::HourBooking* open_booking = nullptr;
  for (const auto& live : this->state_()->hour_records) {
    if (live.valid && live.date_key == date_key && live.hour < 24 && live.booking.flags) {
      record.costs.hours[live.hour] = costs::StoredHour::pack(live.booking);
      has_hour_costs = true;
      if (partial && last.date_key == date_key && last.hour == live.hour) open_booking = &live.booking;
    }
  }
  if (has_hour_costs) record.costs.seal(record.crc32);
  if (open_booking) record.open_hour.store(last.hour, *open_booking, record.costs.checksum);

  auto* slot_buffer = this->hour_flash_slot_buffer_.prepare_write();
  const esp_err_t write_result =
      esp_partition_write(this->flash_partition_, slot_offset, slot_buffer, HOUR_FLASH_SLOT_SIZE);
  if (write_result != ESP_OK) {
    ESP_LOGW(TAG, "Could not write energy hour history slot %u: %s", static_cast<unsigned>(slot_index),
             esp_err_to_name(write_result));
    return false;
  }

  this->scan_hour_archive_();
  return true;
}

bool OpenQuattEnergyHistory::write_hour_day_import_record_locked_(uint32_t date_key, uint32_t hour_mask,
                                                                  const EnergyHistoryValues hours[24], bool rescan,
                                                                  bool preserve,
                                                                  const costs::HourCostExtension* hour_costs) {
  if (!this->runtime_storage_ready()) {
    return false;
  }
  if (!this->is_hour_partition_ready_() || !this->time_is_valid_() || !date_key_valid_(date_key) || hour_mask == 0U ||
      hours == nullptr) {
    return false;
  }

  bool has_values = false;
  for (uint8_t hour = 0; hour < 24U; ++hour) {
    if ((hour_mask & (1UL << hour)) != 0U && record_has_values_(hours[hour])) {
      has_values = true;
      break;
    }
  }
  if (!has_values) {
    return false;
  }

  if (!this->hour_archive_index_complete_ && !this->scan_hour_archive_()) return false;

  const uint32_t sequence = this->next_hour_flash_sequence_;
  const uint32_t slot_index = sequence % static_cast<uint32_t>(this->hour_flash_slot_count_);
  const uint32_t slot_offset = HOUR_FLASH_BASE_OFFSET + (slot_index * HOUR_FLASH_SLOT_SIZE);
  bool sector_erased = false;
  if (!preserve && (slot_offset - HOUR_FLASH_BASE_OFFSET) % FLASH_SECTOR_SIZE == 0) {
    const esp_err_t erase_result = esp_partition_erase_range(this->flash_partition_, slot_offset, FLASH_SECTOR_SIZE);
    if (erase_result != ESP_OK) {
      ESP_LOGW(TAG, "Could not erase imported energy hour history sector %u: %s",
               static_cast<unsigned>((slot_offset - HOUR_FLASH_BASE_OFFSET) / FLASH_SECTOR_SIZE),
               esp_err_to_name(erase_result));
      return false;
    }
    sector_erased = true;
  }

  auto& record = this->hour_flash_slot_buffer_.record;
  record = EnergyHistoryHourDayRecord{};
  record.magic = HOUR_DAY_RECORD_MAGIC;
  record.version = HOUR_DAY_RECORD_VERSION;
  record.flags = 0U;
  record.sequence = sequence;
  record.date_key = date_key;
  record.write_timestamp_s = static_cast<uint32_t>(this->current_time_ms_() / 1000ULL);
  record.hour_mask = hour_mask;
  std::memcpy(record.hours, hours, sizeof(record.hours));
  record.crc32 = hour_day_record_crc_(record);
  if (hour_costs != nullptr) {
    record.costs = *hour_costs;
    record.costs.seal(record.crc32);
  }

  auto* slot_buffer = this->hour_flash_slot_buffer_.prepare_write();
  const esp_err_t write_result =
      esp_partition_write(this->flash_partition_, slot_offset, slot_buffer, HOUR_FLASH_SLOT_SIZE);
  if (write_result != ESP_OK ||
      (preserve && !this->verify_import_write_(slot_offset, slot_buffer, HOUR_FLASH_SLOT_SIZE))) {
    ESP_LOGW(TAG, "Could not confirm imported energy hour history write to slot %u", static_cast<unsigned>(slot_index));
    if (preserve || (sector_erased && !rescan)) {
      this->scan_hour_archive_();
    }
    return false;
  }

  if (rescan || sector_erased) {
    this->scan_hour_archive_();
  } else {
    ++this->next_hour_flash_sequence_;
    date_bitmap_set_(this->state_()->stored_hour_day_bitmap, date_key);
  }
  return true;
}

OpenQuattEnergyHistory::EnergyHistoryValues OpenQuattEnergyHistory::delta_values_(
    const EnergyHistoryValues& current, const EnergyHistoryValues& previous) const {
  return EnergyHistoryValues{
      delta_wh_(current.electrical_input_wh, previous.electrical_input_wh),
      delta_wh_(current.heating_input_wh, previous.heating_input_wh),
      delta_wh_(current.cooling_input_wh, previous.cooling_input_wh),
      delta_wh_(current.heatpump_heat_output_wh, previous.heatpump_heat_output_wh),
      delta_wh_(current.heatpump_cooling_output_wh, previous.heatpump_cooling_output_wh),
      delta_wh_(current.boiler_heat_output_wh, previous.boiler_heat_output_wh),
      delta_wh_(current.system_heat_output_wh, previous.system_heat_output_wh),
  };
}

void OpenQuattEnergyHistory::restore_current_day_hours_(uint32_t date_key, uint8_t current_hour,
                                                        const EnergyHistoryValues& current_values, bool mark_recovered,
                                                        costs::HourBooking booking) {
  if (!this->runtime_storage_ready() || date_key == 0U || current_hour > 23U) {
    return;
  }

  EnergyHistoryValues restored[24];
  costs::StoredHour restored_costs[24]{};
  costs::HourBooking open_booking{};
  uint32_t restored_sequences[24]{};
  bool restored_hours[24]{};
  uint32_t restored_recovered_mask = 0U;
  for (auto& values : restored) {
    values = EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
  }

  for (uint32_t slot_index = 0; slot_index < this->hour_flash_slot_count_; ++slot_index) {
    auto& record = this->hour_flash_slot_buffer_.record;
    if (!this->read_hour_day_record_(slot_index, &record) || !this->hour_day_record_valid_(record) ||
        record.date_key != date_key) {
      continue;
    }
    const bool has_costs = record.costs.valid(record.crc32);
    const uint32_t recovered_mask = recovered_hour_mask_(record);
    for (uint8_t hour = 0; hour < 24U; ++hour) {
      if ((record.hour_mask & (1UL << hour)) == 0U || !record_has_values_(record.hours[hour]) ||
          (restored_hours[hour] && record.sequence < restored_sequences[hour])) {
        continue;
      }
      restored[hour] = record.hours[hour];
      restored_costs[hour] = has_costs ? record.costs.hours[hour] : costs::StoredHour{};
      if (hour == current_hour) {
        open_booking = restored_costs[hour].unpack();
        if (has_costs && record.open_hour.matches(hour, record.costs.checksum)) {
          open_booking.electricity = record.open_hour.electricity;
          open_booking.gas = record.open_hour.gas;
        }
      }
      restored_sequences[hour] = record.sequence;
      restored_hours[hour] = true;
      const uint32_t hour_bit = 1UL << hour;
      restored_recovered_mask = (restored_recovered_mask & ~hour_bit) | (recovered_mask & hour_bit);
    }
  }

  // A date can recur after a clock correction. Its live buckets already
  // include the durable snapshot and may carry newer, sub-milli-euro costs.
  uint32_t live_mask = 0;
  for (const auto& live : this->state_()->hour_records) {
    if (live.valid && live.date_key == date_key && restored_hours[live.hour]) {
      live_mask |= 1UL << live.hour;
      restored[live.hour] = live.values;
    }
  }
  EnergyHistoryValues restored_totals{0U, 0U, 0U, 0U, 0U, 0U, 0U};
  for (uint8_t hour = 0; hour < 24U; ++hour) {
    if (!restored_hours[hour]) {
      continue;
    }
    if ((live_mask & (1UL << hour)) == 0U) {
      this->capture_hour_delta_(date_key, hour, restored[hour], (restored_recovered_mask & (1UL << hour)) != 0U,
                                hour == current_hour ? open_booking : restored_costs[hour].unpack());
    }
    restored_totals.electrical_input_wh =
        add_wh_(restored_totals.electrical_input_wh, restored[hour].electrical_input_wh);
    restored_totals.heating_input_wh = add_wh_(restored_totals.heating_input_wh, restored[hour].heating_input_wh);
    restored_totals.cooling_input_wh = add_wh_(restored_totals.cooling_input_wh, restored[hour].cooling_input_wh);
    restored_totals.heatpump_heat_output_wh =
        add_wh_(restored_totals.heatpump_heat_output_wh, restored[hour].heatpump_heat_output_wh);
    restored_totals.heatpump_cooling_output_wh =
        add_wh_(restored_totals.heatpump_cooling_output_wh, restored[hour].heatpump_cooling_output_wh);
    restored_totals.boiler_heat_output_wh =
        add_wh_(restored_totals.boiler_heat_output_wh, restored[hour].boiler_heat_output_wh);
    restored_totals.system_heat_output_wh =
        add_wh_(restored_totals.system_heat_output_wh, restored[hour].system_heat_output_wh);
  }

  // Older firmware stored per-boot hour fragments. Put any missing restored daily energy in the
  // reboot hour so the live cumulative snapshot reconciles exactly with the restored day counters.
  const auto delta = this->delta_values_(current_values, restored_totals);
  bool includes_recovered_energy = false;
  if (mark_recovered) {
    for (const uint32_t wh :
         {delta.electrical_input_wh, delta.heating_input_wh, delta.cooling_input_wh, delta.heatpump_heat_output_wh,
          delta.heatpump_cooling_output_wh, delta.boiler_heat_output_wh, delta.system_heat_output_wh}) {
      if (wh != 0U && wh != UNKNOWN_WH) {
        includes_recovered_energy = true;
        break;
      }
    }
  }
  this->capture_hour_delta_(date_key, current_hour, delta, includes_recovered_energy, booking);
}

void OpenQuattEnergyHistory::capture_hour_delta_(uint32_t date_key, uint8_t hour, const EnergyHistoryValues& values,
                                                 bool includes_recovered_energy, costs::HourBooking booking) {
  if (!this->runtime_storage_ready() || date_key == 0 || hour > 23 || !record_has_values_(values)) {
    return;
  }

  EnergyHistoryHourRecord* record = nullptr;
  for (auto& candidate : this->state_()->hour_records) {
    if (candidate.valid && candidate.date_key == date_key && candidate.hour == hour) {
      record = &candidate;
      break;
    }
  }

  if (record == nullptr) {
    record = &this->state_()->hour_records[this->next_hour_sequence_ % HOURLY_SLOT_COUNT];
    record->sequence = this->next_hour_sequence_++;
    record->date_key = date_key;
    record->hour = hour;
    record->valid = true;
    record->includes_recovered_energy = false;
    record->booking = {};
    record->values =
        EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
  }

  record->booking.accumulate(booking);
  record->includes_recovered_energy |= includes_recovered_energy;
  record->values.electrical_input_wh = add_wh_(record->values.electrical_input_wh, values.electrical_input_wh);
  record->values.heating_input_wh = add_wh_(record->values.heating_input_wh, values.heating_input_wh);
  record->values.cooling_input_wh = add_wh_(record->values.cooling_input_wh, values.cooling_input_wh);
  record->values.heatpump_heat_output_wh =
      add_wh_(record->values.heatpump_heat_output_wh, values.heatpump_heat_output_wh);
  record->values.heatpump_cooling_output_wh =
      add_wh_(record->values.heatpump_cooling_output_wh, values.heatpump_cooling_output_wh);
  record->values.boiler_heat_output_wh = add_wh_(record->values.boiler_heat_output_wh, values.boiler_heat_output_wh);
  record->values.system_heat_output_wh = add_wh_(record->values.system_heat_output_wh, values.system_heat_output_wh);
}

uint32_t OpenQuattEnergyHistory::get_hour_record_count_() const {
  if (!this->runtime_storage_ready()) {
    return 0;
  }
  uint32_t count = 0;
  for (const auto& record : this->state_()->hour_records) {
    if (record.valid && record_has_values_(record.values)) {
      ++count;
    }
  }
  return count;
}

void OpenQuattEnergyHistory::clear_hour_records_() {
  if (!this->runtime_storage_ready()) {
    return;
  }
  for (auto& record : this->state_()->hour_records) record = {};
  this->next_hour_sequence_ = 0;
  this->has_last_hour_sample_ = false;
  this->last_hour_sample_date_key_ = 0;
  this->last_hour_sample_values_ =
      EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
}

void OpenQuattEnergyHistory::setup_daily_counters_() {
  this->observe_daily_date_(this->clock_->now());
  this->clock_->add_on_time_sync_callback([this] { this->observe_daily_date_(this->clock_->now()); });
  for (size_t index = 0; index < this->daily_counters_.size(); ++index) {
    this->daily_counters_[index]->add_on_state_callback([this, index](float state) {
      // TotalDailyEnergy publishes zero on its scheduled reset, even for idle channels.
      if (state == 0.0f && this->observe_daily_date_(this->clock_->now()) != 0U) {
        this->daily_counters_ready_.set(index);
      }
    });
  }
}

uint32_t OpenQuattEnergyHistory::observe_daily_date_(const ESPTime& now) {
  if (!now.is_valid()) {
    return 0U;
  }
  const uint32_t date_key = (static_cast<uint32_t>(now.year) * 10000U) + (static_cast<uint32_t>(now.month) * 100U) +
                            static_cast<uint32_t>(now.day_of_month);
  if (this->daily_counter_date_ == 0U) {
    // At boot the existing ESPHome preferences supply the same-day totals.
    this->daily_counters_ready_.set();
  } else if (this->daily_counter_date_ != date_key) {
    // The clock can cross midnight before ESPHome runs the individual counter resets.
    this->daily_counters_ready_.reset();
  }
  this->daily_counter_date_ = date_key;
  return date_key;
}

void OpenQuattEnergyHistory::set_cost_rates(double electricity, double gas, costs::Auxiliary source,
                                            costs::FixedElectricityPlan plan, double off_peak, uint8_t off_peak_start,
                                            uint8_t off_peak_end, bool already_settled) {
  const costs::FixedElectricityRates rates{costs::price_micros(electricity), costs::price_micros(off_peak), plan,
                                           off_peak_start, off_peak_end};
  if (this->fixed_electricity_.differs(rates)) {
    if (!already_settled && (this->fixed_electricity_.active() || rates.dual())) this->capture_day_totals();
    this->fixed_electricity_.configure(rates, millis());
  }
  this->cost_meter_.configure(millis(), rates.dual() ? costs::NO_PRICE : rates.normal, costs::price_micros(gas),
                              source);
}

#ifdef USE_OPENQUATT_WEATHER
bool OpenQuattEnergyHistory::set_dynamic_cost_rates(bool electricity, bool gas, double electricity_fee,
                                                    double gas_fee) {
  if (this->state_() == nullptr) return false;
  const auto electric_fee = costs::price_micros(electricity_fee);
  const auto gas_fee_micros = costs::price_micros(gas_fee);
  if (!this->state_()->dynamic_tariffs.config_changed(electricity, gas, electric_fee, gas_fee_micros)) return false;
  // Settle already measured usage before changing the selected source or fee.
  this->capture_day_totals();
  this->state_()->dynamic_tariffs.configure(electricity, gas, electric_fee, gas_fee_micros);
  return true;
}
#endif

void OpenQuattEnergyHistory::set_cost_auxiliary_quality(bool valid, float power_w) {
  this->cost_meter_.auxiliary_quality(valid, power_w);
}

void OpenQuattEnergyHistory::set_cost_electricity_quality(bool valid) { this->cost_meter_.electricity_quality(valid); }

void OpenQuattEnergyHistory::capture_day_totals() {
  if (!this->runtime_storage_ready() || !this->enabled_() || this->clock_ == nullptr) {
    return;
  }
  struct timeval wall{};
  if (gettimeofday(&wall, nullptr) != 0) return;
  const auto now = ESPTime::from_epoch_local(wall.tv_sec);
  if (!now.is_valid()) return;
  const uint64_t utc_ms = static_cast<uint64_t>(wall.tv_sec) * 1000U + static_cast<uint32_t>(wall.tv_usec) / 1000U;
  const uint32_t date_key = this->observe_daily_date_(now);
  if (date_key == 0U || !this->daily_counters_ready_.all()) {
    return;
  }

  std::array<float, DAILY_COUNTER_COUNT> kwh;
  for (size_t index = 0; index < kwh.size(); ++index) {
    auto* counter = this->daily_counters_[index];
    kwh[index] = counter->has_state() ? counter->state : NAN;
  }
  const auto raw = this->pack_values_(kwh[0], kwh[1], kwh[2], kwh[3], kwh[4], kwh[5], kwh[6]);
  if (!record_has_values_(raw)) {
    return;
  }

  const auto raw_electricity = costs::daily_units(kwh[0]);
  const bool cost_clock_regressed = this->cost_meter_.date > date_key;
  if (this->restore_costs_pending_) {
    const HourStateLock lock(this->hour_state_mutex_, 0);
    if (!lock) return;
    this->restore_costs_(date_key, raw_electricity, raw);
  }
  const auto values = this->checkpoint_offset_date_ == date_key ? this->apply_checkpoint_offset_(raw) : raw;
  costs::HourBooking booking{}, previous_booking{};
  uint8_t previous_hour = 24;
  const uint32_t local_day_ms =
      (now.hour * 3600U + now.minute * 60U + now.second) * 1000U + static_cast<uint32_t>(utc_ms % 1000U);
  if (cost_clock_regressed) {
    // Don't settle the uncertain interval or attach a future day's costs to
    // this sample. The existing energy/hour history still receives it.
    this->cost_meter_.electricity_quality(false);
    this->cost_meter_.auxiliary_quality(false);
  } else {
    const auto sample_ms = millis();
    const auto epoch = static_cast<uint32_t>(now.timestamp);
    const auto raw_heat = costs::daily_units(kwh[5]);
    costs::TariffSchedule electricity_schedule{}, gas_schedule{};
    const costs::TariffSchedule *electricity = nullptr, *gas = nullptr;
#ifdef USE_OPENQUATT_WEATHER
    if (this->state_()->dynamic_tariffs.active()) {
      electricity = this->state_()->dynamic_tariffs.schedule(costs::energyzero::Carrier::ELECTRICITY, sample_ms,
                                                             electricity_schedule);
      gas = this->state_()->dynamic_tariffs.schedule(costs::energyzero::Carrier::GAS, sample_ms, gas_schedule);
      this->track_costs_ = true;
    }
#endif
    costs::TariffPeriod fixed_periods[2];
    if (electricity == nullptr && this->fixed_electricity_.active()) {
      electricity_schedule = {fixed_periods, this->fixed_electricity_.periods(utc_ms, sample_ms, fixed_periods)};
      electricity = &electricity_schedule;
    }
    this->cost_meter_.capture(date_key, sample_ms, epoch, raw_electricity, raw_heat, utc_ms, electricity, gas,
                              local_day_ms, &booking, &previous_booking);
    this->track_costs_ |= electricity != nullptr || this->cost_meter_.configured();
  }
  if (previous_booking.flags) {
    const time_t before = now.timestamp - (now.minute * 60 + now.second) - 1;
    const auto previous = ESPTime::from_epoch_local(before);
    if (previous.is_valid()) previous_hour = previous.hour;
  }
  auto* pending = this->state_()->pending_samples;
  if (this->pending_sample_count_ == PENDING_SAMPLE_CAPACITY) {
    // A prolonged import must not create an unbounded queue in the control loop.
    ESP_LOGW(TAG, "Energy history queue full; dropping oldest pending sample");
    std::memmove(pending, pending + 1, (PENDING_SAMPLE_CAPACITY - 1) * sizeof(*pending));
    --this->pending_sample_count_;
    pending[0].booking.flags |= costs::ELECTRICITY_GAP | costs::GAS_GAP;
  }
  pending[this->pending_sample_count_++] =
      PendingSample{date_key,
                    static_cast<uint8_t>(now.hour),
                    previous_hour,
                    values,
                    cost_clock_regressed ? costs::DayCosts{} : this->cost_meter_.day,
                    !cost_clock_regressed && this->track_costs_ && this->cost_storage_ready_(),
                    raw,
                    raw_electricity,
                    booking,
                    previous_booking};
  this->service_pending_history_();
}

bool OpenQuattEnergyHistory::apply_sample_locked_(const PendingSample& sample) {
  const uint32_t date_key = sample.date_key;
  const uint8_t hour = sample.hour;
  const auto& values = sample.values;
  const auto& checkpoint = this->state_()->cost_checkpoint;
  if (this->state_()->day_close_retry_date != date_key) {
    this->state_()->day_close_retry_date = date_key;
    this->state_()->day_close_failures = 0;
  }
  if (this->state_()->day_close_failures != 0 && millis() - this->state_()->day_close_failed_ms < 5000U) return false;
  const auto retry_close = [this](uint32_t closing_date) {
    if (++this->state_()->day_close_failures < 3U) {
      this->state_()->day_close_failed_ms = millis();
      return true;
    }
    ESP_LOGW(TAG, "Leaving energy history available without new cost data for day %u after repeated writes failed",
             static_cast<unsigned>(closing_date));
    return false;
  };
  if (!this->has_current_day_ && checkpoint.costs.date_key != 0U && checkpoint.costs.date_key < date_key) {
    EnergyHistoryRecord energy{};
    costs::CostRecord cost{};
    if (!this->find_day_costs_(checkpoint.costs.date_key, &energy, &cost) ||
        energy.write_timestamp_s < checkpoint.saved_at) {
      auto recovered = costs::unpack(checkpoint.costs);
      recovered.flags |= costs::ELECTRICITY_GAP;
      if ((recovered.flags & costs::GAS_ESTIMATE) != 0U) recovered.flags |= costs::GAS_GAP;
      auto recovered_values = checkpoint.values;
      // Preserve a newer durable energy snapshot even if its companion write was interrupted.
      const bool has_durable_energy = this->find_day_costs_(checkpoint.costs.date_key, &energy, nullptr) &&
                                      energy.write_timestamp_s >= checkpoint.saved_at;
      if (has_durable_energy) {
        const uint32_t delta = delta_wh_(energy.values.electrical_input_wh, checkpoint.values.electrical_input_wh);
        if (delta < costs::UNKNOWN_QUANTITY / 1000U) recovered.add(delta * 1000U, costs::PriceSpan{0, 0, 1});
        if (energy.values.boiler_heat_output_wh != checkpoint.values.boiler_heat_output_wh) {
          recovered.flags |= costs::GAS_GAP;
        }
        recovered_values = energy.values;
      }
      const bool exact_checkpoint_energy =
          has_durable_energy && std::memcmp(&energy.values, &checkpoint.values, sizeof(energy.values)) == 0;
      // Finish the torn close in its original slot instead of adding ring entries on each retry.
      const bool saved =
          exact_checkpoint_energy && (energy.flags & FLAG_COSTS) != 0U
              ? this->write_cost_record_(energy, costs::unpack(checkpoint.costs), false)
              : this->write_record_(checkpoint.costs.date_key, recovered_values, true, true, true, false, &recovered);
      if (!saved) {
        if (retry_close(checkpoint.costs.date_key)) return false;
        if (!this->find_day_costs_(checkpoint.costs.date_key, &energy, nullptr)) {
          this->write_record_(checkpoint.costs.date_key, recovered_values, true, true, true, false);
        }
      }
    }
  }
  if (this->has_current_day_ && this->active_date_key_ != date_key) {
    const auto* day_costs =
        this->current_costs_tracked_ && this->active_date_key_ < date_key ? &this->current_costs_ : nullptr;
    EnergyHistoryRecord energy{};
    const auto& close = this->state_()->cost_checkpoint;
    bool saved = false;
    if (day_costs == nullptr || this->checkpoint_costs_(this->state_()->last_cost_sample, true)) {
      if (day_costs != nullptr && this->find_day_costs_(this->active_date_key_, &energy, nullptr) &&
          (energy.flags & (FLAG_COSTS | FLAG_PARTIAL)) == FLAG_COSTS && energy.write_timestamp_s >= close.saved_at &&
          std::memcmp(&energy.values, &this->current_values_, sizeof(energy.values)) == 0) {
        saved = this->write_cost_record_(energy, *day_costs, false);
      } else {
        saved = this->write_record_(this->active_date_key_, this->current_values_, false, true, true, false, day_costs);
      }
    }
    if (day_costs != nullptr && !saved) {
      if (retry_close(this->active_date_key_)) return false;
      if (!this->find_day_costs_(this->active_date_key_, &energy, nullptr) ||
          ((energy.flags & FLAG_PARTIAL) != 0U ||
           std::memcmp(&energy.values, &this->current_values_, sizeof(energy.values)) != 0)) {
        this->write_record_(this->active_date_key_, this->current_values_, false, true, true, false);
      }
    }
    this->write_hour_day_record_(this->active_date_key_, false);
  }
  this->state_()->day_close_failures = 0;
  const bool starts_new_day_or_boot = !this->has_last_hour_sample_ || this->last_hour_sample_date_key_ != date_key;
  const auto booking = sample.track_costs ? sample.booking : costs::HourBooking{};
  if (starts_new_day_or_boot) {
    this->restore_current_day_hours_(date_key, hour, values, this->mark_boot_recovery_, booking);
    this->mark_boot_recovery_ = false;
  } else {
    this->capture_hour_delta_(date_key, hour, this->delta_values_(values, this->last_hour_sample_values_), false,
                              booking);
  }

  if (sample.track_costs && sample.previous_booking.flags) {
    for (auto& row : this->state_()->hour_records) {
      if (row.valid && row.date_key == date_key && row.hour == sample.previous_hour) {
        row.booking.accumulate(sample.previous_booking);
        break;
      }
    }
  }

  this->active_date_key_ = date_key;
  this->current_values_ = values;
  this->current_costs_ = sample.daily_costs;
  this->current_costs_tracked_ = sample.track_costs;
  this->has_current_day_ = true;
  this->last_hour_sample_date_key_ = date_key;
  this->last_hour_sample_values_ = values;
  this->has_last_hour_sample_ = true;
  if (sample.track_costs) {
    this->state_()->last_cost_sample = sample;
    this->checkpoint_costs_(sample, starts_new_day_or_boot);
  }
  return true;
}

void OpenQuattEnergyHistory::clear_history() {
  if (!this->is_partition_ready_()) {
    return;
  }
  this->pending_sample_count_ = 0;
  this->flush_requested_ = false;
  this->clear_requested_ = true;
  this->service_pending_history_();
}

void OpenQuattEnergyHistory::clear_history_locked_() {
  ++this->archive_clear_generation_;
  const esp_err_t erase_result =
      esp_partition_erase_range(this->flash_partition_, BASE_OFFSET, this->flash_total_bytes_);
  if (erase_result != ESP_OK) {
    ESP_LOGW(TAG, "Could not erase energy history: %s", esp_err_to_name(erase_result));
  }
  if (erase_result == ESP_OK && this->cost_storage_ready_() &&
      esp_partition_erase_range(this->flash_partition_, OpenQuattFlashLayout::ENERGY_COSTS_OFFSET,
                                OpenQuattFlashLayout::ENERGY_COSTS_BYTES) != ESP_OK) {
    ESP_LOGW(TAG, "Could not erase energy cost extensions");
  }
  const size_t max_hour_flash_total_bytes = this->max_hour_flash_total_bytes_();
  if (max_hour_flash_total_bytes > 0U) {
    const esp_err_t erase_hour_result =
        esp_partition_erase_range(this->flash_partition_, HOUR_FLASH_BASE_OFFSET, max_hour_flash_total_bytes);
    if (erase_hour_result != ESP_OK) {
      ESP_LOGW(TAG, "Could not erase energy hour history: %s", esp_err_to_name(erase_hour_result));
    }
  }
  this->has_current_day_ = false;
  this->active_date_key_ = 0;
  this->current_values_ =
      EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
  this->clear_hour_records_();
  nvs_handle_t handle;
  if (nvs_open(SHUTDOWN_NAMESPACE, NVS_READWRITE, &handle) == ESP_OK) {
    if (nvs_erase_key(handle, COST_CHECKPOINT_KEY) == ESP_OK) nvs_commit(handle);
    nvs_close(handle);
  }
  this->state_()->cost_checkpoint = {};
  this->cost_meter_.day = {};
  this->checkpoint_offset_date_ = 0U;
  this->current_costs_ = {};
  this->current_costs_tracked_ = false;
  this->mark_boot_recovery_ = false;
  this->scan_archive_();
  this->scan_hour_archive_();
}

bool OpenQuattEnergyHistory::parse_import_csrf_token(const std::string& token, uint32_t* clear_generation) const {
  const size_t prefix_size = this->csrf_token_.size();
  return prefix_size != 0U && token.size() > prefix_size && token[prefix_size] == '.' &&
         token.compare(0, prefix_size, this->csrf_token_) == 0 &&
         parse_import_uint32_(token.substr(prefix_size + 1U), clear_generation);
}

OpenQuattEnergyHistory::ImportTarget OpenQuattEnergyHistory::inspect_import_target_(uint32_t sequence,
                                                                                    size_t slot_count, size_t base,
                                                                                    size_t slot_size) const {
  if (!slot_count) return ImportTarget::READ_ERROR;
  const auto local_offset = (sequence % slot_count) * slot_size;
  const auto offset = base + local_offset;
  // A normal write erases the sector at its first slot. Restore only uses an
  // erased sector at that boundary, and never erases it itself.
  const auto size = local_offset % FLASH_SECTOR_SIZE == 0 ? FLASH_SECTOR_SIZE : slot_size;
  uint8_t bytes[64];
  for (size_t read = 0; read < size; read += sizeof(bytes)) {
    const auto length = std::min(sizeof(bytes), size - read);
    if (esp_partition_read(this->flash_partition_, offset + read, bytes, length) != ESP_OK)
      return ImportTarget::READ_ERROR;
    for (size_t i = 0; i < length; ++i)
      if (bytes[i] != 0xffU) return ImportTarget::OCCUPIED;
  }
  return ImportTarget::EMPTY;
}

bool OpenQuattEnergyHistory::verify_import_write_(size_t offset, const uint8_t* expected, size_t size) const {
  uint8_t bytes[64];
  for (size_t read = 0; read < size; read += sizeof(bytes)) {
    const auto length = std::min(sizeof(bytes), size - read);
    if (esp_partition_read(this->flash_partition_, offset + read, bytes, length) != ESP_OK ||
        std::memcmp(bytes, expected + read, length) != 0)
      return false;
  }
  return true;
}

std::string OpenQuattEnergyHistory::import_history_records(const std::string& records, uint32_t clear_generation,
                                                           bool preserve) {
  if (!this->is_partition_ready_()) {
    return R"({"ok":false,"error":"partition_unavailable"})";
  }
  if (!this->time_is_valid_()) {
    return R"({"ok":false,"error":"time_unavailable"})";
  }
  if (records.empty()) {
    return R"({"ok":false,"error":"empty_records"})";
  }
  if (records.size() > 24576U) {
    return R"({"ok":false,"error":"payload_too_large"})";
  }

  static constexpr char BUSY[] = R"({"ok":false,"error":"archive_busy"})";
  static constexpr char CLEARED[] = R"({"ok":false,"error":"archive_cleared"})";
  static constexpr char UNCONFIRMED[] = R"({"ok":false,"error":"archive_write_unconfirmed"})";
  {
    const HourStateLock lock(this->hour_state_mutex_);
    if (!lock) {
      return BUSY;
    }
    if (this->archive_clear_generation_ != clear_generation) {
      return CLEARED;
    }
  }

  uint32_t written = 0;
  uint32_t hour_written = 0;
  uint32_t duplicates = 0;
  uint32_t skipped = 0;
  uint32_t invalid = 0;
  uint32_t unsupported = 0;

  size_t line_start = 0;
  while (line_start <= records.size()) {
    size_t line_end = records.find('\n', line_start);
    if (line_end == std::string::npos) {
      line_end = records.size();
    }

    std::string line = trim_copy(records.substr(line_start, line_end - line_start));
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
      line = trim_copy(line);
    }
    line_start = line_end + 1U;

    if (line.empty()) {
      continue;
    }
    if (line[0] == '@') {
      if (line == "@schema|openquatt.energy_history_import.v1") {
        continue;
      }
      ++unsupported;
      continue;
    }

    const auto fields = split_import_fields_(line);
    if (fields.empty()) {
      continue;
    }

    const auto parse_cost = [](const std::string& field, int64_t* out) {
      char* end = nullptr;
      errno = 0;
      const int64_t value = std::strtoll(field.c_str(), &end, 10);
      if (errno != 0 || end == field.c_str() || *end != '\0') return false;
      *out = value;
      return true;
    };
    if (fields[0] == "day" || fields[0] == "daycost") {
      const bool includes_costs = fields[0] == "daycost";
      if (includes_costs && fields.size() != 16U) {
        ++invalid;
        continue;
      }
      const bool compact_quatt_day = fields.size() == 5U;
      const bool compact_day = fields.size() == 6U;
      if (!includes_costs && !compact_quatt_day && !compact_day && fields.size() != 9U) {
        ++invalid;
        continue;
      }

      uint32_t date_key = 0;
      uint32_t parsed_values[7]{};
      EnergyHistoryValues values{};
      bool parsed = parse_import_uint32_(fields[1], &date_key) && date_key_valid_(date_key);
      if (parsed && compact_quatt_day) {
        parsed = parse_import_uint32_(fields[2], &parsed_values[0]) &&
                 parse_import_uint32_(fields[3], &parsed_values[3]) &&
                 parse_import_uint32_(fields[4], &parsed_values[5]);
        parsed_values[1] = parsed_values[0];
        parsed_values[2] = 0U;
        parsed_values[4] = 0U;
        const uint64_t system_heat = static_cast<uint64_t>(parsed_values[3]) + parsed_values[5];
        parsed_values[6] = system_heat > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(system_heat);
      } else if (parsed && compact_day) {
        parsed =
            parse_import_uint32_(fields[2], &parsed_values[0]) && parse_import_uint32_(fields[3], &parsed_values[3]) &&
            parse_import_uint32_(fields[4], &parsed_values[5]) && parse_import_uint32_(fields[5], &parsed_values[6]);
        parsed_values[1] = parsed_values[0];
        parsed_values[2] = 0U;
        parsed_values[4] = 0U;
      } else if (parsed) {
        parsed =
            parse_import_uint32_(fields[2], &parsed_values[0]) && parse_import_uint32_(fields[3], &parsed_values[1]) &&
            parse_import_uint32_(fields[4], &parsed_values[2]) && parse_import_uint32_(fields[5], &parsed_values[3]) &&
            parse_import_uint32_(fields[6], &parsed_values[4]) && parse_import_uint32_(fields[7], &parsed_values[5]) &&
            parse_import_uint32_(fields[8], &parsed_values[6]);
      }
      if (!parsed) {
        ++invalid;
        continue;
      }
      values = EnergyHistoryValues{parsed_values[0], parsed_values[1], parsed_values[2], parsed_values[3],
                                   parsed_values[4], parsed_values[5], parsed_values[6]};
      costs::DayCosts imported_costs{};

      uint32_t flags = 0;
      if (!record_has_values_(values) ||
          (includes_costs &&
           (!parse_cost(fields[9], &imported_costs.electricity_pico) ||
            !parse_cost(fields[10], &imported_costs.gas_pico) ||
            !parse_import_uint32_(fields[11], &imported_costs.unpriced_electricity) ||
            !parse_import_uint32_(fields[12], &imported_costs.unpriced_gas) ||
            !parse_import_uint32_(fields[13], &imported_costs.electric_aux) ||
            !parse_import_uint32_(fields[14], &imported_costs.gas) || !parse_import_uint32_(fields[15], &flags) ||
            flags > costs::ALL_FLAGS || imported_costs.unpriced_gas > imported_costs.gas ||
            ((flags & costs::ELECTRICITY_SEEN) == 0U && imported_costs.electricity_pico != 0) ||
            ((flags & costs::GAS_SEEN) == 0U && imported_costs.gas_pico != 0)))) {
        ++invalid;
        continue;
      }
      imported_costs.flags = static_cast<uint16_t>(flags);
      if (includes_costs && !this->cost_storage_ready_()) {
        ++unsupported;
        continue;
      }

      const HourStateLock lock(this->hour_state_mutex_);
      if (!lock) {
        return BUSY;
      }
      if (this->archive_clear_generation_ != clear_generation) {
        return CLEARED;
      }
      if (preserve && !this->day_archive_index_complete_ && !this->scan_archive_()) return UNCONFIRMED;
      if (date_bitmap_get_(this->state_()->stored_day_bitmap, date_key) ||
          (preserve && this->has_current_day_ && date_key == this->active_date_key_ &&
           record_has_values_(this->current_values_))) {
        ++duplicates;
        continue;
      }
      if (preserve) {
        const auto target =
            this->inspect_import_target_(this->next_sequence_, this->flash_slot_count_, BASE_OFFSET, FLASH_SLOT_SIZE);
        if (target == ImportTarget::READ_ERROR) return UNCONFIRMED;
        if (target == ImportTarget::OCCUPIED) {
          ++skipped;
          continue;
        }
      }

      const auto* day_costs = includes_costs ? &imported_costs : nullptr;
      if (this->write_record_(date_key, values, false, false, false, preserve, day_costs)) {
        ++written;
      } else if (preserve) {
        return UNCONFIRMED;
      } else {
        ++skipped;
      }
      continue;
    }

    if (fields[0] == "hourday" || fields[0] == "hourdaycost") {
      const bool includes_costs = fields[0] == "hourdaycost";
      const size_t energy_fields = fields.size() - (includes_costs ? 72U : 0U);
      const bool compact_quatt_hour_day = energy_fields == 75U;
      const bool compact_hour_day = energy_fields == 99U;
      if (!compact_quatt_hour_day && !compact_hour_day && energy_fields != 171U) {
        ++invalid;
        continue;
      }
      uint32_t date_key = 0;
      uint32_t hour_mask = 0;
      if (!parse_import_uint32_(fields[1], &date_key) || !date_key_valid_(date_key) ||
          !parse_import_uint32_(fields[2], &hour_mask) || (hour_mask & 0xFF000000UL) != 0U || hour_mask == 0U) {
        ++invalid;
        continue;
      }

      for (uint8_t hour = 0; hour < 24U; ++hour) {
        this->state_()->hour_import_values[hour] =
            EnergyHistoryValues{UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH, UNKNOWN_WH};
      }

      bool valid = true;
      for (uint8_t hour = 0; hour < 24U && valid; ++hour) {
        if ((hour_mask & (1UL << hour)) == 0U) {
          continue;
        }
        const size_t fields_per_hour = compact_quatt_hour_day ? 3U : (compact_hour_day ? 4U : 7U);
        const size_t offset = 3U + (static_cast<size_t>(hour) * fields_per_hour);
        uint32_t parsed_values[7]{};
        auto& values = this->state_()->hour_import_values[hour];
        if (compact_quatt_hour_day) {
          valid = parse_import_uint32_(fields[offset], &parsed_values[0]) &&
                  parse_import_uint32_(fields[offset + 1U], &parsed_values[3]) &&
                  parse_import_uint32_(fields[offset + 2U], &parsed_values[5]);
          parsed_values[1] = parsed_values[0];
          parsed_values[2] = 0U;
          parsed_values[4] = 0U;
          const uint64_t system_heat = static_cast<uint64_t>(parsed_values[3]) + parsed_values[5];
          parsed_values[6] = system_heat > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(system_heat);
        } else if (compact_hour_day) {
          valid = parse_import_uint32_(fields[offset], &parsed_values[0]) &&
                  parse_import_uint32_(fields[offset + 1U], &parsed_values[3]) &&
                  parse_import_uint32_(fields[offset + 2U], &parsed_values[5]) &&
                  parse_import_uint32_(fields[offset + 3U], &parsed_values[6]);
          parsed_values[1] = parsed_values[0];
          parsed_values[2] = 0U;
          parsed_values[4] = 0U;
        } else {
          valid = parse_import_uint32_(fields[offset], &parsed_values[0]) &&
                  parse_import_uint32_(fields[offset + 1U], &parsed_values[1]) &&
                  parse_import_uint32_(fields[offset + 2U], &parsed_values[2]) &&
                  parse_import_uint32_(fields[offset + 3U], &parsed_values[3]) &&
                  parse_import_uint32_(fields[offset + 4U], &parsed_values[4]) &&
                  parse_import_uint32_(fields[offset + 5U], &parsed_values[5]) &&
                  parse_import_uint32_(fields[offset + 6U], &parsed_values[6]);
        }
        if (valid) {
          values = EnergyHistoryValues{parsed_values[0], parsed_values[1], parsed_values[2], parsed_values[3],
                                       parsed_values[4], parsed_values[5], parsed_values[6]};
          valid = record_has_values_(values);
        }
      }
      costs::HourCostExtension extension{};
      if (includes_costs) {
        for (unsigned hour = 0; hour < 24 && valid; ++hour) {
          const auto offset = energy_fields + 3 * hour;
          int64_t power, gas;
          uint32_t flags;
          valid = parse_cost(fields[offset], &power) && power >= INT32_MIN && power <= INT32_MAX &&
                  parse_cost(fields[offset + 1], &gas) && gas >= INT32_MIN && gas <= INT32_MAX &&
                  parse_import_uint32_(fields[offset + 2], &flags) && flags <= costs::ALL_FLAGS &&
                  (!power || (flags & costs::ELECTRICITY_SEEN)) && (!gas || (flags & costs::GAS_SEEN)) &&
                  (!flags || (hour_mask & (1U << hour)));
          if (valid)
            extension.hours[hour] = {static_cast<int32_t>(power), static_cast<int32_t>(gas),
                                     static_cast<uint8_t>(flags)};
        }
      }
      if (!valid) {
        ++invalid;
        continue;
      }

      const HourStateLock lock(this->hour_state_mutex_);
      if (!lock) {
        return BUSY;
      }
      if (this->archive_clear_generation_ != clear_generation) {
        return CLEARED;
      }
      if (!this->is_hour_partition_ready_()) {
        ++skipped;
        continue;
      }
      if (preserve && !this->hour_archive_index_complete_ && !this->scan_hour_archive_()) return UNCONFIRMED;
      const auto& live_hours = this->state_()->hour_records;
      const bool live_hours_exist =
          preserve && std::any_of(std::begin(live_hours), std::end(live_hours),
                                  [date_key](const auto& hour) { return hour.valid && hour.date_key == date_key; });
      if (date_bitmap_get_(this->state_()->stored_hour_day_bitmap, date_key) || live_hours_exist) {
        ++duplicates;
        continue;
      }
      if (preserve) {
        const auto target = this->inspect_import_target_(this->next_hour_flash_sequence_, this->hour_flash_slot_count_,
                                                         HOUR_FLASH_BASE_OFFSET, HOUR_FLASH_SLOT_SIZE);
        if (target == ImportTarget::READ_ERROR) return UNCONFIRMED;
        if (target == ImportTarget::OCCUPIED) {
          ++skipped;
          continue;
        }
      }

      if (this->write_hour_day_import_record_locked_(date_key, hour_mask, this->state_()->hour_import_values, false,
                                                     preserve, includes_costs ? &extension : nullptr)) {
        ++hour_written;
      } else if (preserve) {
        return UNCONFIRMED;
      } else {
        ++skipped;
      }
      continue;
    }

    ++unsupported;
  }

  if (written > 0U || hour_written > 0U) {
    const HourStateLock lock(this->hour_state_mutex_);
    if (!lock) {
      return BUSY;
    }
    if (this->archive_clear_generation_ != clear_generation) {
      return CLEARED;
    }
    const bool days_confirmed = written == 0U || this->scan_archive_();
    const bool hours_confirmed = hour_written == 0U || this->scan_hour_archive_();
    if (preserve && (!days_confirmed || !hours_confirmed)) return UNCONFIRMED;
  }

  char response[192];
  std::snprintf(response, sizeof(response),
                "{\"ok\":true,\"written\":%u,\"hour_written\":%u,\"duplicates\":%u,\"skipped\":%u,\"invalid\":%u,"
                "\"unsupported\":%u}",
                static_cast<unsigned>(written), static_cast<unsigned>(hour_written), static_cast<unsigned>(duplicates),
                static_cast<unsigned>(skipped), static_cast<unsigned>(invalid), static_cast<unsigned>(unsupported));
  return response;
}

bool OpenQuattEnergyHistory::write_export_record_(ChunkedTextWriter* writer, uint32_t date_key, int16_t hour,
                                                  const EnergyHistoryValues& values, bool* first,
                                                  const costs::DayCosts* day_costs, costs::StoredHour hour_cost) const {
  if (writer == nullptr || first == nullptr || !date_key_valid_(date_key) || !record_has_values_(values)) {
    return false;
  }
  if (!*first && !writer->printf(",\n")) {
    return false;
  }
  *first = false;

  const std::string date = format_date_key_iso_(date_key);
  if (!writer->printf("    {\"date\":\"%s\"", date.c_str())) {
    return false;
  }
  if (hour >= 0 && !writer->printf(",\"hour\":%u", static_cast<unsigned>(hour))) {
    return false;
  }
  if (hour >= 0 && hour_cost.flags &&
      !writer->printf(",\"hour_cost_v1\":[%d,%d,%u]", static_cast<int>(hour_cost.electricity),
                      static_cast<int>(hour_cost.gas), static_cast<unsigned>(hour_cost.flags)))
    return false;
  if (day_costs != nullptr &&
      !writer->printf(",\"cost_v1\":[\"%lld\",\"%lld\",%u,%u,%u,%u,%u]",
                      static_cast<long long>(day_costs->electricity_pico), static_cast<long long>(day_costs->gas_pico),
                      static_cast<unsigned>(day_costs->unpriced_electricity),
                      static_cast<unsigned>(day_costs->unpriced_gas), static_cast<unsigned>(day_costs->electric_aux),
                      static_cast<unsigned>(day_costs->gas), static_cast<unsigned>(day_costs->flags)))
    return false;
  return write_export_wh_field_(writer, "energy_hp_electric", values.electrical_input_wh) &&
         write_export_wh_field_(writer, "energy_hp_heat", values.heatpump_heat_output_wh) &&
         write_export_wh_field_(writer, "energy_hp_cooling", values.heatpump_cooling_output_wh) &&
         write_export_wh_field_(writer, "energy_boiler_heat", values.boiler_heat_output_wh) &&
         write_export_wh_field_(writer, "heating_input_wh", values.heating_input_wh) &&
         write_export_wh_field_(writer, "cooling_input_wh", values.cooling_input_wh) &&
         (day_costs == nullptr ||
          write_export_wh_field_(writer, "system_heat_output_wh", values.system_heat_output_wh)) &&
         writer->printf("}");
}

void OpenQuattEnergyHistory::clear_export_hour_marks_() {
  if (!this->runtime_storage_ready()) {
    return;
  }
  std::memset(this->state_()->export_hour_date_keys, 0, sizeof(this->state_()->export_hour_date_keys));
  std::memset(this->state_()->export_hour_masks, 0, sizeof(this->state_()->export_hour_masks));
}

bool OpenQuattEnergyHistory::export_hour_marked_(uint32_t date_key, uint8_t hour) const {
  if (!this->runtime_storage_ready() || !date_key_valid_(date_key) || hour > 23U) {
    return false;
  }

  const uint32_t bit = 1UL << hour;
  for (size_t index = 0; index < EXPORT_HOUR_DATE_COUNT; ++index) {
    const uint32_t stored_date_key = this->state_()->export_hour_date_keys[index];
    if (stored_date_key == 0U) {
      return false;
    }
    if (stored_date_key == date_key) {
      return (this->state_()->export_hour_masks[index] & bit) != 0U;
    }
  }
  return false;
}

bool OpenQuattEnergyHistory::mark_export_hour_(uint32_t date_key, uint8_t hour) {
  if (!this->runtime_storage_ready() || !date_key_valid_(date_key) || hour > 23U) {
    return false;
  }

  const uint32_t bit = 1UL << hour;
  for (size_t index = 0; index < EXPORT_HOUR_DATE_COUNT; ++index) {
    if (this->state_()->export_hour_date_keys[index] == date_key) {
      this->state_()->export_hour_masks[index] |= bit;
      return true;
    }
    if (this->state_()->export_hour_date_keys[index] == 0U) {
      this->state_()->export_hour_date_keys[index] = date_key;
      this->state_()->export_hour_masks[index] = bit;
      return true;
    }
  }
  return false;
}

void OpenQuattEnergyHistory::write_history_export(httpd_req_t* req) {
  if (req == nullptr || !this->runtime_storage_ready()) {
    return;
  }

  uint32_t from_date_key = read_query_date_key(req, "from");
  uint32_t to_date_key = read_query_date_key(req, "to");
  if (from_date_key != 0U && to_date_key != 0U && from_date_key > to_date_key) {
    std::swap(from_date_key, to_date_key);
  }

  const EnergyHistoryExportMode mode = read_export_mode(req);
  const bool include_days = export_mode_includes_days(mode);
  const bool include_hours = export_mode_includes_hours(mode);
  ChunkedTextWriter writer(req);
  if (!writer.begin_response("application/json; charset=utf-8", true)) {
    return;
  }

  if (!writer.printf("{\n") || !writer.printf("  \"schema\":\"openquatt.quatt_insights_daily.v1\",\n") ||
      !writer.printf("  \"source\":\"openquatt.energy_history_export.v1\",\n")) {
    ESP_LOGW(TAG, "Failed to start energy history export response");
    return;
  }

  if (this->time_is_valid_()) {
    const std::string exported_at = this->clock_->now().strftime("%Y-%m-%dT%H:%M:%S");
    if (!exported_at.empty() && !writer.printf("  \"exported_at\":\"%s\",\n", exported_at.c_str())) {
      ESP_LOGW(TAG, "Failed to write energy history export metadata");
      return;
    }
  }

  if (!writer.printf("  \"query\":{\"source\":\"openquatt\",\"export_mode\":\"%s\"},\n", export_mode_id(mode)) ||
      !writer.printf("  \"days\":[\n")) {
    ESP_LOGW(TAG, "Failed to write energy history export query");
    return;
  }

  bool first_day = true;
  std::memset(this->state_()->export_date_bitmap, 0, sizeof(this->state_()->export_date_bitmap));
  if (include_days) {
    EnergyHistoryValues live_values{};
    costs::DayCosts live_costs{};
    bool export_live_costs = false;
    uint32_t live_date = 0U;
    {
      const HourStateLock lock(this->hour_state_mutex_);
      if (lock && this->has_current_day_) {
        live_date = this->active_date_key_;
        live_values = this->current_values_;
        live_costs = this->current_costs_;
        export_live_costs = this->current_costs_tracked_;
      }
    }
    if (live_date != 0U && record_has_values_(live_values) &&
        date_key_in_range_(live_date, from_date_key, to_date_key)) {
      if (!this->write_export_record_(&writer, live_date, -1, live_values, &first_day,
                                      export_live_costs ? &live_costs : nullptr)) {
        ESP_LOGW(TAG, "Failed to write current energy export day record");
        return;
      }
      date_bitmap_set_(this->state_()->export_date_bitmap, live_date);
    }

    if (this->flash_slot_count_ > 0U) {
      const uint32_t slot_count = static_cast<uint32_t>(this->flash_slot_count_);
      const uint32_t start_sequence = this->next_sequence_ > slot_count ? this->next_sequence_ - slot_count : 0U;
      for (uint32_t sequence = this->next_sequence_; sequence > start_sequence; --sequence) {
        const uint32_t record_sequence = sequence - 1U;
        const uint32_t slot_index = record_sequence % slot_count;
        EnergyHistoryRecord record{};
        if (!this->read_record_(slot_index, &record)) {
          ESP_LOGW(TAG, "Failed to read energy history export day record");
          writer.abort();
          return;
        }
        if (!this->record_valid_(record) || record.sequence != record_sequence ||
            !date_key_in_range_(record.date_key, from_date_key, to_date_key)) {
          continue;
        }
        if (date_bitmap_get_(this->state_()->export_date_bitmap, record.date_key)) {
          continue;
        }
        date_bitmap_set_(this->state_()->export_date_bitmap, record.date_key);
        costs::CostRecord packed_cost;
        const bool exact = this->read_cost_record_(record, &packed_cost);
        EnergyHistoryRecord prior_energy{};
        const bool has_cost = exact || this->find_day_costs_(record.date_key, &prior_energy, &packed_cost);
        auto day_costs = has_cost ? costs::unpack(packed_cost) : costs::DayCosts{};
        if (has_cost && !exact) {
          // A legacy writer may have appended a newer energy-only snapshot.
          // Preserve known costs, but don't infer a tariff or fuel from it.
          day_costs.flags |= costs::ELECTRICITY_GAP;
          if (record.values.boiler_heat_output_wh != prior_energy.values.boiler_heat_output_wh) {
            day_costs.flags |= costs::GAS_GAP;
          }
          const uint32_t delta = delta_wh_(record.values.electrical_input_wh, prior_energy.values.electrical_input_wh);
          if (delta < costs::UNKNOWN_QUANTITY / 1000U) day_costs.add(delta * 1000U, costs::PriceSpan{0, 0, 1});
        }
        if (!this->write_export_record_(&writer, record.date_key, -1, record.values, &first_day,
                                        has_cost ? &day_costs : nullptr)) {
          ESP_LOGW(TAG, "Failed to write energy history export day record");
          return;
        }
      }
    }
  }

  if (!writer.printf("\n  ],\n") || !writer.printf("  \"hourly\":[\n")) {
    ESP_LOGW(TAG, "Failed to write energy history export separator");
    return;
  }

  bool first_hour = true;
  if (include_hours) {
    this->clear_export_hour_marks_();

    const uint32_t live_slot_count = static_cast<uint32_t>(HOURLY_SLOT_COUNT);
    const uint32_t live_start_sequence =
        this->next_hour_sequence_ > live_slot_count ? this->next_hour_sequence_ - live_slot_count : 0U;
    for (uint32_t sequence = live_start_sequence; sequence < this->next_hour_sequence_; ++sequence) {
      const auto record = this->copy_live_hour_record_(sequence % live_slot_count);
      if (!record.valid || !record_has_values_(record.values) || record.sequence != sequence ||
          !date_key_in_range_(record.date_key, from_date_key, to_date_key) ||
          this->export_hour_marked_(record.date_key, record.hour)) {
        continue;
      }
      if (!this->write_export_record_(&writer, record.date_key, record.hour, record.values, &first_hour, nullptr,
                                      costs::StoredHour::pack(record.booking))) {
        ESP_LOGW(TAG, "Failed to write live energy hour export record");
        return;
      }
      this->mark_export_hour_(record.date_key, record.hour);
    }

    if (this->hour_flash_slot_count_ > 0U) {
      const uint32_t slot_count = static_cast<uint32_t>(this->hour_flash_slot_count_);
      const uint32_t start_sequence =
          this->next_hour_flash_sequence_ > slot_count ? this->next_hour_flash_sequence_ - slot_count : 0U;
      for (uint32_t sequence = this->next_hour_flash_sequence_; sequence > start_sequence; --sequence) {
        const uint32_t record_sequence = sequence - 1U;
        const uint32_t slot_index = record_sequence % slot_count;
        const auto& record = this->state_()->http_hour_record;
        if (!this->read_http_hour_day_record_(slot_index)) {
          ESP_LOGW(TAG, "Failed to read energy history export hour record");
          writer.abort();
          return;
        }
        if (!this->hour_day_record_valid_(record) || record.sequence != record_sequence ||
            !date_key_in_range_(record.date_key, from_date_key, to_date_key)) {
          continue;
        }
        const bool has_costs = record.costs.valid(record.crc32);
        for (uint8_t hour = 0; hour < 24U; ++hour) {
          if ((record.hour_mask & (1UL << hour)) == 0U || !record_has_values_(record.hours[hour])) {
            continue;
          }
          if (this->export_hour_marked_(record.date_key, hour)) {
            continue;
          }
          if (!this->write_export_record_(&writer, record.date_key, hour, record.hours[hour], &first_hour, nullptr,
                                          has_costs ? record.costs.hours[hour] : costs::StoredHour{})) {
            ESP_LOGW(TAG, "Failed to write persisted energy hour export record");
            return;
          }
          this->mark_export_hour_(record.date_key, hour);
        }
      }
    }
  }

  if (!writer.printf("\n  ]\n") || !writer.printf("}\n") || !writer.finish()) {
    ESP_LOGW(TAG, "Failed to finish energy history export response");
  }
}

bool OpenQuattEnergyHistory::write_cost_line_(ChunkedTextWriter& writer, uint32_t sequence, uint32_t date_key,
                                              const costs::DayCosts& day) const {
  return writer.printf("@cost|%u|%u|%lld|%lld|%u|%u|%u|%u|%u\n", static_cast<unsigned>(sequence),
                       static_cast<unsigned>(date_key), static_cast<long long>(day.electricity_pico),
                       static_cast<long long>(day.gas_pico), static_cast<unsigned>(day.unpriced_electricity),
                       static_cast<unsigned>(day.unpriced_gas), static_cast<unsigned>(day.electric_aux),
                       static_cast<unsigned>(day.gas), static_cast<unsigned>(day.flags));
}

#ifdef USE_OPENQUATT_WEATHER
void OpenQuattEnergyHistory::write_tariff_forecast(httpd_req_t* req) {
  using namespace costs::energyzero;
  openquatt_common::PsramBuffer<costs::TariffPeriod> snapshot;
  if (!snapshot.allocate_external(MAX_QUARTERS + MAX_GAS_PERIODS)) {
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_sendstr(req, "tariff_snapshot_unavailable");
    return;
  }
  auto* const electricity = snapshot.data();
  auto* const gas = electricity + MAX_QUARTERS;
  const auto counts = this->state_()->dynamic_tariffs.copy_forecast(electricity, gas);
  ChunkedTextWriter writer(req);
  if (!writer.begin_response("application/json", false, true)) return;
  if (!writer.printf("{\"dynamicElectricity\":%s,\"dynamicGas\":%s", counts.dynamic_electricity ? "true" : "false",
                     counts.dynamic_gas ? "true" : "false"))
    return;
  const auto series = [&](const char* key, const costs::TariffPeriod* values, size_t count) {
    if (!writer.printf(",\"%s\":[", key)) return false;
    for (size_t i = 0; i < count; ++i) {
      const auto& item = values[i];
      if (!writer.printf("%s[%u,%u,%d]", i == 0 ? "" : ",", static_cast<unsigned>(item.starts_at),
                         static_cast<unsigned>(item.ends_at), static_cast<int>(item.price)))
        return false;
    }
    return writer.printf("]");
  };
  if (series("electricity", electricity, counts.electricity) && series("gas", gas, counts.gas) && writer.printf("}")) {
    writer.finish();
  }
}
#endif

void OpenQuattEnergyHistory::write_fixed_cost_preview_(httpd_req_t* req) {
  const auto respond = [req](const char* json) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, json);
  };
  constexpr auto unavailable = R"({"status":"unavailable"})";
  char rate_text[16]{};
  if (!read_query_value(req, "preview_rate", rate_text, sizeof(rate_text))) return respond(unavailable);
  char* end = nullptr;
  const auto rate = std::strtol(rate_text, &end, 10);
  if (end == rate_text || *end != '\0' || rate < -costs::MAX_PRICE || rate > costs::MAX_PRICE)
    return respond(unavailable);

  CostPreview preview;
  auto status = this->start_cost_preview_(preview, read_query_date_key(req, "from"), rate);
  // One interactive request reads at most 128 recent slots, releasing the
  // lock between 16-slot batches. No full-ring pass in an HTTP callback.
  for (uint8_t batch = 0; batch < 8U && status == CostPreviewStatus::MORE; ++batch)
    status = this->advance_cost_preview_(preview);
  if (status != CostPreviewStatus::DONE || this->advance_cost_preview_(preview) != CostPreviewStatus::DONE)
    return respond(unavailable);

  if (preview.coverage == CostPreviewCoverage::NO_UNPRICED) return respond(R"({"status":"none"})");
  if (preview.coverage != CostPreviewCoverage::ESTIMATE) return respond(unavailable);
  char booked[32];
  if ((preview.flags & costs::ELECTRICITY_SEEN) != 0U)
    std::snprintf(booked, sizeof(booked), "\"%lld\"", static_cast<long long>(preview.booked_pico));
  else
    std::strcpy(booked, "null");
  char body[160];
  std::snprintf(body, sizeof(body), R"({"status":"estimate","quantity":%u,"booked":%s,"extra":"%lld","gap":%s})",
                static_cast<unsigned>(preview.quantity), booked, static_cast<long long>(preview.additional_pico),
                (preview.flags & costs::ELECTRICITY_GAP) != 0U ? "true" : "false");
  respond(body);
}

void OpenQuattEnergyHistory::write_history(httpd_req_t* req) {
  if (req == nullptr || !this->runtime_storage_ready()) {
    return;
  }
  if (read_query_flag(req, "preview", false)) return this->write_fixed_cost_preview_(req);

  uint32_t from_date_key = read_query_date_key(req, "from");
  uint32_t to_date_key = read_query_date_key(req, "to");
  if (from_date_key != 0U && to_date_key != 0U && from_date_key > to_date_key) {
    std::swap(from_date_key, to_date_key);
  }
  const bool has_query = httpd_req_get_url_query_len(req) > 0U;
  const bool meta_only = read_query_flag(req, "meta", false);
  const bool include_hours = read_query_flag(req, "hours", !has_query);

  ChunkedTextWriter writer(req);
  if (!writer.begin_response("text/plain; charset=utf-8")) {
    return;
  }
  uint32_t hour_count = 0;
  uint32_t clear_generation = 0;
  {
    const HourStateLock lock(this->hour_state_mutex_);
    if (lock) {
      hour_count = this->get_hour_record_count_();
      clear_generation = this->archive_clear_generation_;
    }
  }
  if (!writer.printf("@schema|3\n") || !writer.printf("@enabled|%u\n", this->enabled_() ? 1U : 0U) ||
      !writer.printf("@csrf|%s.%u\n", this->csrf_token_.c_str(), static_cast<unsigned>(clear_generation)) ||
      !writer.printf("@restore_preserve|1\n") ||
      !writer.printf("@now|%llu\n", static_cast<unsigned long long>(this->current_time_ms_())) ||
      !writer.printf("@records|%u\n", static_cast<unsigned>(this->record_count_)) ||
      !writer.printf("@hours|%u|%u\n", static_cast<unsigned>(hour_count),
                     static_cast<unsigned>(HOURLY_RETENTION_DAYS)) ||
      !writer.printf("@range|%u|%u|%u\n", static_cast<unsigned>(from_date_key), static_cast<unsigned>(to_date_key),
                     include_hours ? 1U : 0U) ||
      !writer.printf("@bounds|%u|%u|%u|%u|%u|%u\n", static_cast<unsigned>(this->stored_day_count_),
                     static_cast<unsigned>(this->oldest_date_key_), static_cast<unsigned>(this->newest_date_key_),
                     static_cast<unsigned>(this->hour_flash_stored_day_count_),
                     static_cast<unsigned>(this->hour_flash_oldest_date_key_),
                     static_cast<unsigned>(this->hour_flash_newest_date_key_)) ||
      !writer.printf("@day_retention|%u|%u|%u|%u\n", this->is_partition_ready_() ? 1U : 0U,
                     static_cast<unsigned>(this->flash_total_bytes_ / 1024U),
                     static_cast<unsigned>(this->next_sequence_),
                     static_cast<unsigned>(this->last_write_timestamp_s_)) ||
      !writer.printf(
          "@hour_retention|%u|%u|%u|%u|%u|%u|%u\n", static_cast<unsigned>(this->hour_flash_requested_retention_days_),
          static_cast<unsigned>(this->hour_flash_slot_count_), this->is_hour_partition_ready_() ? 1U : 0U,
          static_cast<unsigned>(this->hour_flash_record_count_), static_cast<unsigned>(this->next_hour_flash_sequence_),
          static_cast<unsigned>(this->hour_flash_total_bytes_ / 1024U),
          static_cast<unsigned>(this->hour_flash_last_write_timestamp_s_))) {
    ESP_LOGW(TAG, "Failed to start energy history response");
    return;
  }

  if (!meta_only && this->flash_slot_count_ > 0U) {
    const uint32_t slot_count = static_cast<uint32_t>(this->flash_slot_count_);
    const uint32_t start_sequence = this->next_sequence_ > slot_count ? this->next_sequence_ - slot_count : 0U;
    for (uint32_t sequence = start_sequence; sequence < this->next_sequence_; ++sequence) {
      const uint32_t slot_index = sequence % slot_count;
      EnergyHistoryRecord record{};
      if (!this->read_record_(slot_index, &record) || !this->record_valid_(record) || record.sequence != sequence ||
          !date_key_in_range_(record.date_key, from_date_key, to_date_key)) {
        continue;
      }
      if (!writer.printf(
              "%u|%u|%u|%d|%d|%d|%d|%d|%d|%d\n", static_cast<unsigned>(record.sequence),
              static_cast<unsigned>(record.date_key), static_cast<unsigned>(record.flags),
              printable_wh_(record.values.electrical_input_wh), printable_wh_(record.values.heating_input_wh),
              printable_wh_(record.values.cooling_input_wh), printable_wh_(record.values.heatpump_heat_output_wh),
              printable_wh_(record.values.heatpump_cooling_output_wh),
              printable_wh_(record.values.boiler_heat_output_wh), printable_wh_(record.values.system_heat_output_wh))) {
        ESP_LOGW(TAG, "Failed to write energy history response");
        return;
      }
      costs::CostRecord cost;
      if (this->read_cost_record_(record, &cost) &&
          !this->write_cost_line_(writer, record.sequence, record.date_key, costs::unpack(cost))) {
        return;
      }
    }
  }

  costs::DayCosts live_costs;
  uint32_t live_cost_date = 0;
  {
    const HourStateLock lock(this->hour_state_mutex_);
    if (lock && this->has_current_day_ && this->current_costs_tracked_) {
      live_cost_date = this->active_date_key_;
      live_costs = this->current_costs_;
    }
  }
  if (!meta_only && live_cost_date != 0U && date_key_in_range_(live_cost_date, from_date_key, to_date_key) &&
      !this->write_cost_line_(writer, UINT32_MAX, live_cost_date, live_costs)) {
    return;
  }
  if (this->has_current_day_ && record_has_values_(this->current_values_) &&
      date_key_in_range_(this->active_date_key_, from_date_key, to_date_key)) {
    writer.printf("@current|%u|%d|%d|%d|%d|%d|%d|%d\n", static_cast<unsigned>(this->active_date_key_),
                  printable_wh_(this->current_values_.electrical_input_wh),
                  printable_wh_(this->current_values_.heating_input_wh),
                  printable_wh_(this->current_values_.cooling_input_wh),
                  printable_wh_(this->current_values_.heatpump_heat_output_wh),
                  printable_wh_(this->current_values_.heatpump_cooling_output_wh),
                  printable_wh_(this->current_values_.boiler_heat_output_wh),
                  printable_wh_(this->current_values_.system_heat_output_wh));
  }

  if (include_hours && !meta_only) {
    for (uint32_t slot_index = 0; slot_index < this->hour_flash_slot_count_; ++slot_index) {
      const auto& record = this->state_()->http_hour_record;
      if (!this->read_http_hour_day_record_(slot_index) || !this->hour_day_record_valid_(record) ||
          !date_key_in_range_(record.date_key, from_date_key, to_date_key)) {
        continue;
      }
      const bool has_costs = record.costs.valid(record.crc32);
      const uint32_t recovered_mask = recovered_hour_mask_(record);
      for (uint8_t hour = 0; hour < 24U; ++hour) {
        if ((record.hour_mask & (1UL << hour)) == 0U || !record_has_values_(record.hours[hour])) {
          continue;
        }
        const auto cost = has_costs ? record.costs.hours[hour] : costs::StoredHour{};
        if (!writer.printf("@hour|%u|%u|%u|%d|%d|%d|%d|%d|%d|%d|%u|%d|%d|%u\n", static_cast<unsigned>(record.sequence),
                           static_cast<unsigned>(record.date_key), static_cast<unsigned>(hour),
                           printable_wh_(record.hours[hour].electrical_input_wh),
                           printable_wh_(record.hours[hour].heating_input_wh),
                           printable_wh_(record.hours[hour].cooling_input_wh),
                           printable_wh_(record.hours[hour].heatpump_heat_output_wh),
                           printable_wh_(record.hours[hour].heatpump_cooling_output_wh),
                           printable_wh_(record.hours[hour].boiler_heat_output_wh),
                           printable_wh_(record.hours[hour].system_heat_output_wh),
                           (recovered_mask & (1UL << hour)) != 0U ? 1U : 0U, static_cast<int>(cost.electricity),
                           static_cast<int>(cost.gas), static_cast<unsigned>(cost.flags))) {
          ESP_LOGW(TAG, "Failed to write energy persisted hour history response");
          return;
        }
      }
    }

    for (size_t slot_index = 0; slot_index < HOURLY_SLOT_COUNT; ++slot_index) {
      const auto record = this->copy_live_hour_record_(slot_index);
      if (!record.valid || !record_has_values_(record.values) ||
          !date_key_in_range_(record.date_key, from_date_key, to_date_key)) {
        continue;
      }
      const auto cost = costs::StoredHour::pack(record.booking);
      if (!writer.printf("@hour|%u|%u|%u|%d|%d|%d|%d|%d|%d|%d|%u|%d|%d|%u\n",
                         static_cast<unsigned>(0x80000000UL + record.sequence), static_cast<unsigned>(record.date_key),
                         static_cast<unsigned>(record.hour), printable_wh_(record.values.electrical_input_wh),
                         printable_wh_(record.values.heating_input_wh), printable_wh_(record.values.cooling_input_wh),
                         printable_wh_(record.values.heatpump_heat_output_wh),
                         printable_wh_(record.values.heatpump_cooling_output_wh),
                         printable_wh_(record.values.boiler_heat_output_wh),
                         printable_wh_(record.values.system_heat_output_wh), record.includes_recovered_energy ? 1U : 0U,
                         static_cast<int>(cost.electricity), static_cast<int>(cost.gas),
                         static_cast<unsigned>(cost.flags))) {
        ESP_LOGW(TAG, "Failed to write energy hour history response");
        return;
      }
    }
  }

  if (!writer.finish()) {
    ESP_LOGW(TAG, "Failed to terminate energy history response");
  }
}

std::string OpenQuattEnergyHistory::get_available_label() const {
  if (!this->is_partition_ready_()) {
    return "Niet beschikbaar";
  }
  if (this->stored_day_count_ == 0) {
    return "Geen data";
  }
  char buffer[48];
  std::snprintf(buffer, sizeof(buffer), "%u %s", static_cast<unsigned>(this->stored_day_count_),
                this->stored_day_count_ == 1U ? "dag" : "dagen");
  return buffer;
}

std::string OpenQuattEnergyHistory::get_oldest_day_label() const { return format_date_key_(this->oldest_date_key_); }

std::string OpenQuattEnergyHistory::get_newest_day_label() const { return format_date_key_(this->newest_date_key_); }

std::string OpenQuattEnergyHistory::get_last_write_label() const {
  if (this->last_write_timestamp_s_ == 0) {
    return "Geen data";
  }
  if (!this->time_is_valid_()) {
    return "Onbekend";
  }
  auto formatted =
      ESPTime::from_epoch_local(static_cast<time_t>(this->last_write_timestamp_s_)).strftime("%d-%m %H:%M");
  return formatted.empty() ? "Onbekend" : formatted;
}

float OpenQuattEnergyHistory::get_storage_kib() const { return static_cast<float>(this->flash_total_bytes_) / 1024.0f; }

uint32_t OpenQuattEnergyHistory::get_write_count() const { return this->next_sequence_; }

}  // namespace openquatt_energy_history
}  // namespace esphome
