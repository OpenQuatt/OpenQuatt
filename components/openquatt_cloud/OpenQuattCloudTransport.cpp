#include "OpenQuattCloud.h"

#include <cstdio>
#include <cstring>

#include "esphome/components/network/util.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "lwip/dns.h"
#include "lwip/ip4_addr.h"
#include "lwip/tcpip.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"

namespace esphome::openquatt_cloud {

// One request, from DNS lookup to the last response byte.
static constexpr uint64_t REQUEST_DEADLINE_MS = 20000;

static uint64_t transport_ms() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000ULL; }

void OpenQuattCloud::worker_entry_(void* argument) {
  auto* self = static_cast<OpenQuattCloud*>(argument);
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (self->phase_.load(std::memory_order_acquire) != Phase::REQUESTED) continue;
    auto& state = self->storage_[0];
    const uint64_t started = transport_ms();
    state.internal_largest_low = 0;
    switch (state.job) {
      case Job::REGISTER:
        state.result_ok = self->register_job_();
        break;
      case Job::PAIR_CODE:
        state.result_ok = self->pair_code_job_();
        break;
      case Job::UNREGISTER:
        state.result_ok = self->unregister_job_();
        break;
    }
    self->wipe_scratch_();
    // The jobs destroyed TLS and the socket on every path. Release here, not in the main
    // loop: HTTP OTA may block the main loop while waiting for the slot.
    release_https_slot_();
    state.duration_ms = static_cast<uint32_t>(transport_ms() - started);
    state.stack_free = uxTaskGetStackHighWaterMark(nullptr);
    self->phase_.store(Phase::READY, std::memory_order_release);
  }
}

bool OpenQuattCloud::fail_(const char* error, int http_status) {
  auto& state = storage_[0];
  state.error = error;
  state.http_status = http_status;
  return false;
}

void OpenQuattCloud::wipe_scratch_() {
  auto& state = storage_[0];
  mbedtls_platform_zeroize(state.request, sizeof(state.request));
  mbedtls_platform_zeroize(state.response, sizeof(state.response));
  mbedtls_platform_zeroize(state.tls_chunk, sizeof(state.tls_chunk));
  mbedtls_platform_zeroize(&state.registration, sizeof(state.registration));
}

bool OpenQuattCloud::cancelled_() const {
  const auto& state = storage_[0];
  const uint64_t now = transport_ms();
  return cancel_.load(std::memory_order_acquire) || now < state.request_ms ||
         now - state.request_ms >= REQUEST_DEADLINE_MS;
}

void OpenQuattCloud::sample_transport_memory_() {
  const uint32_t block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  auto& low = storage_[0].internal_largest_low;
  if (low == 0 || block < low) low = block;
}

// ---------------------------------------------------------------------------
// Jobs
// ---------------------------------------------------------------------------

bool OpenQuattCloud::register_job_() {
  auto& state = storage_[0];
  char body[160];
  policy::Buffer json(body, sizeof(body));
  json.append(R"({"firmware_version":)");
  policy::append_json_string(json, firmware_version_);
  json.append(R"(,"hardware_profile":)");
  policy::append_json_string(json, hardware_profile_);
  json.append_char('}');
  policy::Buffer request(state.request, sizeof(state.request));
  if (!json.ok() || !policy::build_request(request, policy::kRegister, host_, firmware_version_, body)) {
    return fail_("request_too_large");
  }
  policy::HttpResponse response;
  if (!https_exchange_(request.length(), response)) return false;
  if (response.status == 429) return fail_("rate_limited", response.status);
  if (response.status != 201) return fail_("http_rejected", response.status);
  if (!policy::parse_registration(response.body, response.body_length, state.registration)) {
    return fail_("response_invalid", response.status);
  }

  auto& record = state.job_record;
  std::memset(&record, 0, sizeof(record));
  record.magic = policy::kRecordMagic;
  record.version = policy::kRecordVersion;
  record.enabled = 1;
  std::memcpy(record.device_id, state.registration.device_id, sizeof(record.device_id));
  std::memcpy(record.secret, state.registration.secret, sizeof(record.secret));
  std::memcpy(record.mqtt_host, state.registration.mqtt_host, sizeof(record.mqtt_host));
  record.mqtt_port = state.registration.mqtt_port;
  std::memcpy(state.job_code, state.registration.pairing_code, sizeof(state.job_code));
  if (!policy::valid_record(record)) return fail_("response_invalid", response.status);
  // Not registered until the credentials are durable: a reboot must not lose them.
  return save_record_(record);
}

