#include "openquatt_ble.h"
#include "xiaomi_client.h"
#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <algorithm>
#include <array>

namespace esphome::openquatt_ble {
namespace {
OpenQuattBle* receiver{};
using Record = std::array<uint8_t, 13 + CAPACITY * 41>;
constexpr char STORE[] = "oq_ble";
constexpr char KEY[] = "config";
constexpr char MARKER[] = "state";
constexpr uint8_t DEW = 1;
constexpr uint8_t PENDING = 2;

// Keep the guard independent of the blob. Even a failed commit can change
// NVS, so a reboot must not adopt a candidate before its readback succeeds.
bool mark_storage(bool pending, bool requires_dew) {
  const uint8_t value = (pending ? PENDING : 0) | (requires_dew ? DEW : 0);
  nvs_handle_t handle{};
  if (nvs_open(STORE, NVS_READWRITE, &handle) != ESP_OK) return false;
  uint8_t stored{};
  const bool ok = nvs_set_u8(handle, MARKER, value) == ESP_OK && nvs_commit(handle) == ESP_OK &&
                  nvs_get_u8(handle, MARKER, &stored) == ESP_OK && stored == value;
  nvs_close(handle);
  return ok;
}

void put(uint8_t* dest, uint64_t value, size_t width) {
  for (size_t i = 0; i < width; ++i) {
    dest[i] = uint8_t(value);
    value >>= 8;
  }
}
uint64_t get(const uint8_t* src, size_t width) {
  uint64_t v{};
  while (width) v = (v << 8) | src[--width];
  return v;
}

Record encode(const BleConfig& c) {
  Record r{};
  r[0] = 1;
  r[1] = c.enabled;
  r[2] = c.count;
  put(&r[3], c.revision, 4);
  put(&r[7], c.room_mac, 6);
  for (size_t i = 0; i < c.count; ++i) {
    auto* p = &r[13 + 41 * i];
    const auto& s = c.paired[i];
    put(p, s.mac, 6);
    p[6] = uint8_t(s.protocol);
    p[7] = s.use_dew_point;
    std::memcpy(p + 8, s.name, sizeof(s.name));
  }
  return r;
}

bool load(BleConfig& c, bool& requires_dew) {
  requires_dew = true;
  nvs_handle_t handle{};
  auto err = nvs_open(STORE, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND) return true;
  if (err != ESP_OK) return false;
  uint8_t mark{};
  err = nvs_get_u8(handle, MARKER, &mark);
  // Existing installations can have a valid v1 config without a marker.
  const bool legacy = err == ESP_ERR_NVS_NOT_FOUND;
  if (!legacy) {
    if (err != ESP_OK || mark > (PENDING | DEW)) {
      nvs_close(handle);
      return false;
    }
    requires_dew = (mark & DEW) != 0;
    if (mark & PENDING) {
      nvs_close(handle);
      return false;
    }
  }
  Record r{};
  size_t n = r.size();
  err = nvs_get_blob(handle, KEY, r.data(), &n);
  nvs_close(handle);
  // An existing namespace without its blob is not a fresh installation.
  if (err != ESP_OK || n != r.size() || r[0] != 1 || r[1] > 1 || r[2] > CAPACITY) return false;
  c.enabled = r[1];
  c.count = r[2];
  c.revision = get(&r[3], 4);
  c.room_mac = get(&r[7], 6);
  for (size_t i = 0; i < c.count; ++i) {
    auto* p = &r[13 + 41 * i];
    if (p[7] > 1) return false;
    auto& s = c.paired[i];
    s.mac = get(p, 6);
    s.protocol = Protocol(p[6]);
    s.use_dew_point = p[7];
    std::memcpy(s.name, p + 8, sizeof(s.name));
  }
  if (!legacy && has_dew_assignment(c) != requires_dew) {
    requires_dew = true;
    return false;
  }
  return valid_config(c);
}

bool save(const BleConfig& c) {
  auto record = encode(c);
  nvs_handle_t handle{};
  if (nvs_open(STORE, NVS_READWRITE, &handle) != ESP_OK) return false;
  const bool committed =
      nvs_set_blob(handle, KEY, record.data(), record.size()) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  if (!committed || nvs_open(STORE, NVS_READONLY, &handle) != ESP_OK) return false;
  Record verify{};
  size_t size = verify.size();
  const auto status = nvs_get_blob(handle, KEY, verify.data(), &size);
  nvs_close(handle);
  return status == ESP_OK && size == verify.size() && record == verify;
}

template <typename T>
const T* find(const T* slots, size_t size, uint64_t mac, Protocol protocol) {
  for (size_t i = 0; i < size; ++i)
    if (slots[i].mac == mac && slots[i].protocol == protocol) return slots + i;
  return nullptr;
}
}  // namespace

void OpenQuattBle::setup() {
  receiver = this;
  if (state_.allocate()) {
    auto& s = state_[0];
    s.storage_unknown = !load(s.candidate, s.unknown_requires_dew);
    if (!s.storage_unknown) s.config = s.candidate;
    s.storage_error = s.storage_unknown;
    // Register the endpoint before HTTPD starts. Radio initialisation must wait
    // until the remaining network components have finished setup.
    s.start_on_first_loop = !s.storage_unknown && s.config.enabled;
  } else {
    // A failed PSRAM allocation does not imply a failed NVS read. Never
    // infer the absence of a cooling guard from unreadable settings.
    BleConfig stored{};
    if (load(stored, missing_state_requires_dew_)) missing_state_requires_dew_ = has_dew_assignment(stored);
  }
  register_http_handlers();
}

void OpenQuattBle::radio_(bool enabled) {
  auto& s = state_[0];
  if (!enabled) {
    XiaomiClient::cancel();
    s.switchbot = {};
  }
  s.radio_start.pending = enabled && !scanner_.started();
  if (s.radio_start.pending) {
    const uint32_t now = millis();
    if (!s.radio_start.due(now)) return;
    // The S3 controller may assert during init if this contiguous DMA allocation fails.
    // Include the 2 KiB startup margin used by OpenAmber; verify margin on Q hardware.
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    ESP_LOGI("openquatt_ble", "Bluetooth start: largest internal DMA block %u bytes", unsigned(largest));
    if (!s.radio_start.attempt(now, largest)) {
      ESP_LOGW("openquatt_ble", "BLE start skipped: largest internal DMA block %u bytes", unsigned(largest));
      return;
    }
  }
  scanner_.set_enabled(enabled);
  if (!s.driver_failed && scanner_.failed()) {
    s.ready = false;
    s.driver_failed = true;
    s.searching = false;
    s.discoveries = 0;
    for (auto& entry : s.paired) entry = {};
  }
}

#ifdef USE_WIFI
void OpenQuattBle::set_roaming_suppressed_(bool suppress) {
  auto* station = wifi::global_wifi_component;
  if (!station || suppress == roaming_suppressed_) return;
  if (suppress)
    station->request_roaming_suppression();
  else
    station->release_roaming_suppression();
  roaming_suppressed_ = suppress;
}
#endif

void OpenQuattBle::schedule_(const NimbleScanner::Packet& adv, bool paired) {
#ifdef USE_WIFI
  // Both schedulers run on the ESPHome loop. Keep listening during an existing scan
  // and wait for a fresh advertisement without spending an attempt or touching the cache.
  if (wifi::global_wifi_component && wifi::global_wifi_component->is_roaming_scan_active()) return;
#endif
  auto& s = state_[0];
  const auto now = millis();
  if (s.storage_unknown || s.driver_failed || now - adv.received_at > 1500 || now - s.last_resume < 1000 ||
      !scanner_.ready() || (!paired && (s.discoveries >= CAPACITY || now - s.search_start >= SEARCH_MS)))
    return;
  PollSlot* slot = nullptr;
  for (auto& p : s.polls) {
    if (p.mac == adv.address) {
      slot = &p;
      break;
    }
    if (!slot && !p.mac) slot = &p;
  }
  // Failed discoveries can fill the table. An unsaved address must never
  // block a previously saved thermometer from returning.
  if (!slot && paired) {
    for (auto& p : s.polls) {
      if (!find(s.config.paired, s.config.count, p.mac, Protocol::LYWSD03MMC)) {
        slot = &p;
        *slot = {};
        break;
      }
    }
  }
  if (!slot || now - slot->last < slot->delay || !scanner_.pause_scan()) return;
  slot->mac = adv.address;
  slot->last = now;
  slot->delay = 15000;
  s.poll_revision = s.config.revision;
  s.poll_paired = paired;
  s.poll_search = s.search_start;
  XiaomiClient::begin(adv.address, adv.rssi, slot->handle, now);
#ifdef USE_WIFI
  set_roaming_suppressed_(XiaomiClient::busy());
#endif
}

void OpenQuattBle::collect_(uint32_t now) {
  XiaomiResult result;
  if (!XiaomiClient::poll(now, result)) return;
  auto& s = state_[0];
  s.last_resume = now;
  if (s.config.revision != s.poll_revision || !s.config.enabled || s.storage_unknown ||
      (!s.poll_paired && (!s.searching || s.search_start != s.poll_search || now - s.search_start >= SEARCH_MS)))
    return;
  for (auto& p : s.polls) {
    if (p.mac != result.mac) continue;
    Frame f{};
    p.last = now;
    if (result.valid && decode_lywsd03mmc(result.payload.data(), result.payload.size(), f)) {
      p.handle = result.handle;
      p.delay = 120000;
      p.failures = 0;
      ingest_(result.mac, f, result.rssi, result.received_at);
    } else {
      p.handle = 0;
      p.delay = 5000U << std::min<unsigned>(p.failures, 4);
      if (p.failures < 4) ++p.failures;
    }
    break;
  }
}

void OpenQuattBle::observe_(const NimbleScanner::Packet& adv) {
  auto& s = state_[0];
  const auto now = adv.received_at;
  if (!valid_address(adv.address) || !s.config.enabled || s.storage_unknown || s.driver_failed) return;
  size_t index = 0;
  while (index < s.config.count && s.config.paired[index].mac != adv.address) ++index;
  const bool paired = index < s.config.count;
  if (!paired && (!s.searching || now - s.search_start >= SEARCH_MS)) return;
  Frame f{};
  const auto saved = paired ? s.config.paired[index].protocol : Protocol{};
  if ((!paired || is_switchbot(saved)) && s.switchbot.decode(adv.address, saved, adv.data.data(), adv.length, f)) {
    ingest_(adv.address, f, adv.rssi, now);
  } else if (adv.scan_response || is_switchbot(saved)) {
    return;
  } else if (decode_advertisement(adv.address, adv.data.data(), adv.length, f)) {
    ingest_(adv.address, f, adv.rssi, now);
  } else if (adv.connectable_public && (!paired || s.config.paired[index].protocol == Protocol::LYWSD03MMC) &&
             is_lywsd03mmc(adv.address, adv.data.data(), adv.length)) {
    schedule_(adv, paired);
  }
}

void OpenQuattBle::ingest_(uint64_t mac, const Frame& f, int rssi, uint32_t now) {
  auto& s = state_[0];
  size_t index = 0;
  while (index < s.config.count && s.config.paired[index].mac != mac) ++index;
  const bool paired = index < s.config.count;
  std::lock_guard guard(lock_);
  Measurement* m;
  if (paired) {
    if (s.config.paired[index].protocol != f.protocol) return;
    m = &s.paired[index];
  } else {
    size_t i = 0;
    while (i < s.discoveries && s.discovered[i].mac != mac) ++i;
    if (i == s.discoveries) {
      if (i == CAPACITY) return;
      ++s.discoveries;
    } else if (s.discovered[i].protocol != f.protocol)
      return;
    m = &s.discovered[i];
  }
  m->mac = mac;
  m->protocol = f.protocol;
  if (paired && s.config.room_mac == mac && m->have_temperature && now - m->temperature_ms > FRESH_MS &&
      (m->counter < 0 || m->counter != f.counter))
    ++s.room_generation;
  m->ingest(f, rssi, now);
}

Submit OpenQuattBle::admission_(uint32_t expected, bool reset) {
  auto* web = web_server_base::global_web_server_base;
  if (!state_ || !web || web->is_recovery_active()) return Submit::UNAVAILABLE;
  auto& s = state_[0];
  if (s.storage_unknown != reset) return Submit::UNAVAILABLE;
  if (s.command != Command::NONE) return Submit::BUSY;
  if (expected != s.config.revision) return Submit::CONFLICT;
  s.recovery_epoch = web->recovery_epoch();
  return Submit::ACCEPTED;
}
bool OpenQuattBle::observed_(const BleConfig& candidate, uint32_t now) const {
  const auto& s = state_.data()[0];
  for (size_t i = 0; i < candidate.count; ++i) {
    const auto& p = candidate.paired[i];
    const auto* old = find(s.config.paired, s.config.count, p.mac, p.protocol);
    if (old && (!p.use_dew_point || old->use_dew_point)) continue;
    const auto* d = old ? &s.paired[old - s.config.paired] : find(s.discovered, s.discoveries, p.mac, p.protocol);
    if (!s.config.enabled || !d) return false;
    const auto reading = d->read(now);
    if (!std::isfinite(reading.temperature) || (p.use_dew_point && !std::isfinite(reading.dew_point))) return false;
  }
  return true;
}

Submit OpenQuattBle::submit_config(const BleConfig& candidate, uint32_t expected_revision) {
  std::unique_lock guard(lock_, std::try_to_lock);
  if (!guard) return Submit::BUSY;
  auto admitted = admission_(expected_revision);
  if (admitted != Submit::ACCEPTED) return admitted;
  auto& s = state_[0];
  if (s.driver_failed && candidate.enabled && !s.config.enabled) return Submit::UNAVAILABLE;
  if (!valid_config(candidate) || !observed_(candidate, millis()) || expected_revision == UINT32_MAX)
    return Submit::INVALID;
  s.candidate = candidate;
  s.candidate.revision = expected_revision + 1;
  s.command = Command::CONFIG;
  return Submit::ACCEPTED;
}
Submit OpenQuattBle::submit_reset(uint32_t expected_revision) {
  std::unique_lock guard(lock_, std::try_to_lock);
  if (!guard) return Submit::BUSY;
  const auto admitted = admission_(expected_revision, true);
  if (admitted != Submit::ACCEPTED) return admitted;
  if (expected_revision == UINT32_MAX) return Submit::INVALID;
  auto& s = state_[0];
  s.candidate = {};
  s.candidate.revision = expected_revision + 1;
  s.command = Command::RESET;
  return Submit::ACCEPTED;
}
Submit OpenQuattBle::submit_scan(bool active, uint32_t expected_revision) {
  std::unique_lock guard(lock_, std::try_to_lock);
  if (!guard) return Submit::BUSY;
  const auto admitted = admission_(expected_revision);
  if (admitted != Submit::ACCEPTED) return admitted;
  auto& s = state_[0];
  if (!s.config.enabled || (active && !s.ready)) return Submit::UNAVAILABLE;
  s.command = active ? Command::START : Command::STOP;
  return Submit::ACCEPTED;
}

void OpenQuattBle::apply_(uint32_t now) {
  auto& s = state_[0];
  const auto command = s.command;
  s.command = Command::NONE;
  auto* web = web_server_base::global_web_server_base;
  if (!web || web->recovery_epoch() != s.recovery_epoch || web->is_recovery_active()) return;
  if (command == Command::START) {
    if (!s.ready || s.searching) return;
    s.searching = true;
    s.search_start = now;
    s.switchbot.clear_models();
    for (auto& p : s.polls)
      if (!find(s.config.paired, s.config.count, p.mac, Protocol::LYWSD03MMC)) p = {};
    s.discoveries = 0;
    for (auto& entry : s.discovered) entry = {};
    return;
  }
  if (command == Command::STOP) {
    if (!s.poll_paired) XiaomiClient::cancel();
    s.searching = false;
    return;
  }
  const bool reset = command == Command::RESET;
  if (reset != s.storage_unknown || !observed_(s.candidate, now)) return;
  const auto allowed = [&] { return !web->is_recovery_active() && web->recovery_epoch() == s.recovery_epoch; };
  const bool guard = reset ? s.unknown_requires_dew : has_dew_assignment(s.config) || has_dew_assignment(s.candidate);
  auto persisted = Persist::UNKNOWN;
  if (mark_storage(true, guard) && allowed()) {
    // Reset has no verified record to roll back to.
    if (reset) {
      if (save(s.candidate) && allowed()) persisted = Persist::APPLIED;
    } else {
      persisted = persist_config(s.config, s.candidate, save, allowed);
    }
    if (persisted != Persist::UNKNOWN) {
      const auto& verified = persisted == Persist::APPLIED ? s.candidate : s.config;
      if (!mark_storage(false, has_dew_assignment(verified)) || (persisted == Persist::APPLIED && !allowed())) {
        // HTTPD may have entered recovery while NVS was writing the final marker.
        // Keep the live guard even if storage also refuses the repair.
        if (!mark_storage(true, guard))
          ESP_LOGE("openquatt_ble", "Cannot verify BLE transaction marker; check settings before restart");
        persisted = Persist::UNKNOWN;
      }
    }
  }
  if (persisted != Persist::APPLIED) {
    s.storage_error = true;
    if (persisted == Persist::UNKNOWN) {
      s.storage_unknown = true;
      s.unknown_requires_dew = guard;
      ++s.room_generation;
      s.ready = s.searching = false;
      s.discoveries = 0;
      for (auto& entry : s.paired) entry = {};
      radio_(false);
    }
    return;
  }
  s.storage_unknown = s.storage_error = false;
  Measurement next[CAPACITY]{};
  if (s.config.enabled && s.candidate.enabled) {
    for (size_t i = 0; i < s.candidate.count; ++i) {
      auto& p = s.candidate.paired[i];
      auto* old = find(s.paired, s.config.count, p.mac, p.protocol);
      if (!old) old = find(s.discovered, s.discoveries, p.mac, p.protocol);
      if (old) next[i] = *old;
    }
  }
  std::copy(std::begin(next), std::end(next), s.paired);
  s.discoveries = retain_discoveries(s.discovered, s.discoveries, s.candidate, now);
  if (s.candidate.enabled != s.config.enabled) {
    s.searching = s.ready = false;
    s.discoveries = 0;
    radio_(s.candidate.enabled);
  }
  if (s.candidate.room_mac != s.config.room_mac || (!s.candidate.enabled && s.config.enabled)) ++s.room_generation;
  XiaomiClient::cancel();  // A read belongs to the revision that started it.
  s.config = s.candidate;
  for (auto& p : s.polls)
    if (!s.config.enabled || (!find(s.config.paired, s.config.count, p.mac, Protocol::LYWSD03MMC) &&
                              !find(s.discovered, s.discoveries, p.mac, Protocol::LYWSD03MMC)))
      p = {};
}

void OpenQuattBle::loop() {
  if (!state_) return;
  auto& s = state_[0];
  if (s.start_on_first_loop) {
    std::lock_guard guard(lock_);
    s.start_on_first_loop = false;
    radio_(true);
  }
  collect_(millis());
  const auto tick = millis();
  const bool searching = s.searching && tick - s.search_start < SEARCH_MS;
  bool active = searching || s.switchbot.needs_scan(s.config, s.paired, tick);
#ifdef USE_WIFI
  if (wifi::global_wifi_component && wifi::global_wifi_component->is_roaming_scan_active()) active = false;
#endif
  scanner_.service(tick, active);
  NimbleScanner::Packet packet;
  for (size_t i = 0; i < NimbleScanner::QUEUE_CAPACITY && scanner_.pop(packet); ++i) observe_(packet);
  std::lock_guard guard(lock_);
  const uint32_t now = millis();
  if (scanner_.failed() && !s.driver_failed) radio_(false);
  s.ready = !s.driver_failed && !s.storage_unknown && s.config.enabled && (scanner_.ready() || XiaomiClient::busy());
  if (s.searching && now - s.search_start >= SEARCH_MS) {
    if (!s.poll_paired) XiaomiClient::cancel();
    s.searching = false;
  }
  for (size_t i = 0; i < s.config.count; ++i) s.paired[i].expire(now);
  for (size_t i = 0; i < s.discoveries; ++i) s.discovered[i].expire(now);
  if (s.command != Command::NONE) apply_(now);
#ifdef USE_WIFI
  // Keep the reservation through disconnect. A host reset can end a read without a result.
  if (roaming_suppressed_ && !XiaomiClient::busy()) set_roaming_suppressed_(false);
#endif
  if (s.radio_start.due(millis()) && !s.driver_failed && s.config.enabled && !s.storage_unknown) radio_(true);
}

uint32_t room_generation() { return receiver && receiver->state_ ? receiver->state_[0].room_generation : 0; }
float room_temperature(uint32_t now_ms) {
  if (!receiver || !receiver->state_) return NAN;
  auto& s = receiver->state_[0];
  if (!s.config.enabled || s.storage_unknown) return NAN;
  for (size_t i = 0; i < s.config.count; ++i) {
    if (s.config.paired[i].mac == s.config.room_mac) return s.paired[i].read(now_ms).temperature;
  }
  return NAN;
}
DewPointInput dew_point(uint32_t now_ms) {
  if (!receiver) return {NAN, true};
  if (!receiver->state_) return {NAN, receiver->missing_state_requires_dew_};
  auto& s = receiver->state_[0];
  if (s.storage_unknown) return {NAN, s.unknown_requires_dew};
  return highest_dew_point(s.config, s.paired, now_ms);
}
bool OpenQuattBle::snapshot(BleSnapshot& out) {
  std::unique_lock guard(lock_, std::try_to_lock);
  if (!guard) {
    // Let a short loop update finish. Never block HTTPD on radio or NVS work.
    vTaskDelay(1);
    if (!guard.try_lock()) return false;
  }
  if (!state_) return false;
  auto& s = state_[0];
  out.config = s.config;
  out.pending = s.command != Command::NONE;
  out.storage_error = s.storage_error;
  out.storage_unknown = s.storage_unknown;
  out.driver_error = s.driver_failed;
  out.ready = s.ready;
  out.searching = s.searching;
  const uint32_t now = millis();
  const auto dew = dew_point(now);
  out.dew_required = dew.required;
  out.dew_point = dew.value;
  for (size_t i = 0; i < s.config.count; ++i) {
    out.paired[i] = s.paired[i].read(now);
    out.paired[i].mac = s.config.paired[i].mac;
    out.paired[i].protocol = s.config.paired[i].protocol;
  }
  out.discovered_count = 0;
  for (size_t i = 0; i < s.discoveries; ++i) {
    const auto& d = s.discovered[i];
    const auto reading = d.read(now);
    if (std::isfinite(reading.temperature)) out.discovered[out.discovered_count++] = reading;
  }
  return true;
}
}  // namespace esphome::openquatt_ble
