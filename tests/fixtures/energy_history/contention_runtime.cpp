#include <ctime>
#include <sys/time.h>
#include "ContractTariffRecord.h"
#include "EnergyZeroContractFee.h"
#include "FixedElectricityTariff.h"
#include "EnergyHistoryCorrectionStore.h"
#include "EconomicHeat.h"

#include <array>
#include <atomic>
#include <bitset>
#include <algorithm>
#include <cassert>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace esphome::openquatt_energy_history::costs::energyzero {
enum class Carrier { ELECTRICITY, GAS };
}

namespace esphome::web_server_base {
struct Base {
  bool recovery{};
  uint32_t epoch{};
  bool is_recovery_active() const { return recovery; }
  uint32_t recovery_epoch() const { return epoch; }
};
Base server;
Base* global_web_server_base = &server;
}  // namespace esphome::web_server_base
namespace web_server_base = esphome::web_server_base;

namespace costs = esphome::openquatt_energy_history::costs;
namespace correction = esphome::openquatt_energy_history::correction;

struct OpenQuattFlashLayout {
  static constexpr uint32_t ENERGY_COSTS_OFFSET = 256U;
  static constexpr uint32_t ENERGY_COSTS_BYTES = 256U;
  static constexpr uint32_t ENERGY_COSTS_END_OFFSET = ENERGY_COSTS_OFFSET + ENERGY_COSTS_BYTES;
};

uint32_t monotonic_ms = 1000U;
uint32_t millis() { return monotonic_ms; }
uint32_t flash_us{};
uint32_t micros() { return flash_us; }

namespace network {
bool is_connected() { return false; }
}  // namespace network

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
std::array<std::vector<uint8_t>, 4> contract_blobs;
std::vector<uint8_t> pending_contract_blob;
size_t pending_contract_index;
bool fail_contract_commit, fail_contract_read;
bool fail_correction_buffer;
bool skip_correction_read_copy;
std::vector<const void*> correction_io_addresses;
unsigned contract_commits;
template <typename T>
struct RAMAllocator {
  enum Flags { ALLOC_INTERNAL };
  explicit RAMAllocator(Flags) {}
  T* allocate(size_t count) {
    assert(count == 1 && sizeof(T) == sizeof(correction::RuleRecord));
    if (fail_correction_buffer) return nullptr;
    auto* address = static_cast<T*>(std::malloc(sizeof(T)));
    assert(address);
    correction_io_addresses.push_back(address);
    return address;
  }
};
size_t contract_key(const char* key) {
  if (std::strcmp(key, "contracts_v4") == 0) return 0;
  if (std::strcmp(key, "corrections_v3") == 0) return 1;
  if (std::strcmp(key, "contracts_v1") == 0) return 2;
  if (std::strcmp(key, "corrections_v1") == 0) return 3;
  return contract_blobs.size();
}

int nvs_set_blob(nvs_handle_t, const char* key, const void* src, size_t size) {
  if (const auto i = contract_key(key); i < contract_blobs.size()) {
    assert(i < 2);
    if (i == 1)
      assert(std::find(correction_io_addresses.begin(), correction_io_addresses.end(), src) !=
             correction_io_addresses.end());
    const auto* bytes = static_cast<const uint8_t*>(src);
    pending_contract_blob.assign(bytes, bytes + size);
    pending_contract_index = i;
    return ESP_OK;
  }
  assert(std::strcmp(key, "costs_v1") == 0);
  if (fail_cost_checkpoint) return 1;
  const auto* bytes = static_cast<const uint8_t*>(src);
  cost_checkpoint_blob.assign(bytes, bytes + size);
  return ESP_OK;
}
constexpr int ESP_ERR_NVS_INVALID_LENGTH = 0x110c;
constexpr int ESP_ERR_NVS_TYPE_MISMATCH = 0x1103;
int nvs_get_blob(nvs_handle_t, const char* key, void* dst, size_t* size) {
  if (const auto i = contract_key(key); i < contract_blobs.size()) {
    if (i == 1)
      assert(std::find(correction_io_addresses.begin(), correction_io_addresses.end(), dst) !=
             correction_io_addresses.end());
    if (i == 0 && fail_contract_read) return 1;
    if (contract_blobs[i].empty()) return ESP_ERR_NVS_NOT_FOUND;
    if (*size < contract_blobs[i].size()) return ESP_ERR_NVS_INVALID_LENGTH;
    *size = contract_blobs[i].size();
    if (i == 1 && skip_correction_read_copy) return ESP_OK;
    std::memcpy(dst, contract_blobs[i].data(), *size);
    return ESP_OK;
  }
  assert(std::strcmp(key, "costs_v1") == 0);
  if (cost_checkpoint_blob.empty() || *size != cost_checkpoint_blob.size()) return ESP_ERR_NVS_NOT_FOUND;
  std::memcpy(dst, cost_checkpoint_blob.data(), *size);
  return ESP_OK;
}
int nvs_commit(nvs_handle_t) {
  if (!pending_contract_blob.empty()) {
    if (fail_contract_commit) return 1;
    contract_blobs[pending_contract_index] = std::move(pending_contract_blob);
    ++contract_commits;
  }
  return ESP_OK;
}
void nvs_close(nvs_handle_t) { pending_contract_blob.clear(); }

struct esp_partition_t {
  mutable std::vector<uint8_t> bytes;
  const Mutex* mutex;
  std::function<void(const void*)> after_write;
  std::function<void(size_t)> after_erase;
  bool fail_writes{false}, fail_reads{false}, pretend_write_succeeded{false};
  mutable size_t fail_next_read_at{SIZE_MAX};
  mutable size_t reads{};
  mutable size_t fail_next_write_at{SIZE_MAX};
  size_t size{256};
  size_t torn_write_bytes{0};
  bool fail_cost_writes{false};
  uint32_t read_us{};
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
  ++p->reads;
  flash_us += p->read_us;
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
    void recalc_timestamp_local() {
      struct tm civil{};
      civil.tm_year = year - 1900;
      civil.tm_mon = month - 1;
      civil.tm_mday = day_of_month;
      civil.tm_isdst = -1;
      timestamp = static_cast<uint32_t>(mktime(&civil));
    }
    void increment_day() {
      ++day_of_month;
      recalc_timestamp_local();
      *this = from_epoch_local(timestamp);
    }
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

// COMPONENT_TARIFF_DATES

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

class esphome::openquatt_energy_history::OpenQuattEnergyHistory {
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
  struct HeatingRates {
    int32_t electricity{costs::NO_PRICE};
    int32_t gas{costs::NO_PRICE};
  };
  // COMPONENT_DECLARATIONS