bool OpenQuattCloud::pair_code_job_() {
  auto& state = storage_[0];
  const auto& record = state.job_record;
  policy::Buffer request(state.request, sizeof(state.request));
  if (!policy::build_request(request, policy::kPairingCode, host_, firmware_version_, "{}", record.device_id,
                             record.secret)) {
    return fail_("request_too_large");
  }
  policy::HttpResponse response;
  if (!https_exchange_(request.length(), response)) return false;
  if (response.status == 401) return fail_("unauthorized", response.status);
  if (response.status == 429) return fail_("rate_limited", response.status);
  if (response.status != 201) return fail_("http_rejected", response.status);
  if (!policy::parse_pairing_code(response.body, response.body_length, state.job_code, sizeof(state.job_code))) {
    return fail_("response_invalid", response.status);
  }
  return true;
}

// Asks the cloud to forget the controller, then always clears the local record.
bool OpenQuattCloud::unregister_job_() {
  auto& state = storage_[0];
  const auto& record = state.job_record;
  state.remote_removed = false;
  if (policy::valid_record(record) && network::is_connected() && clock_ != nullptr && clock_->now().is_valid()) {
    policy::Buffer request(state.request, sizeof(state.request));
    policy::HttpResponse response;
    if (policy::build_request(request, policy::kUnregister, host_, firmware_version_, nullptr, record.device_id,
                              record.secret) &&
        https_exchange_(request.length(), response)) {
      // 401 and 404: the cloud no longer knows these credentials, which is the goal.
      state.remote_removed = response.status == 204 || response.status == 401 || response.status == 404;
    }
  }
  return erase_record_();
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------

bool OpenQuattCloud::save_record_(const policy::Record& record) {
  auto& state = storage_[0];
  nvs_handle_t handle;
  if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return fail_("persistence_failed");
  const bool written = nvs_set_blob(handle, kNvsKey, &record, sizeof(record)) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  if (!written) return fail_("persistence_failed");

  // Verify the durable bytes. The response buffer is no longer needed at this point.
  static_assert(sizeof(state.response) >= sizeof(policy::Record), "verification scratch too small");
  size_t size = sizeof(policy::Record);
  bool verified = false;
  if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) == ESP_OK) {
    verified = nvs_get_blob(handle, kNvsKey, state.response, &size) == ESP_OK && size == sizeof(policy::Record) &&
               std::memcmp(state.response, &record, sizeof(policy::Record)) == 0;
    nvs_close(handle);
  }
  mbedtls_platform_zeroize(state.response, sizeof(policy::Record));
  return verified ? true : fail_("persistence_failed");
}

bool OpenQuattCloud::erase_record_() {
  nvs_handle_t handle;
  if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return fail_("persistence_failed");
  const esp_err_t erased = nvs_erase_key(handle, kNvsKey);
  const bool ok = (erased == ESP_OK || erased == ESP_ERR_NVS_NOT_FOUND) && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok ? true : fail_("persistence_failed");
}

// ---------------------------------------------------------------------------
// DNS (asynchronous lwIP lookup; esp-tls getaddrinfo cannot be cancelled)
// ---------------------------------------------------------------------------

void OpenQuattCloud::dns_complete_(const char*, const ip_addr_t* address, void* argument) {
  auto* self = static_cast<OpenQuattCloud*>(argument);
  self->dns_address_.store(address && IP_IS_V4(address) ? ip_2_ip4(address)->addr : 0, std::memory_order_relaxed);
  self->dns_done_.store(true, std::memory_order_release);
}

void OpenQuattCloud::dns_start_(void* argument) {
  auto* self = static_cast<OpenQuattCloud*>(argument);
  ip_addr_t address{};
  const err_t result =
      dns_gethostbyname_addrtype(self->dns_host_, &address, dns_complete_, self, LWIP_DNS_ADDRTYPE_IPV4);
  if (result == ERR_OK)
    dns_complete_(self->dns_host_, &address, self);
  else if (result != ERR_INPROGRESS)
    dns_complete_(self->dns_host_, nullptr, self);
}

