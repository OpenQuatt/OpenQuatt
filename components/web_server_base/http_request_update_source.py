"""Build-local manifest validation and serialized HTTPS OTA for ESPHome 2026.11.1."""

from __future__ import annotations

from functools import wraps
import logging
from pathlib import Path
import tempfile
from typing import Any


_LOGGER = logging.getLogger(__name__)
_ENABLED_KEY = "openquatt_http_request_update_source"
_HOOK_MARKER = "_openquatt_http_request_update_source"
_PATCHES = {
    "http_request_update.h": (
        (
            "  static void update_task(void *params);\n",
            "  static void update_task(void *params);\n"
            "  static void run_check_(void *params);\n",
            1,
        ),
        (
            "  void update() override;\n",
            "  void update() override;\n"
            "  uint32_t manifest_check_timeout_ms() const;\n"
            "  bool manifest_result_matches(const std::string &source) const {\n"
            "    return this->manifest_result_current_ && !this->status_has_error() &&\n"
            "           this->source_url_ != nullptr && this->source_url_ == source;\n"
            "  }\n"
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  void set_manifest_check_paused(bool (*paused)()) { this->manifest_check_paused_ = paused; }\n"
            "#endif\n",
            1,
        ),
        (
            "  bool source_url_owned_{false};",
            "  bool manifest_result_current_{false};\n"
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  static constexpr uint32_t WEATHER_CHECK_RETRY_ID = 1;\n"
            "  static constexpr uint32_t WEATHER_CHECK_RETRY_MS = 250;\n"
            "  bool manifest_waiting_for_weather_{false};\n"
            "  bool (*manifest_check_paused_)(){nullptr};\n"
            "#endif\n"
            "  bool source_url_owned_{false};",
            1,
        ),
        (
            "  void set_source_url_static(const char *source_url) {\n",
            "  void set_source_url_static(const char *source_url) {\n"
            "    this->manifest_result_current_ = false;\n",
            1,
        ),
    ),
    "http_request_update.cpp": (
        (
            '#include <cstring>\n',
            '#include <cstring>\n'
            '#include <new>\n'
            "#ifdef USE_OPENQUATT_WEATHER\n"
            '#include "esphome/components/openquatt_weather/OpenQuattWeatherPolicy.h"\n'
            '#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"\n'
            "#ifdef USE_ESP32\n"
            '#include "esphome/components/openquatt_weather/TariffManifestWorker.h"\n'
            "#endif\n"
            "#endif\n",
            1,
        ),
        (
            "  // Copy before releasing,",
            "  if (this->source_url_ == nullptr || strlen(this->source_url_) != len ||\n"
            "      memcmp(this->source_url_, source_url, len) != 0)\n"
            "    this->manifest_result_current_ = false;\n"
            "  // Copy before releasing,",
            1,
        ),
        (
            "void HttpRequestUpdate::update() {\n",
            "void HttpRequestUpdate::update() {\n"
            "  this->manifest_result_current_ = false;\n"
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  if (this->manifest_waiting_for_weather_) {\n"
            "    this->cancel_timeout(WEATHER_CHECK_RETRY_ID);\n"
            "    this->manifest_waiting_for_weather_ = false;\n"
            "    openquatt_weather::https_slot.set_manifest_waiting(false);\n"
            "  }\n"
            "#endif\n",
            1,
        ),
        (
            "  auto *result = new TaskResult();\n",
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  if (!openquatt_weather::https_slot.try_acquire()) {\n"
            "    this->manifest_waiting_for_weather_ = true;\n"
            "    openquatt_weather::https_slot.set_manifest_waiting(true);\n"
            "    this->set_timeout(WEATHER_CHECK_RETRY_ID, WEATHER_CHECK_RETRY_MS, [this]() {\n"
            "      this->manifest_waiting_for_weather_ = false;\n"
            "      openquatt_weather::https_slot.set_manifest_waiting(false);\n"
            "      if (this->state_ != update::UPDATE_STATE_INSTALLING &&\n"
            "          !(this->manifest_check_paused_ && this->manifest_check_paused_()))\n"
            "        this->update();\n"
            "    });\n"
            "    return;\n"
            "  }\n"
            "#endif\n"
            "  auto *result = new (std::nothrow) TaskResult();\n"
            "  if (result == nullptr) {\n"
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "    openquatt_weather::https_slot.release();\n"
            "#endif\n"
            '    this->status_set_error(LOG_STR("Failed to allocate manifest check"));\n'
            "    return;\n"
            "  }\n",
            1,
        ),
        (
            '  if (xTaskCreate(HttpRequestUpdate::update_task, "update_task", 8192, result, 1, nullptr) != pdPASS) {\n',
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  if (openquatt_weather::tariff_manifest_worker.submit_if_started(HttpRequestUpdate::run_check_, result))\n"
            "    return;\n"
            "  constexpr uint32_t stack_size = openquatt_weather::TariffManifestWorker::STACK_BYTES;\n"
            "#else\n"
            "  constexpr uint32_t stack_size = 8192;\n"
            "#endif\n"
            '  if (xTaskCreate(HttpRequestUpdate::update_task, "update_task", stack_size, result, 1, nullptr) != pdPASS) {\n'
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "    openquatt_weather::https_slot.release();\n"
            "#endif\n"
            '    this->status_set_error(LOG_STR("Failed to start manifest check"));\n',
            1,
        ),
        (
            "void HttpRequestUpdate::update_task(void *params) {\n",
            "uint32_t HttpRequestUpdate::manifest_check_timeout_ms() const {\n"
            "  constexpr uint32_t result_timeout_ms = 20000;\n"
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "  if (this->manifest_waiting_for_weather_)\n"
            "    return result_timeout_ms + oq_weather::kRequestDeadlineMs + 2 * WEATHER_CHECK_RETRY_MS;\n"
            "#endif\n"
            "  return result_timeout_ms;\n"
            "}\n\n"
            "void HttpRequestUpdate::update_task(void *params) {\n"
            "  run_check_(params);\n"
            "  UPDATE_RETURN;\n"
            "}\n"
            "\n"
            "void HttpRequestUpdate::run_check_(void *params) {\n",
            1,
        ),
        (
            "  UPDATE_RETURN;\n}\n\nvoid HttpRequestUpdate::perform(bool force) {\n",
            "  return;\n}\n\nvoid HttpRequestUpdate::perform(bool force) {\n",
            1,
        ),
        (
            "  this_update->defer([this_update, result]() {\n",
            "  this_update->defer([this_update, result]() {\n"
            "    const bool current = this_update->source_url_ != nullptr && result->source_url != nullptr &&\n"
            "                         strcmp(this_update->source_url_, result->source_url) == 0;\n",
            1,
        ),
        (
            "    if (result->error_str != nullptr) {\n",
            "#ifdef USE_OPENQUATT_WEATHER\n"
            "    openquatt_weather::https_slot.release();\n"
            "#endif\n"
            "    if (!current) {\n"
            "      delete result;\n"
            "      return;\n"
            "    }\n"
            "    if (result->error_str != nullptr) {\n",
            1,
        ),
        (
            "    this_update->status_clear_error();\n",
            "    this_update->manifest_result_current_ = true;\n"
            "    this_update->status_clear_error();\n",
            1,
        ),
    ),
}


# Keep ESPHome's TLS, checksum and flash backend. On ESP32 the shared HTTPS task
# performs only the transfer; the application loop owns callbacks and reboot.
_OTA_PATCHES = {
    "ota_http_request.h": (
        (
            "  void cleanup_(ota::OTABackendPtr backend,",
            "  void cleanup_(const ota::OTABackendPtr &backend,",
            1,
        ),
        ("#include <memory>\n", "#include <atomic>\n#include <memory>\n", 1),
        (
            "  uint8_t do_ota_();\n"
            "  std::string get_url_with_auth_(const std::string &url);\n"
            "  bool http_get_md5_();\n",
            "  uint8_t do_ota_(Request &request, ota::OTABackendPtr &backend, std::atomic<int> *progress = nullptr);\n"
            "  static std::string get_url_with_auth_(const Request &request, const std::string &url);\n"
            "  bool http_get_md5_(Request &request, bool feed_loop_watchdog);\n"
            "  void finish_(uint8_t result);\n"
            "  void reject_(uint8_t result);\n"
            "#ifdef USE_ESP32\n"
            "  static void run_download_(void *context);\n"
            "  void service_download_();\n"
            "  std::unique_ptr<Request> download_;\n"
            "  ota::OTABackendPtr download_backend_;\n"
            "  std::atomic<int> download_result_{-1};\n"
            "  std::atomic<int> download_progress_{-1};\n"
            "  uint32_t admission_started_{0};\n"
            "  bool download_submitted_{false};\n"
            "#endif\n",
            1,
        ),
    ),
    "ota_http_request.cpp": (
        (
            '    ESP_LOGE(TAG, "URL not set; cannot start update");\n    return;',
            '    ESP_LOGE(TAG, "URL not set; cannot start update");\n'
            '    this->reject_(OTA_BAD_URL);\n    return;',
            1,
        ),
        (
            '#include "ota_http_request.h"\n',
            '#include "ota_http_request.h"\n'
            "#ifdef USE_ESP32\n"
            "#include <new>\n"
            '#include "esphome/components/openquatt_weather/TariffManifestWorker.h"\n'
            '#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"\n'
            "#endif\n",
            1,
        ),
        (
            "  ESP_LOGI(TAG, \"Starting update\");\n",
            "#ifdef USE_ESP32\n"
            "  if (this->download_ != nullptr) return;\n"
            "  this->download_.reset(new (std::nothrow) Request(*this->request_));\n"
            "  this->download_result_.store(-1, std::memory_order_relaxed);\n"
            "  this->download_progress_.store(-1, std::memory_order_relaxed);\n"
            "  if (this->download_ == nullptr) {\n"
            "    this->reject_(ota::OTA_RESPONSE_ERROR_UNKNOWN);\n"
            "    return;\n"
            "  }\n"
            "  this->download_backend_ = ota::make_ota_backend();\n"
            "  if (!this->download_backend_->reserve()) {\n"
            "    this->download_.reset();\n"
            "    this->download_backend_.reset();\n"
            "    this->reject_(ota::OTA_RESPONSE_ERROR_UPDATE_BUSY);\n"
            "    return;\n"
            "  }\n"
            "#endif\n"
            '  ESP_LOGI(TAG, "Starting update");\n',
            1,
        ),
        (
            "  auto ota_status = this->do_ota_();\n\n  switch (ota_status) {",
            """#ifdef USE_ESP32
  this->admission_started_ = millis();
  this->set_interval("oq_download", 100, [this]() { this->service_download_(); });
  this->service_download_();
#else
  auto backend = ota::make_ota_backend();
  this->finish_(this->do_ota_(*this->request_, backend));
#endif
}

#ifdef USE_ESP32
void OtaHttpRequestComponent::run_download_(void *context) {
  auto *self = static_cast<OtaHttpRequestComponent *>(context);
  const uint8_t result = self->do_ota_(*self->download_, self->download_backend_, &self->download_progress_);
  ESP_LOGI(TAG, "OTA HTTPS task minimum stack reserve: %u bytes",
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  self->download_result_.store(result, std::memory_order_release);
}

void OtaHttpRequestComponent::service_download_() {
  if (!this->download_submitted_) {
    // OTA_STARTED requests weather/cloud to relinquish TLS. Never wait for
    // either client inside the very task that must run its cleanup.
    if (!openquatt_weather::https_slot.try_acquire()) {
      if (millis() - this->admission_started_ < 2000U) return;
      this->cancel_interval("oq_download");
      this->finish_(OTA_CONNECTION_ERROR);
      this->download_backend_.reset();
      this->download_.reset();
      return;
    }
    auto &worker = openquatt_weather::tariff_manifest_worker;
    if (!worker.start() || !worker.submit_if_started(run_download_, this)) {
      openquatt_weather::https_slot.release();
      this->cancel_interval("oq_download");
      this->finish_(OTA_CONNECTION_ERROR);
      this->download_backend_.reset();
      this->download_.reset();
      return;
    }
    this->download_submitted_ = true;
  }
  const int result = this->download_result_.load(std::memory_order_acquire);
  int progress = this->download_progress_.exchange(-1, std::memory_order_relaxed);
#ifdef USE_OTA_STATE_LISTENER
  if (progress >= 0) this->notify_state_(ota::OTA_IN_PROGRESS, progress / 10.0f, 0);
#endif
  if (result < 0) return;

  // Acquire above joins the worker's request writes/cleanup. Release only
  // on this loop, before callbacks are allowed to schedule the next request.
  this->request_->md5_computed = std::move(this->download_->md5_computed);
  this->cancel_interval("oq_download");
  openquatt_weather::https_slot.release();
  this->finish_(static_cast<uint8_t>(result));
  this->download_backend_.reset();
  this->download_.reset();
  this->download_submitted_ = false;
}
#endif

void OtaHttpRequestComponent::reject_(uint8_t result) {
  ESP_LOGW(TAG, "OTA download not admitted: %u", result);
#ifdef USE_OTA_STATE_LISTENER
  // A refused start has no global terminal event; it must not cancel the
  // real owner's holds. Restore only this updater's own state.
  for (auto *listener : this->state_listeners_)
    listener->on_ota_state(ota::OTA_ERROR, 0.0f, result);
#endif
}

void OtaHttpRequestComponent::finish_(uint8_t ota_status) {
  switch (ota_status) {""",
            1,
        ),
        (
            "#ifdef USE_OTA_STATE_LISTENER\n"
            "      this->notify_state_(ota::OTA_ERROR, 0.0f, ota_status);\n"
            "#endif\n"
            "      this->request_->md5_computed.clear();  // will be reset at next attempt\n"
            "      this->request_->md5_expected.clear();  // will be reset at next attempt",
            "      this->request_->md5_computed.clear();\n"
            "      this->request_->md5_expected.clear();\n"
            "#ifdef USE_OTA_STATE_LISTENER\n"
            "      this->notify_state_(ota::OTA_ERROR, 0.0f, ota_status);\n"
            "#endif",
            1,
        ),
        (
            "void OtaHttpRequestComponent::cleanup_(ota::OTABackendPtr backend,",
            "void OtaHttpRequestComponent::cleanup_(const ota::OTABackendPtr &backend,",
            1,
        ),
        (
            "  auto backend = ota::make_ota_backend();\n  auto error_code = backend->begin(",
            "  // The transport already owns this backend and its writer reservation.\n"
            "  auto error_code = backend->begin(",
            1,
        ),
        ("this->cleanup_(std::move(backend),", "this->cleanup_(backend,", 5),
        (
            "uint8_t OtaHttpRequestComponent::do_ota_() {",
            "uint8_t OtaHttpRequestComponent::do_ota_(Request &request, ota::OTABackendPtr &backend, std::atomic<int> *progress) {",
            1,
        ),
        (
            "this->request_->md5_expected.empty() && !this->http_get_md5_()",
            "request.md5_expected.empty() && !this->http_get_md5_(request, progress == nullptr)",
            1,
        ),
        ('ESP_LOGD(TAG, "MD5 expected: %s", this->request_->md5_expected.c_str());',
         'ESP_LOGD(TAG, "MD5 expected: %s", request.md5_expected.c_str());', 1),
        (
            "this->get_url_with_auth_(this->request_->url)",
            "get_url_with_auth_(request, request.url)",
            1,
        ),
        (
            'ESP_LOGI(TAG, "Connecting to: %s", this->request_->url.c_str());',
            'ESP_LOGI(TAG, "Connecting to: %s", request.url.c_str());',
            1,
        ),
        ("    App.feed_wdt();\n    yield();", "    if (progress == nullptr) App.feed_wdt();\n    yield();", 1),
        ("\n  App.feed_wdt();\n  yield();", "\n  if (progress == nullptr) App.feed_wdt();\n  yield();", 1),
        (
            "#ifdef USE_OTA_STATE_LISTENER\n      this->notify_state_(ota::OTA_IN_PROGRESS, percentage, 0);\n#endif",
            "      if (progress != nullptr) {\n"
            "        progress->store(static_cast<int>(percentage * 10.0f), std::memory_order_relaxed);\n"
            "      }\n"
            "#ifdef USE_OTA_STATE_LISTENER\n"
            "      else { this->notify_state_(ota::OTA_IN_PROGRESS, percentage, 0); }\n"
            "#endif",
            1,
        ),
        (
            "this->request_->md5_computed = md5_receive_str;\n"
            "  if (strncmp(this->request_->md5_computed.c_str(), this->request_->md5_expected.c_str(), MD5_SIZE) != 0)",
            "request.md5_computed = md5_receive_str;\n"
            "  if (strncmp(request.md5_computed.c_str(), request.md5_expected.c_str(), MD5_SIZE) != 0)",
            1,
        ),
        (
            "OtaHttpRequestComponent::get_url_with_auth_(const std::string &url) {\n"
            "  if (this->request_->username.empty() || this->request_->password.empty())",
            "OtaHttpRequestComponent::get_url_with_auth_(const Request &request, const std::string &url) {\n"
            "  if (request.username.empty() || request.password.empty())",
            1,
        ),
        (
            "this->request_->username + \":\" + this->request_->password",
            "request.username + \":\" + request.password",
            1,
        ),
        (
            "bool OtaHttpRequestComponent::http_get_md5_() {\n  if (this->request_->md5_url.empty())",
            "bool OtaHttpRequestComponent::http_get_md5_(Request &request, bool feed_loop_watchdog) {\n"
            "  if (request.md5_url.empty())",
            1,
        ),
        (
            "this->get_url_with_auth_(this->request_->md5_url)",
            "get_url_with_auth_(request, request.md5_url)",
            1,
        ),
        (
            'ESP_LOGI(TAG, "Connecting to: %s", this->request_->md5_url.c_str());',
            'ESP_LOGI(TAG, "Connecting to: %s", request.md5_url.c_str());',
            1,
        ),
        (
            "this->request_->md5_expected.resize(MD5_SIZE);",
            "request.md5_expected.resize(MD5_SIZE);",
            1,
        ),
        ("this->request_->md5_expected.data()", "request.md5_expected.data()", 1),
        (
            "                                this->parent_->get_timeout());\n  container->end();",
            "                                this->parent_->get_timeout(), feed_loop_watchdog);\n  container->end();",
            1,
        ),
    ),
    "ota_backend_esp_idf.h": (
        (
            "  OTAResponseTypes begin(size_t image_size, ota::OTAType ota_type = ota::OTA_TYPE_UPDATE_APP);",
            "  // Reserve the existing writer before signalling OTA_STARTED. begin() uses the same lock.\n"
            "  bool reserve() { return this->lock_.is_held() || this->lock_.try_acquire(); }\n"
            "  OTAResponseTypes begin(size_t image_size, ota::OTAType ota_type = ota::OTA_TYPE_UPDATE_APP);",
            1,
        ),
    ),
    "ota_backend_esp_idf.cpp": (
        ("  if (!this->lock_.try_acquire())", "  if (!this->reserve())", 1),
    ),
    "ota_esphome.cpp": (
        (
            "  // Set socket timeouts and blocking mode (see strategy table above)",
            """  [[maybe_unused]] bool ota_started = false;
#ifdef USE_ESP32
  // The handshake is authenticated here but has not started an OTA.
  // Never block the application loop on data of a refused contender.
  if (!this->backend_->reserve()) {
    this->send_error_and_cleanup_(ota::OTA_RESPONSE_ERROR_UPDATE_BUSY);
    return;
  }
#endif

  // Set socket timeouts and blocking mode (see strategy table above)""",
            1,
        ),
        (
            "  this->notify_state_(ota::OTA_STARTED, 0.0f, 0);",
            "  ota_started = true;\n  this->notify_state_(ota::OTA_STARTED, 0.0f, 0);",
            1,
        ),
        (
            "  this->cleanup_connection_();\n\n  this->status_momentary_error(5000);",
            "#ifdef USE_ESP32\n"
            "  // Release the writer only after the terminal listeners see this failure.\n"
            "  auto failed_backend = std::move(this->backend_);\n"
            "#endif\n"
            "  this->cleanup_connection_();\n\n  this->status_momentary_error(5000);",
            1,
        ),
        (
            "  this->notify_state_(ota::OTA_ERROR, 0.0f, static_cast<uint8_t>(error_code));",
            "  if (ota_started) this->notify_state_(ota::OTA_ERROR, 0.0f, static_cast<uint8_t>(error_code));",
            1,
        ),
    ),
    "http_request.h": (
        (
            "                                      uint32_t timeout_ms) {\n  size_t read_index = 0;",
            "                                      uint32_t timeout_ms, bool feed_loop_watchdog = true) {\n"
            "  size_t read_index = 0;",
            1,
        ),
        (
            "    App.feed_wdt();\n    yield();\n\n    auto result = http_read_loop_result(",
            "    if (feed_loop_watchdog) App.feed_wdt();\n    yield();\n\n    auto result = http_read_loop_result(",
            1,
        ),
    ),
    "safe_mode.cpp": (
        (
            '#include "safe_mode.h"\n',
            '#include "safe_mode.h"\n'
            '#ifdef USE_ESP32\n'
            '#include "esphome/components/ota/ota_backend.h"\n'
            '#endif\n',
            1,
        ),
        (
            "void SafeModeComponent::restart_in_safe_mode() {",
            """void SafeModeComponent::restart_in_safe_mode() {
#ifdef USE_ESP32
  ota::UpdateLock reboot_guard;
  if (!reboot_guard.try_acquire()) {
    ESP_LOGW(TAG, "Safe mode restart refused while a firmware update is active");
    return;
  }
#endif""",
            1,
        ),
    ),
    "http_request_idf.cpp": (
        (
            "#ifdef USE_ESP32\n",
            "#ifdef USE_ESP32\n#include \"esphome/components/esp32/hal.h\"\n",
            1,
        ),
        (
            "this->status_momentary_error(ERROR_DURATION_MS);",
            "if (is_main_loop_thread()) this->status_momentary_error(ERROR_DURATION_MS);",
            3,
        ),
        (
            "this->parent_->status_momentary_error(ERROR_DURATION_MS);",
            "if (is_main_loop_thread()) this->parent_->status_momentary_error(ERROR_DURATION_MS);",
            2,
        ),
        (
            "if (esp_task_wdt_status(nullptr) == ESP_OK) {",
            "if (is_main_loop_thread() && esp_task_wdt_status(nullptr) == ESP_OK) {",
            1,
        ),
    ),
}


def _transform(name: str, source: str) -> tuple[str, bool]:
    replacements = (_PATCHES if name in _PATCHES else _OTA_PATCHES)[name]
    # The include anchor is also a prefix of its replacement.
    def original_present(old: str, new: str, count: int) -> bool:
        return source.count(old) == count and new not in source

    def patched_present(old: str, new: str, count: int) -> bool:
        return source.count(new) == count and source.replace(new, "").count(old) == 0

    if all(patched_present(*replacement) for replacement in replacements):
        return source, False
    if not all(original_present(*replacement) for replacement in replacements):
        raise RuntimeError(
            f"OpenQuatt manifest URL ownership fix: unexpected {name}; "
            "review the ESPHome update worker before upgrading this compatibility patch."
        )
    for old, new, count in replacements:
        source = source.replace(old, new, count)
    return source, True



def _ota_source_path(name: str) -> tuple[str, ...]:
    if name.startswith("ota_backend_"):
        return ("ota", name)
    if name == "ota_esphome.cpp":
        return ("esphome", "ota", name)
    if name in ("http_request.h", "http_request_idf.cpp"):
        return ("http_request", name)
    if name == "safe_mode.cpp":
        return ("safe_mode", name)
    return ("http_request", "ota", name)

def _patch_generated_sources(core: Any) -> None:
    prepared = []
    for name in _PATCHES:
        path = Path(core.relative_src_path("esphome", "components", "http_request", "update", name))
        source = path.read_bytes().decode("utf-8")
        patched, changed = _transform(name, source)
        prepared.append((path, patched, changed))
    if len({changed for _, _, changed in prepared}) != 1:
        raise RuntimeError("OpenQuatt manifest URL ownership fix: partially patched update component; review both files.")
    # Validate all sources before replacing any. OTA is a separate patch group:
    # an existing generated update pair may already have the ownership fix.
    for name in _OTA_PATCHES:
        path = Path(core.relative_src_path("esphome", "components", *_ota_source_path(name)))
        patched, changed = _transform(name, path.read_bytes().decode("utf-8"))
        prepared.append((path, patched, changed))
    for path, source, changed in prepared:
        if not changed:
            continue
        # Break hard links: never mutate the installed ESPHome package.
        temporary_path = None
        try:
            with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as temporary:
                temporary_path = Path(temporary.name)
                temporary.write(source.encode("utf-8"))
            temporary_path.replace(path)
        finally:
            if temporary_path is not None:
                temporary_path.unlink(missing_ok=True)
    _LOGGER.info("OpenQuatt: current manifest validation and serialized HTTPS OTA active")


def install_update_source_patch(core: Any, writer: Any) -> None:
    """Enable the version-gated fix for this config, after copying upstream sources."""
    core.data[_ENABLED_KEY] = True
    if getattr(writer.copy_src_tree, _HOOK_MARKER, False):
        return
    original = writer.copy_src_tree

    @wraps(original)
    def copy_src_tree(*args: Any, **kwargs: Any) -> Any:
        result = original(*args, **kwargs)
        if core.data.get(_ENABLED_KEY, False):
            _patch_generated_sources(core)
        return result

    setattr(copy_src_tree, _HOOK_MARKER, True)
    writer.copy_src_tree = copy_src_tree
