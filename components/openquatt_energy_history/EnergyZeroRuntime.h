#pragma once

#include <array>
#include <atomic>
#include <mutex>

#include "EnergyZeroClient.h"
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

  const TariffSchedule* schedule(Carrier carrier, uint32_t now_ms, TariffSchedule& view) const {
    const size_t id = carrier == Carrier::ELECTRICITY ? 0U : 1U;
    if (!options_[id].enabled) return nullptr;
    view = {};
    // On a first fetch or changed contract, wait one sampling window instead
    // of applying the newly received rate backwards to an earlier sample.
    if (storage_ && options_[id].count && now_ms - options_[id].first_ready_ms >= MAX_SAMPLE_MS) {
      view = {periods_(id), options_[id].count};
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
    if (e.count) std::copy_n(periods_(0), e.count, electricity);
    if (g.count) std::copy_n(periods_(1), g.count, gas);
    return {e.count, g.count, e.enabled, g.enabled};
  }

  void poll(const char* date, uint32_t now_ms, uint32_t epoch, bool online) {
    if (phase_.load(std::memory_order_acquire) == Phase::DONE) {
      auto& state = storage_[0];
      auto& options = options_[state.id];
      if (!cancel_.load(std::memory_order_acquire) && options.enabled && date != nullptr &&
          options.generation == state.generation) {
        if (state.result.count) {
          const std::lock_guard lock(snapshot_mutex_);
          if (!options.count) options.first_ready_ms = now_ms;
          std::copy_n(state.scratch_periods.data(), state.result.count, periods_(state.id));
          options.count = state.result.count;
        }
        options.next_attempt_ms = now_ms + (state.result.count ? REFRESH_MS : RETRY_MS);
        if (!options.count || periods_(state.id)[options.count - 1].ends_at <= epoch + RETRY_MS / 1000U) {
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
      return source.enabled && source.fee != NO_PRICE && due_(now_ms, source.next_attempt_ms);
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
    state.fee = options_[id].fee;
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
    int32_t fee{NO_PRICE};
    size_t count{};
    uint32_t generation{}, next_attempt_ms{}, first_ready_ms{};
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

  void configure_(size_t id, bool enabled, int32_t fee) {
    auto& o = options_[id];
    if (o.enabled == enabled && o.fee == fee) return;
    o.enabled = enabled;
    o.fee = fee;
    o.count = 0;
    o.next_attempt_ms = 0;
    ++o.generation;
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
