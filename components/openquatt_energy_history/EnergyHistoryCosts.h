#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace esphome::openquatt_energy_history::costs {

// Quantities are in mWh or µm³ (one millionth of the billing unit).
// Prices are in µ€/kWh or µ€/m³. Their product is in pico-euros.
constexpr int32_t NO_PRICE = INT32_MIN;
constexpr int32_t MAX_PRICE = 25'000'000;
constexpr uint32_t MAX_SAMPLE_MS = 35'000U;
constexpr uint64_t UNITS = 1'000'000ULL;
constexpr double GAS_HEAT_KWH_PER_M3 = 8.79;  // Estimated useful heat, not a gas meter.

inline int32_t price_micros(double euros) {
  if (!std::isfinite(euros) || std::abs(euros) > static_cast<double>(MAX_PRICE) / UNITS) {
    return NO_PRICE;
  }
  return static_cast<int32_t>(std::llround(euros * UNITS));
}

// Tracks the price over the counter's last measurement interval. Settings can
// change between measurements, including more than once. Consumption within
// that short interval is apportioned by time, never repriced after settlement.
struct PriceSpan {
  int64_t price_ms{};
  uint32_t priced_ms{};
  uint32_t elapsed_ms{};
  bool mixed_rates{};
};

// A provider publishes bounded, half-open UTC periods in billing units.
// This is an input to DayCosts, not a second counter or archive.
struct TariffPeriod {
  uint32_t starts_at{};
  uint32_t ends_at{};
  int32_t price{NO_PRICE};
};

inline bool valid_tariff_periods(const TariffPeriod* periods, size_t count) {
  if (count != 0U && periods == nullptr) return false;
  uint32_t previous_end = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto& period = periods[i];
    if (period.starts_at < previous_end || period.ends_at <= period.starts_at || period.price < -MAX_PRICE ||
        period.price > MAX_PRICE) {
      return false;
    }
    previous_end = period.ends_at;
  }
  return true;
}

// Call only with periods validated on ingestion. Do not extrapolate into a
// missing quarter/day, or price an interval whose clock/sample is unusable.
inline PriceSpan tariff_span(const TariffPeriod* periods, size_t count, uint64_t end_ms, uint32_t elapsed_ms) {
  PriceSpan span{0, 0, elapsed_ms};
  if (elapsed_ms == 0U || elapsed_ms > MAX_SAMPLE_MS || end_ms < elapsed_ms) return span;
  const uint64_t start_ms = end_ms - elapsed_ms;
  const auto milliseconds = [](uint32_t seconds) { return static_cast<uint64_t>(seconds) * 1000U; };
  size_t first = 0;
  for (size_t last = count; first < last;) {
    const size_t middle = first + (last - first) / 2U;
    if (milliseconds(periods[middle].ends_at) <= start_ms) {
      first = middle + 1U;
    } else {
      last = middle;
    }
  }
  int32_t first_price = NO_PRICE;
  for (size_t i = first; i < count; ++i) {
    const auto& period = periods[i];
    const uint64_t begin = milliseconds(period.starts_at);
    if (begin >= end_ms) break;
    const uint64_t end = milliseconds(period.ends_at);
    const auto overlap = static_cast<uint32_t>((end < end_ms ? end : end_ms) - (begin > start_ms ? begin : start_ms));
    if (first_price == NO_PRICE) first_price = period.price;
    span.mixed_rates |= period.price != first_price;
    span.priced_ms += overlap;
    span.price_ms += static_cast<int64_t>(period.price) * overlap;
  }
  return span;
}

struct TariffSchedule {
  const TariffPeriod* periods{};
  size_t count{};
};

class PriceWindow {
 public:
  void reset(uint32_t now, int32_t price) {
    this->last_ms_ = this->start_ms_ = now;
    this->price_ = price;
    this->price_ms_ = 0;
    this->priced_ms_ = 0;
  }

  void change(uint32_t now, int32_t price) {
    if (price != this->price_) {
      this->advance_(now);
      this->price_ = price;
    }
  }

  PriceSpan take(uint32_t now) {
    this->advance_(now);
    const PriceSpan span{this->price_ms_, this->priced_ms_, now - this->start_ms_};
    this->reset(now, this->price_);
    return span;
  }

 private:
  void advance_(uint32_t now) {
    const uint32_t elapsed_ms = now - this->start_ms_;
    if (elapsed_ms > MAX_SAMPLE_MS) {
      this->price_ms_ = 0;
      this->priced_ms_ = 0;
    } else if (this->price_ >= -MAX_PRICE && this->price_ <= MAX_PRICE) {
      const uint32_t duration = now - this->last_ms_;
      this->priced_ms_ += duration;
      this->price_ms_ += static_cast<int64_t>(this->price_) * duration;
    }
    this->last_ms_ = now;
  }

