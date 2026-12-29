#pragma once

#include <array>
#include <atomic>
#include <mutex>

#include "EnergyZeroClient.h"
#include "EnergyZeroContractFee.h"
#include "PsramBuffer.h"
#include "esphome/components/openquatt_weather/TariffManifestWorker.h"
#include "esphome/components/openquatt_weather/WeatherHttpsSlot.h"

namespace esphome::openquatt_energy_history::costs::energyzero {

class Runtime {
 public:
  void configure(bool electricity, bool gas, int32_t electricity_fee, int32_t gas_fee) {
    const std::lock_guard lock(snapshot_mutex_);
    configure_(0, electricity, electricity_fee);
    configure_(1, gas, gas_fee);
  }
  void configure_carrier(size_t id, bool enabled, int32_t fee, bool planned_switch = false) {
    const std::lock_guard lock(snapshot_mutex_);
    configure_(id, enabled, fee, planned_switch);
  }
  void prepare_carrier(size_t id, int32_t fee) {
    const std::lock_guard lock(snapshot_mutex_);
    auto& option = options_[id];
    if (option.prepared_fee == fee) return;
    option.prepared_fee = fee;
    if (option.enabled) return;
    option.count = 0;
    option.previous = {};
    option.next_attempt_ms = 0;
    ++option.generation;
  }
  bool has_requests() const { return options_[0].fetch_fee() != NO_PRICE || options_[1].fetch_fee() != NO_PRICE; }
  void set_ota_paused(bool paused) {
    ota_paused_ = paused;
    if (paused) cancel_.store(true, std::memory_order_release);
  }
  bool active() const { return options_[0].enabled || options_[1].enabled; }
  bool busy() const { return phase_.load(std::memory_order_acquire) != Phase::IDLE; }
  bool config_changed(bool electricity, bool gas, int32_t electricity_fee, int32_t gas_fee) const {
    return options_[0].enabled != electricity || options_[1].enabled != gas || options_[0].fee != electricity_fee ||
           options_[1].fee != gas_fee;
  }

  const TariffSchedule* schedule(Carrier carrier, uint32_t now_ms, TariffSchedule& view) {
    const size_t id = carrier == Carrier::ELECTRICITY ? 0U : 1U;
    if (!options_[id].enabled) return nullptr;
    view = {};
    // On a first fetch or changed contract, wait one sampling window instead
    // of applying the newly received rate backwards to an earlier sample.
    if (storage_ && options_[id].count && options_[id].warmup.ready(now_ms)) {
      view = {periods_(id), options_[id].count, options_[id].published_at_ms, {&options_[id].previous, 0U, true}};
    }
    return &view;
  }

  struct ForecastCounts {
    size_t electricity{}, gas{};
    bool dynamic_electricity{}, dynamic_gas{};
  };
  ForecastCounts copy_forecast(TariffPeriod* electricity, TariffPeriod* gas) const {
    const std::lock_guard lock(snapshot_mutex_);
    const auto& e = options_[0];
    const auto& g = options_[1];
    if (e.enabled && e.count) std::copy_n(periods_(0), e.count, electricity);
    if (g.enabled && g.count) std::copy_n(periods_(1), g.count, gas);
    return {e.enabled ? e.count : 0U, g.enabled ? g.count : 0U, e.enabled, g.enabled};
  }

  template <typename Settle>
  void poll(const char* date, uint32_t now_ms, uint32_t epoch, bool online, Settle settle) {
    if (phase_.load(std::memory_order_acquire) == Phase::DONE) {
      auto& state = storage_[0];
      auto& options = options_[state.id];
      const auto still_current = [&] {
        return !cancel_.load(std::memory_order_acquire) && options.fetch_fee() != NO_PRICE && date != nullptr &&
               options.generation == state.generation;
      };
      if (still_current()) {
        if (state.result.count && !same_schedule_(state, options)) {
          // Close the open meter interval against the old table before publishing.
          // If the meter could not sample, the publication bound still prevents retroactive pricing.
          const uint64_t published_at = settle();
          const std::lock_guard lock(snapshot_mutex_);
          if (still_current()) {
            if (!options.count) options.warmup = {now_ms, false};
            const auto admitted_at = published_at ? published_at : tariff_ms(epoch + 1U);
            const auto* last = latest_tariff_started(periods_(state.id), options.count, admitted_at);
            if (last && last->starts_at >= options.previous.starts_at) options.previous = *last;
            std::copy_n(state.scratch_periods.data(), state.result.count, periods_(state.id));
            options.count = state.result.count;
            options.published_at_ms = admitted_at;
          }
        }
        if (still_current()) {
          options.next_attempt_ms = now_ms + (state.result.count ? REFRESH_MS : RETRY_MS);
          if (!options.count || periods_(state.id)[options.count - 1].ends_at <= epoch + RETRY_MS / 1000U)
            options.next_attempt_ms = now_ms + RETRY_MS;
        }
      }
      next_request_ms_ = now_ms + BETWEEN_REQUESTS_MS;
      phase_.store(Phase::IDLE, std::memory_order_release);
    }
    if (ota_paused_ || !online || date == nullptr || phase_.load(std::memory_order_acquire) != Phase::IDLE ||
        !due_(now_ms, next_request_ms_))
      return;
    const auto candidate = [&](size_t id) {
      const auto& source = options_[id];
      return source.fetch_fee() != NO_PRICE && due_(now_ms, source.next_attempt_ms);
    };
    if (!candidate(next_carrier_) && !candidate(1U - next_carrier_)) return;
    const auto id = candidate(next_carrier_) ? next_carrier_ : 1U - next_carrier_;
    if (!storage_ && !storage_.allocate()) {
      next_request_ms_ = now_ms + RETRY_MS;
      return;
    }
    if (!esphome::openquatt_weather::https_slot.try_acquire_weather()) return;
    auto& worker = esphome::openquatt_weather::tariff_manifest_worker;
    if (!worker.start()) {
      esphome::openquatt_weather::https_slot.release();
      next_request_ms_ = now_ms + RETRY_MS;
      return;
    }
    auto& state = storage_[0];
    std::memcpy(state.date, date, sizeof(state.date));
    state.id = id;
    state.generation = options_[id].generation;
    state.fee = options_[id].fetch_fee();
    next_carrier_ = 1U - id;
    cancel_.store(false, std::memory_order_release);
    phase_.store(Phase::REQUESTED, std::memory_order_release);
    worker.submit_if_started(fetch_job_, this);
  }