bool OpenQuattCloud::resolve_dns_(const char* hostname, uint32_t& address) {
  ip4_addr_t literal{};
  if (ip4addr_aton(hostname, &literal)) {
    address = literal.addr;
    return true;
  }
  // A cancelled lookup may still be queued in lwIP. Never rewrite its hostname storage until
  // its callback has completed.
  if (dns_outstanding_ && !dns_done_.load(std::memory_order_acquire)) return fail_("dns_failed");
  std::strncpy(dns_host_, hostname, sizeof(dns_host_) - 1);
  dns_host_[sizeof(dns_host_) - 1] = '\0';
  dns_outstanding_ = true;
  dns_done_.store(false, std::memory_order_relaxed);
  dns_address_.store(0, std::memory_order_relaxed);
  if (tcpip_try_callback(dns_start_, this) != ERR_OK) {
    dns_outstanding_ = false;
    return fail_("dns_failed");
  }
  while (!dns_done_.load(std::memory_order_acquire)) {
    if (cancelled_()) return false;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  dns_outstanding_ = false;
  address = dns_address_.load(std::memory_order_relaxed);
  if (address == 0) return fail_("dns_failed");
  return !cancelled_();
}

// ---------------------------------------------------------------------------
// TLS
// ---------------------------------------------------------------------------

bool OpenQuattCloud::tls_write_(::esp_tls* tls, const char* data, size_t length) {
  size_t sent = 0;
  while (sent < length) {
    if (cancelled_()) return false;
    const ssize_t count = esp_tls_conn_write(tls, data + sent, length - sent);
    sample_transport_memory_();
    if (count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    if (count <= 0) return false;
    sent += static_cast<size_t>(count);
  }
  return true;
}

// Returns >0 bytes read, 0 when the peer closed and <0 on error or cancel.
int OpenQuattCloud::tls_read_(::esp_tls* tls, char* data, size_t size) {
  for (;;) {
    if (cancelled_()) return -1;
    const ssize_t count = esp_tls_conn_read(tls, data, size);
    sample_transport_memory_();
    if (count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    return static_cast<int>(count);
  }
}

// Sends state.request and reads the whole response into state.response.
bool OpenQuattCloud::https_exchange_(size_t request_length, policy::HttpResponse& response) {
  auto& state = storage_[0];
  bool ok = false;
  esp_tls_t* tls = nullptr;
  size_t received = 0;
  do {
    uint32_t address = 0;
    if (!resolve_dns_(host_, address)) break;
    ip4_addr_t ipv4{};
    ipv4.addr = address;
    char numeric_address[16];
    if (!ip4addr_ntoa_r(&ipv4, numeric_address, sizeof(numeric_address))) {
      fail_("dns_failed");
      break;
    }
    // Numeric connect avoids the synchronous getaddrinfo inside esp-tls. The configured
    // hostname remains both SNI and certificate identity.
    esp_tls_cfg_t tls_config{};
    tls_config.non_block = true;
    tls_config.timeout_ms = 50;
    tls_config.common_name = host_;
    tls_config.crt_bundle_attach = esp_crt_bundle_attach;
    tls = esp_tls_init();
    sample_transport_memory_();
    if (tls == nullptr) {
      fail_("tls_allocation_failed");
      break;
    }
    int connected = 0;
    while (!cancelled_() && connected == 0) {
      connected = esp_tls_conn_new_async(numeric_address, std::strlen(numeric_address), 443, &tls_config, tls);
      sample_transport_memory_();
      if (connected == 0) vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (connected != 1) {
      fail_("tls_connect_failed");
      break;
    }
    if (!tls_write_(tls, state.request, request_length)) {
      fail_("tls_write_failed");
      break;
    }
    // Read until the response is complete or the server closes the connection.
    bool failed = false;
    while (!policy::response_complete(state.response, received)) {
      const int count = tls_read_(tls, state.tls_chunk, sizeof(state.tls_chunk));
      if (count < 0) {
        failed = true;
        fail_("tls_read_failed");
        break;
      }
      if (count == 0) break;
      if (static_cast<size_t>(count) > sizeof(state.response) - 1 - received) {
        failed = true;
        fail_("response_too_large");
        break;
      }
      std::memcpy(state.response + received, state.tls_chunk, static_cast<size_t>(count));
      received += static_cast<size_t>(count);
      state.response[received] = '\0';
    }
    if (failed) break;
    if (!policy::parse_response(state.response, received, response)) {
      fail_("response_invalid");
      break;
    }
    ok = true;
  } while (false);
  // Only this worker owns and destroys TLS and the socket, including after cancel.
  if (tls != nullptr) esp_tls_conn_destroy(tls);
  mbedtls_platform_zeroize(state.request, sizeof(state.request));
  if (!ok && cancelled_()) {
    return fail_(cancel_.load(std::memory_order_acquire) ? "cancelled" : "deadline");
  }
  return ok;
}

}  // namespace esphome::openquatt_cloud
