#pragma once

#include <array>
#include <atomic>
#include <cstddef>

#include <esp_http_server.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "PsramBuffer.h"
#include "BackupRequestBody.h"
#include "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h"
#include "esphome/components/web_server/web_server.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"

namespace esphome {
namespace openquatt_house_learning_status {

using openquatt_common::PsramBuffer;

class OpenQuattHouseLearningStatus : public Component {
 public:
  void set_web_server(web_server::WebServer* web_server) { this->web_server_ = web_server; }
  void set_web_auth(openquatt_web_auth::OpenQuattWebAuth* web_auth) { this->web_auth_ = web_auth; }
#ifdef USE_OPENQUATT_MEASUREMENT_ARCHIVE
  void set_archive_handler(AsyncWebHandler* handler) { this->archive_handler_ = handler; }
  AsyncWebHandler* archive_handler() const { return this->archive_handler_; }
#endif

  enum class LineResult : uint8_t { STORED, REFUSED, UNCERTAIN, QUEUED, UNKNOWN };
  using ChangeLine = uint8_t (*)(float, float, float, float, float, bool);
  void set_change_line(ChangeLine change) { this->change_line_ = change; }
  bool request_allows_write(AsyncWebServerRequest* request, bool csrf_in_header = false) const {
    return this->web_auth_ != nullptr && this->web_auth_->request_allows_write(request, csrf_in_header);
  }
  uint32_t queue_line_change(const std::array<float, 5>& values, bool restore);
  LineResult line_result(uint32_t ticket) const;
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override;

  // These publishers copy a complete UTF-8 JSON document into immutable endpoint
  // storage. Call them only from the ESPHome main loop task.
  bool publish_status_json(const char* json, size_t length, size_t shadow_prefix_length = 0U,
                           uint64_t shadow_expires_ms = 0U, uint32_t shadow_generation = 0U,
                           uint32_t context_revision = 0U);
  bool publish_shadow_json(const char* json, size_t length, uint64_t shadow_expires_ms, uint32_t shadow_generation,
                           uint32_t context_revision);
  uint32_t shadow_generation() const { return this->shadow_generation_.load(std::memory_order_acquire); }
  void invalidate_shadow();
  bool publish_export_json(const char* json, size_t length);

  static constexpr size_t BACKUP_LIMIT = 8192;
  static constexpr size_t CLOCK_BACKUP_LIMIT = 2 * BACKUP_LIMIT;
  enum class BackupState : uint8_t { UNKNOWN, QUEUED, STORED, REFUSED, UNCERTAIN };
  struct BackupReport {
    BackupState state = BackupState::UNKNOWN;
    uint16_t written = 0, existing = 0, skipped = 0;
    bool thermal = false;
  };
  enum class BackupSnapshot : uint8_t { UNAVAILABLE, EMPTY, READY };
  enum class RestoreMode : uint8_t { HISTORY, MODEL, CLOCK };
  struct RestoreRequest {
    RestoreMode mode = RestoreMode::HISTORY;
    uint32_t clock_epoch_s = 0;
  };
  bool publish_backup(const uint8_t* bytes, size_t length, bool confirmed_empty = false, bool clock_backup = false);
  BackupSnapshot snapshot_backup(size_t* length, bool clock_backup = false) const;
  uint32_t queue_backup_restore(openquatt_common::BackupRequestBody& body, uint32_t recovery_epoch,
                                uint32_t reset_generation, RestoreRequest request);
  BackupReport backup_report(uint32_t ticket) const;
  bool take_backup_restore(PsramBuffer<uint8_t>& destination, uint32_t& ticket, RestoreRequest& request);
  void finish_backup_restore(uint32_t ticket, const BackupReport& report);
  uint32_t backup_reset_generation() const { return this->backup_reset_generation_.load(); }
  void begin_backup_reset();
  void finish_backup_reset();

  bool request_is_authenticated(AsyncWebServerRequest* request) const {
    return this->web_auth_ != nullptr && this->web_auth_->request_is_authenticated(request);
  }
  bool storage_available() const { return this->storage_available_.load(std::memory_order_acquire); }
  bool try_begin_request() const;
  void end_request() const;
  bool snapshot_status(size_t* length) const;
  bool snapshot_export(size_t* length) const;
  // For other components (the cloud): copy the published status without its heat-demand comparison,
  // or the published export, into `destination` as one JSON document plus NUL. False when nothing is
  // published or it does not fit. Any task; holds the cache lock only for the copy.
  bool copy_status_document(char* destination, size_t capacity, size_t* length) const;
  bool copy_export_document(char* destination, size_t capacity, size_t* length) const;
  void write_snapshot(httpd_req_t* req, size_t length) const;

 protected:
  static constexpr size_t STATUS_BUFFER_SIZE = 5U * 1024U;
  // Retained daily quality; all endpoint copies remain strict PSRAM.
  static constexpr size_t EXPORT_BUFFER_SIZE = 37U * 1024U;
  static constexpr size_t REQUEST_BUFFER_SIZE = EXPORT_BUFFER_SIZE;

  bool publish_json_(PsramBuffer<char>& destination, size_t* stored_length, const char* json, size_t length);
  bool snapshot_json_(const PsramBuffer<char>& source, const size_t* stored_length, size_t* snapshot_length) const;
  bool cache_lock_() const;
  void cache_unlock_() const;

  web_server::WebServer* web_server_{nullptr};
  openquatt_web_auth::OpenQuattWebAuth* web_auth_{nullptr};
#ifdef USE_OPENQUATT_MEASUREMENT_ARCHIVE
  AsyncWebHandler* archive_handler_{nullptr};
#endif
  PsramBuffer<char> status_buffer_{};
  PsramBuffer<char> export_buffer_{};
  mutable PsramBuffer<char> request_buffer_{};
  size_t status_length_{0U};
  size_t shadow_prefix_length_{0U};
  uint64_t shadow_expires_ms_{0U};
  uint32_t status_shadow_generation_{0U};
  uint32_t status_context_revision_{0U};
  std::atomic<uint32_t> shadow_generation_{1U};
  size_t export_length_{0U};
  PsramBuffer<uint8_t> backup_buffer_{};
  PsramBuffer<uint8_t> clock_backup_buffer_{};
  PsramBuffer<uint8_t> backup_pending_{};
  size_t backup_length_{0U};
  uint32_t backup_ticket_{0U}, backup_epoch_{0U};
  int64_t backup_deadline_us_{0};
  BackupReport backup_report_{};
  std::atomic<uint32_t> backup_reset_generation_{0U};
  bool backup_reset_pending_{false}, backup_empty_{false}, backup_clock_{false};
  RestoreRequest backup_restore_request_{};
  StaticSemaphore_t cache_mutex_storage_{};
  StaticSemaphore_t request_mutex_storage_{};
  mutable SemaphoreHandle_t cache_mutex_{nullptr};
  mutable SemaphoreHandle_t request_mutex_{nullptr};
  TaskHandle_t main_loop_task_{nullptr};
  ChangeLine change_line_{nullptr};
  uint32_t line_ticket_{0U};  // Protected by cache_mutex_.
  LineResult line_result_{LineResult::UNKNOWN};
  std::atomic<bool> storage_available_{false};
};

}  // namespace openquatt_house_learning_status
}  // namespace esphome
