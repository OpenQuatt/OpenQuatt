#include <ctime>
#include <sys/time.h>
#include "FixedElectricityTariff.h"

#include <array>
#include <bitset>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace esphome::openquatt_energy_history::costs::energyzero {
enum class Carrier { ELECTRICITY, GAS };
}

namespace costs = esphome::openquatt_energy_history::costs;

struct httpd_req_t {
  uint32_t from;
  std::string rate;
  std::string body;
  bool no_store{false};
};
static void httpd_resp_set_type(httpd_req_t*, const char* type) { assert(std::strcmp(type, "application/json") == 0); }
static void httpd_resp_set_hdr(httpd_req_t* req, const char* key, const char* value) {
  req->no_store = std::strcmp(key, "Cache-Control") == 0 && std::strcmp(value, "no-store") == 0;
}
static void httpd_resp_sendstr(httpd_req_t* req, const char* body) {
  assert(req->no_store && req->body.empty());
  req->body = body;
}
static uint32_t read_query_date_key(httpd_req_t* req, const char* key) {
  assert(std::strcmp(key, "from") == 0);
  return req->from;
}
static bool read_query_value(httpd_req_t* req, const char*, char* value, size_t size) {
  if (req->rate.size() >= size) return false;
  std::strcpy(value, req->rate.c_str());
  return true;
}

struct OpenQuattFlashLayout {
  static constexpr uint32_t ENERGY_COSTS_OFFSET = 256U;
  static constexpr uint32_t ENERGY_COSTS_BYTES = 256U;
  static constexpr uint32_t ENERGY_COSTS_END_OFFSET = ENERGY_COSTS_OFFSET + ENERGY_COSTS_BYTES;
};

uint32_t monotonic_ms = 1000U;
uint32_t millis() { return monotonic_ms; }

struct Mutex {
  bool held_by_http{false};
  bool acquired{false};
  bool http_context{false};
  bool owner_http{false};
  bool release_during_shutdown_wait{false};
  std::function<void()> before_http_take;
};
using SemaphoreHandle_t = Mutex*;
using TickType_t = uint32_t;
constexpr TickType_t portMAX_DELAY = UINT32_MAX;
constexpr int pdTRUE = 1;
constexpr TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
constexpr int ESP_RST_SW = 3;
constexpr int ESP_RST_POWERON = 1;
int reset_reason = ESP_RST_SW;
int esp_reset_reason() { return reset_reason; }

int xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t timeout) {
  if (mutex->http_context) {
    assert(timeout == portMAX_DELAY);
  } else {
    assert(timeout == 0 || timeout == 200);
  }
  if (timeout == 200 && mutex->release_during_shutdown_wait) {
    assert(mutex->held_by_http);
    mutex->held_by_http = false;
  }
  if (mutex->acquired) {
    assert(mutex->owner_http && !mutex->http_context);  // The simulated main loop cannot take HTTP's mutex.
    return 0;
  }
  if (mutex->held_by_http) {
    assert(!mutex->http_context);
    return 0;
  }
  if (mutex->http_context && mutex->before_http_take) {
    std::exchange(mutex->before_http_take, {})();
  }
  mutex->acquired = true;
  mutex->owner_http = mutex->http_context;
  return pdTRUE;
}

void xSemaphoreGive(SemaphoreHandle_t mutex) {
  assert(mutex->acquired && !mutex->held_by_http);
  mutex->acquired = false;
}

using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
using nvs_handle_t = int;
constexpr int NVS_READWRITE = 1;
constexpr int NVS_READONLY = 0;
constexpr int ESP_ERR_NVS_NOT_FOUND = 2;
bool has_shutdown_marker = false;
bool nvs_readonly_failure = false;
uint8_t nvs_shutdown_version = 0;
int nvs_open(const char*, int, nvs_handle_t* handle) {
  *handle = 1;
  return ESP_OK;
}
int nvs_get_u8(nvs_handle_t, const char*, uint8_t* value) {
  if (!has_shutdown_marker) {
    return 1;
  }
  *value = nvs_shutdown_version;
  return ESP_OK;
}
int nvs_erase_key(nvs_handle_t, const char* key) {
  if (std::strcmp(key, "costs_v1") == 0) return ESP_ERR_NVS_NOT_FOUND;
  if (!has_shutdown_marker) {
    return ESP_ERR_NVS_NOT_FOUND;
  }
  if (nvs_readonly_failure) {
    return 1;
  }
  has_shutdown_marker = false;
  return ESP_OK;
}
int nvs_set_u8(nvs_handle_t, const char*, uint8_t value) {
  if (nvs_readonly_failure) {
    return 1;
  }
  nvs_shutdown_version = value;
  has_shutdown_marker = true;
  return ESP_OK;
}
std::vector<uint8_t> cost_checkpoint_blob;
bool fail_cost_checkpoint = false;
int nvs_set_blob(nvs_handle_t, const char* key, const void* src, size_t size) {
  assert(std::strcmp(key, "costs_v1") == 0);
  if (fail_cost_checkpoint) return 1;
  const auto* bytes = static_cast<const uint8_t*>(src);
  cost_checkpoint_blob.assign(bytes, bytes + size);
  return ESP_OK;
}
int nvs_get_blob(nvs_handle_t, const char* key, void* dst, size_t* size) {
  assert(std::strcmp(key, "costs_v1") == 0);
  if (cost_checkpoint_blob.empty() || *size != cost_checkpoint_blob.size()) return ESP_ERR_NVS_NOT_FOUND;
  std::memcpy(dst, cost_checkpoint_blob.data(), *size);
  return ESP_OK;
}
int nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

struct esp_partition_t {
  mutable std::vector<uint8_t> bytes;
  const Mutex* mutex;
  std::function<void(const void*)> after_write;
  std::function<void(size_t)> after_erase;
  bool fail_writes{false}, fail_reads{false}, pretend_write_succeeded{false};
  mutable size_t fail_next_read_at{SIZE_MAX};
  mutable size_t fail_next_write_at{SIZE_MAX};
  size_t size{256};
  size_t torn_write_bytes{0};
  bool fail_cost_writes{false};
};

esp_err_t esp_partition_write(const esp_partition_t* p, size_t offset, const void* src, size_t length) {
  assert(p->mutex->acquired && offset + length <= p->bytes.size());
  if (p->pretend_write_succeeded) return ESP_OK;
  const bool fails = p->fail_writes || offset == p->fail_next_write_at ||
                     (p->fail_cost_writes && offset >= OpenQuattFlashLayout::ENERGY_COSTS_OFFSET);
  if (fails) {
    p->fail_next_write_at = SIZE_MAX;
    length = std::min(length, p->torn_write_bytes);
  }
  const auto* input = static_cast<const uint8_t*>(src);
  for (size_t i = 0; i < length; ++i) {
    assert((p->bytes[offset + i] & input[i]) == input[i]);  // Flash cannot set an erased bit back to one.
    p->bytes[offset + i] = input[i];
  }
  if (fails) return 1;
  if (offset < OpenQuattFlashLayout::ENERGY_COSTS_OFFSET) p->after_write(src);
  return ESP_OK;
}

esp_err_t esp_partition_read(const esp_partition_t* p, size_t offset, void* dst, size_t length) {
  assert(p->mutex->acquired && offset + length <= p->bytes.size());
  if (p->fail_reads || offset == p->fail_next_read_at) {
    p->fail_next_read_at = SIZE_MAX;
    return 1;
  }
  std::memcpy(dst, p->bytes.data() + offset, length);
  return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t* p, size_t offset, size_t length) {
  assert(p->mutex->acquired && offset + length <= p->bytes.size());
  std::fill_n(p->bytes.begin() + offset, length, 0xFFU);
  p->after_erase(length);
  return ESP_OK;
}

constexpr const char* TAG = "test";
const char* esp_err_to_name(int) { return ""; }

template <typename... T>
void ESP_LOGW(T&&...) {}

// COMPONENT_LOCK

struct Clock {
  struct Time {
    int year{2026};
    int month{11};
    int day_of_month{14};
    int hour{0};
    int minute{}, second{};
    uint32_t timestamp{1794614400U};
    bool is_valid() const { return year >= 2019; }
    static Time from_epoch_local(time_t seconds) {
      struct tm local{};
      localtime_r(&seconds, &local);
      return {local.tm_year + 1900,          local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
              static_cast<uint32_t>(seconds)};
    }
  } sample;
  Time now() const { return sample; }
  void add_on_time_sync_callback(std::function<void()> callback) { this->on_sync = std::move(callback); }
  std::function<void()> on_sync;
};

