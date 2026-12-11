// Actual generated lifecycle and client path; no hardware, RTOS or network I/O.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "WeatherHttpsSlot.h"

#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)

uint32_t clock_ms = 0;
unsigned get_calls = 0, writes = 0, starts = 0, errors = 0, completed = 0, image_closes = 0, reboots = 0;
int image_status = 200;
bool other_writer = false, writer_held = false, worker_context = false, image_tls_live = false;
std::string fetched_url;
uint32_t millis() { return clock_ms; }
void delay(uint32_t ms) { clock_ms += ms; }
unsigned uxTaskGetStackHighWaterMark(void*) { return 900; }
struct Application {
  void safe_reboot() {
    assert(!worker_context);
    ++reboots;
  }
} App;

namespace esphome::openquatt_weather {
struct TestWorker {
  bool available{true}, accept_job{true};
  void (*job)(void*){};
  void* argument{};
  bool start() { return available; }
  bool submit_if_started(void (*callback)(void*), void* context) {
    if (!accept_job) return false;
    assert(job == nullptr && !worker_context);
    job = callback;
    argument = context;
    return true;
  }
  void run() {
    assert(job != nullptr);
    auto callback = job;
    job = nullptr;
    worker_context = true;
    callback(argument);
    worker_context = false;
  }
} tariff_manifest_worker;
}  // namespace esphome::openquatt_weather

namespace esphome {
namespace ota {
enum OTAState { OTA_STARTED, OTA_IN_PROGRESS, OTA_COMPLETED, OTA_ERROR };
constexpr uint8_t OTA_RESPONSE_OK = 0, OTA_RESPONSE_ERROR_UNKNOWN = 139, OTA_RESPONSE_ERROR_UPDATE_BUSY = 147;
struct TestBackend {
  bool reserved{false};
  bool reserve() {
    if (other_writer || writer_held) return false;
    reserved = writer_held = true;
    return true;
  }
  ~TestBackend() {
    if (reserved) writer_held = false;
  }
};
using OTABackendPtr = std::unique_ptr<TestBackend>;
OTABackendPtr make_ota_backend() { return std::make_unique<TestBackend>(); }
struct Listener {
  unsigned local_errors{};
  void on_ota_state(OTAState state, float, uint8_t) {
    assert(state == OTA_ERROR && !worker_context);
    ++local_errors;
  }
};
}  // namespace ota
namespace http_request {
constexpr uint8_t OTA_CONNECTION_ERROR = 131, OTA_BAD_URL = 17;
constexpr int HTTP_STATUS_OK = 200;
struct Container {
  int status_code;
  void end() {
    assert(image_tls_live && worker_context);
    assert(!openquatt_weather::https_slot.try_acquire());
    image_tls_live = false;
    ++image_closes;
  }
};
std::shared_ptr<Container> image_get(const std::string& url) {
  assert(worker_context && writer_held);
  ++get_calls;
  fetched_url = url;
  if (image_status == -1) return nullptr;
  image_tls_live = true;
  return std::make_shared<Container>(Container{image_status});
}
class OtaHttpRequestComponent {
 public:
  struct Request {
    std::string url, md5_computed, md5_expected;
  };
  std::unique_ptr<Request> request_, download_;
  ota::OTABackendPtr download_backend_;
  std::atomic<int> download_result_{-1}, download_progress_{-1};
  uint32_t admission_started_{0};
  bool download_submitted_{false};
  uint8_t response = 139;
  std::function<void()> tick;
  ota::Listener local;
  std::vector<ota::Listener*> state_listeners_{&local};
  Request& get_request() {
    if (!request_) request_ = std::make_unique<Request>();
    return *request_;
  }
  void set_url(const std::string& value) { get_request().url = value; }
  void set_md5(const std::string& value) { get_request().md5_expected = value; }
  void set_interval(const char*, uint32_t interval, std::function<void()> callback) {
    assert(!worker_context && interval == 100);
    tick = std::move(callback);
  }
  void cancel_interval(const char*) {
    assert(!worker_context);
    tick = nullptr;
  }
  void service() {
    auto callback = tick;
    assert(callback);
    callback();
  }
  void notify_state_(ota::OTAState state, float, uint8_t) {
    assert(!worker_context && writer_held);
    if (state == ota::OTA_STARTED) ++starts;
    if (state == ota::OTA_ERROR) ++errors;
    if (state == ota::OTA_COMPLETED) ++completed;
  }
  uint8_t do_ota_(Request&, ota::OTABackendPtr&, std::atomic<int>*);
  static void run_download_(void*);
  void service_download_();
  void finish_(uint8_t);
  void reject_(uint8_t);
  void flash();
};

// GENERATED_FLASH

uint8_t OtaHttpRequestComponent::do_ota_(Request& request, ota::OTABackendPtr& backend, std::atomic<int>* progress) {
  assert(backend && backend->reserved);
  auto container = image_get(request.url);
  // GENERATED_IMAGE_ERROR
  ++writes;
  container->end();
  request.md5_computed = "worker result";
  progress->store(1000, std::memory_order_relaxed);
  return response;
}
}  // namespace http_request
namespace update {
enum UpdateState { UPDATE_STATE_AVAILABLE, UPDATE_STATE_INSTALLING };
}  // namespace update
namespace http_request {
class HttpRequestUpdate {
 public:
  update::UpdateState state_ = update::UPDATE_STATE_AVAILABLE;
  OtaHttpRequestComponent* ota_parent_;
  struct {
    std::string md5 = "digest", firmware_url = "https://example.org/firmware.bin";
  } update_info;
  std::function<void()> queued;
  void publish_state() {}
  void defer(std::function<void()>&& action) { queued = std::move(action); }
  void perform(bool force);
};

// GENERATED_PERFORM
}  // namespace http_request
}  // namespace esphome

