#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace esphome::openquatt_energy_history {

constexpr int16_t UNKNOWN_RATE = INT16_MIN;
constexpr int16_t MIXED_RATE = INT16_MAX;
constexpr int32_t UNKNOWN_COST = INT32_MIN;
constexpr uint32_t UNKNOWN_COST_WH = UINT32_MAX;
constexpr uint16_t COST_SERIES_VERSION = 1;
constexpr size_t COST_QUARTERS = 100;

struct CostRates {
  float electricity{NAN};
  float gas{NAN};
  bool enabled{false};
};

struct CostReading {
  uint32_t epoch{0};
  int16_t electricity{UNKNOWN_RATE};
  int16_t gas{UNKNOWN_RATE};
  uint32_t sampled_ms{0};
};

struct CostValue {
  int32_t milli{UNKNOWN_COST};
  bool partial{false};
  bool estimated{false};
};

struct CostPair {
  CostValue electricity, gas;
};

struct DailyCosts {
  int32_t electricity, gas;
  uint32_t checksum;
};

// Appended after the existing record and recovery checksum, inside its flash slot.
struct HourlyCosts {
  uint32_t first_epoch;
  uint16_t version;
  int16_t gas_rate;
  uint32_t partial_electricity, partial_gas;
  int16_t electricity_rates[COST_QUARTERS];
  int16_t electricity_costs[24], gas_costs[24];
  uint32_t checksum;
};
static_assert(sizeof(DailyCosts) == 12);
static_assert(sizeof(HourlyCosts) == 316);