  int64_t price_ms_{};
  uint32_t priced_ms_{};
  int32_t price_{NO_PRICE};
  uint32_t start_ms_{};
  uint32_t last_ms_{};
};

enum class Auxiliary : uint8_t { NONE, GAS, ELECTRIC };
enum Quality : uint16_t {
  ELECTRICITY_SEEN = 1U << 0U,
  GAS_SEEN = 1U << 1U,
  ELECTRICITY_GAP = 1U << 2U,
  GAS_GAP = 1U << 3U,
  ELECTRIC_AUX_ESTIMATE = 1U << 4U,
  GAS_ESTIMATE = 1U << 5U,
  SPLIT_ESTIMATE = 1U << 6U,
};
constexpr uint16_t ALL_FLAGS = (SPLIT_ESTIMATE << 1U) - 1U;

// Both auxiliaries can occur on one day after a *change of configuration*.
// Keep their quantities separate even though electric auxiliary cost goes into
// the same electricity total; a later selection cannot reinterpret old heat.
struct DayCosts {
  int64_t electricity_pico{};
  int64_t gas_pico{};
  uint32_t unpriced_electricity{};
  uint32_t unpriced_gas{};
  uint32_t electric_aux{};
  uint32_t gas{};
  uint16_t flags{};

  bool add(uint32_t quantity, const PriceSpan& price, Auxiliary source = Auxiliary::NONE) {
    const bool uses_gas = source == Auxiliary::GAS;
    const auto gap = uses_gas ? GAS_GAP : ELECTRICITY_GAP;
    const auto elapsed = price.elapsed_ms;
    const int64_t limit = static_cast<int64_t>(price.priced_ms) * MAX_PRICE;
    if (elapsed == 0U || price.priced_ms > elapsed || price.price_ms < -limit || price.price_ms > limit) {
      this->flags |= gap;
      return false;
    }
    // Dividing the price*time integral first would lose price resolution.
    // Split the quantity before multiplying so intermediate products fit int64.
    const bool has_price = elapsed <= MAX_SAMPLE_MS && price.priced_ms > 0U;
    const uint32_t priced =
        has_price ? static_cast<uint32_t>((static_cast<uint64_t>(quantity) * price.priced_ms + elapsed / 2U) / elapsed)
                  : 0U;
    const uint32_t unpriced = quantity - priced;
    auto& cost = uses_gas ? this->gas_pico : this->electricity_pico;
    auto& missing = uses_gas ? this->unpriced_gas : this->unpriced_electricity;
    if (unpriced > UINT32_MAX - missing || (uses_gas && quantity > UINT32_MAX - this->gas) ||
        (source == Auxiliary::ELECTRIC && quantity > UINT32_MAX - this->electric_aux)) {
      this->flags |= gap;
      return false;
    }
    int64_t amount = 0;
    if (has_price) {
      amount = static_cast<int64_t>(quantity / elapsed) * price.price_ms +
               static_cast<int64_t>(quantity % elapsed) * price.price_ms / elapsed;
      if ((amount > 0 && cost > INT64_MAX - amount) || (amount < 0 && cost < INT64_MIN - amount)) {
        this->flags |= gap;
        return false;
      }
      this->flags |= uses_gas ? GAS_SEEN : ELECTRICITY_SEEN;
      if ((price.priced_ms != elapsed || price.mixed_rates) && quantity != 0U) {
        this->flags |= SPLIT_ESTIMATE;
      }
    }
    cost += amount;
    missing += unpriced;
    if (uses_gas) {
      this->gas += quantity;
      this->flags |= GAS_ESTIMATE;
    } else if (source == Auxiliary::ELECTRIC) {
      this->electric_aux += quantity;
      this->flags |= ELECTRIC_AUX_ESTIMATE;
    }
    return true;
  }
};

// Consumes the same absolute daily totals as the energy archive. It does
// not re-integrate the compressor or auxiliary power sensors.
constexpr uint32_t UNKNOWN_QUANTITY = UINT32_MAX;
inline uint32_t daily_units(float kwh) {
  const double scaled = static_cast<double>(kwh) * UNITS;
  return std::isfinite(scaled) && scaled >= 0.0 && scaled < UNKNOWN_QUANTITY - 0.5
             ? static_cast<uint32_t>(std::llround(scaled))
             : UNKNOWN_QUANTITY;
}