using namespace esphome::http_request;
using esphome::openquatt_weather::https_slot;
using esphome::openquatt_weather::tariff_manifest_worker;

void dispatch(bool update_path, OtaHttpRequestComponent& ota) {
  if (update_path) {
    HttpRequestUpdate update;
    update.ota_parent_ = &ota;
    update.perform(false);
    assert(update.queued && update.state_ == esphome::update::UPDATE_STATE_INSTALLING);
    update.queued();
  } else {
    ota.set_url("https://example.org/firmware.bin");
    ota.set_md5("digest");
    ota.flash();
  }
}

void assert_released(OtaHttpRequestComponent& ota) {
  assert(!ota.tick && !ota.download_ && !writer_held && !image_tls_live);
  assert(https_slot.try_acquire());
  https_slot.release();
}

int main() {
  for (bool update_path : {false, true}) {
    OtaHttpRequestComponent ota;
    clock_ms = update_path ? UINT32_MAX - 250 : 0U;
    assert(https_slot.try_acquire_weather());
    dispatch(update_path, ota);
    assert(ota.tick && writer_held && tariff_manifest_worker.job == nullptr && get_calls == 0);
    clock_ms += 500;
    https_slot.release();  // Close the competing handshake without blocking the main loop.
    ota.service();
    assert(tariff_manifest_worker.job != nullptr && get_calls == 0);
    ota.set_url("https://example.org/another.bin");
    ota.flash();  // Cannot race or replace an admitted request.
    tariff_manifest_worker.run();
    assert(errors == 0 && writer_held);  // Terminal callbacks are on the next main tick.
    ota.service();
    assert(fetched_url == "https://example.org/firmware.bin");
    assert(get_calls == 1 && writes == 1 && image_closes == 1 && starts == 1 && errors == 1 && reboots == 0);
    assert_released(ota);
    starts = get_calls = writes = errors = image_closes = 0;

    // Admission timeout must not touch the busy TLS client's ownership.
    assert(https_slot.try_acquire_weather());
    dispatch(update_path, ota);
    clock_ms += 1999;
    ota.service();
    assert(writer_held && errors == 0);
    clock_ms += 1;
    ota.service();
    assert(!writer_held && !ota.tick && get_calls == 0 && errors == 1);
    assert(!https_slot.try_acquire());
    https_slot.release();

    // Busy writer isn't a START/ERROR for the real owner (local status only).
    const unsigned before = starts;
    other_writer = true;
    dispatch(update_path, ota);
    other_writer = false;
    assert(starts == before && errors == 1 && ota.local.local_errors == 1);
    assert_released(ota);

    for (bool available : {false, true}) {
      tariff_manifest_worker.available = available;
      tariff_manifest_worker.accept_job = false;
      unsigned failures = errors;
      dispatch(update_path, ota);
      assert(errors == failures + 1 && get_calls == 0);
      assert_released(ota);
    }
    tariff_manifest_worker.accept_job = true;

    for (int rejected_status : {404, 500, -1}) {
      image_status = rejected_status;
      get_calls = writes = image_closes = 0;
      dispatch(update_path, ota);
      tariff_manifest_worker.run();
      ota.service();
      assert(get_calls == 1 && writes == 0);
      assert(image_closes == (rejected_status == -1 ? 0U : 1U));
      assert_released(ota);
    }
    image_status = 200;
    ota.response = esphome::ota::OTA_RESPONSE_OK;
    dispatch(update_path, ota);
    tariff_manifest_worker.run();
    assert(completed == 0 && reboots == 0);
    ota.service();
    assert(completed == 1 && reboots == 1);
    assert_released(ota);
    starts = errors = get_calls = writes = image_closes = completed = reboots = 0;
  }
}
