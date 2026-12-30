#include "OpenQuattCloud.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "esphome/components/network/util.h"
#include "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"
#ifdef USE_OPENQUATT_CLOUD_LEARNING
#include "esphome/components/openquatt_house_learning_status/OpenQuattHouseLearningStatus.h"
#endif

namespace esphome::openquatt_cloud {

static const char* const TAG = "openquatt.cloud";
static constexpr uint32_t OTA_QUIET_TIMEOUT_MS = 180000;
// The web app may ask for a fresh code at most this often; the cloud allows 5 per minute.
static constexpr uint32_t FRESH_CODE_INTERVAL_MS = 15000;
// The first check-in after boot is spread out, so controllers that restart together (after a
// power cut) do not all arrive at once.
static constexpr uint32_t BOOT_CHECK_IN_MIN_MS = 20000;
static constexpr uint32_t BOOT_CHECK_IN_SPREAD_MS = 40000;
static constexpr uint32_t REGISTERED_CHECK_IN_MS = 2000;
static constexpr uint32_t RETRY_MIN_MS = 5000;
static constexpr uint32_t RETRY_MAX_MS = 300000;
static constexpr uint32_t REMOTE_STORE_RETRY_MS = 10000;
static constexpr uint32_t BUSY_RETRY_MS = 2000;
// Connected while the last successful check-in is this recent; the cloud says offline after 120 s.
static constexpr uint32_t CONNECTED_STALE_MS = 150000;
static constexpr uint32_t INCIDENT_SAMPLE_MS = 1000;
// A changed incident goes out this soon instead of after the normal check-in interval.
static constexpr uint32_t INCIDENT_CHECK_IN_MS = 3000;
// The learning provider is read at most this often.
static constexpr uint32_t LEARNING_POLL_MS = 5000;
// A reply asking for the next check-in this soon means someone watches the house.
static constexpr uint16_t WATCHED_CHECK_IN_S = 5;

namespace {
class Locked {
 public:
  explicit Locked(SemaphoreHandle_t lock) : lock_(lock) { xSemaphoreTake(lock_, portMAX_DELAY); }
  ~Locked() { xSemaphoreGive(lock_); }
  Locked(const Locked&) = delete;
  Locked& operator=(const Locked&) = delete;

