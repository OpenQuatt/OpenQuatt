#include "OpenQuattCloud.h"

#include <algorithm>
#include <cstring>

#include "esphome/components/network/util.h"
#include "esphome/components/openquatt_web_auth/OpenQuattWebAuth.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"

#ifdef USE_OPENQUATT_WEATHER
#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"
#endif

namespace esphome::openquatt_cloud {

static const char* const TAG = "openquatt.cloud";
// The TLS handshake runs on this stack, so it stays in internal RAM like the weather worker.
static constexpr uint32_t CLOUD_TASK_STACK_SIZE = 6144;
static constexpr uint32_t OTA_QUIET_TIMEOUT_MS = 180000;
// The web app may ask for a fresh code at most this often; the cloud allows 5 per minute.
static constexpr uint32_t FRESH_CODE_INTERVAL_MS = 15000;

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
  load_record_();
  if (pause_ != nullptr) {
    pause_->add_on_state_callback([this](bool paused) {
      if (paused) cancel_.store(true, std::memory_order_release);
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
  }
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
  if (phase_.load(std::memory_order_acquire) == Phase::READY) handle_result_();
  if (phase_.load(std::memory_order_acquire) == Phase::IDLE) dispatch_();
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
    // HTTP OTA waits briefly for the shared HTTPS slot: abort the exchange now.
    cancel_.store(true, std::memory_order_release);
  } else if (state == ota::OTA_ERROR || state == ota::OTA_ABORT) {
    ota_hold_.store(false, std::memory_order_release);
  }
}

void OpenQuattCloud::on_shutdown() { cancel_.store(true, std::memory_order_release); }

bool OpenQuattCloud::acquire_https_slot_() {
#ifdef USE_OPENQUATT_WEATHER
  // Yields to a waiting OTA manifest check, like the weather client.
  return openquatt_weather::https_slot.try_acquire_weather();
#else
  return true;
#endif
}

void OpenQuattCloud::release_https_slot_() {
#ifdef USE_OPENQUATT_WEATHER
  openquatt_weather::https_slot.release();
#endif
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
  } else {
    if (pair_requested && !record_loaded_ && state_ != State::REGISTERING) {
      Locked locked(lock_);
      inbox_.pair_requested = false;
      published_.pair_pending = false;
    }
    return;
  }

  // Removing the registration never waits: without network or clock it is cleared locally.
  const char* waiting = nullptr;
  if (paused_()) {
    waiting = "waiting_pause";
  } else if (job != Job::UNREGISTER && !network::is_connected()) {
    waiting = "waiting_network";
  } else if (job != Job::UNREGISTER && !clock_valid_()) {
    waiting = "waiting_clock";
  }
  if (waiting != nullptr) {
    if (job == Job::REGISTER && from_inbox) {
      Locked locked(lock_);
      published_.error = waiting;
    }
    return;
  }
  if (!acquire_https_slot_()) return;  // Retry on a later loop.

  auto& state = storage_[0];
  if (job == Job::REGISTER) {
    std::memset(&state.job_record, 0, sizeof(state.job_record));
  } else {
    state.job_record = state.active;
  }
  if (!start_job_(job)) {
    release_https_slot_();
    mbedtls_platform_zeroize(&state.job_record, sizeof(state.job_record));
    if (job == Job::PAIR_CODE) {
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
  if (worker_ == nullptr && !worker_attempted_) {
    worker_attempted_ = true;
    if (xTaskCreate(&OpenQuattCloud::worker_entry_, "oq_cloud", CLOUD_TASK_STACK_SIZE, this, tskIDLE_PRIORITY + 1,
                    &worker_) != pdPASS) {
      worker_ = nullptr;
      ESP_LOGE(TAG, "Cloud worker task allocation failed");
    }
  }
  if (worker_ == nullptr) return false;
  state.job = job;
  state.result_ok = false;
  state.error = "none";
  state.http_status = 0;
  state.remote_removed = false;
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
  xTaskNotifyGive(worker_);
  return true;
}

void OpenQuattCloud::handle_result_() {
  auto& state = storage_[0];
  worker_stack_min_ = worker_stack_min_ == 0 ? state.stack_free : std::min(worker_stack_min_, state.stack_free);
  if (state.internal_largest_low != 0) {
    worker_largest_low_ = worker_largest_low_ == 0 ? state.internal_largest_low
                                                   : std::min(worker_largest_low_, state.internal_largest_low);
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
        Locked locked(lock_);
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
        // Removed here even when the cloud could not be reached; the app can still unpair it.
        set_state_(State::OFF, state.remote_removed ? "none" : "cloud_unreachable");
      } else {
        set_state_(State::REGISTERED, state.error);
      }
      break;
  }
  mbedtls_platform_zeroize(&state.job_record, sizeof(state.job_record));
  state.job_code[0] = '\0';
  phase_.store(Phase::IDLE, std::memory_order_release);
}

}  // namespace esphome::openquatt_cloud
