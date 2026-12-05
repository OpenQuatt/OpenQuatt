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
  bool enabled{false};
};

struct CostReading {
  uint32_t epoch{0};
  int16_t electricity{UNKNOWN_RATE};
  uint32_t sampled_ms{0};
};

struct CostValue {
  int32_t milli{UNKNOWN_COST};
  bool partial{false};
  bool estimated{false};
};

struct DailyCosts {
  int32_t electricity, reserved;
  uint32_t checksum;
};

// Cost extension inside the existing flash slot. Reserved fields keep the trial layout readable.
struct HourlyCosts {
  uint32_t first_epoch;
  uint16_t version;
  int16_t reserved_rate;
  uint32_t partial_electricity, reserved_partial;
  int16_t electricity_rates[COST_QUARTERS];
  int16_t electricity_costs[24], reserved_costs[24];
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
  return fixed_history_rate_valid(rates.electricity) && fixed_history_rate_valid(rates.reserved) &&
         (rates.electricity != UNKNOWN_RATE || rates.reserved != UNKNOWN_RATE) &&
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

inline CostValue unpack_hour_cost(const HourlyCosts& record, uint8_t hour) {
  const int16_t milli = record.electricity_costs[hour];
  return {milli == UNKNOWN_RATE ? UNKNOWN_COST : milli, (record.partial_electricity & (1UL << hour)) != 0};
}

class CostLedger {
 public:
  void reset(uint32_t first_epoch = 0) {
    first_epoch_ = first_epoch;
    electricity_.reset();
    rates_.fill(UNKNOWN_RATE);
  }

  void restore(const HourlyCosts& record) {
    reset(record.first_epoch);
    std::copy_n(record.electricity_rates, rates_.size(), rates_.begin());
    for (uint8_t hour = 0; hour < 24; ++hour) electricity_.restore(hour, unpack_hour_cost(record, hour));
  }

  void remember(CostReading current) {
    if (first_epoch_ == 0 || current.epoch < first_epoch_) return;
    const size_t index = (current.epoch - first_epoch_) / 900U;
    if (index >= rates_.size()) return;
    if (current.electricity != UNKNOWN_RATE) {
      rates_[index] =
          rates_[index] == UNKNOWN_RATE || rates_[index] == current.electricity ? current.electricity : MIXED_RATE;
    }
  }

  void gap(uint8_t hour, uint32_t electrical_wh) {
    if (electrical_wh != 0U) electricity_.partial.set(hour);
  }

  void capture(uint8_t previous_hour, CostReading previous, uint8_t hour, CostReading current, uint32_t electrical_wh) {
    remember(current);
    const uint32_t elapsed_ms = current.sampled_ms - previous.sampled_ms;
    const auto clock_ms = static_cast<int64_t>(current.epoch - previous.epoch) * 1000;
    if (!previous.epoch || current.epoch <= previous.epoch || elapsed_ms > 90000 ||
        std::abs(clock_ms - elapsed_ms) > 2000) {
      gap(hour, electrical_wh);
      return;
    }
    const auto old_quarter = previous.epoch / 900U;
    const auto new_quarter = current.epoch / 900U;
    if (old_quarter == new_quarter) {
      electricity_.add(hour, electrical_wh,
                       previous.electricity == current.electricity ? current.electricity : UNKNOWN_RATE);
      return;
    }
    // A counter delta straddling a quarter boundary is shared by elapsed time.
    const uint32_t before = new_quarter * 900U - previous.epoch;
    const uint32_t duration = current.epoch - previous.epoch;
    const uint32_t allocated =
        electrical_wh == UNKNOWN_COST_WH
            ? electrical_wh
            : static_cast<uint32_t>((static_cast<uint64_t>(electrical_wh) * before + duration / 2U) / duration);
    electricity_.add(previous_hour, allocated, previous.electricity);
    if (before < duration) {
      electricity_.add(hour, electrical_wh == UNKNOWN_COST_WH ? electrical_wh : electrical_wh - allocated,
                       current.electricity);
    }
  }

  CostValue hour(uint8_t index) const { return electricity_.hour(index); }
  CostValue day() const { return electricity_.day(); }
  bool active() const { return first_epoch_ != 0; }

  bool snapshot(HourlyCosts& out) const {
    if (!active()) return false;
    out.first_epoch = first_epoch_;
    out.version = COST_SERIES_VERSION;
    out.reserved_rate = UNKNOWN_RATE;
    out.partial_electricity = static_cast<uint32_t>(electricity_.partial.to_ulong());
    out.reserved_partial = 0;
    std::fill_n(out.reserved_costs, 24, UNKNOWN_RATE);
    std::copy(rates_.begin(), rates_.end(), out.electricity_rates);
    for (uint8_t i = 0; i < 24; ++i) {
      out.electricity_costs[i] = compact_(hour(i), out.partial_electricity, i);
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
    void add(uint8_t hour, uint32_t wh, int16_t rate) {
      if (wh == UNKNOWN_COST_WH || (wh != 0 && rate == UNKNOWN_RATE)) {
        partial.set(hour);
      } else {
        if (wh != 0) micro[hour] += static_cast<int64_t>(wh) * rate;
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

  Channel electricity_;
  uint32_t first_epoch_{0};
  std::array<int16_t, COST_QUARTERS> rates_{};
};

}  // namespace esphome::openquatt_energy_history