 private:
  SemaphoreHandle_t lock_;
};

const char* state_name(OpenQuattCloud::State state) {
  switch (state) {
    case OpenQuattCloud::State::OFF:
      return "off";
    case OpenQuattCloud::State::REGISTERING:
      return "registering";
    case OpenQuattCloud::State::REGISTERED:
      return "registered";
    case OpenQuattCloud::State::UNREGISTERING:
      return "unregistering";
  }
  return "off";
}
}  // namespace

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

void OpenQuattCloud::setup() {
  lock_ = xSemaphoreCreateMutexStatic(&lock_storage_);
  if (lock_ == nullptr || !storage_.allocate()) {
    ESP_LOGE(TAG, "Strict PSRAM allocation failed; cloud stays off");
    storage_.release();
    register_http_handler(this);  // Fail closed with 503 instead of a missing route.
    mark_failed();
    return;
  }
  storage_[0].error = "none";
  reset_incidents_();
  load_record_();
  if (pause_ != nullptr) {
    pause_->add_on_state_callback([this](bool paused) {
      if (!paused) return;
      cancel_.store(true, std::memory_order_release);
      wake_worker_();
    });
  }
  ota::get_global_ota_callback()->add_global_state_listener(this);
  register_http_handler(this);
}

void OpenQuattCloud::load_record_() {
  auto& state = storage_[0];
  std::memset(&state.active, 0, sizeof(state.active));
  nvs_handle_t handle;
  esp_err_t result = nvs_open(kNvsNamespace, NVS_READONLY, &handle);
  if (result == ESP_OK) {
    size_t size = sizeof(state.active);
    result = nvs_get_blob(handle, kNvsKey, &state.active, &size);
    nvs_close(handle);
    if (result == ESP_OK && size == sizeof(state.active) && policy::valid_record(state.active) &&
        state.active.enabled == 1U) {
      record_loaded_ = true;
      set_state_(State::REGISTERED, "none");
      schedule_check_in_(BOOT_CHECK_IN_MIN_MS + random_uint32() % BOOT_CHECK_IN_SPREAD_MS);
      return;
    }
    if (result != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGE(TAG, "Stored cloud registration is invalid; the cloud stays off until switched on again");
      mbedtls_platform_zeroize(&state.active, sizeof(state.active));
      set_state_(State::OFF, "stored_record_invalid");
      return;
    }
  } else if (result != ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGW(TAG, "Cloud registration unreadable (%s)", esp_err_to_name(result));
  }
  mbedtls_platform_zeroize(&state.active, sizeof(state.active));
  set_state_(State::OFF, "none");
}

void OpenQuattCloud::dump_config() {
  ESP_LOGCONFIG(TAG, "OpenQuatt Cloud:");
  ESP_LOGCONFIG(TAG, "  Host: %s", host_);
  ESP_LOGCONFIG(TAG, "  State: %s", state_name(state_));
  if (is_failed()) ESP_LOGCONFIG(TAG, "  Unavailable: strict PSRAM allocation failed");
  ESP_LOGCONFIG(TAG, "  Learning uploads: %s",
                learning_source_ == nullptr || !learning_provider_ ? "not linked"
                : learning_alloc_failed_                           ? "unavailable (no PSRAM buffer)"
                                                                   : "linked (PSRAM buffer while registered)");
}

// ---------------------------------------------------------------------------
// HTTPD-task interface
// ---------------------------------------------------------------------------

bool OpenQuattCloud::authenticated(AsyncWebServerRequest* request) const {
  return web_auth_ == nullptr || web_auth_->request_is_authenticated(request);
}

bool OpenQuattCloud::auth_enabled() const { return web_auth_ != nullptr && web_auth_->is_auth_enabled(); }

std::string OpenQuattCloud::csrf_token() const { return web_auth_ != nullptr ? web_auth_->get_csrf_token() : ""; }

void OpenQuattCloud::request_enabled(bool enabled) {
  Locked locked(lock_);
  inbox_.enabled_pending = true;
  inbox_.enabled = enabled;
  if (!enabled) {
    inbox_.pair_requested = false;
    published_.pair_pending = false;
    // Takes the permission back at once, also when the registration can only be removed later.
    inbox_.remote_pending = true;
    inbox_.remote_control = false;
  }
}

bool OpenQuattCloud::request_remote_control(bool allowed) {
  Locked locked(lock_);
  if (!published_.registered) return false;
  if (allowed && inbox_.enabled_pending && !inbox_.enabled) return false;
  inbox_.remote_pending = true;
  inbox_.remote_control = allowed;
  return true;
}

OpenQuattCloud::PairResult OpenQuattCloud::request_pair_code(bool fresh, char* code, size_t size, uint32_t& remaining_s,
                                                             const char*& error) {
  Locked locked(lock_);
  error = nullptr;
  remaining_s = 0;
  if (published_.pair_error != nullptr && !published_.pair_pending) {
    // Report a failed request once; the next call starts a new one.
    error = published_.pair_error;
    published_.pair_error = nullptr;
    return PairResult::FAILED;
  }
  const bool switching_on = inbox_.enabled_pending && inbox_.enabled;
  if (!published_.registered && published_.state != State::REGISTERING && !switching_on) {
    return PairResult::NOT_REGISTERED;
  }
  const uint32_t now = millis();
  if (published_.code[0] != '\0') {
    remaining_s = policy::pair_code_remaining_s(published_.code_issued_ms, now);
    const bool may_refresh = now - last_fresh_ms_ >= FRESH_CODE_INTERVAL_MS;
    if (remaining_s > 0 && (!fresh || !may_refresh)) {
      std::strncpy(code, published_.code, size - 1);
      code[size - 1] = '\0';
      return PairResult::READY;
    }
    if (fresh && may_refresh) last_fresh_ms_ = now;
    mbedtls_platform_zeroize(published_.code, sizeof(published_.code));
  }
  if (!published_.pair_pending) {
    inbox_.pair_requested = true;
    published_.pair_pending = true;
  }
  return PairResult::PENDING;
}

// ---------------------------------------------------------------------------
// Main loop
// ---------------------------------------------------------------------------

void OpenQuattCloud::loop() {
  if (!storage_) return;
  update_ota_hold_();
  sample_incidents_();
  if (connected_ && millis() - last_check_in_ok_ms_ >= CONNECTED_STALE_MS) set_connected_(false);
  if (phase_.load(std::memory_order_acquire) == Phase::READY) handle_result_();
  if (phase_.load(std::memory_order_acquire) != Phase::IDLE) return;
  apply_remote_control_(false);
  dispatch_();
}

void OpenQuattCloud::set_state_(State state, const char* error) {
  const bool has_error = std::strcmp(error, "none") != 0;
  if (state != state_ || has_error)
    ESP_LOGI(TAG, "State: %s%s%s", state_name(state), has_error ? ", " : "", has_error ? error : "");
  state_ = state;
  Locked locked(lock_);
  published_.state = state;
  published_.error = error;
  published_.registered = state == State::REGISTERED;
  published_.remote_control = record_loaded_ && storage_[0].active.remote_control == 1U;
}

void OpenQuattCloud::set_connected_(bool connected) {
  if (connected == connected_) return;
  connected_ = connected;
  ESP_LOGI(TAG, "Check-ins %s", connected ? "reach the cloud" : "stopped reaching the cloud");
  Locked locked(lock_);
  published_.connected = connected;
}

void OpenQuattCloud::schedule_check_in_(uint32_t delay_ms) {
  check_in_from_ms_ = millis();
  check_in_delay_ms_ = delay_ms;
  check_in_scheduled_ = true;
}

bool OpenQuattCloud::check_in_due_() const {
  return check_in_scheduled_ && millis() - check_in_from_ms_ >= check_in_delay_ms_;
}

// The body of the next check-in: the status from the YAML provider plus answers, at most one of
// them a history (about 2 KB); the next follows in the check-in right after. Without room for the
// status it still checks in.
void OpenQuattCloud::build_check_in_() {
  auto& state = storage_[0];
  const int64_t ts = static_cast<int64_t>(clock_->now().timestamp);
  policy::Answer answers[policy::kAnswersPerCheckIn];
  size_t answer_count = 0;
  bool history_taken = false;
  bool history_ready = false;
  answered_mask_ = 0;
  for (uint8_t index = 0; index < request_count_ && answer_count < policy::kAnswersPerCheckIn; ++index) {
    const auto& request = requests_[index];
    if (request.kind != policy::RequestKind::UNSUPPORTED) {
      if (history_taken) continue;
      history_taken = true;
      history_ready = build_history_(request.kind == policy::RequestKind::HISTORY_WEEK, ts);
    }
    answers[answer_count++] = policy::Answer{request.id, request.kind};
    answered_mask_ = static_cast<uint8_t>(answered_mask_ | (1U << index));
  }
  const policy::HistorySnapshot* history = history_ready ? &state.history : nullptr;
  // Filled in place in PSRAM, so a larger status does not grow the main-loop stack.
  policy::StateSnapshot& snapshot = state.snapshot;
  new (&snapshot) policy::StateSnapshot();
  const bool has_state = state_provider_ && state_provider_(snapshot);
  if (chill_command_handler_) snapshot.remote_control = remote_control_allowed_() ? 1 : 0;
  // Results are small and someone waits for them, so every fallback below keeps them.
  const auto* results = &state.results;
  results_sent_ = static_cast<uint8_t>(std::min<size_t>(results->count, policy::kResultsPerCheckIn));
  // Incident changes go oldest first, a few per check-in; the list of current incidents comes last.
  const auto& queue = state.incident_queue;
  const size_t change_count = std::min<size_t>(queue.count, policy::kIncidentChangesPerCheckIn);
  const bool list_known = incidents_known_ && state.incidents.complete;
  const policy::IncidentReport incidents{queue.items, change_count, list_known ? &state.incidents : nullptr};
  if (list_known) snapshot.incidents_active = state.incidents.count;
  incident_sent_through_ = change_count > 0 ? queue.items[change_count - 1].sequence : 0;
  policy::Buffer body(state.body, sizeof(state.body));
  if (policy::build_check_in_body(body, firmware_version_, has_state ? &snapshot : nullptr, ts, answers, answer_count,
                                  history, &incidents, results))
    return;
  ESP_LOGW(TAG, "Check-in too large; sending it without the status");
  policy::Buffer smaller(state.body, sizeof(state.body));
  if (policy::build_check_in_body(smaller, firmware_version_, nullptr, ts, answers, answer_count, history, &incidents,
                                  results))
    return;
  // The list goes with every check-in, so it is the cheapest part to leave out next.
  const policy::IncidentReport changes_only{queue.items, change_count, nullptr};
  policy::Buffer without_list(state.body, sizeof(state.body));
  if (policy::build_check_in_body(without_list, firmware_version_, nullptr, ts, answers, answer_count, history,
                                  &changes_only, results))
    return;
  policy::Buffer without_history(state.body, sizeof(state.body));
  if (policy::build_check_in_body(without_history, firmware_version_, nullptr, ts, answers, answer_count, nullptr,
                                  &incidents, results))
    return;
  incident_sent_through_ = 0;
  policy::Buffer minimal(state.body, sizeof(state.body));
  policy::build_check_in_body(minimal, firmware_version_, nullptr, ts, answers, answer_count, nullptr, nullptr,
                              results);
}

bool OpenQuattCloud::build_history_(bool week, int64_t now) {
  if (!history_provider_) return false;
  auto& history = storage_[0].history;
  policy::begin_history(history, week, now);
  if (!history_provider_(history)) {
    ESP_LOGW(TAG, "Energy history busy; the history request gets an error");
    return false;
  }
  policy::finish_history(history);
  return true;
}

// Reads the learning provider at most every LEARNING_POLL_MS and decides whether the cloud's copy is out of date.
bool OpenQuattCloud::learning_due_() {
  if (learning_source_ == nullptr || !learning_provider_ || learning_alloc_failed_) return false;
  // The buffer exists only while the controller has a registration, so a controller with the cloud off
  // keeps its PSRAM. Without it the cloud works as before, without learning uploads.
  if (learning_body_.data() == nullptr && !learning_body_.allocate_external(policy::kLearningBodyMax)) {
    learning_alloc_failed_ = true;
    ESP_LOGE(TAG, "Strict PSRAM allocation for learning uploads failed; they stay off until registered again");
    return false;
  }
  const uint32_t now = millis();
  if (!learning_polled_ || now - learning_polled_ms_ >= LEARNING_POLL_MS) {
    learning_polled_ = true;
    learning_polled_ms_ = now;
    policy::LearningSnapshot snapshot;
    if (!learning_provider_(snapshot)) return false;
    learning_snapshot_ = snapshot;
  }
  return policy::learning_upload_due(learning_, learning_snapshot_.enabled, learning_snapshot_.fingerprint, watched_,
                                     now);
}

// The body of a learning upload: the envelope, the status without its comparison and the export without its
// diagnostics, copied straight into the PSRAM buffer. With learning off, only that it is off.
bool OpenQuattCloud::build_learning_() {
  const auto& snapshot = learning_snapshot_;
  policy::Buffer body(learning_body_.data(), learning_body_.size());
  learning_pending_enabled_ = snapshot.enabled;
  learning_pending_fingerprint_ = snapshot.fingerprint;
  if (!snapshot.enabled) {
    body.append(R"({"v":1,"enabled":false})");
    learning_length_ = body.length();
    return body.ok();
  }
#ifdef USE_OPENQUATT_CLOUD_LEARNING
  policy::append_learning_prefix(body, snapshot);
  size_t length = 0;
  if (!body.ok() || !learning_source_->copy_status_document(body.end(), body.space(), &length)) return false;
  body.commit(length);
  body.append(R"(,"export":)");
  if (!body.ok() || !learning_source_->copy_export_document(body.end(), body.space(), &length)) return false;
  body.commit(policy::cut_between(body.end(), length, snapshot.export_cut_from, snapshot.export_cut_to));
  body.append_char('}');
  learning_length_ = body.length();
  return body.ok();
#else
  return false;
#endif
}

// Remembers what the cloud has, or backs off. A rejected upload counts as sent, so the same content is not
// sent again until it changes or the refresh is due.
void OpenQuattCloud::handle_learning_result_() {
  auto& state = storage_[0];
  const uint32_t now = millis();
  const bool rejected = !state.result_ok && state.http_status >= 400 && state.http_status < 500 &&
                        state.http_status != 401 && state.http_status != 429;
  if (state.result_ok || rejected) {
    if (rejected) ESP_LOGW(TAG, "Learning upload rejected (HTTP %d)", state.http_status);
    learning_.sent = true;
    learning_.sent_enabled = learning_pending_enabled_;
    learning_.sent_fingerprint = learning_pending_fingerprint_;
    learning_.sent_ms = now;
    learning_.wait_ms = 0;
    learning_failures_ = 0;
    return;
  }
  learning_.wait_from_ms = now;
  if (std::strcmp(state.error, "https_busy") == 0) {
    learning_.wait_ms = BUSY_RETRY_MS;
    return;
  }
  if (learning_failures_ < 16) ++learning_failures_;
  learning_.wait_ms = policy::learning_retry_ms(learning_failures_, random_uint32());
}

// Compares the current incidents once a second while the controller has a registration. The first
// sample only sets the baseline: the list in every check-in reports what is current. While that list
// is incomplete and stays home, the first sample goes as changes instead, so nothing waits for it.
void OpenQuattCloud::sample_incidents_() {
  if (!incidents_provider_ || !record_loaded_) return;
  const uint32_t now = millis();
  if (now - incidents_sampled_ms_ < INCIDENT_SAMPLE_MS) return;
  incidents_sampled_ms_ = now;
  auto& state = storage_[0];
  policy::clear_incidents(state.incidents_next);
  if (!incidents_provider_(state.incidents_next)) return;
  if (incidents_known_ || !state.incidents_next.complete) {
    const int64_t ts = clock_valid_() ? static_cast<int64_t>(clock_->now().timestamp) : 0;
    const size_t queued =
        policy::queue_incident_changes(state.incidents, state.incidents_next, ts, state.incident_queue);
    // Report a change soon rather than after the normal interval. Only once check-ins reach the cloud:
    // the spread of the first check-in after boot and the backoff after a failure stay.
    if (queued > 0 && connected_ && check_in_scheduled_ && check_in_failures_ == 0 &&
        check_in_delay_ms_ > now - check_in_from_ms_ + INCIDENT_CHECK_IN_MS) {
      schedule_check_in_(INCIDENT_CHECK_IN_MS);
    }
  }
  state.incidents = state.incidents_next;
  incidents_known_ = true;
}

void OpenQuattCloud::reset_incidents_() {
  auto& state = storage_[0];
  policy::clear_incidents(state.incidents);
  policy::clear_incidents(state.incidents_next);
  state.incident_queue.count = 0;
  incidents_known_ = false;
  incident_sent_through_ = 0;
}

void OpenQuattCloud::drop_answered_() {
  uint8_t kept = 0;
  for (uint8_t index = 0; index < request_count_; ++index) {
    if ((answered_mask_ & (1U << index)) != 0U) continue;
    if (kept != index) requests_[kept] = requests_[index];
    ++kept;
  }
  request_count_ = kept;
  answered_mask_ = 0;
}

// Switching off holds at once, also while it still has to be stored.
bool OpenQuattCloud::remote_control_allowed_() {
  if (!record_loaded_ || storage_[0].active.remote_control != 1U) return false;
  Locked locked(lock_);
  return !inbox_.remote_pending || inbox_.remote_control;
}

// Carries out the commands of a check-in reply. Each one gets a result, so the app never waits in vain.
void OpenQuattCloud::run_commands_() {
  auto& state = storage_[0];
  for (uint8_t index = 0; index < state.reply.command_count; ++index) {
    const auto& command = state.reply.commands[index];
    const int64_t now = static_cast<int64_t>(clock_->now().timestamp);
    const char* reason = policy::command_refusal(command, remote_control_allowed_(), now);
    if (reason == nullptr) reason = chill_command_handler_ ? chill_command_handler_(command.chill) : "unsupported";
    if (reason != nullptr) ESP_LOGW(TAG, "Command from the cloud not carried out: %s", reason);
    policy::push_command_result(state.results, command.id, reason);
  }
  state.reply.command_count = 0;
}

void OpenQuattCloud::update_ota_hold_() {
  if (ota_hold_.load(std::memory_order_acquire) &&
      millis() - ota_progress_ms_.load(std::memory_order_relaxed) >= OTA_QUIET_TIMEOUT_MS) {
    ota_hold_.store(false, std::memory_order_release);
  }
}

bool OpenQuattCloud::paused_() const {
  return ota_hold_.load(std::memory_order_acquire) || (pause_ != nullptr && pause_->state);
}

// TLS without a valid clock would accept certificates regardless of their validity period.
bool OpenQuattCloud::clock_valid_() const { return clock_ != nullptr && clock_->now().is_valid(); }

void OpenQuattCloud::on_ota_global_state(ota::OTAState state, float, uint8_t, ota::OTAComponent*) {
  if (state == ota::OTA_STARTED || state == ota::OTA_IN_PROGRESS) {
    ota_progress_ms_.store(millis(), std::memory_order_relaxed);
    ota_hold_.store(true, std::memory_order_release);
    // HTTP OTA waits briefly for the shared HTTPS slot: abort the exchange and close the
    // session now.
    cancel_.store(true, std::memory_order_release);
    wake_worker_();
  } else if (state == ota::OTA_ERROR || state == ota::OTA_ABORT) {
    ota_hold_.store(false, std::memory_order_release);
  }
}

void OpenQuattCloud::on_shutdown() {
  cancel_.store(true, std::memory_order_release);
  wake_worker_();
}

// Switching remote control off has to survive the restart, also when it was asked during an update that held
// the main loop.
bool OpenQuattCloud::teardown() {
  if (!storage_) return true;
  {
    Locked locked(lock_);
    if (!inbox_.remote_pending || inbox_.remote_control) return true;
  }
  // The worker may be storing the same record; on_shutdown cancelled it.
  if (phase_.load(std::memory_order_acquire) == Phase::REQUESTED) return false;
  if (phase_.load(std::memory_order_acquire) == Phase::READY) handle_result_();
  apply_remote_control_(true);
  return true;
}

void OpenQuattCloud::wake_worker_() { openquatt_common::https_worker.wake(); }

bool OpenQuattCloud::acquire_https_slot_() {
  // Yields to a waiting OTA manifest check, like the weather client.
  return openquatt_weather::https_slot.try_acquire_weather();
}

void OpenQuattCloud::release_https_slot_() { openquatt_weather::https_slot.release(); }

bool OpenQuattCloud::slot_wanted_() { return openquatt_weather::https_slot.wanted(); }

void OpenQuattCloud::release_slot_() {
  if (slot_owned_.exchange(false, std::memory_order_acq_rel)) release_https_slot_();
}

// Picks the next job. Switching on or off wins over a code request; requests wait while the
// network, the clock or the HTTPS slot are not available, or while an OTA or service hold runs.
void OpenQuattCloud::dispatch_() {
  bool enabled_pending = false;
  bool want_enabled = false;
  bool pair_requested = false;
  {
    Locked locked(lock_);
    enabled_pending = inbox_.enabled_pending;
    want_enabled = inbox_.enabled;
    pair_requested = inbox_.pair_requested;
  }

  Job job;
  bool from_inbox = false;
  if (enabled_pending && want_enabled && !record_loaded_) {
    job = Job::REGISTER;
    from_inbox = true;
  } else if (enabled_pending && !want_enabled && record_loaded_) {
    job = Job::UNREGISTER;
    from_inbox = true;
  } else if (enabled_pending) {
    // Already in the requested state.
    Locked locked(lock_);
    inbox_.enabled_pending = false;
    return;
  } else if (reregister_after_pair_ && record_loaded_) {
    // The cloud no longer knew this controller (an unpaired registration is removed after a
    // while): register again with fresh credentials and hand out the new code.
    job = Job::REGISTER;
  } else if (pair_requested && record_loaded_) {
    job = Job::PAIR_CODE;
  } else if (record_loaded_ && state_ == State::REGISTERED && check_in_due_()) {
    job = Job::CHECK_IN;
  } else if (record_loaded_ && state_ == State::REGISTERED && connected_ && learning_due_()) {
    job = Job::LEARNING;
  } else {
    if (pair_requested && !record_loaded_ && state_ != State::REGISTERING) {
      Locked locked(lock_);
      inbox_.pair_requested = false;
      published_.pair_pending = false;
    }
    return;
  }

  // Removing the registration never waits: without network or clock it is cleared locally.
  const bool local = job == Job::UNREGISTER;
  const char* waiting = nullptr;
  if (paused_()) {
    waiting = "waiting_pause";
  } else if (!local && !network::is_connected()) {
    waiting = "waiting_network";
  } else if (!local && !clock_valid_()) {
    waiting = "waiting_clock";
  }
  if (waiting != nullptr) {
    if (job == Job::REGISTER && from_inbox) {
      Locked locked(lock_);
      published_.error = waiting;
    }
    return;
  }
  // The worker may be closing an idle session right now: retry on a later loop.
  if (slot_gate_.exchange(true, std::memory_order_acquire)) return;
  struct GateRelease {
    std::atomic<bool>& gate;
    ~GateRelease() { gate.store(false, std::memory_order_release); }
  } gate_release{slot_gate_};
  // An open check-in session already holds the slot; the worker closes it for one-shot jobs.
  const bool slot_taken_here = !slot_owned_.load(std::memory_order_acquire);
  if (slot_taken_here) {
    if (!acquire_https_slot_()) return;  // Retry on a later loop.
    slot_owned_.store(true, std::memory_order_release);
  }

  auto& state = storage_[0];
  if (job == Job::REGISTER) {
    std::memset(&state.job_record, 0, sizeof(state.job_record));
  } else {
    state.job_record = state.active;
  }
  if (job == Job::CHECK_IN) build_check_in_();
  if (job == Job::LEARNING && !build_learning_()) {
    // Nothing published yet, or it did not fit: try again after the minimum gap. A slot that the open
    // session holds stays with it, or another client could open a second connection beside it.
    if (slot_taken_here) release_slot_();
    mbedtls_platform_zeroize(&state.job_record, sizeof(state.job_record));
    learning_.wait_from_ms = millis();
    learning_.wait_ms = policy::kLearningMinGapMs;
    return;
  }
  if (!start_job_(job)) {
    release_slot_();
    mbedtls_platform_zeroize(&state.job_record, sizeof(state.job_record));
    if (job == Job::CHECK_IN) {
      schedule_check_in_(RETRY_MAX_MS);
      Locked locked(lock_);
      published_.error = "worker_unavailable";
    } else if (job == Job::LEARNING) {
      learning_.wait_from_ms = millis();
      learning_.wait_ms = policy::kLearningRetryMaxMs;
    } else if (job == Job::PAIR_CODE) {
      Locked locked(lock_);
      inbox_.pair_requested = false;
      published_.pair_pending = false;
      published_.pair_error = "worker_unavailable";
    } else {
      Locked locked(lock_);
      if (from_inbox) inbox_.enabled_pending = false;
      published_.error = "worker_unavailable";
    }
    return;
  }
  if (job == Job::CHECK_IN) check_in_scheduled_ = false;
  Locked locked(lock_);
  if (job == Job::PAIR_CODE) {
    inbox_.pair_requested = false;
  } else if (from_inbox) {
    inbox_.enabled_pending = false;
  }
  if (job == Job::REGISTER) {
    published_.state = State::REGISTERING;
    published_.error = "none";
  } else if (job == Job::UNREGISTER) {
    published_.state = State::UNREGISTERING;
    published_.error = "none";
    published_.registered = false;
    mbedtls_platform_zeroize(published_.code, sizeof(published_.code));
  }
}

bool OpenQuattCloud::start_job_(Job job) {
  auto& state = storage_[0];
  if (!worker_ready_ && !worker_attempted_) {
    worker_attempted_ = true;
    worker_ready_ = openquatt_common::https_worker.attach(this);
    if (!worker_ready_) ESP_LOGE(TAG, "Shared HTTPS worker unavailable");
  }
  if (!worker_ready_) return false;
  state.job = job;
  state.result_ok = false;
  state.error = "none";
  state.http_status = 0;
  state.remote_removed = false;
  state.secret_rotated = false;
  state.job_code[0] = '\0';
  state.request_ms = static_cast<uint64_t>(esp_timer_get_time()) / 1000ULL;
  if (job == Job::REGISTER) {
    state_ = State::REGISTERING;
  } else if (job == Job::UNREGISTER) {
    state_ = State::UNREGISTERING;
  }
  cancel_.store(false, std::memory_order_release);
  // An OTA or pause that started before the reset above must still cancel this job.
  if (paused_()) cancel_.store(true, std::memory_order_release);
  phase_.store(Phase::REQUESTED, std::memory_order_release);
  wake_worker_();
  return true;
}

void OpenQuattCloud::handle_result_() {
  auto& state = storage_[0];
  worker_stack_min_ = worker_stack_min_ == 0 ? state.stack_free : std::min(worker_stack_min_, state.stack_free);
  if (state.internal_largest_low != 0) {
    worker_largest_low_ = worker_largest_low_ == 0 ? state.internal_largest_low
                                                   : std::min(worker_largest_low_, state.internal_largest_low);
  }
  {
    Locked locked(lock_);
    published_.worker_stack_min = worker_stack_min_;
    published_.internal_block_min = worker_largest_low_;
  }
  ESP_LOGD(TAG, "Job %u done in %u ms: %s (stack free %u B, internal largest block %u B)",
           static_cast<unsigned>(state.job), static_cast<unsigned>(state.duration_ms),
           state.result_ok ? "ok" : state.error, static_cast<unsigned>(state.stack_free),
           static_cast<unsigned>(state.internal_largest_low));

  switch (state.job) {
    case Job::REGISTER:
      reregister_after_pair_ = false;
      if (state.result_ok) {
        state.active = state.job_record;
        record_loaded_ = true;
        set_state_(State::REGISTERED, "none");
        check_in_failures_ = 0;
        request_count_ = 0;
        state.results.count = 0;
        // A new registration starts empty in the cloud.
        learning_ = {};
        learning_failures_ = 0;
        learning_alloc_failed_ = false;
        schedule_check_in_(REGISTERED_CHECK_IN_MS);
        Locked locked(lock_);
        // A new registration starts with remote control off, whatever was asked for the old one.
        inbox_.remote_pending = false;
        if (state.job_code[0] != '\0') {
          std::memcpy(published_.code, state.job_code, sizeof(published_.code));
          published_.code_issued_ms = millis();
          published_.pair_pending = false;
          inbox_.pair_requested = false;
        }
      } else {
        // A failed renewal leaves the old record in place; switching off still removes it.
        set_state_(record_loaded_ ? State::REGISTERED : State::OFF, state.error);
        Locked locked(lock_);
        if (published_.pair_pending) {
          published_.pair_pending = false;
          inbox_.pair_requested = false;
          published_.pair_error = state.error;
        }
      }
      break;

    case Job::PAIR_CODE: {
      Locked locked(lock_);
      if (state.result_ok) {
        std::memcpy(published_.code, state.job_code, sizeof(published_.code));
        published_.code_issued_ms = millis();
        published_.pair_pending = false;
      } else if (state.http_status == 401) {
        // Unknown to the cloud: register again; the code request stays pending.
        reregister_after_pair_ = true;
      } else {
        published_.pair_pending = false;
        published_.pair_error = state.error;
      }
      break;
    }

    case Job::UNREGISTER:
      if (state.result_ok) {
        mbedtls_platform_zeroize(&state.active, sizeof(state.active));
        record_loaded_ = false;
        check_in_scheduled_ = false;
        request_count_ = 0;
        state.results.count = 0;
        learning_ = {};
        learning_failures_ = 0;
        learning_alloc_failed_ = false;
        // No job runs now, so the worker no longer reads it.
        learning_body_.release();
        learning_length_ = 0;
        reset_incidents_();
        set_connected_(false);
        // Removed here even when the cloud could not be reached; the app can still unpair it.
        set_state_(State::OFF, state.remote_removed ? "none" : "cloud_unreachable");
        Locked locked(lock_);
        inbox_.remote_pending = false;
      } else {
        set_state_(State::REGISTERED, state.error);
      }
      break;

    case Job::CHECK_IN:
      handle_check_in_result_();
      break;

    case Job::LEARNING:
      handle_learning_result_();
      break;
  }
  mbedtls_platform_zeroize(&state.job_record, sizeof(state.job_record));
  state.job_code[0] = '\0';
  phase_.store(Phase::IDLE, std::memory_order_release);
}

// Stores the asked position of the switch for remote control with the registration; only while the worker is idle,
// so nothing else writes that record. Switching on counts once it is stored, switching off from the moment it was
// asked (see remote_control_allowed_). When storing fails the switch goes off, and that is tried again until it is
// stored: what the flash holds then is not known, and a restart would read it.
void OpenQuattCloud::apply_remote_control_(bool now) {
  bool wanted = false;
  {
    Locked locked(lock_);
    if (!inbox_.remote_pending) return;
    wanted = inbox_.remote_control;
  }
  auto& active = storage_[0].active;
  const bool store = record_loaded_ && (remote_store_failed_ || (active.remote_control == 1U) != wanted);
  if (store) {
    if (!now && !wanted && remote_store_failed_ && millis() - remote_store_ms_ < REMOTE_STORE_RETRY_MS) return;
    active.remote_control = wanted ? 1U : 0U;
    remote_store_failed_ = !policy::valid_record(active) || !save_record_(active);
    if (remote_store_failed_) {
      active.remote_control = 0U;
      remote_store_ms_ = millis();
      ESP_LOGE(TAG, "Remote control %s could not be stored", wanted ? "on" : "off");
      Locked locked(lock_);
      // Stays pending as off, unless a newer choice came in.
      if (inbox_.remote_control == wanted) inbox_.remote_control = false;
      published_.remote_control = false;
      if (wanted) published_.error = "persistence_failed";
      return;
    }
    ESP_LOGI(TAG, "Remote control %s", wanted ? "on" : "off");
  }
  {
    Locked locked(lock_);
    // A newer choice made meanwhile stays pending.
    if (inbox_.remote_control == wanted) inbox_.remote_pending = false;
    published_.remote_control = record_loaded_ && active.remote_control == 1U;
  }
  // The app learns about the switch soon.
  if (store && connected_ && check_in_scheduled_ && check_in_failures_ == 0) schedule_check_in_(0);
}

// Schedules the next check-in: when the cloud asks, right away while answers are waiting, or
// with backoff and jitter after a failure.
void OpenQuattCloud::handle_check_in_result_() {
  auto& state = storage_[0];
  if (!state.result_ok && std::strcmp(state.error, "https_busy") == 0) {
    // Another HTTPS user holds the slot right now: try again shortly, without counting a failure.
    schedule_check_in_(BUSY_RETRY_MS);
    return;
  }
  if (!state.result_ok) {
    // A rejected check-in must not keep carrying the same answers forever: drop the ones it sent.
    if (state.http_status >= 400 && state.http_status < 500 && state.http_status != 401 && state.http_status != 429) {
      drop_answered_();
      policy::drop_incident_changes(state.incident_queue, incident_sent_through_);
      policy::drop_command_results(state.results, results_sent_);
    }
    results_sent_ = 0;
    incident_sent_through_ = 0;
    if (check_in_failures_ < 16) ++check_in_failures_;
    uint32_t delay = RETRY_MIN_MS << std::min<uint8_t>(check_in_failures_ - 1U, 6U);
    if (delay > RETRY_MAX_MS || state.http_status == 401) delay = RETRY_MAX_MS;
    delay = delay - delay / 4U + random_uint32() % (delay / 2U + 1U);
    schedule_check_in_(delay);
    set_connected_(false);
    // An OTA or service hold cancels a check-in; that is not a problem worth showing.
    if (std::strcmp(state.error, "cancelled") != 0) set_state_(State::REGISTERED, state.error);
    return;
  }
  check_in_failures_ = 0;
  last_check_in_ok_ms_ = millis();
  watched_ = state.reply.next_check_in_s <= WATCHED_CHECK_IN_S;
  if (state.secret_rotated) {
    state.active = state.job_record;
    ESP_LOGI(TAG, "Stored the new cloud secret");
  }
  drop_answered_();
  policy::drop_incident_changes(state.incident_queue, incident_sent_through_);
  incident_sent_through_ = 0;
  policy::drop_command_results(state.results, results_sent_);
  results_sent_ = 0;
  for (uint8_t index = 0; index < state.reply.request_count && request_count_ < policy::kMaxAnswers; ++index) {
    requests_[request_count_++] = state.reply.requests[index];
  }
  run_commands_();
  // Answers and command results go out right away (someone waits for them); incident changes soon.
  uint32_t next_ms = static_cast<uint32_t>(state.reply.next_check_in_s) * 1000U;
  if (state.incident_queue.count > 0) next_ms = std::min(next_ms, INCIDENT_CHECK_IN_MS);
  schedule_check_in_(request_count_ > 0 || state.results.count > 0 ? 0U : next_ms);
  set_connected_(true);
  set_state_(State::REGISTERED, "none");
}

}  // namespace esphome::openquatt_cloud