class Meter {
 public:
  DayCosts day{};
  uint32_t date{};
  bool configured() const { return electricity_ != NO_PRICE || gas_ != NO_PRICE; }

  void configure(uint32_t now, int32_t electricity, int32_t gas, Auxiliary source) {
    this->electricity_ = electricity;
    this->gas_ = gas;
    this->electricity_window_.change(now, electricity);
    this->gas_window_.change(now, gas);
    this->source_changed_ |= this->source_ != source;
    this->source_ = source;
  }

  void electricity_quality(bool valid) { this->electricity_invalid_ |= !valid; }

  void auxiliary_quality(bool valid) { this->auxiliary_invalid_ |= !valid; }

  void restore(uint32_t date_key, const DayCosts& snapshot, uint32_t previous_electricity,
               uint32_t current_electricity) {
    this->date = date_key;
    this->day = snapshot;
    // The independently restored ESPHome counter can be newer or older than
    // the joint checkpoint. Any excess is known but its tariff is not.
    this->prior_electricity_ = current_electricity;
    if (previous_electricity != UNKNOWN_QUANTITY && current_electricity != UNKNOWN_QUANTITY &&
        current_electricity >= previous_electricity) {
      this->day.add(current_electricity - previous_electricity, PriceSpan{0, 0, 1});
    }
    this->day.flags |= ELECTRICITY_GAP;
    if (this->source_ == Auxiliary::GAS || (this->day.flags & GAS_ESTIMATE) != 0U) this->day.flags |= GAS_GAP;
    this->prior_heat_ = UNKNOWN_QUANTITY;
  }

  void capture(uint32_t sample_date, uint32_t now, uint32_t epoch, uint32_t electricity, uint32_t heat,
               uint64_t utc_ms = 0, const TariffSchedule* electric_schedule = nullptr,
               const TariffSchedule* gas_schedule = nullptr, uint32_t local_day_ms = 0) {
    auto electric_price = this->electricity_window_.take(now);
    auto gas_price = this->gas_window_.take(now);
    const bool new_day = sample_date != this->date;
    const bool sampled = this->date != 0U;
    const auto shift = static_cast<int64_t>(epoch) - this->epoch_;
    const int64_t clock_skew = shift * 1000 - electric_price.elapsed_ms;
    const bool known_time = sampled && clock_skew >= -2000 && clock_skew <= 2000;
    // Null means fixed-rate mode. An empty selected schedule means the rate
    // is unknown; never fall back to a stale or unrelated fixed rate.
    const bool schedule_clock_valid = epoch != 0U && utc_ms / 1000U == epoch;
    const auto scheduled_price = [schedule_clock_valid, utc_ms, new_day, local_day_ms](const TariffSchedule& forecast,
                                                                                       uint32_t elapsed) {
      // After a witnessed daily reset the counter contains only today's use.
      // Never include yesterday's prices, or price a rollover we did not sample.
      if (!schedule_clock_valid || elapsed > MAX_SAMPLE_MS ||
          (new_day && (local_day_ms == 0U || local_day_ms > elapsed + 2000U))) {
        return PriceSpan{0, 0, elapsed == 0U ? 1U : elapsed};
      }
      return tariff_span(forecast.periods, forecast.count, utc_ms, new_day ? local_day_ms : elapsed);
    };
    if (electric_schedule != nullptr) electric_price = scheduled_price(*electric_schedule, electric_price.elapsed_ms);
    if (gas_schedule != nullptr) gas_price = scheduled_price(*gas_schedule, gas_price.elapsed_ms);
    if (new_day) {
      this->day = {};
      this->date = sample_date;
    }
    const auto unpriced = PriceSpan{0, 0, electric_price.elapsed_ms == 0U ? 1U : electric_price.elapsed_ms};
    const auto prior_electric = this->prior_electricity_;
    const auto prior_heat = this->prior_heat_;
    if (new_day) {
      // The first counter after boot is known, but must never be retroactively
      // billed. Only the compressor input is identified for that earlier period.
      if (!this->electricity_invalid_ && electricity != UNKNOWN_QUANTITY) {
        this->day.add(electricity, sampled && known_time ? electric_price : unpriced);
      } else if (electricity != 0U) {
        this->day.flags |= ELECTRICITY_GAP;
      }
    } else if (this->electricity_invalid_ || electricity == UNKNOWN_QUANTITY || prior_electric == UNKNOWN_QUANTITY ||
               electricity < prior_electric) {
      this->day.flags |= ELECTRICITY_GAP;
    } else {
      this->day.add(electricity - prior_electric, known_time ? electric_price : unpriced);
    }

    if (this->source_ != Auxiliary::NONE) {
      const auto gap = this->source_ == Auxiliary::GAS ? GAS_GAP : ELECTRICITY_GAP;
      if (this->source_changed_ || this->auxiliary_invalid_ || heat == UNKNOWN_QUANTITY ||
          (!new_day && (prior_heat == UNKNOWN_QUANTITY || heat < prior_heat))) {
        this->day.flags |= gap;
        if (this->source_changed_ && prior_heat != UNKNOWN_QUANTITY && heat > prior_heat) {
          this->day.flags |= GAS_GAP | ELECTRICITY_GAP;
        }
      } else if (!new_day || sampled) {
        const auto start = new_day ? 0U : prior_heat;
        const auto source = this->source_;
        const auto to_billing_units = [source](uint32_t useful_heat) {
          return source == Auxiliary::GAS ? static_cast<uint32_t>(std::llround(useful_heat / GAS_HEAT_KWH_PER_M3))
                                          : useful_heat;
        };
        const auto span = source == Auxiliary::GAS ? gas_price : electric_price;
        this->day.add(to_billing_units(heat) - to_billing_units(start), known_time ? span : unpriced, source);
      } else if (heat != 0U) {
        this->day.flags |= gap;
      }
    } else if (!new_day && heat != UNKNOWN_QUANTITY && prior_heat != UNKNOWN_QUANTITY && heat > prior_heat) {
      // Useful heat without an identified fuel cannot become gas or electricity.
      this->day.flags |= GAS_GAP | ELECTRICITY_GAP;
    }
    this->prior_electricity_ = electricity;
    this->prior_heat_ = heat;
    this->epoch_ = epoch;
    this->source_changed_ = false;
    this->auxiliary_invalid_ = false;
    this->electricity_invalid_ = false;
  }