inline uint32_t cost_checksum(uint32_t base_crc, const void* data, size_t size) {
  auto* bytes = static_cast<const uint8_t*>(data);
  uint32_t hash = 2166136261U ^ 0x31545343U ^ base_crc;
  for (size_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619U;
  return hash;
}

// The same 12 bytes can hold fixed tariffs instead of accumulated amounts.
constexpr uint32_t FIXED_HISTORY_TAG = 0x46495844U;

inline bool fixed_history_rate_valid(int32_t rate) { return rate == UNKNOWN_RATE || (rate >= 0 && rate < MIXED_RATE); }

inline uint32_t fixed_history_checksum(uint32_t base_crc, const DailyCosts& rates) {
  return cost_checksum(base_crc ^ FIXED_HISTORY_TAG, &rates, offsetof(DailyCosts, checksum));
}

inline bool fixed_history_rates_valid(uint32_t base_crc, const DailyCosts& rates) {
  return fixed_history_rate_valid(rates.electricity) && fixed_history_rate_valid(rates.gas) &&
         (rates.electricity != UNKNOWN_RATE || rates.gas != UNKNOWN_RATE) &&
         rates.checksum == fixed_history_checksum(base_crc, rates);
}

inline CostValue estimate_fixed_history_cost(uint32_t wh, int32_t rate, uint32_t wh_per_unit, bool partial) {
  if (rate == UNKNOWN_RATE || wh == UNKNOWN_COST_WH) return {};
  const uint64_t milli = (static_cast<uint64_t>(wh) * rate + wh_per_unit / 2U) / wh_per_unit;
  if (milli > INT32_MAX / 2) return {UNKNOWN_COST, true};
  return {static_cast<int32_t>(milli), partial, true};
}

inline bool can_program_fixed_history_rates(const DailyCosts& current, const DailyCosts& target) {
  const auto* stored = reinterpret_cast<const uint8_t*>(&current);
  const auto* next = reinterpret_cast<const uint8_t*>(&target);
  for (size_t byte = 0; byte < sizeof(DailyCosts); ++byte) {
    if ((stored[byte] & next[byte]) != next[byte]) return false;
  }
  return true;
}

inline int16_t encode_rate(float rate) {
  if (!std::isfinite(rate) || rate < -32.767f || rate > 32.766f) return UNKNOWN_RATE;
  return static_cast<int16_t>(std::lround(rate * 1000.0f));
}

// The low bit holds partial coverage. Reserve INT32_MIN and allow signed costs.
inline int32_t pack_daily_cost(CostValue value) {
  if (value.milli <= INT32_MIN / 2 || value.milli > INT32_MAX / 2) return UNKNOWN_COST;
  return value.milli * 2 + static_cast<int32_t>(value.partial);
}

inline CostValue unpack_daily_cost(int32_t value) {
  if (value == UNKNOWN_COST) return {};
  const bool partial = (static_cast<uint32_t>(value) & 1U) != 0;
  return {(value - static_cast<int32_t>(partial)) / 2, partial};
}

inline CostPair unpack_hour_cost(const HourlyCosts& record, uint8_t hour) {
  const auto unpack = [hour](int16_t milli, uint32_t mask) -> CostValue {
    return {milli == UNKNOWN_RATE ? UNKNOWN_COST : milli, (mask & (1UL << hour)) != 0};
  };
  return {unpack(record.electricity_costs[hour], record.partial_electricity),
          unpack(record.gas_costs[hour], record.partial_gas)};
}

class CostLedger {
 public:
  void reset(uint32_t first_epoch = 0) {
    first_epoch_ = first_epoch;
    electricity_.reset();
    gas_.reset();
    rates_.fill(UNKNOWN_RATE);
    gas_rate_ = UNKNOWN_RATE;
  }

  void restore(const HourlyCosts& record) {
    reset(record.first_epoch);
    std::copy_n(record.electricity_rates, rates_.size(), rates_.begin());
    gas_rate_ = record.gas_rate;
    for (uint8_t hour = 0; hour < 24; ++hour) {
      const auto pair = unpack_hour_cost(record, hour);
      electricity_.restore(hour, pair.electricity);
      gas_.restore(hour, pair.gas);
    }
  }

  void remember(CostReading current) {
    if (first_epoch_ == 0 || current.epoch < first_epoch_) return;
    const size_t index = (current.epoch - first_epoch_) / 900U;
    if (index >= rates_.size()) return;
    if (current.electricity != UNKNOWN_RATE) {
      rates_[index] =
          rates_[index] == UNKNOWN_RATE || rates_[index] == current.electricity ? current.electricity : MIXED_RATE;
    }
    if (current.gas != UNKNOWN_RATE) {
      gas_rate_ = gas_rate_ == UNKNOWN_RATE || gas_rate_ == current.gas ? current.gas : MIXED_RATE;
    }
  }

  void gap(uint8_t hour, uint32_t electrical_wh, uint32_t thermal_wh) {
    if (electrical_wh != 0U) electricity_.partial.set(hour);
    if (thermal_wh != 0U) gas_.partial.set(hour);
  }

  void capture(uint8_t previous_hour, CostReading previous, uint8_t hour, CostReading current, uint32_t electrical_wh,
               uint32_t thermal_wh) {
    remember(current);
    const uint32_t elapsed_ms = current.sampled_ms - previous.sampled_ms;
    const auto clock_ms = static_cast<int64_t>(current.epoch - previous.epoch) * 1000;
    if (!previous.epoch || current.epoch <= previous.epoch || elapsed_ms > 90000 ||
        std::abs(clock_ms - elapsed_ms) > 2000) {
      gap(hour, electrical_wh, thermal_wh);
      return;
    }
    const auto old_quarter = previous.epoch / 900U;
    const auto new_quarter = current.epoch / 900U;
    if (old_quarter == new_quarter) {
      apply_(hour, electrical_wh, thermal_wh,
             previous.electricity == current.electricity ? current.electricity : UNKNOWN_RATE,
             previous.gas == current.gas ? current.gas : UNKNOWN_RATE);
      return;
    }
    // The counters report the energy between samples. Share that delta by
    // elapsed time when a sample straddles the tariff boundary.
    const uint32_t before = new_quarter * 900U - previous.epoch;
    const uint32_t duration = current.epoch - previous.epoch;
    const auto share = [before, duration](uint32_t total) {
      if (total == UNKNOWN_COST_WH) return total;
      return static_cast<uint32_t>((static_cast<uint64_t>(total) * before + duration / 2U) / duration);
    };
    const uint32_t electric_before = share(electrical_wh), gas_before = share(thermal_wh);
    const int16_t gas_rate = previous.gas == current.gas ? current.gas : UNKNOWN_RATE;
    apply_(previous_hour, electric_before, gas_before, previous.electricity, gas_rate);
    if (before < duration) {
      apply_(hour, electrical_wh == UNKNOWN_COST_WH ? electrical_wh : electrical_wh - electric_before,
             thermal_wh == UNKNOWN_COST_WH ? thermal_wh : thermal_wh - gas_before, current.electricity, gas_rate);
    }
  }

  CostPair hour(uint8_t index) const { return {electricity_.hour(index), gas_.hour(index)}; }
  CostPair day() const { return {electricity_.day(), gas_.day()}; }
  bool active() const { return first_epoch_ != 0; }

  bool snapshot(HourlyCosts& out) const {
    if (!active()) return false;
    out.first_epoch = first_epoch_;
    out.version = COST_SERIES_VERSION;
    out.gas_rate = gas_rate_;
    out.partial_electricity = static_cast<uint32_t>(electricity_.partial.to_ulong());
    out.partial_gas = static_cast<uint32_t>(gas_.partial.to_ulong());
    std::copy(rates_.begin(), rates_.end(), out.electricity_rates);
    for (uint8_t i = 0; i < 24; ++i) {
      const auto pair = hour(i);
      out.electricity_costs[i] = compact_(pair.electricity, out.partial_electricity, i);
      out.gas_costs[i] = compact_(pair.gas, out.partial_gas, i);
    }
    return true;
  }

 private:
  struct Channel {
    std::array<int64_t, 24> micro{};
    std::bitset<24> seen, partial;

    void reset() { *this = {}; }
    void restore(uint8_t hour, CostValue value) {
      if (value.milli != UNKNOWN_COST) {
        micro[hour] = static_cast<int64_t>(value.milli) * 1000;
        seen.set(hour);
      }
      partial.set(hour, value.partial);
    }
    void add(uint8_t hour, uint32_t wh, int16_t rate, float factor) {
      if (wh == UNKNOWN_COST_WH || (wh != 0 && rate == UNKNOWN_RATE)) {
        partial.set(hour);
      } else {
        if (wh != 0) micro[hour] += std::llround(static_cast<double>(wh) * rate * factor);
        if (wh != 0 || rate != UNKNOWN_RATE) seen.set(hour);
      }
    }
    static int32_t milli(int64_t micro) {
      const int64_t value = (micro + (micro < 0 ? -500 : 500)) / 1000;
      return value <= INT32_MIN / 2 || value > INT32_MAX / 2 ? UNKNOWN_COST : static_cast<int32_t>(value);
    }
    CostValue hour(uint8_t index) const { return {seen[index] ? milli(micro[index]) : UNKNOWN_COST, partial[index]}; }
    CostValue day() const {
      int64_t total = 0;
      for (auto amount : micro) total += amount;
      return {seen.any() ? milli(total) : UNKNOWN_COST, partial.any()};
    }
  };

  static int16_t compact_(CostValue value, uint32_t& partial, uint8_t hour) {
    if (value.milli == UNKNOWN_COST) return UNKNOWN_RATE;
    if (value.milli <= INT16_MIN || value.milli > INT16_MAX) {
      partial |= 1UL << hour;
      return UNKNOWN_RATE;
    }
    return static_cast<int16_t>(value.milli);
  }

  void apply_(uint8_t hour, uint32_t electrical_wh, uint32_t thermal_wh, int16_t electric_rate, int16_t gas_rate) {
    electricity_.add(hour, electrical_wh, electric_rate, 1.0f);
    gas_.add(hour, thermal_wh, gas_rate, 1.0f / 8.79f);
  }

  Channel electricity_, gas_;
  uint32_t first_epoch_{0};
  std::array<int16_t, COST_QUARTERS> rates_{};
  int16_t gas_rate_{UNKNOWN_RATE};
};

}  // namespace esphome::openquatt_energy_history