  struct Forecast {
    costs::TariffPeriod period{}, gas_period{};
    bool dynamic_enabled_without_forecast{};
    bool carry_market_rate{};
    uint64_t published_ms{};
    bool electricity_enabled{true}, gas_enabled{true};
    int32_t electricity_fee{costs::NO_PRICE}, gas_fee{costs::NO_PRICE};
    bool active() const {
      return (period.ends_at != 0 || gas_period.ends_at != 0 || dynamic_enabled_without_forecast) &&
             (electricity_enabled || gas_enabled);
    }
    bool busy() const { return false; }
    bool has_requests() const { return active(); }
    void prepare_carrier(size_t, int32_t) {}
    template <typename Settle>
    void poll(const char*, uint32_t, uint32_t, bool, Settle) {}
    bool config_changed(bool electricity, bool gas, int32_t new_electricity_fee, int32_t new_gas_fee) const {
      return electricity != electricity_enabled || gas != gas_enabled || new_electricity_fee != electricity_fee ||
             new_gas_fee != gas_fee;
    }
    void configure_carrier(size_t id, bool enabled, int32_t fee, bool planned_switch = false) {
      auto& active = id ? gas_enabled : electricity_enabled;
      auto& price = id ? gas_fee : electricity_fee;
      auto& quote = id ? gas_period : period;
      if ((active != enabled || price != fee) &&
          (!planned_switch || !enabled || !costs::energyzero::reprice_contract_fee(&quote, 1, price, fee)))
        quote = {};
      active = enabled;
      price = fee;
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
      const auto* selected = carrier == costs::energyzero::Carrier::GAS && gas_period.ends_at ? &gas_period : &period;
      out = selected->ends_at == 0 ? costs::TariffSchedule{}
                                   : costs::TariffSchedule{selected, 1, published_ms, {nullptr, 0, carry_market_rate}};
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
    correction::Corrections corrections;
    CorrectionJob correction_job;
    DisplayJob display_job;
    std::array<ContractState, 2> contracts;
    costs::ContractTariffClock contract_clock;
    costs::ContractTariffCatalog contract_catalog;
    costs::ContractTariffCatalog pending_contract_catalog;
    costs::ContractTariffCatalog edited_contract_catalog;
    costs::ContractTariffCatalog contract_readback;
    uint64_t last_contract_tick{};
    Forecast dynamic_tariffs;
    CostCheckpoint cost_checkpoint{};
    uint32_t day_close_failed_ms{}, day_close_retry_date{}, cost_checkpoint_ms{}, last_tariff_poll_ms{};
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
  const char* contract_timezone_{};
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
  mutable HourFlashSlot hour_flash_slot_buffer_{};
  uint32_t next_hour_sequence_{0};
  uint32_t archive_clear_generation_{0};
  uint32_t daily_archive_revision_{0};
  uint32_t day_scan_end_{0};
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
  std::atomic<uint32_t> display_queued_{0};
  std::atomic<uint32_t> correction_queued_{0};
  std::atomic<uint32_t> contract_edit_status_{0};
  std::atomic<uint32_t> contract_calendar_epoch_{0};
  std::atomic<bool> contract_storage_unconfirmed_{false};
  std::array<bool, 2> regular_dynamic_{};
  std::array<int32_t, 2> regular_fees_{costs::NO_PRICE, costs::NO_PRICE};
  mutable std::mutex contract_catalog_mutex_;
  std::atomic<bool> follow_pending_{false};
  uint32_t last_contract_retry_ms_{};
  std::function<void()> pending_contract_callback;
  void defer(std::function<void()> callback) {
    assert(!pending_contract_callback);
    pending_contract_callback = std::move(callback);
  }
  void finish_contract_request() { std::exchange(pending_contract_callback, {})(); }

  OpenQuattEnergyHistory() {
    for (size_t index = 0; index < daily_counters_.size(); ++index) {
      daily_counters_[index] = &sensor_states[index];
    }
    setup_daily_counters_();
    load_corrections_();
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

using esphome::openquatt_energy_history::OpenQuattEnergyHistory;

// COMPONENT_DEFINITIONS

bool consume_test_shutdown_marker() {
  bool stale_marker;
  return consume_clean_shutdown_marker(stale_marker);
}

int main() {
  constexpr uint32_t day = 20261114U;
  {
    using correction::ArchiveReader;
    using correction::Carrier;
    using correction::ReadStatus;
    OpenQuattEnergyHistory history;
    history.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    history.flash.bytes.resize(history.flash.size, 0xff);
    const auto write = [&](uint32_t date, uint32_t wh, const costs::DayCosts* cost = nullptr) {
      const HourStateLock lock(&history.mutex, 0);
      assert(lock);
      const OpenQuattEnergyHistory::EnergyHistoryValues v{wh, 0, 0, 0, 0, 0, 0};
      assert(history.write_record_(date, v, false, false, false, false, cost));
    };
    costs::DayCosts recorded{};
    recorded.flags = costs::ELECTRICITY_SEEN | costs::GAS_SEEN | costs::GAS_ESTIMATE;
    recorded.gas = 1000000;
    recorded.gas_pico = 1100000000000;
    write(day - 1, 2000, &recorded);
    write(day - 3, 0, &recorded);  // nonchronological, measured zero has distinct coverage
    write(day - 1, 3500);          // newer record without companion
    history.flash.bytes[2 * history.FLASH_SLOT_SIZE + offsetof(OpenQuattEnergyHistory::EnergyHistoryRecord, crc32)] ^=
        1U;
    {
      const HourStateLock lock(&history.mutex, 0);
      assert(history.scan_archive_());
      assert(history.next_sequence_ == 2U);  // boot scan drops the identifiable corrupt tail
    }
    const auto unchanged = history.flash.bytes;
    const correction::Rule electric{
        day - 3, day, 250000, correction::Carrier::ELECTRICITY, true, correction::Method::REPRICE_FIXED};
    uint32_t scratch[3]{};
    ArchiveReader reader(electric, day, scratch, 3);
    std::optional<ArchiveReader::Result> result;
    history.mutex.held_by_http = true;
    const auto reads_before = history.flash.reads;
    assert(history.advance_correction_preview(reader, &result) == ReadStatus::BUSY);
    assert(history.flash.reads == reads_before);
    history.mutex.held_by_http = false;
    const auto finish = [&](ArchiveReader& task) {
      ReadStatus status;
      for (unsigned step = 0; step < 20; ++step) {
        const auto start = history.flash.reads;
        status = history.advance_correction_preview(task, &result);
        assert(!history.mutex.acquired && history.flash.reads - start <= 8);
        if (status != ReadStatus::WORKING) return status;
      }
      assert(false);
      return status;
    };
    assert(finish(reader) == ReadStatus::READY && result);
    assert(result->absent_days == 1 && result->unreadable_days == 1);
    assert(result->projection.covered() == 1 && !result->projection.corrected.days);
    assert(!result->evidence.priceable && result->evidence.rule == electric);
    const auto old_evidence = result->evidence;
    assert(!result->projection.difference() && history.flash.bytes == unchanged);
    assert(history.flash.reads - reads_before == 6);  // drie posities inclusief CRC-fout, twee dagen, één kostenrecord
    const correction::Rule gas{day - 3, day, 1200000, Carrier::GAS, true, correction::Method::REPRICE_FIXED};
    uint32_t gas_scratch[3]{};
    ArchiveReader gas_reader(gas, day, gas_scratch, 3);
    assert(finish(gas_reader) == ReadStatus::READY && result);
    assert(result->projection.corrected.pico == 1200000000000);
    assert(result->projection.original.pico == 1100000000000);
    assert(history.flash.bytes == unchanged);

    uint32_t other[3]{};
    ArchiveReader unsafe(electric, day, other, 3);
    history.flash.fail_next_read_at = 0;
    assert(finish(unsafe) == ReadStatus::IO_ERROR && !result);
    ArchiveReader companion_error(electric, day, other, 3);
    history.flash.fail_next_read_at = OpenQuattFlashLayout::ENERGY_COSTS_OFFSET + history.FLASH_SLOT_SIZE;
    assert(finish(companion_error) == ReadStatus::IO_ERROR && !result);
    ArchiveReader too_small(electric, day, other, 2);
    assert(finish(too_small) == ReadStatus::INVALID && !result);
    ArchiveReader corrupt_identity(electric, day, other, 3);
    history.flash.bytes[0] ^= 1U;
    assert(finish(corrupt_identity) == ReadStatus::UNIDENTIFIABLE && !result);
    history.flash.bytes[0] ^= 1U;

    // Updating only the companion must invalidate even an already-completed
    // preview, though it does not change the clear generation or next sequence.
    const auto seq = history.next_sequence_;
    {
      const HourStateLock lock(&history.mutex, 0);
      auto existing = history.flash_day(1);
      assert(history.write_cost_record_(existing, recorded));
    }
    assert(history.next_sequence_ == seq);
    assert(history.advance_correction_preview(reader, &result) == ReadStatus::STALE && !result);
    ArchiveReader after_same_contents(electric, day, other, 3);
    assert(finish(after_same_contents) == ReadStatus::READY && result);
    assert(result->evidence.selection == old_evidence.selection);
    assert(!(result->evidence == old_evidence));  // same records, new mutation revision
    ArchiveReader before_clear(electric, day, other, 3);
    assert(history.advance_correction_preview(before_clear) == ReadStatus::WORKING);
    history.clear_history();
    assert(history.advance_correction_preview(before_clear, &result) == ReadStatus::STALE && !result);
    ArchiveReader empty(electric, day, other, 3);
    assert(finish(empty) == ReadStatus::READY && result);
    assert(result->absent_days == 3 && !result->projection.corrected.pico);
    assert(!result->evidence.priceable && result->evidence.selection != old_evidence.selection);
    // Rotate a full physical ring after a preview is ready; old dates cannot
    // survive as ghost rows in the next projection.
    write(day - 7, 1000);
    write(day - 6, 1000);
    write(day - 5, 1000);
    write(day - 4, 1000);
    ArchiveReader before_rotate(
        correction::Rule{day - 7, day, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
        day, nullptr, 0);
    assert(finish(before_rotate) == ReadStatus::INVALID);
    uint32_t week[7]{};
    ArchiveReader old_ring(
        correction::Rule{day - 7, day, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
        day, week, 7);
    assert(finish(old_ring) == ReadStatus::READY && result->projection.corrected.days == 4);
    write(day - 2, 1000);
    assert(history.advance_correction_preview(old_ring, &result) == ReadStatus::STALE && !result);
    ArchiveReader rotated(
        correction::Rule{day - 7, day, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
        day, week, 7);
    assert(finish(rotated) == ReadStatus::READY && result->projection.corrected.days == 3);
    assert(result->absent_days == 4);
  }
  {
    using correction::ArchiveReader;
    using correction::ReadStatus;
    OpenQuattEnergyHistory history;
    history.flash_slot_count_ = 12;
    history.flash_total_bytes_ = history.flash_slot_count_ * history.FLASH_SLOT_SIZE;
    history.flash.size = history.flash_total_bytes_;
    history.flash.bytes.resize(history.flash.size, 0xff);
    uint32_t scratch[3]{};
    ArchiveReader reader(
        correction::Rule{day - 3, day, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
        day, scratch, 3);
    assert(history.advance_correction_preview(reader) == ReadStatus::WORKING);
    assert(history.flash.reads == 8 && !history.mutex.acquired);
    assert(history.advance_correction_preview(reader) == ReadStatus::WORKING);
    assert(history.flash.reads == 12 && !history.mutex.acquired);
    for (unsigned n = 0; n < 2; ++n) assert(history.advance_correction_preview(reader) == ReadStatus::WORKING);
    std::optional<ArchiveReader::Result> result;
    assert(history.advance_correction_preview(reader, &result) == ReadStatus::READY);
    assert(result->absent_days == 3 && history.flash.reads == 12);
  }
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
    const auto pending_before_clear = history.pending_sample_count_;
    assert(pending_before_clear > 0);
    history.clear_history();
    assert(history.pending_sample_count_ == pending_before_clear && history.clears == 0);
    history.mutex.held_by_http = false;
    history.loop();
    assert(history.pending_sample_count_ == 0 && history.clears == 1 && !history.has_current_day_ &&
           history.day_writes.size() == 1);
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
    const auto revision_before_hour_write = history.daily_archive_revision_;
    const auto sequence_before_hour_write = history.next_hour_flash_sequence_;
    assert(!history.write_hour_slot(date, true));
    assert(history.next_hour_flash_sequence_ == sequence_before_hour_write);
    assert(history.daily_archive_revision_ != revision_before_hour_write);
    assert(history.read_hour_day_record_(0, &record) && history.hour_day_record_valid_(record));
    assert(!record.costs.valid(record.crc32));

    OpenQuattEnergyHistory imported;
    prepare(imported);
    std::string line = "hourdaycost|20261114|16";
    for (int hour = 0; hour < 24; ++hour) line += "|10|20|0";
    for (int hour = 0; hour < 24; ++hour) line += hour == 4 ? "|-1|0|3" : "|0|0|0";
    assert(imported.import_days(line.c_str(), "", true).find(R"("hour_written":1)") != std::string::npos);

    // An installation export omits unknown heat pump counters from a gas-only hour.
    OpenQuattEnergyHistory sparse;
    prepare(sparse);
    std::string gas_line = "hourdaycost|20261115|512";
    for (int hour = 0; hour < 24; ++hour)
      gas_line +=
          hour == 9 ? "|4294967295|4294967295|4294967295|4294967295|4294967295|8790|4294967295" : "|0|0|0|0|0|0|0";
    for (int hour = 0; hour < 24; ++hour) gas_line += hour == 9 ? "|0|14|2" : "|0|0|0";
    assert(sparse.import_days(gas_line.c_str(), "", true).find(R"("hour_written":1)") != std::string::npos);
    const HourStateLock imported_lock(&imported.mutex, 0);
    assert(imported.read_hour_day_record_(0, &record) && imported.hour_day_record_valid_(record));
    assert(record.costs.valid(record.crc32) && record.costs.hours[4].gas == 0 && record.costs.hours[4].flags == 3);
    const HourStateLock sparse_lock(&sparse.mutex, 0);
    assert(sparse.read_hour_day_record_(0, &record) && sparse.hour_day_record_valid_(record));
    assert(record.hour_mask == (1U << 9) && record.hours[9].electrical_input_wh == UINT32_MAX &&
           record.hours[9].heatpump_heat_output_wh == UINT32_MAX && record.hours[9].boiler_heat_output_wh == 8790);
    assert(record.costs.valid(record.crc32) && record.costs.hours[9].gas == 14 && record.costs.hours[9].flags == 2);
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
  // Calendar edits use trusted time without touching the ongoing meter
  // sample, and make the new revision visible only after a verified save.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    OpenQuattEnergyHistory local;
    local.contract_timezone_ = "UTC";
    constexpr uint32_t now = 1794614400U;
    const costs::FixedContract successor{now + 86'400, 0, 170'000};
    local.wall_override_ms = uint64_t(now) * 1000;
    assert(local.set_fixed_contracts(Carrier::ELECTRICITY, 0, &successor, 1) == Edit::CLOCK_UNAVAILABLE);
    local.synchronize_contract_clock();
    fail_contract_commit = true;
    assert(local.set_fixed_contracts(Carrier::ELECTRICITY, 0, &successor, 1) == Edit::STORAGE_UNAVAILABLE);
    assert(local.state.contract_catalog.records[0].revision == 0 && !local.contract_storage_unconfirmed_.load());
    fail_contract_commit = false;
    assert(local.set_fixed_contracts(Carrier::ELECTRICITY, 0, &successor, 1) == Edit::SAVED);
    assert(local.state.contract_catalog.records[0].entries[0].price == 170'000 && contract_commits == 1);
    assert(local.set_fixed_contracts(Carrier::ELECTRICITY, 0, nullptr, 0) == Edit::STALE);
    assert(local.set_fixed_contracts(Carrier::ELECTRICITY, 1, &successor, 1) == Edit::UNCHANGED);
    assert(contract_commits == 1 && local.state.contract_catalog.records[1].revision == 0);

    OpenQuattEnergyHistory restored;
    restored.contract_timezone_ = "UTC";
    restored.load_contracts_();
    assert(restored.state.contract_catalog.records[0].revision == 1);
    assert(restored.state.contract_catalog.records[0].entries[0].starts_at == successor.starts_at);
    restored.wall_override_ms = local.wall_override_ms;
    restored.synchronize_contract_clock();
    assert(restored.set_fixed_contracts(Carrier::ELECTRICITY, 1, nullptr, 0) == Edit::SAVED);
    OpenQuattEnergyHistory canceled;
    canceled.contract_timezone_ = "UTC";
    canceled.load_contracts_();
    assert(canceled.state.contract_catalog.records[0].revision == 2 &&
           canceled.state.contract_catalog.records[0].count == 0);
    assert(contract_commits == 2);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Inclusive date selection uses the real local midnight on both DST days.
  {
    setenv("TZ", "Europe/Amsterdam", 1);
    tzset();
    assert(costs::contract_date_boundary(20260329, true) - costs::contract_date_boundary(20260329) == 23 * 3600U);
    assert(costs::contract_date_boundary(20261025, true) - costs::contract_date_boundary(20261025) == 25 * 3600U);
    OpenQuattEnergyHistory history;
    OpenQuattEnergyHistory::EnergyHistoryHourDayRecord hours{};
    hours.hour_mask = (1U << 24U) - 1U;
    hours.hours[2].electrical_input_wh = 2000U;  // 00:00 and 01:00 UTC in one local bucket.
    const costs::FixedElectricityRates rates{300000, 200000, costs::FixedElectricityPlan::DUAL_DAILY, 23, 7};
    assert(history.dual_hour_cost_(hours, rates, costs::contract_date_boundary(20261025),
                                   costs::contract_date_boundary(20261025, true), 2000U) == 400000000000LL);
    assert(!history.dual_hour_cost_(hours, rates, costs::contract_date_boundary(20261025),
                                    costs::contract_date_boundary(20261025, true), 1999U));
    const auto new_year = costs::contract_date_boundary(20270101);
    assert(new_year == 1798758000U);
    assert(costs::contract_date_boundary(20261231, true) == new_year);
    setenv("TZ", "UTC", 1);
    tzset();
  }
  // Jaarcontract, opvolger en opslag van beide dragers.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    OpenQuattEnergyHistory local;
    local.contract_timezone_ = "UTC";
    local.wall_override_ms = 1794614400000ULL;
    local.synchronize_contract_clock();
    costs::FixedContract rows[3], gas;
    assert(costs::parse_fixed_contract_row("20250101,20251231,250000", rows[0]));
    assert(costs::parse_fixed_contract_row("20260101,20261231,18000,dynamic", rows[1]));
    assert(costs::parse_fixed_contract_row("20270101,0,300000,nl,190000,23,7", rows[2]));
    assert(rows[2].off_start == 23 && rows[2].off_end == 7);
    assert(costs::parse_fixed_contract_row("20260101,0,0,dynamic", gas));
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, rows, 3, &rows[2], 1) == Edit::INVALID);
    assert(!contract_commits && contract_blobs[0].empty());
    fail_contract_commit = true;
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, rows, 3, &gas, 1) == Edit::STORAGE_UNAVAILABLE);
    assert(!contract_commits && contract_blobs[0].empty());
    fail_contract_commit = false;
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, rows, 3, &gas, 1) == Edit::SAVED);
    assert(contract_commits == 1);
    OpenQuattEnergyHistory restored;
    restored.contract_timezone_ = "UTC";
    restored.load_contracts_();
    const auto& catalog = restored.state.contract_catalog;
    assert(catalog.revision() == 1 && !catalog.use[0].since && !catalog.use[1].since);
    for (size_t i = 0; i < 3; ++i) assert(rows[i].same_rate(catalog.records[0].entries[i]));
    assert(gas.same_rate(catalog.records[1].entries[0]));
    assert(
        !restored.contract_correction_current_({20260101, 20260102, 18000, correction::Carrier::ELECTRICITY, true}, 1));
    assert(!restored.contract_correction_current_({20270101, 20270102, 300000, correction::Carrier::ELECTRICITY, true},
                                                  1));
    assert(
        restored.contract_correction_current_({20250101, 20250102, 250000, correction::Carrier::ELECTRICITY, true}, 1));
    for (const auto invalid : {"20260101,0,-1,dynamic", "20260101,0,0,dynamic,0", "20260101,0,0,nl,0,24,7",
                               "20260101,0,0,daily,0,7,7", "20260101,0,0,other", "20260101,0,0,nl,0,7,8,9"})
      assert(!costs::parse_fixed_contract_row(invalid, rows[0]));
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // A restored catalogue can price new use and still follow its future plan.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    constexpr uint32_t start = 1794614400U, next = start + 86400U;
    OpenQuattEnergyHistory source;
    source.contract_timezone_ = "UTC";
    source.wall_override_ms = uint64_t(start + 300) * 1000U;
    source.synchronize_contract_clock();
    source.capture(14, 0, 0);
    const costs::FixedContract power[]{{start, 0, 300000}, {next, 0, 400000}};
    const costs::FixedContract gas[]{{start, 0, 1100000}, {next, 0, 1200000}};
    assert(source.set_fixed_contracts(Carrier::BOTH, 0, power, 1, gas, 1, start) == Edit::SAVED);
    assert(source.set_fixed_contracts(Carrier::BOTH, 1, power, 2, gas, 2, 0, 0, 0, false, 0, next) == Edit::SAVED);
    const auto saved = source.state.contract_catalog;
    contract_blobs[0].clear();
    OpenQuattEnergyHistory destination;
    destination.contract_timezone_ = "UTC";
    destination.wall_override_ms = uint64_t(start + 301) * 1000U;
    destination.set_cost_rates(.25, 1.25, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7,
                               false);
    destination.synchronize_contract_clock();
    destination.capture(14, 0, 0);
    auto invalid = saved;
    ++invalid.records[0].entries[0].starts_at;
    assert(destination.restore_contract_backup_(invalid, 0) == Edit::INVALID);
    auto backup = saved;
    assert(destination.restore_contract_backup_(backup, 0) == Edit::SAVED);
    assert(destination.state.contract_catalog.records[1].entries[1].scheduled());
    assert(destination.state.contract_catalog.use[0].since == start + 301);
    assert(destination.state.contract_catalog.use[1].since == start + 301);
    assert(destination.current_heating_rates().electricity == 300000 &&
           destination.current_heating_rates().gas == 1100000);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Both carriers use one commit. A conflict or failed commit preserves both.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    OpenQuattEnergyHistory local;
    local.contract_timezone_ = "UTC";
    constexpr uint32_t now = 1794614400U;
    costs::ContractTariffCatalog pilot_catalogue;
    pilot_catalogue.version = 3;
    const auto* pilot_bytes = reinterpret_cast<const uint8_t*>(&pilot_catalogue);
    const std::vector<uint8_t> pilot(pilot_bytes, pilot_bytes + sizeof(pilot_catalogue));
    contract_blobs[2] = pilot;
    local.load_contracts_();
    assert(!local.contract_storage_unconfirmed_.load() && !local.state.contract_catalog.revision());
    local.wall_override_ms = uint64_t(now) * 1000;
    local.synchronize_contract_clock();
    const costs::FixedContract historic{now - 86'400, now, 250'000};
    const costs::FixedContract conflict[]{historic, historic};
    const costs::FixedContract gas{now - 86'400, now, 1'200'000};
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, &historic, 1, conflict, 2) == Edit::INVALID);
    assert(contract_blobs[0].empty() && !contract_commits);
    fail_contract_commit = true;
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, &historic, 1, &gas, 1) == Edit::STORAGE_UNAVAILABLE);
    assert(contract_blobs[0].empty() && !contract_commits);
    fail_contract_commit = false;
    assert(local.set_fixed_contracts(Carrier::BOTH, 0, &historic, 1, &gas, 1) == Edit::SAVED);
    OpenQuattEnergyHistory restored;
    restored.contract_timezone_ = "UTC";
    restored.load_contracts_();
    assert(restored.state.contract_catalog.revision() == 1 && contract_commits == 1);
    assert(restored.state.contract_catalog.records[0].entries[0].price == 250'000 &&
           restored.state.contract_catalog.records[1].entries[0].price == 1'200'000);
    assert(!restored.state.contract_catalog.use[0].since && !restored.state.contract_catalog.use[1].since);
    const correction::Rule selected{
        20261113, 20261114, 250'000, correction::Carrier::ELECTRICITY, true, correction::Method::REPRICE_FIXED};
    assert(restored.contract_correction_current_(selected, 1));
    assert(!restored.contract_correction_current_(selected, 2));
    auto wrong = selected;
    ++wrong.rate;
    assert(!restored.contract_correction_current_(wrong, 1));
    assert(contract_blobs[2] == pilot);
    contract_blobs[2].clear();
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // The actual correction NVS adapter owns a separate key and verifies with
  // a fresh handle. Commit failure does not expose a rule or keep staging open.
  {
    using correction::SaveResult;
    constexpr uint32_t today = 20270101;
    constexpr correction::Rule rule{
        20261229, 20261231, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE};
    const correction::ArchiveEvidence evidence{rule, 100, 1, 2, 3, true};
    correction::RuleRecord pilot_record;
    pilot_record.version = 2;
    const auto* pilot_bytes = reinterpret_cast<const uint8_t*>(&pilot_record);
    const std::vector<uint8_t> pilot(pilot_bytes, pilot_bytes + sizeof(pilot_record));
    contract_blobs[3] = pilot;
    CorrectionNvsStore nvs;
    correction::Corrections rules;
    assert(rules.restore(nvs) && rules.revision() == 0U);
    const auto plan = rules.preview(rule, evidence, today);
    assert(plan && contract_blobs[1].empty() && !contract_commits);
    fail_contract_commit = true;
    assert(rules.confirm(nvs, *plan, evidence, today) == SaveResult::UNCONFIRMED);
    assert(!rules.applies(rule, evidence) && pending_contract_blob.empty() && contract_blobs[1].empty());
    fail_contract_commit = false;
    assert(rules.restore(nvs));
    skip_correction_read_copy = true;
    assert(rules.confirm(nvs, *plan, evidence, today) == SaveResult::UNCONFIRMED);
    assert(!rules.applies(rule, evidence));
    skip_correction_read_copy = false;
    assert(rules.restore(nvs) && rules.applies(rule, evidence));
    assert(contract_blobs[1].size() == sizeof(correction::RuleRecord) && contract_commits == 1);

    CorrectionNvsStore boot_nvs;
    correction::Corrections after_boot;
    assert(after_boot.restore(boot_nvs) && after_boot.applies(rule, evidence));
    assert(after_boot.invalidate_archive(boot_nvs, *after_boot.revision()) == SaveResult::SAVED);
    assert(!after_boot.applies(rule, evidence) && contract_commits == 2);
    CorrectionNvsStore restore_nvs;
    correction::Corrections after_restore;
    assert(after_restore.restore(restore_nvs) && !after_restore.applies(rule, evidence));
    assert(after_restore.undo(restore_nvs, rule, *after_restore.revision()) == SaveResult::SAVED);
    assert(!after_restore.find(correction::Carrier::ELECTRICITY, 20261229));
    contract_blobs[1].pop_back();  // Wrong record length must not look like a new installation.
    assert(!after_restore.restore(restore_nvs));
    assert(contract_blobs[0].empty());
    assert(contract_blobs[3] == pilot);
    contract_blobs[3].clear();
    contract_blobs[1].clear();
    contract_commits = 0;
  }
  // Protect existing history when persisting correction invalidation fails.
  // Restoring byte-identical records after a clear must not revive the rule.
  {
    using correction::SaveResult;
    constexpr correction::Rule rule{
        20261113U, 20261114U, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE};
    constexpr correction::ArchiveEvidence evidence{rule, 100, 1, 2, 3, true};
    constexpr auto* day_export = "day|20261113|300|550|0\n";
    CorrectionNvsStore store;
    OpenQuattEnergyHistory history;
    assert(history.import_days(day_export, "", true).find(R"("written":1)") != std::string::npos);
    const auto plan = history.state.corrections.preview(rule, evidence, 20261114U);
    assert(plan && history.state.corrections.confirm(store, *plan, evidence, 20261114U) == SaveResult::SAVED);
    const auto original = history.flash.bytes;
    fail_correction_buffer = true;
    assert(history.import_days("day|20261112|200|350|0\n") == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.flash.bytes == original && contract_commits == 1);
    fail_correction_buffer = false;
    fail_contract_commit = true;
    history.clear_history();
    assert(history.flash.bytes == original && history.clears == 0 && history.archive_clear_generation_ == 0);
    assert(history.import_days("day|20261112|200|350|0\n") == R"({"ok":false,"error":"archive_write_unconfirmed"})");
    assert(history.flash.bytes == original && contract_commits == 1);

    // Non-destructive empty-slot imports remain available. Provenance must
    // still be re-read before the correction can be used on a view.
    assert(history.import_days("day|20261112|200|350|0\n", "", true).find(R"("written":1)") != std::string::npos);
    assert(contract_commits == 1);
    fail_contract_commit = false;
    history.clear_history();
    assert(history.clears == 1 && history.archive_clear_generation_ == 1 && contract_commits == 2);
    assert(history.import_days(day_export, "", true).find(R"("written":1)") != std::string::npos);
    assert(!history.state.corrections.applies(rule, evidence));
    OpenQuattEnergyHistory rebooted;
    assert(!rebooted.state.corrections.applies(rule, evidence));
    assert(rebooted.state.corrections.find(correction::Carrier::ELECTRICITY, rule.from) == rule);
    correction::RuleListing list;
    assert(rebooted.list_history_corrections(list) == correction::ReadStatus::READY && list.count == 1);
    assert(list.entries[0].rule == rule && list.entries[0].needs_review);
    contract_blobs[1].clear();
    contract_commits = 0;
  }
  {
    constexpr correction::Rule rule{
        20261113U, 20261114U, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE};
    constexpr correction::ArchiveEvidence evidence{rule, 100, 1, 2, 3, true};
    CorrectionNvsStore store;
    OpenQuattEnergyHistory history;
    const auto plan = history.state.corrections.preview(rule, evidence, 20261114U);
    assert(plan);
    assert(history.state.corrections.confirm(store, *plan, evidence, 20261114U) == correction::SaveResult::SAVED);
    assert(history.import_days("day|20261113|300|550|0\nday|20261112|200|350|0\n").find(R"("written":2)") !=
           std::string::npos);
    assert(contract_commits == 2 && !history.state.corrections.applies(rule, evidence));
    contract_blobs[1].clear();
    contract_commits = 0;
  }
  // Prepare and confirm against the real archive reader and NVS adapter.
  // Cumulative totals and their original costs are never written by either
  // applying or undoing this projection.
  {
    using correction::ArchiveReader;
    using correction::ReadStatus;
    using correction::SaveResult;
    constexpr uint32_t today = 20261114U;
    constexpr correction::Rule rule{
        20261113U, today, 250000, correction::Carrier::ELECTRICITY, true, correction::Method::REPRICE_FIXED};
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = 1794614400000ULL;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    const auto write_price = [&](OpenQuattEnergyHistory& history, uint32_t date, int64_t price = 600000000000LL) {
      const HourStateLock lock(&history.mutex, 0);
      assert(lock);
      const OpenQuattEnergyHistory::EnergyHistoryValues units{2000, 0, 0, 0, 0, 0, 0};
      costs::DayCosts old;
      old.flags = costs::ELECTRICITY_SEEN;
      old.electricity_pico = price;
      assert(history.write_record_(date, units, false, false, false, false, &old));
    };
    write_price(h, rule.from);
    const auto finish = [&](ArchiveReader& reader) {
      std::optional<ArchiveReader::Result> result;
      ReadStatus status = ReadStatus::WORKING;
      for (size_t step = 0; step < 32 && status == ReadStatus::WORKING; ++step) {
        status = h.advance_correction_preview(reader, &result);
      }
      assert(status == ReadStatus::READY && result);
      assert(result->projection.original.pico == 600000000000LL);
      assert(result->projection.corrected.pico == 500000000000LL);
      assert(result->projection.difference() == -100000000000LL);
      return result->evidence;
    };
    uint32_t scratch[1], fresh_scratch[1];
    ArchiveReader preview(rule, today, scratch, 1);
    finish(preview);
    std::optional<correction::PendingCorrection> pending;
    assert(h.prepare_history_correction(preview, pending) == ReadStatus::STALE && !pending);
    h.synchronize_contract_clock();
    assert(h.prepare_history_correction(preview, pending) == ReadStatus::READY && pending && !contract_commits);
    write_price(h, rule.from - 1);  // Old preview must not be authorized on a changed archive.
    ArchiveReader newer(rule, today, fresh_scratch, 1);
    const auto recent = finish(newer);
    assert(h.confirm_history_correction(*pending, newer) == SaveResult::STALE && !contract_commits);
    assert(h.prepare_history_correction(newer, pending) == ReadStatus::READY && pending);
    ArchiveReader confirm(rule, today, scratch, 1);
    assert(finish(confirm) == recent);
    const auto expected = h.flash.bytes;
    h.mutex.held_by_http = true;
    assert(h.confirm_history_correction(*pending, confirm) == SaveResult::BUSY);
    h.mutex.held_by_http = false;
    fail_contract_commit = true;
    assert(h.confirm_history_correction(*pending, confirm) == SaveResult::UNCONFIRMED);
    assert(h.flash.bytes == expected && !contract_commits);
    fail_contract_commit = false;
    assert(h.prepare_history_correction(newer, pending) == ReadStatus::READY && pending);
    assert(h.confirm_history_correction(*pending, confirm) == SaveResult::SAVED);
    assert(h.flash.bytes == expected && contract_commits == 1);
    correction::RuleListing list;
    assert(h.list_history_corrections(list) == ReadStatus::READY && list.count == 1 && list.revision == 1);
    assert(list.entries[0].rule == rule && !list.entries[0].needs_review);
    std::optional<ArchiveReader::Result> saved;
    assert(h.read_saved_history_correction(confirm, saved) == ReadStatus::READY && saved);
    assert(saved->projection.original.pico == 600000000000LL && saved->projection.corrected.pico == 500000000000LL);
    correction::RuleRecord backup;
    assert(h.state.corrections.snapshot(backup));
    OpenQuattEnergyHistory rebooted;
    assert(rebooted.state.corrections.applies(rule, recent));
    assert(rebooted.undo_history_correction(rule, *rebooted.state.corrections.revision()) == SaveResult::SAVED);
    assert(!rebooted.state.corrections.applies(rule, recent));
    assert(h.flash.bytes == expected && contract_commits == 2);

    // A replacement controller imports the same records into different slots.
    OpenQuattEnergyHistory destination;
    destination.contract_timezone_ = "UTC";
    destination.wall_override_ms = 1794614400000ULL;
    destination.synchronize_contract_clock();
    destination.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    destination.flash.bytes.resize(destination.flash.size, 0xff);
    write_price(destination, rule.from - 3);
    write_price(destination, rule.from - 2);
    constexpr auto* saved_day = "daycost|20261113|2000|0|0|0|0|0|0|600000000000|0|0|0|0|0|1\n";
    assert(destination.import_days(saved_day, "", true).find(R"("written":1)") != std::string::npos);
    constexpr auto* gas_day =
        "daycost|20261109|4294967295|4294967295|4294967295|4294967295|4294967295|"
        "8790|8790|0|0|0|1000000|0|1000000|32\n";
    assert(destination.import_days(gas_day, "", true).find(R"("written":1)") != std::string::npos);
    const auto copied = destination.flash.bytes;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    assert(destination.restore_correction_backup_(backup, 1) == Edit::STALE);
    assert(destination.restore_correction_backup_(backup, 2) == Edit::SAVED);
    ArchiveReader relocated(rule, today, fresh_scratch, 1);
    while (destination.advance_correction_preview(relocated, nullptr) == ReadStatus::WORKING) {
    }
    assert(destination.read_saved_history_correction(relocated, saved) == ReadStatus::READY);
    assert(saved->evidence.sequence != recent.sequence);
    assert(saved->evidence.selection != recent.selection && saved->evidence.portable == recent.portable &&
           destination.flash.bytes == copied);
    // Same date and usage, different booked costs: keep the adjustment dormant.
    write_price(destination, rule.from, 610000000000LL);
    ArchiveReader different(rule, today, fresh_scratch, 1);
    while (destination.advance_correction_preview(different, nullptr) == ReadStatus::WORKING) {
    }
    assert(destination.read_saved_history_correction(different, saved) == ReadStatus::INVALID);
    contract_blobs[1].clear();
    contract_commits = 0;
  }
  // De opstartscan bewijst welk deel leeg is. Na een leesfout is dat bewijs vervallen.
  {
    using correction::ArchiveReader;
    using correction::ReadStatus;
    OpenQuattEnergyHistory h;
    h.flash_slot_count_ = 16384;
    h.flash.size = h.flash_total_bytes_ = h.flash_slot_count_ * h.FLASH_SLOT_SIZE;
    h.flash.bytes.resize(h.flash.size, 0xff);
    const auto scan = [&]() {
      const HourStateLock lock(&h.mutex, 0);
      return h.scan_archive_();
    };
    const auto write = [&]() {
      const HourStateLock lock(&h.mutex, 0);
      return h.write_record_(day - 1, {2000, 0, 0, 0, 0, 0, 0}, false, false, false, false);
    };
    const auto preview = [&](ReadStatus expected, size_t reads) {
      const auto before = h.flash.reads;
      uint32_t scratch[1];
      ArchiveReader reader({day - 1, day, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
                           day, scratch, 1);
      std::optional<ArchiveReader::Result> result;
      auto status = ReadStatus::WORKING;
      for (unsigned step = 0; step < 2050 && status == ReadStatus::WORKING; ++step)
        status = h.advance_correction_preview(reader, &result);
      assert(status == expected && h.flash.reads - before == reads && !h.mutex.acquired);
      if (expected == ReadStatus::READY) {
        assert(result && result->projection.corrected.pico == 500000000000LL);
      } else {
        assert(!result);
      }
    };
    assert(write() && scan());
    preview(ReadStatus::READY, 2);
    h.flash.fail_next_read_at = 17 * h.FLASH_SLOT_SIZE;
    assert(!scan());
    preview(ReadStatus::READY, h.flash_slot_count_ + 1);
    assert(scan());
    // Een mislukte tweede schrijfactie verandert de sequentie niet.
    h.flash.fail_next_write_at = h.FLASH_SLOT_SIZE;
    h.flash.torn_write_bytes = 3;
    assert(!write() && h.next_sequence_ == 1);
    preview(ReadStatus::UNIDENTIFIABLE, 2);
    assert(scan());
    preview(ReadStatus::UNIDENTIFIABLE, 2);
    // Ook voorbij een lange reeks lege posities telt een enkel afwijkend
    // byte mee, zelfs als de magic van het record nog uit 0xff bestaat.
    std::fill_n(h.flash.bytes.begin() + h.FLASH_SLOT_SIZE, h.flash.torn_write_bytes, 0xff);
    h.flash.bytes[100 * h.FLASH_SLOT_SIZE + 20] = 0;
    assert(scan());
    preview(ReadStatus::UNIDENTIFIABLE, 101);
  }
  // Zonder opstartscan controleert ook een korte aanvraag alle posities.
  {
    using Action = OpenQuattEnergyHistory::CorrectionAction;
    using Status = OpenQuattEnergyHistory::CorrectionStatus;
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = 1794614400000ULL;
    h.flash_slot_count_ = 16384;
    h.flash.size = h.flash_total_bytes_ = h.flash_slot_count_ * h.FLASH_SLOT_SIZE;
    h.flash.bytes.resize(h.flash.size, 0xff);
    h.synchronize_contract_clock();
    const auto ticket = h.enqueue_history_correction_(
        {Action::PREVIEW,
         {20261113U, 20261114U, 250000, correction::Carrier::ELECTRICITY, false, correction::Method::AVERAGE},
         0,
         0});
    assert(ticket);
    const auto step = [&]() {
      const auto before = h.flash.reads;
      monotonic_ms += 20;
      h.wall_override_ms += 20;
      h.loop();
      assert(!h.mutex.acquired && h.flash.reads - before <= 64);
      return h.flash.reads - before;
    };
    // Een trage leesstap verbruikt het budget, ook als de microsecondenteller overloopt.
    flash_us = UINT32_MAX - 500;
    h.flash.read_us = 125;
    assert(step() == 8);
    h.flash.read_us = 0;
    h.mutex.held_by_http = true;
    assert(step() == 0);
    h.mutex.held_by_http = false;
    assert(step() == 64);
    std::optional<OpenQuattEnergyHistory::CorrectionResponse> response;
    for (unsigned i = 0; i < 260; ++i) {
      step();
      assert(h.read_correction_response_(ticket, response) && response);
      if (response->status != Status::PENDING) break;
    }
    assert(response->status == Status::PREVIEW && !response->can_confirm && response->totals);
    assert(response->totals->absent_days == 1 && h.flash.reads == h.flash_slot_count_ && !contract_commits);
  }
  // Real mailbox and main-loop job: preview and read are nonmutating;
  // confirm scans anew and only reports success after durable readback.
  {
    using Action = OpenQuattEnergyHistory::CorrectionAction;
    using Status = OpenQuattEnergyHistory::CorrectionStatus;
    using Response = OpenQuattEnergyHistory::CorrectionResponse;
    constexpr correction::Rule rule{
        20261113U, 20261114U, 250000, correction::Carrier::ELECTRICITY, true, correction::Method::REPRICE_FIXED};
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = 1794614400000ULL;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    h.synchronize_contract_clock();
    const auto write_price = [&](uint32_t date) {
      const HourStateLock lock(&h.mutex, 0);
      assert(lock);
      const OpenQuattEnergyHistory::EnergyHistoryValues units{2000, 0, 0, 0, 0, 0, 0};
      costs::DayCosts old;
      old.flags = costs::ELECTRICITY_SEEN;
      old.electricity_pico = 600000000000LL;
      assert(h.write_record_(date, units, false, false, false, false, &old));
    };
    write_price(rule.from);
    using ContractCarrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    const costs::FixedContract expired{costs::contract_date_boundary(rule.from),
                                       costs::contract_date_boundary(rule.until), rule.rate};
    assert(h.set_fixed_contracts(ContractCarrier::ELECTRICITY, 0, &expired, 1) == Edit::SAVED);
    contract_commits = 0;
    const auto tick = [&](unsigned elapsed = 5U) {
      monotonic_ms += elapsed;
      h.wall_override_ms += elapsed;
      h.loop();
    };
    const auto complete = [&](uint32_t ticket) -> Response {
      assert(ticket);
      for (unsigned n = 0; n < 20; ++n) {
        tick();
        std::optional<Response> response;
        assert(h.read_correction_response_(ticket, response) && response);
        if (response->status != Status::PENDING) return *response;
      }
      assert(false && "bounded tiny archive did not finish");
      return {};
    };
    const OpenQuattEnergyHistory::CorrectionRequest preview{Action::PREVIEW, rule, 0, 0, 1};
    const auto first = h.enqueue_history_correction_(preview);
    assert(first && !h.enqueue_history_correction_(preview) && !contract_commits);
    h.mutex.held_by_http = true;
    tick();
    std::optional<Response> response;
    assert(!h.read_correction_response_(first, response) && !response);
    h.mutex.held_by_http = false;
    const auto original = complete(first);
    assert(original.status == Status::PREVIEW && original.can_confirm && original.totals);
    assert(original.totals->projection.original.pico == 600000000000LL);
    assert(original.totals->projection.corrected.pico == 500000000000LL);
    assert(!contract_commits);

    const auto queued = h.enqueue_history_correction_({Action::CONFIRM, {}, 0, first});
    assert(queued && !h.enqueue_history_correction_({Action::CONFIRM, {}, 0, first}));
    write_price(rule.from - 1);
    assert(complete(queued).status == Status::STALE && !contract_commits);
    assert(h.read_correction_response_(first, response) && !response);

    const auto recovery = h.enqueue_history_correction_(preview);
    ++web_server_base::server.epoch;
    assert(complete(recovery).status == Status::UNAVAILABLE && !contract_commits);
    const auto next = h.enqueue_history_correction_(preview);
    assert(complete(next).can_confirm);
    tick(300000U);
    assert(complete(h.enqueue_history_correction_({Action::CONFIRM, {}, 0, next})).status == Status::STALE &&
           !contract_commits);

    const auto fresh = h.enqueue_history_correction_(preview);
    assert(complete(fresh).can_confirm);
    const auto before = h.flash.bytes;
    fail_contract_commit = true;
    assert(complete(h.enqueue_history_correction_({Action::CONFIRM, {}, 0, fresh})).status == Status::UNCONFIRMED);
    assert(!contract_commits && h.flash.bytes == before);
    fail_contract_commit = false;
    const auto retry = h.enqueue_history_correction_(preview);
    assert(complete(retry).can_confirm);
    assert(complete(h.enqueue_history_correction_({Action::CONFIRM, {}, 0, retry})).status == Status::SAVED);
    assert(h.flash.bytes == before && contract_commits == 1);
    const auto applied = complete(h.enqueue_history_correction_({Action::READ_SAVED, rule, 0, 0}));
    assert(applied.status == Status::SAVED_RESULT && applied.totals && !applied.can_confirm);
    assert(applied.totals->projection.difference() == -100000000000LL);
    const auto display = h.enqueue_history_correction_({Action::READ_DAYS, rule, 1, 0});
    assert(display && !h.enqueue_history_correction_({Action::READ_DAYS, rule, 1, 0}));
    auto another = preview;
    another.revision = 1;
    const auto interactive = h.enqueue_history_correction_(another);
    assert(interactive && interactive != display);
    assert(complete(interactive).can_confirm);
    assert(complete(display).status == Status::SAVED_RESULT);
    const auto& price = h.state_()->display_job.days[0];
    assert(price.date == rule.from && price.sequence == 0 && price.rate == rule.rate && price.pico == 500000000000LL);
    assert(h.read_correction_response_(interactive, response) && response && response->can_confirm);
    assert(complete(h.enqueue_history_correction_({Action::UNDO, rule, 0, 0})).status == Status::STALE);
    assert(complete(h.enqueue_history_correction_({Action::UNDO, rule, 1, 0})).status == Status::SAVED);
    assert(complete(h.enqueue_history_correction_({Action::READ_SAVED, rule, 0, 0})).status == Status::STALE);
    assert(h.flash.bytes == before && contract_commits == 2);
    // A changed catalogue revokes a contract preview. A committed rule still
    // uses its original price and measured records after later catalogue edits.
    auto sourced = rule;
    sourced.from_contract = true;
    OpenQuattEnergyHistory::CorrectionRequest contract_preview{Action::PREVIEW, sourced, 2, 0, 1};
    const auto contract_ticket = h.enqueue_history_correction_(contract_preview);
    assert(complete(contract_ticket).can_confirm);
    const auto pending_confirm = h.enqueue_history_correction_({Action::CONFIRM, {}, 0, contract_ticket});
    assert(pending_confirm);
    h.flash.read_us = 1000;
    tick();
    h.flash.read_us = 0;
    assert(h.read_correction_response_(pending_confirm, response) && response && response->status == Status::PENDING);
    const costs::FixedContract planned{costs::contract_date_boundary(20270101), 0, 1'200'000};
    assert(h.set_fixed_contracts(ContractCarrier::GAS, 1, &planned, 1) == Edit::SAVED);
    assert(!h.state.contract_catalog.use[1].since);
    const auto after_edit = h.flash.bytes;
    assert(complete(pending_confirm).status == Status::STALE && h.flash.bytes == after_edit);
    contract_preview.contract_revision = 2;
    const auto current = h.enqueue_history_correction_(contract_preview);
    assert(complete(current).can_confirm);
    assert(complete(h.enqueue_history_correction_({Action::CONFIRM, {}, 0, current})).status == Status::SAVED);
    assert(h.set_fixed_contracts(ContractCarrier::GAS, 2, nullptr, 0) == Edit::SAVED);
    auto previous = expired;
    previous.price += 10000;
    assert(h.set_fixed_contracts(ContractCarrier::ELECTRICITY, 3, &previous, 1, nullptr, 0, 0, 0, expired.starts_at) ==
           Edit::SAVED);
    assert(!h.contract_correction_current_(sourced, 4));
    auto corrected = sourced;
    corrected.rate = previous.price;
    assert(h.contract_correction_current_(corrected, 4));
    assert(h.set_fixed_contracts(ContractCarrier::ELECTRICITY, 4, nullptr, 0, nullptr, 0, 0, 0, 0, false, rule.from) ==
           Edit::SAVED);
    assert(!h.contract_correction_current_(corrected, 5));
    const auto sourced_saved = complete(h.enqueue_history_correction_({Action::READ_SAVED, sourced, 0, 0}));
    assert(sourced_saved.status == Status::SAVED_RESULT && sourced_saved.totals);
    assert(sourced_saved.totals->projection.corrected.pico == 500000000000LL && h.flash.bytes == before);
    assert(complete(h.enqueue_history_correction_({Action::UNDO, sourced, 3, 0})).status == Status::SAVED);
    auto manual = rule;
    manual.method = correction::Method::AVERAGE;
    manual.from_contract = false;
    const auto full = complete(h.enqueue_history_correction_({Action::PREVIEW, manual, 4, 0}));
    assert(full.status == Status::PREVIEW && !full.can_confirm && !full.totals->projection.corrected.pico);
    {
      const HourStateLock lock(&h.mutex, 0);
      costs::DayCosts mixed;
      mixed.flags = costs::ELECTRICITY_SEEN;
      mixed.electricity_pico = 1440000000000LL;
      mixed.unpriced_electricity = 4000000;
      assert(h.write_record_(rule.from, {10000, 0, 0, 0, 0, 0, 0}, false, false, false, false, &mixed));
    }
    const auto mixed_before = h.flash.bytes;
    auto dynamic = expired;
    dynamic.type = costs::ContractType::ENERGYZERO;
    dynamic.price = 18000;
    assert(h.set_fixed_contracts(ContractCarrier::ELECTRICITY, 5, &dynamic, 1) == Edit::SAVED);
    manual.from_contract = true;
    manual.rate = 300000;
    const auto supplement = h.enqueue_history_correction_({Action::PREVIEW, manual, 4, 0, 6});
    const auto added = complete(supplement);
    assert(added.can_confirm && added.totals->projection.original.pico == 1440000000000LL);
    assert(added.totals->projection.corrected.pico == 1200000000000LL);
    assert(added.totals->projection.estimated_units == 4000000 && !added.totals->projection.difference());
    assert(complete(h.enqueue_history_correction_({Action::CONFIRM, {}, 0, supplement})).status == Status::SAVED);
    assert(complete(h.enqueue_history_correction_({Action::READ_SAVED, manual, 0, 0})).status == Status::SAVED_RESULT);
    assert(complete(h.enqueue_history_correction_({Action::UNDO, manual, 5})).status == Status::SAVED);
    assert(h.flash.bytes == mixed_before);
    contract_blobs[0].clear();
    contract_blobs[1].clear();
    contract_commits = 0;
  }
  // The HTTP-side staging method never updates the tariff itself. Another
  // request cannot pile up, and a recovery epoch change revokes old requests.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = 1794614400000ULL;
    h.synchronize_contract_clock();
    OpenQuattEnergyHistory::ContractRequest command{};
    command.carrier = Carrier::GAS;
    command.row = {1794700800U, 0, 1200000};
    const auto first = h.enqueue_contract_edit_(command);
    assert(first == 1 && h.contract_edit_status_.load() == (first << 8U));
    assert(!h.enqueue_contract_edit_(command) && !contract_commits);
    ++web_server_base::server.epoch;
    h.finish_contract_request();
    assert(static_cast<uint8_t>(h.contract_edit_status_.load()) == static_cast<uint8_t>(Edit::STORAGE_UNAVAILABLE));
    assert(h.state.contract_catalog.records[1].revision == 0 && !contract_commits);
    const auto second = h.enqueue_contract_edit_(command);
    assert(second == 2 && !contract_commits);
    h.finish_contract_request();
    assert(static_cast<uint8_t>(h.contract_edit_status_.load()) == static_cast<uint8_t>(Edit::SAVED));
    assert(h.state.contract_catalog.records[1].revision == 1 && contract_commits == 1);
    assert(h.state.contract_catalog.records[0].revision == 0);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Actueel is een kalenderstatus. Alleen expliciete ingebruikname verandert de prijsbron.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    constexpr uint32_t start = 1794614400U, now = start + 12 * 3600U;
    costs::FixedContract row{start, start + 86400U, 200000};
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = uint64_t(now) * 1000 + 300;
    h.clock.sample = Clock::Time::from_epoch_local(now);
    h.set_cost_rates(0.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.set_dynamic_cost_rates(false, false, 0, 0);
    h.synchronize_contract_clock();
    h.capture(14, 12, 0);
    const auto advance = [&](float qty) {
      monotonic_ms += 10000;
      h.wall_override_ms += 10000;
      h.sensor_states[0].publish(qty);
    };
    const auto submit = [&](uint32_t rev, uint32_t activate, uint32_t edit) {
      return h.set_fixed_contracts(Carrier::ELECTRICITY, rev, &row, 1, nullptr, 0, activate, edit);
    };
    assert(submit(0, 0, 0) == Edit::SAVED);
    assert(h.current_heating_rates().electricity == 300000);
    row.price = 210000;
    assert(submit(1, 0, start) == Edit::SAVED);
    assert(h.current_heating_rates().electricity == 300000);
    assert(submit(2, start + 86400U, 0) == Edit::INVALID);
    advance(.010f);
    assert(submit(2, start, start) == Edit::SAVED);
    assert(h.state.contract_catalog.use[0].boundary_ms() == h.wall_override_ms);
    assert(h.current_costs_.electricity_pico == 3000000000LL);
    assert(h.current_heating_rates().electricity == 210000 && h.current_heating_rates().gas == 1200000);
    advance(.020f);
    row.price = 400000;
    assert(submit(3, 0, start) == Edit::INVALID);
    assert(submit(2, start, start) == Edit::STALE);
    assert(submit(3, start, start) == Edit::SAVED);
    assert(h.current_costs_.electricity_pico == 5100000000LL);
    assert(h.current_heating_rates().electricity == 400000);
    advance(.030f);
    row.price = 500000;
    fail_contract_commit = true;
    assert(submit(4, start, start) == Edit::STORAGE_UNAVAILABLE);
    fail_contract_commit = false;
    assert(h.current_heating_rates().electricity == 400000);
    assert(h.current_costs_.electricity_pico == 9100000000LL);
    advance(.040f);
    row = {start, start + 86400U, 18000, 0, costs::ContractType::ENERGYZERO};
    assert(submit(4, start, start) == Edit::SAVED);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE);
    h.set_dynamic_cost_rates(false, false, .50, 0);
    auto& forecast = h.state.dynamic_tariffs;
    assert(forecast.electricity_enabled && forecast.electricity_fee == 18000);
    advance(.050f);
    h.capture_day_totals();
    assert(h.current_costs_.unpriced_electricity == 10000);
    forecast.period = {now, now + 3600, 170000};
    assert(h.current_heating_rates().electricity == 170000);
    advance(.060f);
    row = {start, start + 86400U, 340000, 0, costs::ContractType::DUAL_DAILY, 23, 7, 150000};
    assert(submit(5, start, start) == Edit::SAVED);
    assert(h.current_costs_.electricity_pico == 14800000000LL);
    assert(h.current_heating_rates().electricity == 340000 && !forecast.electricity_enabled);
    OpenQuattEnergyHistory restored;
    restored.contract_timezone_ = "UTC";
    restored.wall_override_ms = h.wall_override_ms;
    restored.clock.sample = h.clock.sample;
    restored.load_contracts_();
    restored.set_cost_rates(.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    assert(restored.current_heating_rates().electricity == costs::NO_PRICE);
    restored.synchronize_contract_clock();
    assert(restored.current_heating_rates().electricity == 340000);
    costs::TariffSchedule view;
    const auto expiry = uint64_t(start + 86400U) * 1000;
    restored.apply_planned_contracts_(monotonic_ms, expiry, {expiry - 1000});
    assert(!restored.contract_rate_(0, monotonic_ms, expiry, {expiry - 1000}, nullptr, view)->count);
    restored.load_contracts_();
    assert(restored.state.contract_catalog.use[0].expired);
    assert(restored.current_heating_rates().electricity == costs::NO_PRICE);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Actueel wijzigen aan de hand van de oude begindatum. Alleen de gekozen regel mag veranderen.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    constexpr uint32_t today = 1794614400U, start = today - 86400U, end = today + 86400U;
    costs::FixedContract rows[]{{start - 86400U, start, 270000}, {start, end, 200000}, {end, 0, 290000}};
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = uint64_t(today + 43200) * 1000;
    h.clock.sample = Clock::Time::from_epoch_local(today + 43200);
    h.set_cost_rates(.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.synchronize_contract_clock();
    h.capture(14, 12, 0);
    const auto edit = [&](uint32_t rev, uint32_t original, uint32_t activate, bool stop = false) {
      return h.set_fixed_contracts(Carrier::ELECTRICITY, rev, rows, 3, nullptr, 0, activate, original, 0, stop);
    };
    assert(edit(0, 0, 0) == Edit::SAVED);
    rows[1].price = 220000;
    assert(edit(1, start, 0) == Edit::SAVED);
    assert(h.current_heating_rates().electricity == 300000);
    assert(edit(2, start, start) == Edit::SAVED);
    rows[1] = {today, end, 370000};
    rows[2].price++;
    assert(edit(3, start, today) == Edit::INVALID);
    rows[2].price--;
    assert(edit(3, start, 0) == Edit::INVALID);
    assert(edit(3, start, start) == Edit::INVALID);
    assert(edit(3, start, 0, true) == Edit::INVALID);
    monotonic_ms += 10000;
    h.wall_override_ms += 10000;
    h.sensor_states[0].publish(.010f);
    assert(edit(3, start, today) == Edit::SAVED);
    assert(h.current_costs_.electricity_pico == 2200000000LL);
    assert(h.current_heating_rates().electricity == 370000);
    rows[1] = {start, today, 260000};
    assert(edit(4, today, 0) == Edit::INVALID);
    assert(edit(4, today, start) == Edit::INVALID);
    assert(edit(4, today, start, true) == Edit::INVALID);
    monotonic_ms += 10000;
    h.wall_override_ms += 10000;
    h.sensor_states[0].publish(.020f);
    fail_contract_commit = true;
    assert(edit(4, today, 0, true) == Edit::STORAGE_UNAVAILABLE);
    fail_contract_commit = false;
    assert(h.current_heating_rates().electricity == 370000);
    assert(edit(4, today, 0, true) == Edit::SAVED);
    assert(h.current_costs_.electricity_pico == 5900000000LL);
    h.load_contracts_();
    assert(h.current_heating_rates().electricity == costs::NO_PRICE && h.current_heating_rates().gas == 1200000);
    assert(h.state.contract_catalog.use[0].expired);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Beide bronnen moeten samen wijzigen. De geplande opvolger blijft uit.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    constexpr uint32_t start = 1794614400U, end = start + 86400U;
    const costs::FixedContract power[]{{start, 0, 600000}, {end, 0, 200000}};
    const costs::FixedContract gas{start, 0, 1000000};
    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.wall_override_ms = uint64_t(end - 10) * 1000;
    h.clock.sample = Clock::Time::from_epoch_local(end - 10);
    h.set_cost_rates(.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.synchronize_contract_clock();
    h.capture(14, 23, 0);
    const auto both = [&]() { return h.set_fixed_contracts(Carrier::BOTH, 0, power, 2, &gas, 1, start); };
    const auto use_gas = [&]() {
      const auto rates = h.current_heating_rates();
      return oq_economic_heat::prefer_gas(false, rates.electricity, rates.gas, 3.0f);
    };
    assert(!use_gas());
    fail_contract_commit = true;
    assert(both() == Edit::STORAGE_UNAVAILABLE);
    fail_contract_commit = false;
    assert(h.current_heating_rates().gas == 1200000 && !use_gas());
    assert(both() == Edit::SAVED && contract_commits == 1);
    assert(h.current_heating_rates().electricity == 600000 && h.current_heating_rates().gas == 1000000 && use_gas());
    monotonic_ms += 15000;
    h.wall_override_ms += 15000;
    h.clock.sample = Clock::Time::from_epoch_local(end + 5);
    h.capture(15, 0, 0);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE && !use_gas());
    assert(h.current_heating_rates().gas == 1000000);
    assert(h.state.contract_catalog.use[0].expired && !h.state.contract_catalog.use[1].expired);
    assert(h.set_fixed_contracts(Carrier::ELECTRICITY, 1, power, 2, nullptr, 0, start) == Edit::INVALID);
    // De achteraf aangepaste periode omvat het eerdere activeringsmoment niet meer.
    costs::FixedContract historic[]{{start - 86400U, start, 240000}, power[1]};
    const auto amend = [&](uint32_t rev, uint32_t original) {
      return h.set_fixed_contracts(Carrier::ELECTRICITY, rev, historic, 2, nullptr, 0, 0, 0, original);
    };
    assert(h.set_fixed_contracts(Carrier::ELECTRICITY, 1, historic, 2, nullptr, 0, end, 0, start) == Edit::INVALID);
    assert(amend(1, end) == Edit::INVALID);
    assert(amend(1, start) == Edit::SAVED);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE);
    assert(h.state.contract_catalog.use[0].expired);
    assert(h.set_fixed_contracts(Carrier::ELECTRICITY, 2, historic, 2, nullptr, 0, end) == Edit::SAVED);
    const auto boundary = h.state.contract_catalog.use[0].boundary_ms();
    historic[0] = {start, 0, 12000, 0, costs::ContractType::ENERGYZERO};
    historic[1].price++;
    assert(amend(3, start - 86400U) == Edit::INVALID);
    historic[1].price--;
    assert(amend(2, start - 86400U) == Edit::STALE);
    fail_contract_commit = true;
    assert(amend(3, start - 86400U) == Edit::STORAGE_UNAVAILABLE);
    fail_contract_commit = false;
    assert(h.current_heating_rates().electricity == 200000 && h.state.contract_catalog.revision() == 3);
    assert(amend(3, start - 86400U) == Edit::SAVED);
    assert(h.state.contract_catalog.use[0].boundary_ms() == boundary);
    assert(!h.state.dynamic_tariffs.electricity_enabled);

    assert(h.current_heating_rates().electricity == 200000 && h.current_heating_rates().gas == 1000000);
    // Opslag is geschreven, maar bevestiging ontbreekt. Geen oud of nieuw tarief raden.
    fail_contract_read = true;
    auto changed = power[1];
    changed.price = 370000;
    const costs::FixedContract edited[]{historic[0], changed};
    assert(h.set_fixed_contracts(Carrier::ELECTRICITY, 4, edited, 2, nullptr, 0, end, end) ==
           Edit::STORAGE_UNAVAILABLE);
    fail_contract_read = false;
    assert(h.contract_storage_unconfirmed_ && h.current_heating_rates().electricity == costs::NO_PRICE);
    OpenQuattEnergyHistory rebooted;
    rebooted.contract_timezone_ = "UTC";
    rebooted.load_contracts_();
    assert(rebooted.state.contract_catalog.records[0].at(end)->price == 370000);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // The planner adds a successor when the user gives an active tariff a future start.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    using Use = OpenQuattEnergyHistory::ContractUseChange;
    constexpr uint32_t boundary = 1794614400U;
    const auto set_clock = [&](OpenQuattEnergyHistory& history, uint32_t now) {
      history.wall_override_ms = uint64_t(now) * 1000;
      history.clock.sample = Clock::Time::from_epoch_local(now);
      history.set_cost_rates(.25, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
      history.synchronize_contract_clock();
    };
    OpenQuattEnergyHistory writer;
    writer.contract_timezone_ = "UTC";
    set_clock(writer, boundary - 20);
    writer.capture(writer.clock.sample.day_of_month, 23, 0);
    OpenQuattEnergyHistory::ContractRequest command{};
    command.carrier = Carrier::ELECTRICITY;
    command.use = Use::NOW;
    command.row = {boundary - 86400U, 0, 250000};
    assert(writer.apply_contract_edit_(command) == Edit::SAVED);

    command.revision = 1;
    command.use = Use::SCHEDULE;
    command.row = {boundary, 0, 300000};
    assert(writer.apply_contract_edit_(command) == Edit::SAVED);
    assert(writer.current_heating_rates().electricity == 250000);

    OpenQuattEnergyHistory restored;
    restored.contract_timezone_ = "UTC";
    restored.load_contracts_();
    const auto& catalog = restored.state.contract_catalog;
    assert(catalog.revision() == 2 && catalog.records[0].count == 2 && catalog.records[0].entries[1].scheduled());
    set_clock(restored, boundary - 20);
    restored.capture(restored.clock.sample.day_of_month, 23, 0);
    assert(restored.current_heating_rates().electricity == 250000);
    monotonic_ms += 20000;
    restored.wall_override_ms = uint64_t(boundary) * 1000;
    restored.clock.sample = Clock::Time::from_epoch_local(boundary);
    restored.capture(restored.clock.sample.day_of_month, 0, 0);
    assert(restored.current_heating_rates().electricity == 300000);
    assert(catalog.use[0].since == boundary && catalog.records[0].entries[0].ends_at == boundary);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // A first stored plan takes over once due, without assigning its price to earlier use.
  {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    constexpr uint32_t boundary = 1794614400U + 7U * 3600U;
    const costs::FixedContract planned{boundary, 0, 200000};
    OpenQuattEnergyHistory writer;
    writer.contract_timezone_ = "UTC";
    writer.wall_override_ms = uint64_t(boundary - 20) * 1000;
    writer.synchronize_contract_clock();
    const auto schedule = [&] {
      return writer.set_fixed_contracts(Carrier::ELECTRICITY, 0, &planned, 1, nullptr, 0, 0, 0, 0, false, 0, boundary);
    };
    assert(schedule() == Edit::SAVED);

    OpenQuattEnergyHistory h;
    h.contract_timezone_ = "UTC";
    h.load_contracts_();
    assert(h.state.contract_catalog.records[0].entries[0].scheduled());
    h.wall_override_ms = writer.wall_override_ms;
    h.clock.sample = Clock::Time::from_epoch_local(boundary - 20);
    h.set_cost_rates(.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    assert(!h.contract_calendar_epoch_.load());
    h.synchronize_contract_clock();
    const auto sample = [&](uint32_t epoch, float qty) {
      monotonic_ms += uint64_t(epoch) * 1000 - h.wall_override_ms;
      h.wall_override_ms = uint64_t(epoch) * 1000;
      h.clock.sample = Clock::Time::from_epoch_local(epoch);
      h.capture(h.clock.sample.day_of_month, h.clock.sample.hour, qty);
    };
    sample(boundary - 20, 0);
    sample(boundary - 10, .010f);
    assert(h.contract_calendar_epoch_.load() == boundary - 10);
    assert(h.current_costs_.electricity_pico == 3000000000LL);
    sample(boundary + 1, .020f);
    assert(h.current_costs_.electricity_pico > 3000000000LL && h.current_costs_.electricity_pico < 5000000000LL);
    assert(h.current_costs_.unpriced_electricity);
    assert(h.current_heating_rates().electricity == 200000 && h.current_heating_rates().gas == 1200000);
    assert(h.state.contract_catalog.use[0].since == boundary && contract_commits == 2);

    OpenQuattEnergyHistory rebooted;
    assert(rebooted.contract_ticks_(UINT32_MAX - 1000) == UINT32_MAX - 1000);
    assert(rebooted.contract_ticks_(1001) == uint64_t(UINT32_MAX) + 1002);
    rebooted.contract_timezone_ = "Europe/Amsterdam";
    rebooted.load_contracts_();
    assert(rebooted.contract_storage_unconfirmed_.load());
    const auto persisted = contract_blobs[0];
    const uint32_t trial_version = 3;
    std::memcpy(contract_blobs[0].data(), &trial_version, sizeof(trial_version));
    const auto trial = contract_blobs[0];
    OpenQuattEnergyHistory unsupported;
    unsupported.contract_timezone_ = "UTC";
    unsupported.load_contracts_();
    assert(unsupported.contract_storage_unconfirmed_.load() && !unsupported.state.contract_catalog.revision());
    assert(contract_blobs[0] == trial && contract_commits == 2);
    contract_blobs[0] = persisted;
    contract_blobs[0].pop_back();
    OpenQuattEnergyHistory broken;
    broken.contract_timezone_ = "UTC";
    broken.load_contracts_();
    assert(broken.contract_storage_unconfirmed_.load());
    costs::TariffSchedule from_store;
    const auto unknown = broken.contract_rate_(0, monotonic_ms, uint64_t(boundary + 10) * 1000,
                                               {uint64_t(boundary + 9) * 1000}, nullptr, from_store);
    assert(unknown && unknown->count == 0);

    // Failed reads never replace a valid plan. The main loop can recover it.
    contract_blobs[0] = persisted;
    OpenQuattEnergyHistory transient;
    transient.contract_timezone_ = "UTC";
    transient.wall_override_ms = uint64_t(boundary + 10) * 1000;
    transient.synchronize_contract_clock();
    fail_contract_read = true;
    transient.load_contracts_();
    assert(transient.reset_unavailable_contracts_() == Edit::STORAGE_UNAVAILABLE);
    fail_contract_read = false;
    assert(transient.reset_unavailable_contracts_() == Edit::STALE);
    assert(transient.contract_storage_unconfirmed_ && contract_blobs[0] == persisted);
    monotonic_ms += CONTRACT_WRITE_RETRY_MS;
    transient.wall_override_ms += CONTRACT_WRITE_RETRY_MS;
    // A qualified clock is insufficient if HTTP still owns the measurement lock.
    transient.restore_costs_pending_ = true;
    transient.mutex.held_by_http = true;
    transient.retry_contract_load_(monotonic_ms);
    assert(transient.contract_storage_unconfirmed_ && contract_blobs[0] == persisted);
    transient.mutex.held_by_http = false;
    transient.restore_costs_pending_ = false;
    monotonic_ms += CONTRACT_WRITE_RETRY_MS;
    transient.wall_override_ms += CONTRACT_WRITE_RETRY_MS;
    transient.synchronize_contract_clock();
    transient.retry_contract_load_(monotonic_ms);
    assert(!transient.contract_storage_unconfirmed_ && transient.state.contract_catalog.use[0].since == boundary);
    assert(contract_blobs[0] == persisted && contract_commits == 2);

    // An explicitly confirmed reset removes only an unreadable catalogue.
    contract_blobs[0] = trial;
    unsupported.wall_override_ms = transient.wall_override_ms;
    unsupported.synchronize_contract_clock();
    const auto corrections_before = contract_blobs[1];
    fail_contract_commit = true;
    assert(unsupported.reset_unavailable_contracts_() == Edit::STORAGE_UNAVAILABLE);
    assert(unsupported.contract_storage_unconfirmed_ && contract_blobs[0] == trial);
    fail_contract_commit = false;
    assert(unsupported.reset_unavailable_contracts_() == Edit::SAVED);
    assert(!unsupported.contract_storage_unconfirmed_ && unsupported.state.contract_catalog.valid("UTC"));
    assert(unsupported.state.contract_catalog.records[0].count == 0 &&
           !unsupported.state.contract_catalog.use[0].since);
    assert(unsupported.state.contract_catalog.records[1].count == 0 &&
           !unsupported.state.contract_catalog.use[1].since);
    assert(unsupported.reset_unavailable_contracts_() == Edit::STALE);
    assert(contract_blobs[1] == corrections_before && contract_commits == 3);
    contract_blobs[0].clear();
    cost_checkpoint_blob.clear();
    contract_commits = 0;
  }

  // The actual production quote accessor is read-only and uses the current
  // quarter alongside the gas day. Empty selected Dynamic is not Fixed.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    constexpr uint32_t day_start = 1794614400U, boundary = day_start + 7 * 3600U;
    using Auxiliary = costs::Auxiliary;
    using Plan = costs::FixedElectricityPlan;
    h.clock.sample = Clock::Time::from_epoch_local(boundary - 1);
    h.set_cost_rates(0.30, 1.20, Auxiliary::GAS, Plan::DUAL_DAILY, 0.20, 23, 7, true);
    assert(h.current_heating_rates().electricity == 200000 && h.current_heating_rates().gas == 1200000);
    h.clock.sample = Clock::Time::from_epoch_local(boundary);
    assert(h.current_heating_rates().electricity == 300000);

    auto& forecast = h.state.dynamic_tariffs;
    forecast.configure(true, true, 0, 0);
    forecast.dynamic_enabled_without_forecast = true;
    forecast.period = {boundary, boundary + 900, -20000};
    forecast.gas_period = {day_start, day_start + 86400, 1750000};
    const auto now = h.current_heating_rates();
    assert(now.electricity == -20000 && now.gas == 1750000);
    assert(!oq_economic_heat::prefer_gas(true, now.electricity, now.gas, 3.0f));
    forecast.published_ms = uint64_t(boundary) * 1000 + 500;
    assert(h.current_heating_rates().electricity == costs::NO_PRICE);
    h.wall_override_ms = forecast.published_ms;
    assert(h.current_heating_rates().electricity == -20000);
    h.wall_override_ms = 0;
    h.clock.sample = Clock::Time::from_epoch_local(boundary + 900);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE && h.current_heating_rates().gas == 1750000);
    forecast.period = {};
    assert(h.current_heating_rates().electricity == costs::NO_PRICE);
    forecast.configure(false, true, 0, 0);
    assert(h.current_heating_rates().electricity == 300000 && h.current_heating_rates().gas == 1750000);
    assert(h.current_costs_.electricity_pico == 0 && h.current_costs_.gas_pico == 0);

    h.set_cost_rates(0.30, 1.20, Auxiliary::ELECTRIC, Plan::SINGLE, 0.20, 23, 7, true);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE &&
           h.current_heating_rates().gas == costs::NO_PRICE);
    forecast.configure(false, false, 0, 0);
    h.set_cost_rates(0.30, 1.20, Auxiliary::GAS, Plan::SINGLE, 0.20, 23, 7, true);
    h.clock.sample = {};
    assert(h.current_heating_rates().electricity == 300000 && h.current_heating_rates().gas == 1200000);
  }
  // The actual controller capture continues both dynamic bookings beyond the last quote.
  {
    setenv("TZ", "UTC", 1);
    tzset();
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    constexpr uint32_t epoch = 1794614400U + 17 * 3600U;
    auto& forecast = h.state.dynamic_tariffs;
    forecast.carry_market_rate = true;
    forecast.period = {epoch - 60, epoch + 10, 250000};
    forecast.gas_period = {epoch - 60, epoch + 10, 1240000};
    h.set_cost_rates(NAN, NAN, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    const auto sample = [&](uint32_t seconds, float kwh, float heat) {
      monotonic_ms += seconds * 1000;
      h.clock.sample = Clock::Time::from_epoch_local(h.wall_override_ms / 1000 + seconds);
      h.wall_override_ms = static_cast<uint64_t>(h.clock.sample.timestamp) * 1000;
      for (auto& sensor : h.sensor_states) sensor.publish(0);
      h.sensor_states[0].publish(kwh);
      h.sensor_states[5].publish(heat);
      h.capture_day_totals();
    };
    h.wall_override_ms = static_cast<uint64_t>(epoch - 10) * 1000;
    sample(0, 0, 0);
    sample(10, 1, 8.79f);
    sample(20, 2, 17.58f);
    assert(h.current_costs_.electricity_pico == 500'000'000'000LL);
    assert(h.current_costs_.gas_pico == 2'480'000'000'000LL);
    assert(h.current_costs_.unpriced_electricity == 0 && h.current_costs_.unpriced_gas == 0);
    const auto hour = h.hour(day, 17).booking;
    assert(!(hour.flags & (costs::ELECTRICITY_GAP | costs::GAS_GAP)) && (hour.flags & costs::SPLIT_ESTIMATE));
    assert(h.current_heating_rates().electricity == costs::NO_PRICE &&
           h.current_heating_rates().gas == costs::NO_PRICE);

    // Replacing the quote begins at publication. The held booking is frozen.
    forecast.period = {epoch + 10, epoch + 3600, 300000};
    forecast.gas_period = {epoch + 10, epoch + 3600, 1500000};
    forecast.published_ms = h.wall_override_ms;
    sample(20, 3, 26.37f);
    assert(h.current_costs_.electricity_pico == 800'000'000'000LL);
    assert(h.current_costs_.gas_pico == 3'980'000'000'000LL);
    assert(h.current_costs_.unpriced_electricity == 0 && h.current_costs_.unpriced_gas == 0);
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
  // Tariefplanning en Laagste kosten blijven beschikbaar zonder energiehistorie of meters.
  {
    using H = OpenQuattEnergyHistory;
    using Edit = H::ContractEdit;
    const auto boundary = costs::contract_date_boundary(20270101);
    contract_blobs[0].clear();
    H h;
    h.contract_timezone_ = "Europe/Amsterdam";
    h.history_enabled = false;
    h.clock.sample = Clock::Time::from_epoch_local(boundary - 30);
    h.set_cost_rates(.25, 1.24, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    assert(h.current_heating_rates().electricity == 250000);
    h.synchronize_contract_clock();
    H::ContractRequest command{};
    command.carrier = H::ContractCarrier::ELECTRICITY;
    command.use = H::ContractUseChange::SCHEDULE;
    command.row = {boundary, 0, 300000};
    assert(h.apply_contract_edit_(command) == Edit::SAVED);
    h.capture_day_totals();
    assert(h.current_heating_rates().electricity == 250000);
    monotonic_ms += 30000;
    h.clock.sample = Clock::Time::from_epoch_local(boundary);
    h.capture_day_totals();
    const auto rates = h.current_heating_rates();
    assert(rates.electricity == 300000 && rates.gas == 1240000);
    assert(h.state.contract_catalog.use[0].since == boundary);
    assert(h.day_writes.empty() && h.cost_meter_.date == 0);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // A committed first plan can be confirmed after a later plan became due.
  {
    using H = OpenQuattEnergyHistory;
    using Edit = H::ContractEdit;
    using Use = H::ContractUseChange;
    const auto first = costs::contract_date_boundary(20270101);
    const auto second = costs::contract_date_boundary(20270102);
    H h;
    h.contract_timezone_ = "Europe/Amsterdam";
    h.history_enabled = false;
    h.clock.sample = Clock::Time::from_epoch_local(first - 20);
    h.set_cost_rates(.25, 1.24, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.synchronize_contract_clock();
    assert(h.apply_contract_edit_({H::ContractCarrier::ELECTRICITY, Use::SCHEDULE, 0, 0, {first, 0, 300000}, {}}) ==
           Edit::SAVED);
    assert(h.apply_contract_edit_({H::ContractCarrier::GAS, Use::SCHEDULE, 1, 0, {second, 0, 1500000}, {}}) ==
           Edit::SAVED);
    const auto sample = [&](uint32_t epoch) {
      monotonic_ms += (epoch - h.clock.sample.timestamp) * 1000;
      h.clock.sample = Clock::Time::from_epoch_local(epoch);
      h.capture_day_totals();
    };
    sample(first - 10);
    fail_contract_read = true;
    sample(first + 1);
    assert(h.contract_storage_unconfirmed_ && contract_commits == 3);
    assert(h.current_heating_rates().electricity == costs::NO_PRICE);
    fail_contract_read = false;
    sample(second + 1);
    assert(!h.contract_storage_unconfirmed_ && !h.follow_pending_ && contract_commits == 3);
    assert(h.current_heating_rates().electricity == 300000);
    assert(h.current_heating_rates().gas == costs::NO_PRICE);
    sample(second + 10);
    assert(h.current_heating_rates().electricity == 300000 && h.current_heating_rates().gas == 1500000);
    assert(contract_commits == 4 && h.day_writes.empty());
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // De webapp verwijdert alleen de gekozen lokale dag. De andere periode
  // blijft ongewijzigd, ook bij een gat en een jaarwisseling.
  for (const bool active : {true, false}) {
    using H = OpenQuattEnergyHistory;
    using Edit = H::ContractEdit;
    contract_blobs[0].clear();
    H h;
    h.contract_timezone_ = "Europe/Amsterdam";
    const auto now = costs::contract_date_boundary(20261216) + 43200U;
    h.clock.sample = Clock::Time::from_epoch_local(now);
    h.wall_override_ms = uint64_t(now) * 1000;
    h.set_cost_rates(.30, 1.20, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.synchronize_contract_clock();
    h.capture(16, 12, 0);
    costs::FixedContract rows[2];
    assert(costs::parse_fixed_contract_row("20261214,20261220,250000", rows[0]));
    assert(costs::parse_fixed_contract_row("20261225,20270109,170000", rows[1]));
    assert(h.set_fixed_contracts(H::ContractCarrier::ELECTRICITY, 0, rows, 2, nullptr, 0, rows[0].starts_at) ==
           Edit::SAVED);
    const auto keep = h.state.contract_catalog.records[0].entries[active ? 1 : 0];
    H::ContractRequest command{};
    command.carrier = H::ContractCarrier::ELECTRICITY;
    command.revision = 1;
    command.original_start = rows[active ? 0 : 1].starts_at;
    const auto send = [&]() {
      assert(h.enqueue_contract_edit_(command));
      h.finish_contract_request();
      return static_cast<Edit>(h.contract_edit_status_.load() & 0xffU);
    };
    command.use = active ? H::ContractUseChange::NONE : H::ContractUseChange::STOP;
    assert(send() == Edit::INVALID);
    command.use = active ? H::ContractUseChange::STOP : H::ContractUseChange::NONE;
    command.original_start++;
    assert(send() == Edit::INVALID);
    command.original_start--;
    assert(h.current_heating_rates().electricity == 250000);
    monotonic_ms += 10000;
    h.wall_override_ms += 10000;
    h.sensor_states[0].publish(.010f);
    const auto saved = contract_blobs[0];
    fail_contract_commit = true;
    assert(send() == Edit::STORAGE_UNAVAILABLE && contract_blobs[0] == saved);
    fail_contract_commit = false;
    assert(send() == Edit::SAVED);
    assert(send() == Edit::STALE);
    h.load_contracts_();
    const auto& record = h.state.contract_catalog.records[0];
    assert(record.count == 1 && record.revision == 2);
    assert(costs::same_contract_entries(record, &keep, 1) && record.entries[0].history_only == keep.history_only);
    assert(h.current_heating_rates().electricity == (active ? costs::NO_PRICE : 250000));
    assert(h.current_heating_rates().gas == 1200000);
    if (active) assert(h.current_costs_.electricity_pico == 2500000000LL);
    contract_blobs[0].clear();
    contract_commits = 0;
  }
  // Amsterdam 31 december 23:59:50 -> 1 januari 00:00:10. Dagmeters
  // publiceren na de reset alleen verbruik uit het nieuwe jaar.
  for (int scenario : {0, 1, 2, 3, 4, 5, 6}) {
    using Carrier = OpenQuattEnergyHistory::ContractCarrier;
    using Edit = OpenQuattEnergyHistory::ContractEdit;
    const auto boundary = costs::contract_date_boundary(20270101);
    assert(boundary == 1798758000U);
    const bool switches_both = scenario < 2 || scenario == 6;
    const auto start = costs::contract_date_boundary(20260101);
    const auto end = scenario == 0 ? costs::contract_date_boundary(20280101) : 0U;
    costs::FixedContract power[]{{start, boundary, 250000}, {boundary, end, 300000}};
    costs::FixedContract gas[]{{start, 0, 1240000}, {boundary, 0, 1500000}};
    if (scenario == 1) {
      power[1].type = costs::ContractType::DUAL_DAILY;
      power[1].off_price = 190000;
      power[1].off_start = 23;
      power[1].off_end = 7;
      gas[1].type = costs::ContractType::ENERGYZERO;
      gas[1].price = 90000;
    }
    if (scenario == 6) {
      power[1].type = costs::ContractType::ENERGYZERO;
      power[1].price = 20000;
    }
    cost_checkpoint_blob.clear();
    contract_blobs[0].clear();
    OpenQuattEnergyHistory h;
    h.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
    h.flash.bytes.resize(h.flash.size, 0xff);
    h.contract_timezone_ = "Europe/Amsterdam";
    h.clock.sample = Clock::Time::from_epoch_local(boundary - 30);
    h.set_cost_rates(.77, 1.99, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
    h.synchronize_contract_clock();
    h.capture(31, 23, 0);
    using H = OpenQuattEnergyHistory;
    using Use = H::ContractUseChange;
    const auto submit = [&](Carrier carrier, uint32_t rev, Use use, costs::FixedContract row,
                            costs::FixedContract gas_row = {}, uint32_t original_start = 0) {
      const auto ticket = h.enqueue_contract_edit_({carrier, use, rev, original_start, row, gas_row});
      assert(ticket);
      h.finish_contract_request();
      return static_cast<Edit>(h.contract_edit_status_.load() & 0xffU);
    };
    assert(submit(Carrier::BOTH, 0, Use::NOW, power[0], gas[0]) == Edit::SAVED);
    assert(submit(Carrier::ELECTRICITY, 1, Use::SCHEDULE, power[0]) == Edit::INVALID);
    if (switches_both)
      assert(submit(Carrier::BOTH, 1, Use::SCHEDULE, power[1], gas[1]) == Edit::SAVED);
    else
      assert(submit(Carrier::ELECTRICITY, 1, Use::SCHEDULE, power[1]) == Edit::SAVED);
    assert(submit(Carrier::ELECTRICITY, 1, Use::SCHEDULE, power[1]) == Edit::STALE);
    if (scenario == 2) assert(submit(Carrier::ELECTRICITY, 2, Use::NONE, {}, {}, boundary) == Edit::SAVED);
    if (scenario == 3) {
      power[1].price++;
      assert(submit(Carrier::ELECTRICITY, 2, Use::NONE, power[1], {}, boundary) == Edit::SAVED);
    }
    h.load_contracts_();
    if (scenario == 1) {
      h.state.dynamic_tariffs.gas_period = {boundary - 18U * 3600U, boundary + 6U * 3600U, 1230000};
      h.state.dynamic_tariffs.gas_fee = 90000;  // Prepared while the fixed contract was active.
    }
    if (scenario == 6) {
      h.state.dynamic_tariffs.period = {boundary, boundary + 900U, 180000};
      h.state.dynamic_tariffs.electricity_fee = 20000;
    }
    const auto sample = [&](uint32_t seconds, float kwh, float heat) {
      monotonic_ms += seconds * 1000;
      h.clock.sample = Clock::Time::from_epoch_local(h.clock.sample.timestamp + seconds);
      for (auto& sensor : h.sensor_states) sensor.publish(0);
      h.sensor_states[0].publish(kwh);
      h.sensor_states[5].publish(heat);
      h.capture_day_totals();
    };
    sample(20, 1, 1.6f);
    const auto december = h.current_costs_;
    assert(december.electricity_pico == 250000000000LL && !december.unpriced_electricity);
    assert(december.gas && december.gas_pico == int64_t(december.gas) * 1240000);
    assert(h.current_heating_rates().electricity == 250000);
    fail_contract_commit = scenario == 4;
    fail_contract_read = scenario == 5;
    sample(20, 1, 1.6f);
    fail_contract_read = false;
    fail_contract_commit = false;
    const int32_t january_gas = scenario == 1 ? 1230000 : switches_both ? 1500000 : 1240000;
    assert(h.current_heating_rates().gas == (scenario == 5 ? costs::NO_PRICE : january_gas));
    assert(h.current_costs_.gas_pico == (scenario == 5 ? 0 : int64_t(december.gas) * january_gas));
    const auto archived = h.flash_day(0);
    assert(archived.date_key == 20261231 && archived.values.electrical_input_wh == 1000);
    costs::CostRecord packed{};
    const auto* bytes = h.flash.bytes.data() + OpenQuattFlashLayout::ENERGY_COSTS_OFFSET;
    std::memcpy(&packed, bytes, sizeof(packed));
    assert(costs::valid(packed, archived.sequence, archived.crc32, archived.date_key));
    assert(costs::unpack(packed).electricity_pico == december.electricity_pico);
    assert(costs::unpack(packed).gas_pico == december.gas_pico);
    if (switches_both) {
      const int32_t january_electricity = scenario == 1 ? 190000 : scenario == 6 ? 180000 : 300000;
      assert(h.current_heating_rates().electricity == january_electricity);
      assert(h.state.contract_catalog.use[0].since == boundary && h.state.contract_catalog.use[1].since == boundary);
      assert(h.state.contract_catalog.records[0].entries[1].scheduled());
      assert(submit(Carrier::ELECTRICITY, 2, Use::SCHEDULE, power[1]) == Edit::STALE);
      sample(20, 3, 1.6f);
      assert(h.current_costs_.electricity_pico == 3000000LL * january_electricity &&
             !h.current_costs_.unpriced_electricity);
      assert(h.hour(20270101, 0).values.electrical_input_wh == 3000);
      OpenQuattEnergyHistory restored;
      restored.contract_timezone_ = h.contract_timezone_;
      restored.set_cost_rates(.77, 1.99, costs::Auxiliary::GAS, costs::FixedElectricityPlan::SINGLE, NAN, 23, 7, false);
      restored.clock.sample = h.clock.sample;
      restored.load_contracts_();
      restored.synchronize_contract_clock();
      assert(restored.current_heating_rates().electricity == (scenario == 6 ? costs::NO_PRICE : january_electricity));
      assert(restored.current_heating_rates().gas == (scenario == 1 ? costs::NO_PRICE : january_gas));
      if (scenario == 1) {
        sample(7 * 3600U - 50, 3, 1.6f);  // 20 seconds before the end of the Dutch off-peak window.
        assert(h.current_heating_rates().electricity == 190000);
        const auto booked = h.current_costs_.electricity_pico;
        sample(20, 4, 1.6f);
        assert(h.current_costs_.electricity_pico - booked == 190000000000LL);
        assert(h.current_heating_rates().electricity == 300000);
      }
      if (scenario == 0) {
        const auto commits = contract_commits;
        restored.wall_override_ms = uint64_t(boundary - 1) * 1000;
        restored.synchronize_contract_clock();
        assert(restored.current_heating_rates().electricity == costs::NO_PRICE);
        assert(restored.current_heating_rates().gas == costs::NO_PRICE);
        costs::TariffSchedule legacy{}, timeline;
        for (size_t carrier = 0; carrier < 2; ++carrier) {
          const auto* rate = restored.contract_rate_(carrier, monotonic_ms, restored.wall_override_ms,
                                                     {restored.wall_override_ms - 1000}, &legacy, timeline);
          assert(rate && rate != &legacy && !rate->count);
        }
        assert(contract_commits == commits);

        // Stoppen door een al gestart plan naar morgen te verplaatsen mag het niet opnieuw plannen.
        const auto tomorrow = costs::contract_date_boundary(20270102);
        power[1].starts_at = tomorrow;
        assert(h.set_fixed_contracts(Carrier::ELECTRICITY, h.state.contract_catalog.revision(), power, 2, nullptr, 0, 0,
                                     boundary, 0, true) == Edit::SAVED);
        restored.flash.size = OpenQuattFlashLayout::ENERGY_COSTS_END_OFFSET;
        restored.flash.bytes.resize(restored.flash.size, 0xff);
        restored.load_contracts_();
        assert(restored.state.contract_catalog.use[0].expired);
        restored.wall_override_ms = uint64_t(tomorrow - 10) * 1000;
        restored.clock.sample = Clock::Time::from_epoch_local(tomorrow - 10);
        restored.synchronize_contract_clock();
        restored.capture(1, 23, 0);
        monotonic_ms += 20000;
        restored.wall_override_ms += 20000;
        restored.clock.sample = Clock::Time::from_epoch_local(tomorrow + 10);
        for (auto& sensor : restored.sensor_states) sensor.publish(0);
        restored.capture(2, 0, 1);
        assert(restored.current_heating_rates().electricity == costs::NO_PRICE);
        assert(restored.current_heating_rates().gas == january_gas && contract_commits == commits + 1);
        assert(!restored.state.contract_catalog.records[0].entries[1].scheduled());
        assert(!restored.current_costs_.electricity_pico && restored.current_costs_.unpriced_electricity == 1000000);
      }
    } else {
      assert(h.current_heating_rates().electricity == costs::NO_PRICE);
      assert(h.current_costs_.unpriced_electricity == 1000000 && !h.current_costs_.electricity_pico);
      if (scenario >= 4) {
        assert(submit(Carrier::ELECTRICITY, 2, Use::NONE, power[1], {}, boundary) == Edit::STORAGE_UNAVAILABLE);
        sample(30, 2, 1.6f);
        sample(30, 3, 1.6f);
        assert(h.current_costs_.unpriced_electricity == 2000000 && h.current_costs_.electricity_pico == 300000000000LL);
      }
    }
    assert(std::memcmp(&packed, bytes, sizeof(packed)) == 0 && h.day_writes.size() == 1);
    cost_checkpoint_blob.clear();
    contract_blobs[0].clear();
    contract_commits = 0;
  }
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