using ESPTime = Clock::Time;

struct Counter {
  float state{0.0f};
  bool has_state() const { return true; }
  void add_on_state_callback(std::function<void(float)> callback) { this->on_state = std::move(callback); }
  void publish(float value) {
    this->state = value;
    this->on_state(value);
  }
  std::function<void(float)> on_state;
};

class OpenQuattEnergyHistory {
 public:
  static constexpr uint32_t UNKNOWN_WH = UINT32_MAX;
  static constexpr size_t DAILY_COUNTER_COUNT = 7;
  static constexpr size_t HOURLY_SLOT_COUNT = 168;
  static constexpr size_t FLASH_SLOT_SIZE = 64;
  static constexpr uint32_t HOUR_DAY_RECORD_MAGIC = 0x3248454F;
  static constexpr uint16_t HOUR_DAY_RECORD_VERSION = 1;
  static constexpr size_t HOUR_FLASH_SLOT_SIZE = 1024;
  static constexpr uint32_t RECORD_MAGIC = 0x3148454F;
  static constexpr uint16_t RECORD_VERSION = 1;
  static constexpr uint16_t FLAG_PARTIAL = 1;
  static constexpr uint16_t FLAG_COSTS = 2;
  static constexpr size_t BASE_OFFSET = 0;
  static constexpr size_t HOUR_FLASH_BASE_OFFSET = 256;
  static constexpr size_t FLASH_SECTOR_SIZE = 128;
  static constexpr uint16_t MIN_DATE_YEAR = 2020;
  static constexpr uint16_t MAX_DATE_YEAR = 2099;
  static constexpr size_t DATE_BITMAP_BYTES = ((MAX_DATE_YEAR - MIN_DATE_YEAR + 1) * 12 * 31 + 7) / 8;

  // COMPONENT_RECORDS
  // COMPONENT_DECLARATIONS

  struct Forecast {
    costs::TariffPeriod period{};
    bool electricity_enabled{true}, gas_enabled{true};
    int32_t electricity_fee{costs::NO_PRICE}, gas_fee{costs::NO_PRICE};
    bool active() const { return period.ends_at != 0 && (electricity_enabled || gas_enabled); }
    bool config_changed(bool electricity, bool gas, int32_t new_electricity_fee, int32_t new_gas_fee) const {
      return electricity != electricity_enabled || gas != gas_enabled || new_electricity_fee != electricity_fee ||
             new_gas_fee != gas_fee;
    }
    void configure(bool electricity, bool gas, int32_t new_electricity_fee, int32_t new_gas_fee) {
      electricity_enabled = electricity;
      gas_enabled = gas;
      electricity_fee = new_electricity_fee;
      gas_fee = new_gas_fee;
    }
    const costs::TariffSchedule* schedule(costs::energyzero::Carrier carrier, uint32_t,
                                          costs::TariffSchedule& out) const {
      if (carrier == costs::energyzero::Carrier::ELECTRICITY ? !electricity_enabled : !gas_enabled) return nullptr;
      out = {&period, 1};
      return &out;
    }
  };
  // The normal fixtures drive local calendar fields directly. An explicit
  // wall sample lets the regression advance past the previous RTC reading.
  uint64_t wall_override_ms{};
  int gettimeofday(struct timeval* wall, void*) const {
    const auto& s = clock.sample;
    struct tm tm{};
    tm.tm_year = s.year - 1900;
    tm.tm_mon = s.month - 1;
    tm.tm_mday = s.day_of_month;
    tm.tm_hour = s.hour;
    tm.tm_min = s.minute;
    tm.tm_sec = s.second;
    tm.tm_isdst = -1;
    const auto local = Clock::Time::from_epoch_local(s.timestamp);
    const auto epoch = local.month == s.month && local.day_of_month == s.day_of_month && local.hour == s.hour &&
                               local.minute == s.minute && local.second == s.second
                           ? s.timestamp
                           : mktime(&tm);
    wall->tv_sec = wall_override_ms ? wall_override_ms / 1000 : epoch;
    wall->tv_usec = (wall_override_ms % 1000) * 1000;
    return 0;
  }
  struct State {
    Forecast dynamic_tariffs;
    CostCheckpoint cost_checkpoint{};
    uint32_t day_close_failed_ms{}, day_close_retry_date{}, cost_checkpoint_ms{};
    uint8_t day_close_failures{};
    PendingSample last_cost_sample{};
    uint8_t stored_cost_day_bitmap[DATE_BITMAP_BYTES]{};
    PendingSample pending_samples[PENDING_SAMPLE_CAPACITY]{};
    EnergyHistoryHourRecord hour_records[HOURLY_SLOT_COUNT]{};
    EnergyHistoryValues hour_import_values[24]{}, hour_snapshot_values[24]{};
    uint8_t stored_day_bitmap[DATE_BITMAP_BYTES]{};
    uint8_t stored_hour_day_bitmap[DATE_BITMAP_BYTES]{};
  } state;
  struct Archived {
    uint32_t date;
    uint32_t wh;
    bool partial;
  };
  struct HourArchive {
    uint32_t date;
    uint8_t hour;
    uint32_t wh;
    bool partial;
  };
  std::vector<Archived> day_writes;
  std::vector<HourArchive> hour_writes;
  unsigned clears{0};
  unsigned refreshes{0};
  Mutex mutex;
  Clock clock;
  SemaphoreHandle_t hour_state_mutex_{&mutex};
  Clock* clock_{&clock};
  std::array<Counter, DAILY_COUNTER_COUNT> sensor_states{};
  std::array<Counter*, DAILY_COUNTER_COUNT> daily_counters_{};
  std::bitset<DAILY_COUNTER_COUNT> daily_counters_ready_{};
  uint32_t daily_counter_date_{0};
  size_t pending_sample_count_{0};
  size_t hour_flash_slot_count_{0};
  bool history_enabled{true};
  bool clear_requested_{false};
  bool retention_refresh_requested_{false};
  bool flush_requested_{false};
  bool has_current_day_{false};
  uint32_t active_date_key_{0};
  EnergyHistoryValues current_values_{};
  EnergyHistoryValues checkpoint_offset_{};
  costs::Meter cost_meter_{};
  costs::FixedElectricityTariff fixed_electricity_{};
  costs::DayCosts current_costs_{};
  uint32_t checkpoint_offset_date_{0};
  bool current_costs_tracked_{false}, restore_costs_pending_{false}, track_costs_{false};
  bool has_last_hour_sample_{false};
  bool mark_boot_recovery_{true};
  bool stale_shutdown_marker_{false};
  bool fail_hour_writes{false};
  uint32_t last_hour_sample_date_key_{0};
  EnergyHistoryValues last_hour_sample_values_{};
  HourFlashSlot hour_flash_slot_buffer_{};
  uint32_t next_hour_sequence_{0};
  uint32_t archive_clear_generation_{0};
  uint32_t cost_archive_revision_{0};
  std::string csrf_token_{"test-secret"};
  uint32_t next_sequence_{0};
  bool day_archive_index_complete_{false}, hour_archive_index_complete_{false};
  uint32_t next_hour_flash_sequence_{0};
  uint32_t record_count_{0};
  uint32_t stored_day_count_{0};
  uint32_t oldest_date_key_{0};
  uint32_t newest_date_key_{0};
  uint32_t last_write_timestamp_s_{0};
  size_t flash_total_bytes_{256};
  size_t flash_slot_count_{4};
  esp_partition_t flash{std::vector<uint8_t>(flash_total_bytes_, 0xFFU), &mutex, {}, {}};
  const esp_partition_t* flash_partition_{&flash};
  std::function<void()> while_import_writes;

  OpenQuattEnergyHistory() {
    for (size_t index = 0; index < daily_counters_.size(); ++index) {
      daily_counters_[index] = &sensor_states[index];
    }
    setup_daily_counters_();
    flash.after_write = [this](const void* data) {
      EnergyHistoryRecord record{};
      std::memcpy(&record, data, sizeof(record));
      assert(record_crc_(record) == record.crc32);
      day_writes.push_back({record.date_key, record.values.electrical_input_wh, (record.flags & FLAG_PARTIAL) != 0});
      if (mutex.owner_http && while_import_writes) {
        std::exchange(while_import_writes, {})();
      }
    };
    flash.after_erase = [this](size_t length) {
      if (length == flash_total_bytes_) {
        ++clears;
      }
    };
  }

