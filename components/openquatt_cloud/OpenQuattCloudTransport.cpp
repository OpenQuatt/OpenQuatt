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
// The check-in session closes after this long without a check-in (the cloud asks every 5-30 s).
static constexpr uint64_t SESSION_IDLE_MS = 90000;
// A kept-open session that sends nothing back this long is treated as dropped (a NAT that forgot
// it) and replaced within the same request deadline.
static constexpr uint32_t STALE_FIRST_BYTE_MS = 8000;

static uint64_t transport_ms() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000ULL; }

// Shared HTTPS worker: runs a requested job, otherwise checks whether the idle session should
// close. It is called after every wake-up (OTA, pause and shutdown wake it at once) and at least
// every HttpsWorker::IDLE_POLL_MS.
void OpenQuattCloud::https_worker_service() {
  if (phase_.load(std::memory_order_acquire) != Phase::REQUESTED) {
    close_idle_session_();
    return;
  }
  auto& state = storage_[0];
  const uint64_t started = transport_ms();
  state.internal_largest_low = 0;
  // At most one TLS session at a time: the one-shot jobs open their own connection.
  if (state.job == Job::REGISTER || state.job == Job::PAIR_CODE || state.job == Job::UNREGISTER) close_session_();
  switch (state.job) {
    case Job::REGISTER:
      state.result_ok = register_job_();
      break;
    case Job::PAIR_CODE:
      state.result_ok = pair_code_job_();
      break;
    case Job::UNREGISTER:
      state.result_ok = unregister_job_();
      break;
    case Job::CHECK_IN:
      state.result_ok = check_in_job_();
      break;
    case Job::LEARNING:
      state.result_ok = learning_job_();
      break;
  }
  wipe_scratch_();
  // One-shot jobs destroyed TLS and the socket on every path; a check-in may keep its session
  // for the next one, together with the slot. Release here, not in the main loop: HTTP OTA may
  // block the main loop while waiting for the slot.
  if (cancel_.load(std::memory_order_acquire)) close_session_();
  if (session_ == nullptr) release_slot_();
  state.duration_ms = static_cast<uint32_t>(transport_ms() - started);
  state.stack_free = uxTaskGetStackHighWaterMark(nullptr);
  phase_.store(Phase::READY, std::memory_order_release);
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
  mbedtls_platform_zeroize(&state.rotated, sizeof(state.rotated));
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

// Sends the status and answers on the kept-open session. A session that fails before any reply
// byte arrived (closed or dropped while idle) is replaced once; after a partial reply the cloud
// may already have handled the check-in, so it is not sent again.
bool OpenQuattCloud::check_in_job_() {
  auto& state = storage_[0];
  const auto& record = state.job_record;
  const size_t body_length = std::strlen(state.body);
  policy::Buffer head(state.request, sizeof(state.request));
  if (!policy::build_request_head(head, policy::kCheckIn, host_, firmware_version_, body_length, record.device_id,
                                  record.secret, true)) {
    return fail_("request_too_large");
  }
  policy::HttpResponse response;
  bool closes = false;
  bool exchanged = false;
  for (int attempt = 0; attempt < 2 && !exchanged; ++attempt) {
    const bool reused = session_ != nullptr;
    if (!reused && !connect_(session_)) break;
    bool answered = false;
    exchanged = exchange_(session_, head.length(), state.body, body_length, true, reused ? STALE_FIRST_BYTE_MS : 0,
                          response, closes, answered);
    if (!exchanged) {
      close_session_();
      if (!reused || answered || cancelled_()) break;
    }
  }
  mbedtls_platform_zeroize(state.request, sizeof(state.request));
  if (!exchanged) {
    if (cancelled_()) return fail_(cancel_.load(std::memory_order_acquire) ? "cancelled" : "deadline");
    return false;
  }
  session_used_ms_ = transport_ms();
  if (closes) close_session_();
  if (response.status == 401) return fail_("unauthorized", response.status);
  if (response.status == 429) return fail_("rate_limited", response.status);
  if (response.status != 200) return fail_("http_rejected", response.status);
  return apply_check_in_reply_(response);
}

// The learning upload goes over the check-in session, like a check-in, and expects 204.
bool OpenQuattCloud::learning_job_() {
  auto& state = storage_[0];
  const auto& record = state.job_record;
  const char* body = learning_body_.data();
  const size_t body_length = learning_length_;
  if (body == nullptr || body_length == 0) return fail_("request_too_large");
  policy::Buffer head(state.request, sizeof(state.request));
  if (!policy::build_request_head(head, policy::kLearning, host_, firmware_version_, body_length, record.device_id,
                                  record.secret, true)) {
    return fail_("request_too_large");
  }
  policy::HttpResponse response;
  bool closes = false;
  bool exchanged = false;
  for (int attempt = 0; attempt < 2 && !exchanged; ++attempt) {
    const bool reused = session_ != nullptr;
    if (!reused && !connect_(session_)) break;
    bool answered = false;
    exchanged = exchange_(session_, head.length(), body, body_length, true, reused ? STALE_FIRST_BYTE_MS : 0, response,
                          closes, answered);
    if (!exchanged) {
      close_session_();
      if (!reused || answered || cancelled_()) break;
    }
  }
  mbedtls_platform_zeroize(state.request, sizeof(state.request));
  if (!exchanged) {
    if (cancelled_()) return fail_(cancel_.load(std::memory_order_acquire) ? "cancelled" : "deadline");
    return false;
  }
  session_used_ms_ = transport_ms();
  if (closes) close_session_();
  if (response.status == 401) return fail_("unauthorized", response.status);
  if (response.status == 429) return fail_("rate_limited", response.status);
  if (response.status != 204) return fail_("http_rejected", response.status);
  return true;
}

// Kept out of check_in_job_ so its locals are not on the stack during the TLS handshake. A new
// secret is durable before the main loop uses it; the cloud keeps sending it until then.
__attribute__((noinline)) bool OpenQuattCloud::apply_check_in_reply_(const policy::HttpResponse& response) {
  auto& state = storage_[0];
  if (!policy::parse_check_in_reply(response.body, response.body_length, state.reply)) {
    return fail_("response_invalid", response.status);
  }
  const char* secret = state.reply.new_secret;
  if (secret[0] == '\0' || std::strcmp(secret, state.job_record.secret) == 0) {
    mbedtls_platform_zeroize(state.reply.new_secret, sizeof(state.reply.new_secret));
    return true;
  }
  auto& rotated = state.rotated;
  rotated = state.job_record;
  std::memset(rotated.secret, 0, sizeof(rotated.secret));
  std::memcpy(rotated.secret, secret, std::strlen(secret));
  mbedtls_platform_zeroize(state.reply.new_secret, sizeof(state.reply.new_secret));
  const bool saved = policy::valid_record(rotated) ? save_record_(rotated) : fail_("response_invalid", response.status);
  if (saved) {
    state.job_record = rotated;
    state.secret_rotated = true;
  }
  mbedtls_platform_zeroize(&rotated, sizeof(rotated));
  return saved;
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

// Returns >0 bytes read, 0 when the peer closed, -1 on error or cancel and -2 once
// `give_up_ms` (when set) has passed without data.
int OpenQuattCloud::tls_read_(::esp_tls* tls, char* data, size_t size, uint64_t give_up_ms) {
  for (;;) {
    if (cancelled_()) return -1;
    if (give_up_ms != 0 && transport_ms() >= give_up_ms) return -2;
    const ssize_t count = esp_tls_conn_read(tls, data, size);
    sample_transport_memory_();
    if (count == ESP_TLS_ERR_SSL_WANT_READ || count == ESP_TLS_ERR_SSL_WANT_WRITE) {
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    return static_cast<int>(count);
  }
}

// The main loop takes the slot before it starts a job and only the job's own end or the idle
// close (never during a job) gives it back, so it is held here. Never wait for it: the holder's
// job may be queued behind this one on the shared worker.
bool OpenQuattCloud::ensure_slot_() { return slot_owned_.load(std::memory_order_acquire) ? true : fail_("https_busy"); }

// Resolves the host and opens a TLS connection, under the HTTPS slot. On failure `tls` stays null.
bool OpenQuattCloud::connect_(::esp_tls*& tls) {
  tls = nullptr;
  if (!ensure_slot_()) return false;
  uint32_t address = 0;
  if (!resolve_dns_(host_, address)) return false;
  ip4_addr_t ipv4{};
  ipv4.addr = address;
  char numeric_address[16];
  if (!ip4addr_ntoa_r(&ipv4, numeric_address, sizeof(numeric_address))) return fail_("dns_failed");
  // Numeric connect avoids the synchronous getaddrinfo inside esp-tls. The configured
  // hostname remains both SNI and certificate identity.
  esp_tls_cfg_t tls_config{};
  tls_config.non_block = true;
  tls_config.timeout_ms = 50;
  tls_config.common_name = host_;
  tls_config.crt_bundle_attach = esp_crt_bundle_attach;
  esp_tls_t* connection = esp_tls_init();
  sample_transport_memory_();
  if (connection == nullptr) return fail_("tls_allocation_failed");
  int connected = 0;
  while (!cancelled_() && connected == 0) {
    connected = esp_tls_conn_new_async(numeric_address, std::strlen(numeric_address), 443, &tls_config, connection);
    sample_transport_memory_();
    if (connected == 0) vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (connected != 1) {
    esp_tls_conn_destroy(connection);
    return fail_("tls_connect_failed");
  }
  tls = connection;
  return true;
}

// Writes state.request[0..head_length) and the body, then reads one response into
// state.response. With keep_alive the response must end by its length; otherwise the server
// closing the connection also ends it. `answered` turns true with the first response byte;
// `first_byte_ms` (when set) limits the wait for it.
bool OpenQuattCloud::exchange_(::esp_tls* tls, size_t head_length, const char* body, size_t body_length,
                               bool keep_alive, uint32_t first_byte_ms, policy::HttpResponse& response, bool& closes,
                               bool& answered) {
  auto& state = storage_[0];
  closes = !keep_alive;
  answered = false;
  if (!tls_write_(tls, state.request, head_length) || (body_length > 0 && !tls_write_(tls, body, body_length))) {
    return fail_("tls_write_failed");
  }
  size_t received = 0;
  state.response[0] = '\0';
  const uint64_t give_up_ms = first_byte_ms != 0 ? transport_ms() + first_byte_ms : 0;
  while (!policy::response_complete(state.response, received)) {
    const int count = tls_read_(tls, state.tls_chunk, sizeof(state.tls_chunk), received == 0 ? give_up_ms : 0);
    if (count == -2) return fail_("connection_stale");
    if (count < 0) return fail_("tls_read_failed");
    if (count == 0) {
      if (keep_alive) return fail_("connection_closed");
      closes = true;
      break;
    }
    answered = true;
    if (static_cast<size_t>(count) > sizeof(state.response) - 1 - received) return fail_("response_too_large");
    std::memcpy(state.response + received, state.tls_chunk, static_cast<size_t>(count));
    received += static_cast<size_t>(count);
    state.response[received] = '\0';
  }
  if (keep_alive && policy::response_closes(state.response, received)) closes = true;
  if (!policy::parse_response(state.response, received, response)) return fail_("response_invalid");
  return true;
}

// Sends state.request on a new connection and reads the whole response into state.response.
bool OpenQuattCloud::https_exchange_(size_t request_length, policy::HttpResponse& response) {
  esp_tls_t* tls = nullptr;
  bool closes = true;
  bool answered = false;
  const bool ok = connect_(tls) && exchange_(tls, request_length, nullptr, 0, false, 0, response, closes, answered);
  // Only this worker owns and destroys TLS and the socket, including after cancel.
  if (tls != nullptr) esp_tls_conn_destroy(tls);
  mbedtls_platform_zeroize(storage_[0].request, sizeof(storage_[0].request));
  if (!ok && cancelled_()) {
    return fail_(cancel_.load(std::memory_order_acquire) ? "cancelled" : "deadline");
  }
  return ok;
}

void OpenQuattCloud::close_session_() {
  if (session_ == nullptr) return;
  esp_tls_conn_destroy(session_);
  session_ = nullptr;
}

// Between jobs: an OTA, a service hold or shutdown (all set cancel_), another HTTPS user
// waiting for the slot, or a quiet period closes the session and frees the slot. Not while the
// main loop is between its look at slot_owned_ and the job it starts: that job relies on the slot.
void OpenQuattCloud::close_idle_session_() {
  if (session_ == nullptr) return;
  if (!cancel_.load(std::memory_order_acquire) && !slot_wanted_() &&
      transport_ms() - session_used_ms_ < SESSION_IDLE_MS) {
    return;
  }
  if (slot_gate_.exchange(true, std::memory_order_acquire)) return;  // Next poll.
  if (phase_.load(std::memory_order_acquire) != Phase::REQUESTED) {
    close_session_();
    release_slot_();
  }
  slot_gate_.store(false, std::memory_order_release);
}

}  // namespace esphome::openquatt_cloud