 private:
  PriceWindow electricity_window_{};
  PriceWindow gas_window_{};
  uint32_t prior_electricity_{UNKNOWN_QUANTITY};
  uint32_t prior_heat_{UNKNOWN_QUANTITY};
  uint32_t epoch_{};
  int32_t electricity_{NO_PRICE};
  int32_t gas_{NO_PRICE};
  Auxiliary source_{Auxiliary::NONE};
  bool source_changed_{};
  bool auxiliary_invalid_{};
  bool electricity_invalid_{};
};

// Exactly one optional extension per legacy slot. Sequence and checksum bind
// it to the matching immutable energy snapshot; an old writer cannot adopt it
// by merely appending a new record for the same date.
struct __attribute__((packed)) CostRecord {
  static constexpr uint32_t MAGIC = 0x3143514fU;  // OQC1
  uint32_t magic{MAGIC};
  uint32_t sequence{};
  uint32_t fingerprint{};
  uint32_t date_key{};
  int64_t electricity_pico{};
  int64_t gas_pico{};
  uint32_t unpriced_electricity{};
  uint32_t unpriced_gas{};
  uint32_t electric_aux{};
  uint32_t gas{};
  uint16_t flags{};
  uint16_t reserved{};
  uint32_t checksum{};
};

static_assert(sizeof(CostRecord) == 56U);
static_assert(offsetof(CostRecord, checksum) == 52U);

inline uint32_t checksum(const CostRecord& record) {
  const auto* bytes = reinterpret_cast<const uint8_t*>(&record);
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < offsetof(CostRecord, checksum); ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8U; ++bit) {
      crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
    }
  }
  return ~crc;
}

inline CostRecord pack(const DayCosts& day, uint32_t sequence, uint32_t fingerprint, uint32_t date_key) {
  CostRecord record{
      CostRecord::MAGIC,
      sequence,
      fingerprint,
      date_key,
      day.electricity_pico,
      day.gas_pico,
      day.unpriced_electricity,
      day.unpriced_gas,
      day.electric_aux,
      day.gas,
      day.flags,
      0U,
      0U,
  };
  record.checksum = checksum(record);
  return record;
}

inline bool valid(const CostRecord& record, uint32_t sequence, uint32_t fingerprint, uint32_t date_key) {
  return record.magic == CostRecord::MAGIC && record.sequence == sequence && record.fingerprint == fingerprint &&
         record.date_key == date_key && record.reserved == 0U && (record.flags & ~ALL_FLAGS) == 0U &&
         record.checksum == checksum(record);
}

inline DayCosts unpack(const CostRecord& record) {
  return {record.electricity_pico,
          record.gas_pico,
          record.unpriced_electricity,
          record.unpriced_gas,
          record.electric_aux,
          record.gas,
          record.flags};
}

}  // namespace esphome::openquatt_energy_history::costs