  std::string import_days(const char* records, const std::string& token = "", bool preserve = false) {
    mutex.http_context = true;
    uint32_t generation = 0;
    const auto effective_token = token.empty() ? csrf_token_ + "." + std::to_string(archive_clear_generation_) : token;
    assert(parse_import_csrf_token(effective_token, &generation));
    const auto result = import_history_records(records, generation, preserve);
    mutex.http_context = false;
    return result;
  }

  void run_main(const std::function<void()>& step) {
    assert(mutex.http_context);
    mutex.http_context = false;
    step();
    mutex.http_context = true;
  }

  State* state_() { return &state; }
  const State* state_() const { return &state; }
  bool runtime_storage_ready() const { return true; }
  bool enabled_() const { return history_enabled; }
  bool is_partition_ready_() const { return true; }
  bool time_is_valid_() const { return true; }
  uint64_t test_time_ms{1000U};
  uint64_t current_time_ms_() const { return test_time_ms; }
  bool is_hour_partition_ready_() const { return hour_flash_slot_count_ > 0; }
  size_t max_hour_flash_total_bytes_() const { return 0; }
  bool write_hour_day_record_(uint32_t date, bool partial) {
    assert(mutex.acquired);
    if (is_hour_partition_ready_()) return write_hour_slot(date, partial);
    if (fail_hour_writes) {
      return false;
    }
    for (const auto& row : state.hour_records) {
      if (row.valid && row.date_key == date) {
        hour_writes.push_back({date, row.hour, row.values.electrical_input_wh, partial});
      }
    }
    return true;
  }

  void configure_hour_flash_window_() {
    assert(mutex.acquired);
    ++refreshes;
  }
  bool scan_hour_archive_() {
    assert(mutex.acquired);
    return hour_flash_slot_count_ > 0;
  }

  EnergyHistoryRecord flash_day(uint32_t slot_index) const {
    EnergyHistoryRecord record{};
    std::memcpy(&record, flash.bytes.data() + slot_index * FLASH_SLOT_SIZE, sizeof(record));
    assert(record_valid_(record));
    return record;
  }

  void capture(int day, int hour, float electricity) {
    const bool next_day = day != clock.sample.day_of_month;
    clock.sample.day_of_month = day;
    clock.sample.hour = hour;
    if (next_day) {
      for (auto& counter : sensor_states) {
        counter.publish(0.0f);
      }
    }
    const std::array<float, DAILY_COUNTER_COUNT> values{electricity, electricity,    0, 2 * electricity, 0,
                                                        0,           2 * electricity};
    for (size_t index = 0; index < values.size(); ++index) {
      sensor_states[index].publish(values[index]);
    }
    capture_day_totals();
  }

  EnergyHistoryHourRecord hour(uint32_t date, uint8_t hour) const {
    for (const auto& row : state.hour_records) {
      if (row.valid && row.date_key == date && row.hour == hour) {
        return row;
      }
    }
    assert(false);
    return {};
  }
};

// COMPONENT_DEFINITIONS

bool consume_test_shutdown_marker() {
  bool stale_marker;
  return consume_clean_shutdown_marker(stale_marker);
}