 private:
  static constexpr uint32_t REFRESH_MS = 3U * 3600U * 1000U;
  static constexpr uint32_t RETRY_MS = 30U * 60U * 1000U;
  static constexpr uint32_t BETWEEN_REQUESTS_MS = 60U * 1000U;
  enum class Phase : uint8_t { IDLE, REQUESTED, DONE };
  struct Option {
    bool enabled{};
    int32_t fee{NO_PRICE}, prepared_fee{NO_PRICE};
    int32_t fetch_fee() const { return enabled ? fee : prepared_fee; }
    size_t count{};
    uint32_t generation{}, next_attempt_ms{};
    TariffWarmup warmup{};
    uint64_t published_at_ms{};
    TariffPeriod previous{};
  };
  struct Storage {
    std::array<TariffPeriod, MAX_QUARTERS> electricity{}, scratch_periods{};
    std::array<TariffPeriod, MAX_GAS_PERIODS> gas{};
    alignas(std::max_align_t) uint8_t parser_arena[96 * 1024]{};
    size_t id{};
    uint32_t generation{};
    int32_t fee{};
    char date[11]{};
    FetchResult result{};
  };

  bool same_schedule_(const Storage& state, const Option& option) const {
    return option.count == state.result.count &&
           std::equal(state.scratch_periods.data(), state.scratch_periods.data() + option.count, periods_(state.id),
                      [](const TariffPeriod& a, const TariffPeriod& b) {
                        return a.starts_at == b.starts_at && a.ends_at == b.ends_at && a.price == b.price;
                      });
  }

  void configure_(size_t id, bool enabled, int32_t fee, bool planned_switch = false) {
    auto& o = options_[id];
    if (o.enabled == enabled && o.fee == fee) return;
    const auto previous_fee = o.fetch_fee();
    o.enabled = enabled;
    o.fee = fee;
    o.next_attempt_ms = 0;
    o.previous = {};
    ++o.generation;
    if (planned_switch && enabled && o.count && previous_fee != NO_PRICE &&
        reprice_contract_fee(periods_(id), o.count, previous_fee, fee))
      return;
    o.count = 0;
  }

  static bool due_(uint32_t now, uint32_t deadline) {
    return deadline == 0U || static_cast<int32_t>(now - deadline) >= 0;
  }

  const TariffPeriod* periods_(size_t id) const {
    return id == 0U ? storage_[0].electricity.data() : storage_[0].gas.data();
  }
  TariffPeriod* periods_(size_t id) { return id == 0U ? storage_[0].electricity.data() : storage_[0].gas.data(); }

  static void fetch_job_(void* context) {
    auto& runtime = *static_cast<Runtime*>(context);
    auto& state = runtime.storage_[0];
    state.result = fetch(state.id == 0U ? Carrier::ELECTRICITY : Carrier::GAS, state.date, state.fee,
                         state.parser_arena, sizeof(state.parser_arena), state.scratch_periods.data(),
                         state.id == 0U ? MAX_QUARTERS : MAX_GAS_PERIODS, runtime.cancel_);
    esphome::openquatt_weather::https_slot.release();
    runtime.phase_.store(Phase::DONE, std::memory_order_release);
  }

  esphome::openquatt_common::PsramObjectArray<Storage, 1> storage_;
  Option options_[2]{};
  mutable std::mutex snapshot_mutex_;
  bool ota_paused_{};  // Written by the same ESPHome loop as poll().
  std::atomic<bool> cancel_{false};
  std::atomic<Phase> phase_{Phase::IDLE};
  uint32_t next_request_ms_{};
  size_t next_carrier_{};
};

}  // namespace esphome::openquatt_energy_history::costs::energyzero
