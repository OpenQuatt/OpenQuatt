#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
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
#include "HttpsWorker.h"
#include "OpenQuattCloudPolicy.h"
#include "PsramBuffer.h"

struct esp_tls;

namespace esphome::openquatt_web_auth {
class OpenQuattWebAuth;
}

namespace esphome::openquatt_house_learning_status {
class OpenQuattHouseLearningStatus;
}

namespace esphome::openquatt_cloud {

// Optional link to OpenQuatt Cloud. Off by default. It registers the controller, fetches
// pairing codes for the app, checks in over HTTPS with the status and removes the registration
// again (docs/development/cloud.md).
//
// Ownership:
// - Main loop: the active record, the state machine and job dispatch. It publishes a copy of
//   the state under lock_.
// - HTTPD task: reads the published state and leaves requests in the locked inbox. It never
//   touches NVS or TLS and never sees the secret.
// - Worker (the shared HTTPS worker, openquatt_common::HttpsWorker): while a job is REQUESTED it
//   owns the job fields (NVS, DNS, TLS, the HTTP exchange). It alone owns the check-in TLS
//   session, which stays open between check-ins.
// - Learning upload: the main loop fills learning_body_ before a LEARNING job; the worker only reads it
//   while the job is REQUESTED.
// - HTTPS slot: a TLS connection of this component only exists while it holds the shared slot
//   (slot_owned_). The main loop takes the slot for a job unless the session already holds it,
//   so a job never waits for it on the shared worker; the worker releases it once no connection
//   is left. An idle session closes, releasing the slot, on OTA, pause or shutdown (cancel_), when
//   someone else wants the slot, or after a quiet period. slot_gate_ keeps that close apart from
//   the main loop between its look at slot_owned_ and the job it starts.
// The component never writes control state.
class OpenQuattCloud : public Component,
                       public ota::OTAGlobalStateListener,
                       public openquatt_common::HttpsWorkerClient {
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
  // Fills the status for every check-in; false sends the check-in without it. Main loop.
  void set_state_provider(std::function<bool(policy::StateSnapshot&)> value) { state_provider_ = std::move(value); }
  // Fills the hours and power of a history window; false when the energy history is busy. Main loop.
  void set_history_provider(std::function<bool(policy::HistorySnapshot&)> value) {
    history_provider_ = std::move(value);
  }
  // Fills the current incidents; false while they are unknown. Main loop, once a second.
  void set_incidents_provider(std::function<bool(policy::IncidentList&)> value) {
    incidents_provider_ = std::move(value);
  }
  // The house learning whose status and export go to the cloud, and the provider of the switch, the
  // configured house line and the fingerprint. Both or neither. Main loop.
  void set_learning_source(openquatt_house_learning_status::OpenQuattHouseLearningStatus* value) {
    learning_source_ = value;
  }
  void set_learning_provider(std::function<bool(policy::LearningSnapshot&)> value) {
    learning_provider_ = std::move(value);
  }
  // Carries out a command for a Chill; nullptr when applied, else the reason why not. Main loop, and
  // only while remote control is on.
  void set_chill_command_handler(std::function<const char*(const policy::ChillCommand&)> value) {
    chill_command_handler_ = std::move(value);
  }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  bool teardown() override;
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
  // The local switch for commands from the cloud; false while the controller has no registration.
  bool request_remote_control(bool allowed);
  // Returns the current code, or asks the worker for one. `fresh` replaces a valid code.
  PairResult request_pair_code(bool fresh, char* code, size_t size, uint32_t& remaining_s, const char*& error);
  // Telemetry: cloud is enabled and registered (persists after restart). Main loop only.
  bool is_enabled() const { return record_loaded_; }

 protected:
  static constexpr const char* kNvsNamespace = "oq_cloud";
  static constexpr const char* kNvsKey = "record";
  static constexpr size_t kRequestMax = 1024;
  static constexpr size_t kResponseMax = 4096;
  static constexpr size_t kBodyMax = policy::kCheckInBodyMax;
  static constexpr size_t kStatusJsonMax = 512;

  enum class Phase : uint8_t { IDLE, REQUESTED, READY };
  enum class Job : uint8_t { REGISTER, PAIR_CODE, UNREGISTER, CHECK_IN, LEARNING };

  struct Storage {
    policy::Record active;                 // Main loop only.
    policy::Record job_record;             // Worker-owned while REQUESTED; wiped afterwards.
    policy::Registration registration;     // Worker scratch.
    char job_code[12];                     // Worker result: a pairing code.
    char request[kRequestMax];             // Worker scratch; may hold credentials, wiped after use.
    char response[kResponseMax];           // Worker scratch; may hold the secret, wiped after use.
    char tls_chunk[512];                   // Worker scratch.
    char status_json[kStatusJsonMax];      // HTTPD scratch under the HTTP lease.
    char body[kBodyMax];                   // CHECK_IN: written by the main loop before the job.
    policy::HistorySnapshot history;       // Main-loop scratch for a history answer.
    policy::StateSnapshot snapshot;        // Main-loop scratch for the status of a check-in.
    policy::CheckInReply reply;            // CHECK_IN result; the worker wipes a new secret itself.
    policy::Record rotated;                // Worker scratch for a new secret; wiped after use.
    policy::IncidentList incidents;        // Main loop: the current incidents at the last sample.
    policy::IncidentList incidents_next;   // Main-loop scratch for a new sample.
    policy::IncidentQueue incident_queue;  // Main loop: changes waiting for a check-in.
    policy::CommandResults results;        // Main loop: command results waiting for a check-in.
    Job job;
    bool result_ok;
    const char* error;
    int http_status;
    bool remote_removed;  // UNREGISTER: the cloud confirmed the removal.
    bool secret_rotated;  // CHECK_IN: job_record holds the new secret, already in NVS.
    uint32_t duration_ms;
    uint32_t stack_free;
    uint32_t internal_largest_low;
    uint64_t request_ms;
  };
  // 24 KB since the status carries the Chills (an 8 KB body); PSRAM only, allocated fail-closed.
  static_assert(sizeof(Storage) <= 24U * 1024U, "cloud data must fit its strict PSRAM budget");

  // Published under lock_ for the HTTPD task.
  struct Published {
    State state{State::OFF};
    const char* error{"none"};
    bool registered{false};
    char code[12]{};
    uint32_t code_issued_ms{0};
    bool pair_pending{false};
    const char* pair_error{nullptr};  // Set by a failed code request until the web app reads it.
    bool connected{false};            // The last check-in reached the cloud, recently.
    bool remote_control{false};       // The stored switch for commands from the cloud.
    uint32_t worker_stack_min{0};     // Lowest free stack of the shared worker after a job (B).
    uint32_t internal_block_min{0};   // Smallest largest internal free block during a job (B).
  };

  // Requests from the HTTPD task, guarded by lock_.
  struct Inbox {
    bool enabled_pending{false};
    bool enabled{false};
    bool pair_requested{false};
    bool remote_pending{false};
    bool remote_control{false};
  };

  void https_worker_service() override;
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
  void handle_check_in_result_();
  void schedule_check_in_(uint32_t delay_ms);
  bool check_in_due_() const;
  void build_check_in_();
  bool build_history_(bool week, int64_t now);
  bool learning_due_();
  bool build_learning_();
  void handle_learning_result_();
  void drop_answered_();
  bool remote_control_allowed_();
  void run_commands_();
  void apply_remote_control_(bool now);
  void sample_incidents_();
  void reset_incidents_();
  void set_connected_(bool connected);
  static bool acquire_https_slot_();
  static void release_https_slot_();

  // Worker side (OpenQuattCloudTransport.cpp).
  bool register_job_();
  bool pair_code_job_();
  bool unregister_job_();
  bool check_in_job_();
  bool learning_job_();
  bool apply_check_in_reply_(const policy::HttpResponse& response);
  bool https_exchange_(size_t request_length, policy::HttpResponse& response);
  bool connect_(::esp_tls*& tls);
  bool exchange_(::esp_tls* tls, size_t head_length, const char* body, size_t body_length, bool keep_alive,
                 uint32_t first_byte_ms, policy::HttpResponse& response, bool& closes, bool& answered);
  bool ensure_slot_();
  void release_slot_();
  void close_session_();
  void close_idle_session_();
  void wake_worker_();
  static bool slot_wanted_();
  bool save_record_(const policy::Record& record);
  bool erase_record_();
  bool tls_write_(::esp_tls* tls, const char* data, size_t length);
  int tls_read_(::esp_tls* tls, char* data, size_t size, uint64_t give_up_ms = 0);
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
  std::function<bool(policy::StateSnapshot&)> state_provider_;
  std::function<bool(policy::HistorySnapshot&)> history_provider_;
  std::function<bool(policy::IncidentList&)> incidents_provider_;
  openquatt_house_learning_status::OpenQuattHouseLearningStatus* learning_source_{nullptr};
  std::function<bool(policy::LearningSnapshot&)> learning_provider_;
  std::function<const char*(const policy::ChillCommand&)> chill_command_handler_;
  // Strict PSRAM, allocated on the main loop at the first learning upload of a registration and released
  // when the registration is removed; empty otherwise.
  openquatt_common::PsramBuffer<char> learning_body_;
  size_t learning_length_{0};  // Written before a LEARNING job, read by the worker during it.

  StaticSemaphore_t lock_storage_{};
  SemaphoreHandle_t lock_{nullptr};
  Published published_{};  // Guarded by lock_.
  Inbox inbox_{};          // Guarded by lock_.

  std::atomic<Phase> phase_{Phase::IDLE};
  std::atomic<bool> cancel_{false};
  std::atomic<bool> http_busy_{false};
  std::atomic<bool> ota_hold_{false};
  std::atomic<bool> slot_owned_{false};
  std::atomic<bool> slot_gate_{false};  // Try-lock, see the ownership notes above.
  std::atomic<uint32_t> ota_progress_ms_{0};

  bool worker_ready_{false};  // Main loop: attached to the shared HTTPS worker.
  bool worker_attempted_{false};
  // DNS callbacks target this permanent component, never request-local memory.
  char dns_host_[policy::kHostMax + 1]{};
  std::atomic<bool> dns_done_{false};
  std::atomic<uint32_t> dns_address_{0};
  bool dns_outstanding_{false};  // Worker only.
  ::esp_tls* session_{nullptr};  // Worker only: the kept-open check-in connection.
  uint64_t session_used_ms_{0};  // Worker only.

  // Main-loop state.
  State state_{State::OFF};
  bool record_loaded_{false};  // `active` holds a valid registration.
  bool reregister_after_pair_{false};
  uint32_t last_fresh_ms_{0};
  uint32_t check_in_from_ms_{0};
  uint32_t check_in_delay_ms_{0};
  bool check_in_scheduled_{false};
  uint8_t check_in_failures_{0};
  uint32_t last_check_in_ok_ms_{0};
  bool connected_{false};
  // Requests from the cloud waiting for an answer, oldest first; answered_mask_ marks the ones the
  // check-in in flight carries.
  policy::ReplyRequest requests_[policy::kMaxAnswers]{};
  uint8_t request_count_{0};
  uint8_t answered_mask_{0};
  uint32_t remote_store_ms_{0};
  bool remote_store_failed_{false};  // What the flash holds is not known; off is stored again until it works.
  uint8_t results_sent_{0};          // How many command results the check-in in flight carries.
  // Incidents: `incidents` holds a sample once known; the check-in in flight carries the queued
  // changes up to incident_sent_through_ (0: none).
  bool incidents_known_{false};
  uint32_t incidents_sampled_ms_{0};
  uint32_t incident_sent_through_{0};
  uint32_t worker_stack_min_{0};
  uint32_t worker_largest_low_{0};
  // Learning uploads (main loop).
  policy::LearningSnapshot learning_snapshot_{};
  policy::LearningSchedule learning_{};
  uint32_t learning_polled_ms_{0};
  bool learning_polled_{false};
  bool learning_pending_enabled_{false};
  uint32_t learning_pending_fingerprint_{0};
  uint8_t learning_failures_{0};
  bool learning_alloc_failed_{false};  // Until the next registration.
  bool watched_{false};                // The last check-in reply asked to come back within 5 s: someone looks.
};

// Registers the /openquatt/cloud/* routes (OpenQuattCloudHttp.cpp).
void register_http_handler(OpenQuattCloud* owner);

}  // namespace esphome::openquatt_cloud