static void test_historical_cost_preview() {
  using History = OpenQuattEnergyHistory;
  using Status = History::CostPreviewStatus;
  using Coverage = History::CostPreviewCoverage;
  const auto initialize = [](History& history) {
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xFFU);
  };
  const auto append = [](History& history, uint32_t date, const costs::DayCosts* cost, bool partial = false) {
    const HourStateLock lock(&history.mutex, 0);
    History::EnergyHistoryValues values{20'000, 20'000, 0, 29'000, 0, 1200, 30'200};
    assert(lock && history.write_record_(date, values, partial, true, false, false, cost));
  };
  const auto finish = [](History& history, History::CostPreview& preview) {
    for (unsigned step = 0; step < 16; ++step) {
      if (history.advance_cost_preview_(preview, 1) == Status::DONE) return;
      assert(preview.status == Status::MORE);
    }
    assert(false);
  };
  History history;
  initialize(history);
  constexpr uint32_t gap = costs::ELECTRICITY_GAP | costs::GAS_GAP;
  const costs::DayCosts partial{3'600'000'000'000LL, 0, 8'000'000, 0, 0, 0, costs::ELECTRICITY_SEEN | gap};
  const costs::DayCosts priced_zero{0, 0, 0, 0, 0, 0, costs::ELECTRICITY_SEEN};
  // Deliberately nonchronological: imports can add earlier calendar days later.
  append(history, 20261113U, &partial);
  append(history, 20261112U, &priced_zero);
  auto e_boiler_estimate = partial;
  e_boiler_estimate.flags |= costs::ELECTRIC_AUX_ESTIMATE;
  e_boiler_estimate.electric_aux = 500'000;
  append(history, 20261111U, &e_boiler_estimate);
  const auto original = history.flash.bytes;
  const auto request = [&](uint32_t date, const char* rate) {
    httpd_req_t req{date, rate, {}};
    history.write_fixed_cost_preview_(&req);
    return req.body;
  };
  assert(request(20261113U, "250000") ==
         R"({"status":"estimate","quantity":8000000,"booked":"3600000000000","extra":"2000000000000","gap":true})");
  assert(request(20261112U, "250000") == R"({"status":"none"})");
  assert(request(20261114U, "250000") == R"({"status":"unavailable"})");
  assert(request(20261111U, "250000") == R"({"status":"unavailable"})");
  assert(request(20261113U, "25000001") == R"({"status":"unavailable"})");
  assert(history.flash.bytes == original);
  History::CostPreview preview{};
  assert(history.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  history.mutex.held_by_http = true;
  const auto cursor = preview.cursor;
  assert(history.advance_cost_preview_(preview) == Status::BUSY && preview.cursor == cursor);
  history.mutex.held_by_http = false;
  finish(history, preview);
  assert(preview.coverage == Coverage::ESTIMATE && preview.quantity == 8'000'000);
  assert(preview.booked_pico == 3'600'000'000'000LL && preview.additional_pico == 2'000'000'000'000LL);
  assert(preview.flags == (costs::ELECTRICITY_SEEN | gap));
  assert(history.start_cost_preview_(preview, 20261131U, 250000) == Status::INVALID);
  assert(history.start_cost_preview_(preview, 20261113U, costs::NO_PRICE) == Status::INVALID);
  assert(history.start_cost_preview_(preview, 20261113U, 0) == Status::MORE);
  finish(history, preview);
  assert(preview.coverage == Coverage::ESTIMATE && preview.additional_pico == 0);
  assert(history.flash.bytes == original);
  assert(history.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  assert(history.advance_cost_preview_(preview, 1) == Status::MORE);
  // Newer real energy row makes the older matching cost ineligible.
  append(history, 20261113U, nullptr);
  assert(request(20261113U, "250000") == R"({"status":"unavailable"})");
  assert(history.advance_cost_preview_(preview, 1) == Status::STALE);
  const auto newer = history.flash.bytes;
  assert(history.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  finish(history, preview);
  assert(preview.coverage == Coverage::NO_EXACT_COST);
  assert(history.flash.bytes == newer);

  History torn_newest;
  initialize(torn_newest);
  append(torn_newest, 20261113U, &partial);
  append(torn_newest, 20261113U, &partial);
  const auto crc =
      torn_newest.BASE_OFFSET + torn_newest.FLASH_SLOT_SIZE + offsetof(History::EnergyHistoryRecord, crc32);
  torn_newest.flash.bytes[crc] ^= 0x10U;
  assert(torn_newest.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  assert(torn_newest.advance_cost_preview_(preview) == Status::UNAVAILABLE);

  History partial_close;
  initialize(partial_close);
  append(partial_close, 20261113U, &partial);
  append(partial_close, 20261113U, &partial, true);
  assert(partial_close.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  finish(partial_close, preview);
  assert(preview.coverage == Coverage::NOT_CLOSED);
  append(partial_close, 20261112U, &partial);
  const auto torn_offset = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + 2 * partial_close.FLASH_SLOT_SIZE;
  partial_close.flash.bytes[torn_offset] ^= 0x10U;
  assert(partial_close.start_cost_preview_(preview, 20261112U, 250000) == Status::MORE);
  finish(partial_close, preview);
  assert(preview.coverage == Coverage::NO_EXACT_COST);
  assert(partial_close.start_cost_preview_(preview, 20261112U, 250000) == Status::MORE);
  {
    const HourStateLock lock(&partial_close.mutex, 0);
    assert(lock);
    auto existing = partial_close.flash_day(0);
    partial_close.write_cost_record_(existing, partial);  // No new energy sequence.
  }
  assert(partial_close.advance_cost_preview_(preview, 1) == Status::STALE);
  assert(partial_close.start_cost_preview_(preview, 20261113U, 250000) == Status::MORE);
  ++partial_close.clock.sample.day_of_month;
  assert(partial_close.advance_cost_preview_(preview) == Status::STALE);
  partial_close.has_current_day_ = true;
  partial_close.active_date_key_ = 20261113U;
  assert(partial_close.start_cost_preview_(preview, 20261113U, 250000) == Status::DONE);
  assert(preview.coverage == Coverage::NOT_CLOSED);
}

static void test_cost_preview_index_lifecycle() {
  using History = OpenQuattEnergyHistory;
  using Status = History::CostPreviewStatus;
  using Coverage = History::CostPreviewCoverage;
  constexpr uint32_t first = 20261110U;
  History h;
  h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
  h.flash.bytes.resize(h.flash.size, 0xFFU);
  const costs::DayCosts estimated{0, 0, 1'000'000, 0, 0, 0, costs::ELECTRICITY_SEEN | costs::ELECTRICITY_GAP};
  auto append = [&](uint32_t date, bool rescan = true) {
    const HourStateLock lock(&h.mutex, 0);
    const History::EnergyHistoryValues values{1000, 1000, 0, 3000, 0, 0, 3000};
    assert(lock && h.write_record_(date, values, false, rescan, false, false, &estimated));
  };
  auto scan = [&]() {
    const HourStateLock lock(&h.mutex, 0);
    assert(lock);
    return h.scan_archive_();
  };
  auto preview = [&](History::CostPreview& p, uint32_t day) { return h.start_cost_preview_(p, day, 250'000); };
  auto finish = [&](History::CostPreview& p, Coverage expected) {
    const auto frozen = h.flash.bytes;
    for (unsigned step = 0; step < 16; ++step) {
      auto status = h.advance_cost_preview_(p, 1);
      assert(!h.mutex.acquired);
      if (status == Status::DONE) {
        assert(p.coverage == expected && h.flash.bytes == frozen);
        return;
      }
      assert(status == Status::MORE);
    }
    assert(false);
  };
  History::CostPreview p{};
  assert(scan());
  assert(preview(p, first) == Status::DONE);
  finish(p, Coverage::NOT_FOUND);  // A genuinely absent day is not an energy zero.
  append(first);
  assert(h.advance_cost_preview_(p) == Status::STALE);  // Invalidates even a completed zero-read preview.
  assert(preview(p, first) == Status::MORE);
  finish(p, Coverage::ESTIMATE);
  assert(p.quantity == 1'000'000 && p.additional_pico == 250'000'000'000LL);

  assert(preview(p, first + 1U) == Status::DONE);
  finish(p, Coverage::NOT_FOUND);
  assert(h.import_days("day|20261111|1000|3000|0\n", "", true).find(R"("written":1)") != std::string::npos);
  assert(h.advance_cost_preview_(p) == Status::STALE);
  assert(preview(p, first + 1U) == Status::MORE);
  finish(p, Coverage::NO_EXACT_COST);  // Import indexed a new day, but no matching cost record.

  assert(preview(p, first) == Status::MORE);
  h.flash.fail_next_read_at = h.BASE_OFFSET;
  assert(!scan() && !h.day_archive_index_complete_);
  assert(h.advance_cost_preview_(p) == Status::STALE);
  assert(preview(p, first) == Status::UNAVAILABLE);  // A partial bitmap is never proof of absence.
  assert(scan());
  assert(preview(p, first) == Status::MORE);
  finish(p, Coverage::ESTIMATE);

  append(first + 2U, false);
  append(first + 3U, false);
  assert(preview(p, first + 1U) == Status::MORE);
  append(first + 2U, false);  // Wrap and erase the old sector; keep the new record.
  assert(h.advance_cost_preview_(p) == Status::STALE);
  assert(preview(p, first) == Status::DONE);
  finish(p, Coverage::NOT_FOUND);
  assert(preview(p, first + 2U) == Status::MORE);
  finish(p, Coverage::ESTIMATE);
  h.clear_history();
  h.loop();
  assert(h.advance_cost_preview_(p) == Status::STALE);
  assert(preview(p, first + 2U) == Status::DONE);
  finish(p, Coverage::NOT_FOUND);
}

int main() {
  test_historical_cost_preview();
  test_cost_preview_index_lifecycle();
  constexpr uint32_t day = 20261114U;
  {
    OpenQuattEnergyHistory history;
    history.capture(14, 17, 0.1f);
    history.mutex.held_by_http = true;
    history.capture(14, 17, 0.13f);
    history.capture(14, 18, 0.15f);
    history.loop();
    assert(history.pending_sample_count_ == 2);
    assert(history.hour(day, 17).values.electrical_input_wh == 100);
    assert(!history.mutex.acquired);
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.pending_sample_count_ == 0);
    assert(history.hour(day, 17).values.electrical_input_wh == 130);
    const auto after_boundary = history.hour(day, 18);
    assert(after_boundary.values.electrical_input_wh == 20 && !after_boundary.includes_recovered_energy);
    history.loop();
    assert(history.hour(day, 18).values.electrical_input_wh == 20);
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 23, 0.5f);
    history.clock.sample.day_of_month = 15;
    history.clock.sample.hour = 0;
    history.capture_day_totals();
    assert(history.active_date_key_ == day && history.day_writes.empty());

    // A capture that sees a mix of yesterday's and reset counters must also wait.
    for (size_t index = 0; index + 1 < history.sensor_states.size(); ++index) {
      history.sensor_states[index].publish(0.0f);
    }
    history.capture_day_totals();
    assert(history.active_date_key_ == day && history.day_writes.empty());

    history.sensor_states.back().publish(0.0f);
    history.capture_day_totals();
    assert(history.day_writes.size() == 1 && history.day_writes[0].wh == 500);
    assert(history.hour(day + 1, 0).values.electrical_input_wh == 0);
    history.capture(15, 0, 0.012f);
    assert(history.hour(day + 1, 0).values.electrical_input_wh == 12);
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 23, 0.5f);
    history.mutex.held_by_http = true;
    history.capture(14, 23, 0.56f);
    history.capture(15, 0, 0.012f);
    history.loop();
    assert(history.day_writes.empty() && history.hour_writes.empty());
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.day_writes.size() == 1 && history.hour_writes.size() == 1);
    assert(history.day_writes[0].date == day && history.day_writes[0].wh == 560 && !history.day_writes[0].partial);
    assert(history.hour_writes[0].date == day && history.hour_writes[0].hour == 23 && history.hour_writes[0].wh == 560);
    const auto midnight = history.hour(day + 1, 0);
    assert(midnight.values.electrical_input_wh == 12 && !midnight.includes_recovered_energy);
    history.capture(15, 0, 0.022f);
    assert(history.hour(day + 1, 0).values.electrical_input_wh == 22);
    assert(history.day_writes.size() == 1);
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 23, 0.5f);
    history.mutex.held_by_http = true;
    history.capture(14, 23, 0.56f);
    history.capture(15, 0, 0.012f);
    history.history_enabled = false;
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.pending_sample_count_ == 2 && history.active_date_key_ == day);
    assert(history.day_writes.empty());
    history.refresh_hourly_retention();
    assert(history.refreshes == 1 && history.pending_sample_count_ == 2);
    history.history_enabled = true;
    history.capture(15, 0, 0.022f);
    assert(history.day_writes.size() == 1 && history.day_writes[0].date == day && history.day_writes[0].wh == 560);
    assert(history.hour(day + 1, 0).values.electrical_input_wh == 22);
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 18, 0.05f);
    history.mutex.held_by_http = true;
    history.capture(14, 18, 0.057f);
    history.refresh_hourly_retention();
    assert(!history.force_flush());
    history.on_shutdown();
    assert(history.refreshes == 0 && history.day_writes.empty());
    assert(!consume_test_shutdown_marker());
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.refreshes == 1 && history.day_writes.size() == 1);
    assert(history.day_writes[0].wh == 57 && history.day_writes[0].partial);
    history.loop();
    assert(history.refreshes == 1 && history.day_writes.size() == 1);

    history.mutex.held_by_http = true;
    history.capture(14, 18, 0.065f);
    assert(!history.force_flush());
    history.clear_history();
    assert(history.pending_sample_count_ == 0 && history.clears == 0);
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.clears == 1 && !history.has_current_day_ && history.day_writes.size() == 1);
  }

  {
    OpenQuattEnergyHistory before_ota;
    before_ota.capture(14, 17, 0.050f);
    before_ota.mutex.held_by_http = true;
    before_ota.capture(14, 17, 0.057f);
    before_ota.mutex.release_during_shutdown_wait = true;
    before_ota.on_shutdown();
    assert(before_ota.pending_sample_count_ == 0);
    assert(before_ota.day_writes.size() == 1 && before_ota.day_writes[0].wh == 57);
    assert(before_ota.hour_writes.size() == 1 && before_ota.hour_writes[0].wh == 57);

    OpenQuattEnergyHistory after_ota;
    after_ota.mark_boot_recovery_ = !consume_test_shutdown_marker();
    after_ota.capture(14, 18, 0.065f);
    assert(after_ota.hour(day, 18).values.electrical_input_wh == 65);
    assert(!after_ota.hour(day, 18).includes_recovered_energy);
    assert(!consume_test_shutdown_marker());  // The handoff is single use.

    before_ota.mutex.release_during_shutdown_wait = false;
    before_ota.on_shutdown();
    reset_reason = ESP_RST_POWERON;
    OpenQuattEnergyHistory after_power_cut;
    after_power_cut.mark_boot_recovery_ = !consume_test_shutdown_marker();
    after_power_cut.capture(14, 18, 0.065f);
    assert(after_power_cut.hour(day, 18).includes_recovered_energy);
    reset_reason = ESP_RST_SW;
    assert(!consume_test_shutdown_marker());
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 17, 0.050f);
    nvs_readonly_failure = true;
    history.on_shutdown();
    assert(!has_shutdown_marker);
    nvs_readonly_failure = false;
    history.on_shutdown();
    assert(has_shutdown_marker);
    nvs_readonly_failure = true;
    assert(!consume_clean_shutdown_marker(history.stale_shutdown_marker_));
    assert(history.stale_shutdown_marker_);
    nvs_readonly_failure = false;
    history.mutex.held_by_http = true;
    history.on_shutdown();
    assert(!history.stale_shutdown_marker_ && !has_shutdown_marker);
  }

  for (const bool fail_day_write : {false, true}) {
    OpenQuattEnergyHistory history;
    history.capture(14, 17, 0.050f);
    history.flash.fail_writes = fail_day_write;
    history.fail_hour_writes = !fail_day_write;
    history.on_shutdown();
    assert(!consume_test_shutdown_marker());
  }

  {
    OpenQuattEnergyHistory history;
    history.capture(14, 23, 0.56f);
    history.while_import_writes = [&] {
      history.run_main([&] { history.capture(15, 0, 0.012f); });
      assert(history.pending_sample_count_ == 1 && history.active_date_key_ == day);
      history.mutex.before_http_take = [&] { history.run_main([&] { history.loop(); }); };
    };
    const auto result = history.import_days("day|20261113|300|550|0\nday|20261114|999|999|0\nday|20261112|200|350|0\n");
    assert(result.find(R"("written":2)") != std::string::npos);
    assert(result.find(R"("duplicates":1)") != std::string::npos);
    assert(history.record_count_ == 3 && history.next_sequence_ == 3);
    assert(history.flash_day(0).sequence == 0 && history.flash_day(0).date_key == day - 1);
    assert(history.flash_day(1).sequence == 1 && history.flash_day(1).date_key == day);
    assert(history.flash_day(1).values.electrical_input_wh == 560);
    assert(history.flash_day(2).sequence == 2 && history.flash_day(2).date_key == day - 2);
    assert(history.hour(day + 1, 0).values.electrical_input_wh == 12);
  }

  {
    OpenQuattEnergyHistory history;
    const char* full =
        "day|20261111|100|250|0\nday|20261112|200|350|0\n"
        "day|20261113|300|550|0\nday|20261114|400|650|0\n";
    assert(history.import_days(full, "", true).find(R"("written":4)") != std::string::npos);
    const auto snapshot = history.flash.bytes;
    const auto result = history.import_days("day|20261110|50|100|0\nday|20261113|225|500|0\n", "", true);
    assert(result.find(R"("skipped":1)") != std::string::npos && result.find(R"("duplicates":1)") != std::string::npos);
    assert(history.flash.bytes == snapshot);
  }

  {
    OpenQuattEnergyHistory history;
    const char* input = "day|20261113|300|550|0\n";
    const auto blank = history.flash.bytes;
    auto verify_error = [&] {
      const auto response = history.import_days(input, "", true);
      assert(response == R"({"ok":false,"error":"archive_write_unconfirmed"})");
      assert(history.flash.bytes == blank && history.next_sequence_ == 0);
    };
    history.flash.fail_reads = true;
    verify_error();
    history.flash.fail_reads = false;
    history.flash.fail_writes = true;
    verify_error();
    history.flash.fail_writes = false;
    history.flash.pretend_write_succeeded = true;
    verify_error();
    history.flash.pretend_write_succeeded = false;
    assert(history.import_days(input, "", true).find(R"("written":1)") != std::string::npos);
    assert(history.import_days(input, "", true).find(R"("duplicates":1)") != std::string::npos);
  }

  {
    OpenQuattEnergyHistory history;
    const char* existing = "day|20261113|300|550|0\n";
    assert(history.import_days(existing, "", true).find(R"("written":1)") != std::string::npos);
    history.while_import_writes = [&] { history.flash.fail_next_read_at = 0; };
    const auto interrupted = history.import_days("day|20261112|200|350|0\n", "", true);
    assert(interrupted == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(!history.day_archive_index_complete_);
    assert(history.import_days(existing, "", true).find(R"("duplicates":1)") != std::string::npos);
    assert(history.day_archive_index_complete_ && history.next_sequence_ == 2);
    assert(history.flash_day(0).date_key == day - 1);
    assert(history.flash_day(1).date_key == day - 2);
  }

  for (const char* input : {"day|20261113|300|550|0\n", "day|20261113|300|550|0\nday|20261112|200|350|0\n"}) {
    OpenQuattEnergyHistory history;
    history.while_import_writes = [&] {
      history.run_main([&] { history.clear_history(); });
      assert(history.clear_requested_ && history.clears == 0);
      history.mutex.before_http_take = [&] { history.run_main([&] { history.loop(); }); };
    };
    assert(history.import_days(input) == R"({"ok":false,"error":"archive_cleared"})");
    assert(history.clears == 1 && history.record_count_ == 0 && history.next_sequence_ == 0);
    assert(std::all_of(history.flash.bytes.begin(), history.flash.bytes.end(), [](uint8_t b) { return b == 0xFFU; }));
    assert(history.import_days("day|20261113|300|550|0\n").find(R"("written":1)") != std::string::npos);
    assert(history.flash_day(0).sequence == 0 && history.flash_day(0).date_key == day - 1);
  }

  {
    OpenQuattEnergyHistory history;
    const std::string old_token = "test-secret.0";
    const char* first = "day|20261113|300|550|0\n";
    const char* second = "day|20261112|200|350|0\n";
    uint32_t generation = 0;
    assert(!history.parse_import_csrf_token("wrong-secret.0", &generation));
    assert(!history.parse_import_csrf_token("test-secret", &generation));
    assert(!history.parse_import_csrf_token("test-secret.bad", &generation));
    assert(history.import_days(first, old_token).find(R"("written":1)") != std::string::npos);
    history.clear_history();
    assert(history.import_days(second, old_token) == R"({"ok":false,"error":"archive_cleared"})");
    assert(history.record_count_ == 0 && history.next_sequence_ == 0);
    assert(history.import_days(second, "test-secret.1").find(R"("written":1)") != std::string::npos);
    assert(history.flash_day(0).date_key == day - 2);
  }

  {
    OpenQuattEnergyHistory history;
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xFFU);
    const char* input = "daycost|20261113|300|300|0|550|0|0|550|300000000|0|0|0|0|0|1\n";
    const auto blank = history.flash.bytes;
    history.flash.pretend_write_succeeded = true;
    assert(history.import_days(input, "", true) == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.flash.bytes == blank && history.next_sequence_ == 0);
    history.flash.pretend_write_succeeded = false;
    history.flash.bytes[OpenQuattFlashLayout::ENERGY_COSTS_OFFSET] = 0;
    const auto occupied = history.flash.bytes;
    assert(history.import_days(input, "", true) == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.flash.bytes == occupied && history.next_sequence_ == 0);
    history.flash.bytes = blank;
    assert(history.import_days(input, "", true).find(R"("written":1)") != std::string::npos);
    const auto record = history.flash_day(0);
    costs::CostRecord packed{};
    std::memcpy(&packed, history.flash.bytes.data() + OpenQuattFlashLayout::ENERGY_COSTS_OFFSET, sizeof(packed));
    assert(costs::valid(packed, record.sequence, record.crc32, record.date_key));
    assert(costs::unpack(packed).electricity_pico == 300000000);
    assert(history.import_days(input, "", true).find(R"("duplicates":1)") != std::string::npos);
  }
  {
    OpenQuattEnergyHistory history;
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xFFU);
    const char* existing = "daycost|20261112|200|200|0|350|0|0|350|200000000|0|0|0|0|0|1\n";
    const char* retry = "daycost|20261113|300|300|0|550|0|0|550|300000000|0|0|0|0|0|1\n";
    const char* changed = "daycost|20261113|301|301|0|550|0|0|550|300000000|0|0|0|0|0|1\n";
    assert(history.import_days(existing, "", true).find(R"("written":1)") != std::string::npos);
    const auto prior = history.flash.bytes;
    const auto slot = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + 64;
    history.flash.fail_next_write_at = 64;
    assert(history.import_days(retry, "", true) == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.next_sequence_ == 1);
    assert(std::equal(prior.begin(), prior.begin() + 128, history.flash.bytes.begin()));
    assert(history.flash.bytes[slot] != 0xffU);
    history.test_time_ms += 1000;
    const auto interrupted = history.flash.bytes;
    assert(history.import_days(changed, "", true) == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.flash.bytes == interrupted);
    OpenQuattEnergyHistory recovered;
    recovered.flash.size = history.flash.size;
    recovered.flash.bytes = interrupted;
    recovered.test_time_ms = history.test_time_ms + 1000;
    assert(recovered.import_days(retry, "", true).find(R"("written":1)") != std::string::npos);
    assert(recovered.import_days(retry, "", true).find(R"("duplicates":1)") != std::string::npos);
    assert(std::equal(prior.begin(), prior.begin() + 64, recovered.flash.bytes.begin()));
    assert(std::equal(prior.begin() + slot - 64, prior.begin() + slot, recovered.flash.bytes.begin() + slot - 64));
    costs::CostRecord packed{};
    std::memcpy(&packed, recovered.flash.bytes.data() + slot, sizeof(packed));
    const auto restored = recovered.flash_day(1);
    assert(restored.write_timestamp_s == 1);
    assert(costs::valid(packed, restored.sequence, restored.crc32, restored.date_key));
    assert(costs::unpack(packed).electricity_pico == 300000000);
  }

  {
    cost_checkpoint_blob.clear();
    OpenQuattEnergyHistory running;
    running.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    running.flash.bytes.resize(running.flash.size, 0xFFU);
    OpenQuattEnergyHistory::PendingSample outgoing{};
    outgoing.date_key = day;
    outgoing.hour = 23;
    outgoing.values.electrical_input_wh = 500;
    outgoing.track_costs = true;
    outgoing.daily_costs.electricity_pico = 150'000'000'000;
    outgoing.daily_costs.flags = costs::ELECTRICITY_SEEN;
    OpenQuattEnergyHistory::PendingSample incoming = outgoing;
    incoming.date_key = day + 1U;
    incoming.hour = 0;
    incoming.values.electrical_input_wh = 12;
    incoming.daily_costs.electricity_pico = 3'600'000'000;
    {
      const HourStateLock lock(&running.mutex, 0);
      assert(running.apply_sample_locked_(outgoing));
      // The periodic checkpoint has not run since the final measurement.
      running.test_time_ms += 1000;
      outgoing.values.electrical_input_wh = 560;
      outgoing.daily_costs.electricity_pico = 168'000'000'000;
      assert(running.apply_sample_locked_(outgoing));
    }
    assert(running.state.cost_checkpoint.values.electrical_input_wh == 500);
    running.flash.fail_next_write_at = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET;
    running.flash.torn_write_bytes = 17;
    running.state.pending_samples[0] = incoming;
    running.pending_sample_count_ = 1;
    running.loop();
    assert(running.flash_day(0).values.electrical_input_wh == 560);
    assert(running.flash.bytes[OpenQuattFlashLayout::ENERGY_COSTS_OFFSET] != 0xffU);
    assert(running.flash.bytes[OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + 17] == 0xffU);
    assert(running.pending_sample_count_ == 1 && running.active_date_key_ == day);
    assert(running.state.cost_checkpoint.values.electrical_input_wh == 560);

    OpenQuattEnergyHistory rebooted;
    rebooted.flash.size = running.flash.size;
    rebooted.flash.bytes = running.flash.bytes;
    rebooted.test_time_ms = running.test_time_ms + 1000;
    {
      const HourStateLock lock(&rebooted.mutex, 0);
      assert(rebooted.scan_archive_());
      rebooted.load_cost_checkpoint_();
      assert(rebooted.apply_sample_locked_(incoming));
      OpenQuattEnergyHistory::EnergyHistoryRecord recovered{};
      costs::CostRecord recovered_cost{};
      assert(rebooted.find_day_costs_(day, &recovered, &recovered_cost));
      assert(recovered.values.electrical_input_wh == 560);
      assert(rebooted.next_sequence_ == 1);  // The torn companion was completed in place.
      assert(recovered_cost.electricity_pico == 168'000'000'000);
      assert(rebooted.state.cost_checkpoint.costs.date_key == day + 1U);
    }
    cost_checkpoint_blob.clear();
  }

  {
    OpenQuattEnergyHistory history;
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xFFU);
    history.cost_meter_.configure(millis(), 300'000, costs::NO_PRICE, costs::Auxiliary::NONE);
    history.capture(14, 17, 0.050f);
    history.capture(15, 17, 0.020f);
    assert(history.cost_meter_.date == day + 1U);
    history.capture(14, 18, 0.060f);
    history.capture(14, 18, 0.070f);
    assert(history.active_date_key_ == day && !history.current_costs_tracked_);
    assert(history.current_values_.electrical_input_wh == 70);
    assert(history.hour(day, 18).values.electrical_input_wh == 70);
    history.capture(15, 18, 0.030f);
    assert(history.current_costs_tracked_ && history.current_costs_.electricity_pico == 0);
  }

  for (const bool nvs_failure : {false, true}) {
    cost_checkpoint_blob.clear();
    OpenQuattEnergyHistory history;
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xFFU);
    history.cost_meter_.configure(millis(), 300'000, costs::NO_PRICE, costs::Auxiliary::NONE);
    history.capture(14, 23, 0.560f);
    history.capture(14, 23, 0.570f);
    const auto old_checkpoint = cost_checkpoint_blob;
    fail_cost_checkpoint = nvs_failure;
    history.flash.fail_cost_writes = !nvs_failure;
    history.capture(15, 0, 0.010f);
    const auto protected_checkpoint = cost_checkpoint_blob;
    assert(nvs_failure == (protected_checkpoint == old_checkpoint));
    assert(history.active_date_key_ == day && history.pending_sample_count_ == 1);
    history.loop();  // Cooldown: a busy main loop must not exhaust the budget.
    assert(history.state.day_close_failures == 1 && cost_checkpoint_blob == protected_checkpoint);
    monotonic_ms += 5000U;
    history.loop();
    assert(history.active_date_key_ == day && cost_checkpoint_blob == protected_checkpoint);
    monotonic_ms += 5000U;
    history.loop();
    assert(history.active_date_key_ == day + 1U && history.pending_sample_count_ == 0);
    assert(history.flash_day(0).values.electrical_input_wh == 570);
    assert(history.next_sequence_ == 1);
    {
      const HourStateLock lock(&history.mutex, 0);
      OpenQuattEnergyHistory::EnergyHistoryRecord energy{};
      costs::CostRecord costs_record{};
      assert(!history.find_day_costs_(day, &energy, &costs_record));
    }
    assert(history.hour(day + 1U, 0).values.electrical_input_wh == 10);
    fail_cost_checkpoint = false;
    cost_checkpoint_blob.clear();
  }
  {
    // Use the production slot writer and restore reader on simulated NOR.
    // Erase/write layout and the daily checkpoint are independent.
    OpenQuattEnergyHistory history;
    auto prepare = [](OpenQuattEnergyHistory& h) {
      h.hour_flash_slot_count_ = 1;
      h.hour_archive_index_complete_ = true;
      h.flash.bytes.resize(h.HOUR_FLASH_BASE_OFFSET + h.HOUR_FLASH_SLOT_SIZE, 0xff);
      h.flash.size = h.flash.bytes.size();
      h.flash.after_write = [](const void*) {};
    };
    // Two 2 Wh readings at 0.20 EUR/kWh straddle a graceful restart.
    // The exported field is in milli-euros, so the control is exactly 1.
    {
      cost_checkpoint_blob.clear();
      OpenQuattEnergyHistory first, resumed, continuous;
      auto start = [&](OpenQuattEnergyHistory& h, float kwh) {
        prepare(h);
        h.cost_meter_.configure(millis(), 200000, costs::NO_PRICE, costs::Auxiliary::NONE);
        h.capture(14, 4, kwh);
      };
      auto next = [&](OpenQuattEnergyHistory& h, float kwh) {
        monotonic_ms += 10000U;
        h.clock.sample.timestamp += 10;
        h.clock.sample.second += 10;
        h.capture(14, 4, kwh);
      };
      start(continuous, 0);
      next(continuous, 0.002f);
      next(continuous, 0.004f);
      const auto expected = continuous.hour(day, 4).booking;
      assert(expected.electricity == 800000000 && costs::StoredHour::pack(expected).electricity == 1);
      cost_checkpoint_blob.clear();
      start(first, 0);
      next(first, 0.002f);
      assert(first.hour(day, 4).booking.electricity == 400000000);
      first.on_shutdown();
      // Existing OCH1 lab slots have no precision tail. A torn or unrelated
      // tail also leaves the independently checked milli-euro hours intact.
      for (bool legacy : {false, true}) {
        OpenQuattEnergyHistory fallback;
        prepare(fallback);
        fallback.flash.bytes = first.flash.bytes;
        auto* tail = fallback.flash.bytes.data() + fallback.HOUR_FLASH_BASE_OFFSET +
                     offsetof(OpenQuattEnergyHistory::EnergyHistoryHourDayRecord, open_hour);
        if (legacy)
          std::fill_n(tail, sizeof(costs::OpenHourPrecision), 0xff);
        else
          tail[sizeof(costs::OpenHourPrecision) - 1] ^= 1;
        const HourStateLock guard(&fallback.mutex, 0);
        fallback.restore_current_day_hours_(day, 4, first.current_values_, true, {});
        assert(fallback.hour(day, 4).booking.electricity == 0);
        assert(fallback.hour(day, 4).booking.flags & costs::ELECTRICITY_SEEN);
      }
      prepare(resumed);
      resumed.flash.bytes = first.flash.bytes;
      resumed.restore_costs_pending_ = true;
      resumed.cost_meter_.configure(millis(), 200000, costs::NO_PRICE, costs::Auxiliary::NONE);
      {
        const HourStateLock guard(&resumed.mutex, 0);
        resumed.scan_archive_();
        resumed.load_cost_checkpoint_();
      }
      resumed.capture(14, 4, 0.002f);
      next(resumed, 0.004f);
      const auto actual = resumed.hour(day, 4).booking;
      assert(actual.electricity == expected.electricity && costs::StoredHour::pack(actual).electricity == 1);
      cost_checkpoint_blob.clear();
    }
    prepare(history);
    constexpr uint32_t date = 20261114;
    const OpenQuattEnergyHistory::EnergyHistoryValues energy{10, 10, 0, 20, 0, 0, 20};
    const HourStateLock lock(&history.mutex, 0);
    history.capture_hour_delta_(date, 4, energy, false, {-1000000000LL, 0, costs::ELECTRICITY_SEEN});
    assert(history.write_hour_slot(date, true));
    OpenQuattEnergyHistory::EnergyHistoryHourDayRecord record{};
    assert(history.read_hour_day_record_(0, &record) && history.hour_day_record_valid_(record));
    assert(record.costs.valid(record.crc32) && record.costs.hours[4].electricity == -1);
    const auto snapshot = history.flash.bytes;
    // A graceful OTA flush has an intact tail. Never distribute the energy
    // recovered from a newer counter to the reboot hour as money.
    history.clear_hour_records_();
    history.restore_current_day_hours_(date, 6, energy, true, {});
    assert(history.hour(date, 4).booking.electricity == -1000000000LL);
    assert(history.hour(date, 6).booking.flags == 0);
    history.restore_current_day_hours_(date, 6, energy, true, {});
    assert(history.hour(date, 4).booking.electricity == -1000000000LL);
    assert(history.hour(date, 4).values.electrical_input_wh == 10);
    // One downgrade/upgrade check: the old reader verifies the first 696
    // bytes and may erase all new metadata when it rewrites its 708 bytes.
    assert(history.fnv1a_hash_(snapshot.data() + history.HOUR_FLASH_BASE_OFFSET, 696) == record.crc32);
    std::fill(history.flash.bytes.begin() + history.HOUR_FLASH_BASE_OFFSET + 708, history.flash.bytes.end(), 0xff);
    history.clear_hour_records_();
    history.restore_current_day_hours_(date, 6, energy, true, {});
    assert(history.hour(date, 4).values.electrical_input_wh == 10 && !history.hour(date, 4).booking.flags);
    // Simulated power cut after legacy kWh and part of the extension.
    std::fill(history.flash.bytes.begin() + history.HOUR_FLASH_BASE_OFFSET, history.flash.bytes.end(), 0xff);
    history.capture_hour_delta_(date, 4, {}, false, {2000000000LL, 0, costs::ELECTRICITY_SEEN});
    history.flash.fail_next_write_at = history.HOUR_FLASH_BASE_OFFSET;
    history.flash.torn_write_bytes = 810;
    assert(!history.write_hour_slot(date, true));
    assert(history.read_hour_day_record_(0, &record) && history.hour_day_record_valid_(record));
    assert(!record.costs.valid(record.crc32));

    OpenQuattEnergyHistory imported;
    prepare(imported);
    std::string line = "hourdaycost|20261114|16";
    for (int hour = 0; hour < 24; ++hour) line += "|10|20|0";
    for (int hour = 0; hour < 24; ++hour) line += hour == 4 ? "|-1|0|3" : "|0|0|0";
    assert(imported.import_days(line.c_str(), "", true).find(R"("hour_written":1)") != std::string::npos);
    const HourStateLock imported_lock(&imported.mutex, 0);
    assert(imported.read_hour_day_record_(0, &record) && imported.hour_day_record_valid_(record));
    assert(record.costs.valid(record.crc32) && record.costs.hours[4].gas == 0 && record.costs.hours[4].flags == 3);
  }

  {
    cost_checkpoint_blob.clear();
    OpenQuattEnergyHistory running;
    OpenQuattEnergyHistory::PendingSample snapshot{};
    snapshot.date_key = 20261114;
    snapshot.track_costs = true;
    snapshot.raw_electricity = 1000000;
    snapshot.values.electrical_input_wh = snapshot.raw_values.electrical_input_wh = 1000;
    snapshot.daily_costs.flags = costs::ELECTRICITY_SEEN;
    snapshot.daily_costs.electricity_pico = 300000000000LL;
    assert(running.checkpoint_costs_(snapshot, true));

    OpenQuattEnergyHistory reboot;
    reboot.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    reboot.flash.bytes.resize(reboot.flash.size, 0xff);
    reboot.load_cost_checkpoint_();
    reboot.restore_costs_pending_ = true;
    reboot.cost_meter_.configure(millis(), 300000, costs::NO_PRICE, costs::Auxiliary::NONE);
    reboot.capture(14, 12, 1.0f);
    assert(reboot.current_costs_.electricity_pico == 300000000000LL);
    auto midday = reboot.hour(20261114, 12);
    assert(midday.booking.electricity == 0 && !(midday.booking.flags & costs::ELECTRICITY_SEEN));
    assert(midday.booking.flags & costs::ELECTRICITY_GAP);
    reboot.clock.sample.timestamp += 10;
    reboot.clock.sample.second = 10;
    monotonic_ms += 10000;
    reboot.capture(14, 12, 1.1f);
    assert(reboot.hour(20261114, 12).booking.electricity == 30000000000LL);
    assert(reboot.current_costs_.electricity_pico == 330000000000LL);
    cost_checkpoint_blob.clear();
  }

  // The day card and hour bar use the same measured boiler-energy delta.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    cost_checkpoint_blob.clear();
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    constexpr uint32_t epoch = 1794614400U + 6 * 3600;
    h.clock.sample = Clock::Time::from_epoch_local(epoch);
    h.set_cost_rates(0.30, 1.50, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.capture(14, 6, 0);

    monotonic_ms += 30000;
    h.clock.sample = Clock::Time::from_epoch_local(epoch + 30);
    h.set_cost_auxiliary_quality(true, 4000.0f);
    h.sensor_states[5].publish(1.6f);
    h.set_cost_auxiliary_quality(false, 0.0f);
    h.capture_day_totals();

    const auto hour = h.hour(day, 6);
    const auto unit = costs::StoredHour::pack(hour.booking);
    assert(hour.values.boiler_heat_output_wh == 1600);
    assert(h.current_costs_.gas == 182025U && h.current_costs_.gas_pico == 273037500000LL);
    assert(unit.gas == 273 && (unit.flags & costs::GAS_SEEN) && (unit.flags & costs::GAS_GAP));
    cost_checkpoint_blob.clear();
  }

  // The system clock ticks between an older RTC observation and the sample.
  // The complete interval still has a dynamic tariff at the newer instant.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    const uint32_t epoch = 1794614400U;
    h.clock.sample = Clock::Time::from_epoch_local(epoch);
    h.state.dynamic_tariffs.period = {epoch - 100, epoch + 100, 200000};
    h.wall_override_ms = static_cast<uint64_t>(epoch) * 1000 + 999;
    h.capture(14, 0, 0);
    monotonic_ms += 10000;
    h.clock.sample.second = 9;
    h.clock.sample.timestamp = epoch + 9;
    h.wall_override_ms += 10000;
    h.capture(14, 0, 0.010f);
    assert(h.current_costs_.electricity_pico == 2000000000LL && h.current_costs_.unpriced_electricity == 0);
    assert(h.hour(day, 0).booking.electricity == 2000000000LL);
    // A genuine backward step has no reliable pricing interval.
    monotonic_ms += 10000;
    h.wall_override_ms -= 5000;
    h.capture(14, 0, 0.020f);
    assert(h.current_costs_.electricity_pico == 2000000000LL && h.current_costs_.unpriced_electricity == 10000);
    assert(h.hour(day, 0).booking.flags & costs::ELECTRICITY_GAP);
  }
  // A fixed dual electricity plan remains active alongside dynamic gas.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    const uint32_t boundary = 1794614400U + 7 * 3600U;
    h.clock.sample = Clock::Time::from_epoch_local(boundary - 10);
    h.state.dynamic_tariffs.period = {boundary - 100, boundary + 100, 1200000};
    h.state.dynamic_tariffs.electricity_enabled = false;
    h.fixed_electricity_.configure({300000, 200000, costs::FixedElectricityPlan::DUAL_DAILY, 23, 7},
                                   monotonic_ms - costs::MAX_SAMPLE_MS);
    h.cost_meter_.configure(millis(), costs::NO_PRICE, costs::NO_PRICE, costs::Auxiliary::NONE);
    h.wall_override_ms = (boundary - 10ULL) * 1000;
    h.capture(14, 6, 0);
    monotonic_ms += 20000;
    h.wall_override_ms += 20000;
    h.capture(14, 7, 0.010f);
    assert(h.hour(day, 6).booking.electricity == 1000000000LL);
    assert(h.hour(day, 7).booking.electricity == 1500000000LL);
    assert(h.current_costs_.electricity_pico == 2500000000LL);
  }
  // Settling a source change must not take a second, zero-length sample
  // under the new source. Keep real coverage gaps, but don't create one here.
  for (const bool was_dynamic : {false, true}) {
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    constexpr uint32_t epoch = 1794614400U + 17 * 3600U;
    const auto set_rates = [&](bool dynamic) {
      const bool already_settled = h.set_dynamic_cost_rates(dynamic, false, 0.0, NAN);
      h.set_cost_rates(dynamic ? NAN : 0.30, NAN, costs::Auxiliary::NONE,
                       dynamic ? costs::FixedElectricityPlan::SINGLE : costs::FixedElectricityPlan::DUAL_DAILY, 0.20,
                       23, 7, already_settled);
    };
    h.state.dynamic_tariffs.configure(was_dynamic, false, 0, costs::NO_PRICE);
    h.state.dynamic_tariffs.period = {epoch - 60U, epoch + 60U, 250000};
    if (!was_dynamic) {
      h.fixed_electricity_.configure({300000, 200000, costs::FixedElectricityPlan::DUAL_DAILY, 23, 7},
                                     millis() - costs::MAX_SAMPLE_MS);
    }
    h.wall_override_ms = 1000ULL * (epoch - 10U);
    h.capture(14, 16, 0);
    monotonic_ms += 20000;
    h.wall_override_ms += 20000;
    h.capture(14, 17, 0);
    monotonic_ms += 10000;
    h.wall_override_ms += 10000;
    h.sensor_states[0].publish(0.010f);
    h.sensor_states[1].publish(0.010f);
    const auto expected = was_dynamic ? 2500000000LL : 3000000000LL;
    set_rates(!was_dynamic);
    assert(h.current_costs_.electricity_pico == expected);
    assert(h.current_costs_.unpriced_electricity == 0);
    assert(!(h.current_costs_.flags & costs::ELECTRICITY_GAP));
    const auto hour = h.hour(day, 17).booking;
    assert(hour.electricity == expected && !(hour.flags & costs::ELECTRICITY_GAP));
    monotonic_ms += 20000;
    h.wall_override_ms += 20000;
    h.capture(14, 17, 0.020f);
    assert(h.current_costs_.electricity_pico == 5500000000LL);
    assert(!(h.hour(day, 17).booking.flags & costs::ELECTRICITY_GAP));
    // A genuinely unpriced interval must still appear in the coverage.
    monotonic_ms += 45000;
    h.wall_override_ms += 45000;
    h.capture(14, 17, 0.030f);
    assert(h.current_costs_.electricity_pico == 5500000000LL);
    assert(h.current_costs_.unpriced_electricity == 10000);
    assert(h.hour(day, 17).booking.flags & costs::ELECTRICITY_GAP);
  }
  // Europe/Amsterdam changes offset at 01:00 UTC. Run the same 10 Wh
  // interval through the actual capture/queue path on both transitions.
  setenv("TZ", "Europe/Amsterdam", 1);
  tzset();
  for (bool autumn : {false, true}) {
    struct tm boundary{};
    boundary.tm_year = 126;
    boundary.tm_mon = autumn ? 9 : 2;
    boundary.tm_mday = autumn ? 25 : 29;
    boundary.tm_hour = 1;
    const auto epoch = timegm(&boundary);
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    auto capture = [&](time_t time, float kwh) {
      struct tm local{};
      localtime_r(&time, &local);
      h.clock.sample.month = local.tm_mon + 1;
      h.clock.sample.minute = local.tm_min;
      h.clock.sample.second = local.tm_sec;
      h.clock.sample.timestamp = time;
      h.capture(local.tm_mday, local.tm_hour, kwh);
    };
    h.cost_meter_.configure(millis(), 200000, costs::NO_PRICE, costs::Auxiliary::NONE);
    capture(epoch - 10, 0);
    monotonic_ms += 10000;
    h.cost_meter_.configure(millis(), 600000, costs::NO_PRICE, costs::Auxiliary::NONE);
    monotonic_ms += 10000;
    capture(epoch + 10, 0.01f);
    assert(h.current_costs_.electricity_pico == 4000000000LL);
    if (autumn) {
      assert(h.hour(20261025, 2).booking.electricity == 4000000000LL);
    } else {
      assert(h.hour(20260329, 1).booking.electricity == 1000000000LL);
      assert(h.hour(20260329, 3).booking.electricity == 3000000000LL);
      for (const auto& row : h.state.hour_records) assert(!row.valid || row.hour != 2);
    }
  }
}
