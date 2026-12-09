#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include <esp_http_server.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/ota/ota_backend.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"
#include "lwip/ip_addr.h"
#include "OpenQuattCloudPolicy.h"
#include "PsramBuffer.h"

struct esp_tls;

namespace esphome::openquatt_web_auth {
class OpenQuattWebAuth;
}

namespace esphome::openquatt_cloud {

// Optional link to OpenQuatt Cloud. Off by default. This step registers the controller,
// fetches pairing codes for the app and removes the registration again; the MQTT connection
// follows later (docs/development/cloud.md).
//
// Ownership:
// - Main loop: the active record, the state machine and job dispatch. It publishes a copy of
//   the state under lock_.
// - HTTPD task: reads the published state and leaves requests in the locked inbox. It never
//   touches NVS or TLS and never sees the secret.
// - Worker task: while a job is REQUESTED it owns the job fields (NVS, DNS, TLS, the HTTP
//   exchange) and releases the HTTPS slot.
// The component never writes control state.
class OpenQuattCloud : public Component, public ota::OTAGlobalStateListener {
 public:
  enum class State : uint8_t { OFF, REGISTERING, REGISTERED, UNREGISTERING };
  enum class PairResult : uint8_t { READY, PENDING, NOT_REGISTERED, FAILED, UNAVAILABLE };

  void set_web_auth(openquatt_web_auth::OpenQuattWebAuth* value) { web_auth_ = value; }
  void set_clock(time::RealTimeClock* value) { clock_ = value; }
  // Runtime polling pause (OTA and service holds): no new cloud work, abort a request.
  void set_pause_sensor(binary_sensor::BinarySensor* value) { pause_ = value; }
  void set_host(const char* value) { host_ = value; }
  void set_firmware_version(const char* value) { firmware_version_ = value; }
  void set_hardware_profile(const char* value) { hardware_profile_ = value; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void on_ota_global_state(ota::OTAState state, float, uint8_t, ota::OTAComponent*) override;

  // HTTPD-task interface. Each call must hold the HTTP scratch lease.
  bool available() const { return storage_ && lock_ != nullptr; }
  bool authenticated(AsyncWebServerRequest* request) const;
  bool auth_enabled() const;
  std::string csrf_token() const;
  bool begin_http() { return !http_busy_.exchange(true, std::memory_order_acquire); }
  void end_http() { http_busy_.store(false, std::memory_order_release); }
  bool write_status(httpd_req_t* req, bool host_allowed);
  void request_enabled(bool enabled);
  // Returns the current code, or asks the worker for one. `fresh` replaces a valid code.
  PairResult request_pair_code(bool fresh, char* code, size_t size, uint32_t& remaining_s, const char*& error);

 protected:
  static constexpr const char* kNvsNamespace = "oq_cloud";
  static constexpr const char* kNvsKey = "record";
  static constexpr size_t kRequestMax = 1024;
  static constexpr size_t kResponseMax = 2048;
  static constexpr size_t kStatusJsonMax = 512;

  enum class Phase : uint8_t { IDLE, REQUESTED, READY };
  enum class Job : uint8_t { REGISTER, PAIR_CODE, UNREGISTER };

  struct Storage {
    policy::Record active;              // Main loop only.
    policy::Record job_record;          // Worker-owned while REQUESTED; wiped afterwards.
    policy::Registration registration;  // Worker scratch.
    char job_code[12];                  // Worker result: a pairing code.
    char request[kRequestMax];          // Worker scratch; may hold credentials, wiped after use.
    char response[kResponseMax];        // Worker scratch; may hold the secret, wiped after use.
    char tls_chunk[512];                // Worker scratch.
    char status_json[kStatusJsonMax];   // HTTPD scratch under the HTTP lease.
    Job job;
    bool result_ok;
    const char* error;
    int http_status;
    bool remote_removed;  // UNREGISTER: the cloud confirmed the removal.
    uint32_t duration_ms;
    uint32_t stack_free;
    uint32_t internal_largest_low;
    uint64_t request_ms;
  };
  static_assert(sizeof(Storage) <= 6U * 1024U, "cloud data must fit its strict PSRAM budget");

  // Published under lock_ for the HTTPD task.
  struct Published {
    State state{State::OFF};
    const char* error{"none"};
    bool registered{false};
    char code[12]{};
    uint32_t code_issued_ms{0};
    bool pair_pending{false};
    const char* pair_error{nullptr};  // Set by a failed code request until the web app reads it.
  };

  // Requests from the HTTPD task, guarded by lock_.
  struct Inbox {
    bool enabled_pending{false};
    bool enabled{false};
    bool pair_requested{false};
  };

  static void worker_entry_(void* argument);
  static void dns_start_(void* argument);
  static void dns_complete_(const char*, const ip_addr_t* address, void* argument);

  void load_record_();
  void set_state_(State state, const char* error);
  bool paused_() const;
  bool clock_valid_() const;
  void update_ota_hold_();
  void dispatch_();
  bool start_job_(Job job);
  void handle_result_();
  static bool acquire_https_slot_();
  static void release_https_slot_();

  // Worker side (OpenQuattCloudTransport.cpp).
  bool register_job_();
  bool pair_code_job_();
  bool unregister_job_();
  bool https_exchange_(size_t request_length, policy::HttpResponse& response);
  bool save_record_(const policy::Record& record);
  bool erase_record_();
  bool tls_write_(::esp_tls* tls, const char* data, size_t length);
  int tls_read_(::esp_tls* tls, char* data, size_t size);
  bool cancelled_() const;
  bool resolve_dns_(const char* hostname, uint32_t& address);
  void sample_transport_memory_();
  bool fail_(const char* error, int http_status = 0);
  void wipe_scratch_();

  openquatt_common::PsramObjectArray<Storage, 1> storage_;
  openquatt_web_auth::OpenQuattWebAuth* web_auth_{nullptr};
  time::RealTimeClock* clock_{nullptr};
  binary_sensor::BinarySensor* pause_{nullptr};
  const char* host_{"cloud.openquatt.nl"};
  const char* firmware_version_{"unknown"};
  const char* hardware_profile_{"unknown"};

  StaticSemaphore_t lock_storage_{};
  SemaphoreHandle_t lock_{nullptr};
  Published published_{};  // Guarded by lock_.
  Inbox inbox_{};          // Guarded by lock_.

  std::atomic<Phase> phase_{Phase::IDLE};
  std::atomic<bool> cancel_{false};
  std::atomic<bool> http_busy_{false};
  std::atomic<bool> ota_hold_{false};
  std::atomic<uint32_t> ota_progress_ms_{0};

  TaskHandle_t worker_{nullptr};
  bool worker_attempted_{false};
  // DNS callbacks target this permanent component, never request-local memory.
  char dns_host_[policy::kHostMax + 1]{};
  std::atomic<bool> dns_done_{false};
  std::atomic<uint32_t> dns_address_{0};
  bool dns_outstanding_{false};  // Worker only.

  // Main-loop state.
  State state_{State::OFF};
  bool record_loaded_{false};  // `active` holds a valid registration.
  bool reregister_after_pair_{false};
  uint32_t last_fresh_ms_{0};
  uint32_t worker_stack_min_{0};
  uint32_t worker_largest_low_{0};
};

// Registers the /openquatt/cloud/* routes (OpenQuattCloudHttp.cpp).
void register_http_handler(OpenQuattCloud* owner);

}  // namespace esphome::openquatt_cloud
