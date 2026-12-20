#pragma once

#include <algorithm>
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
  bool carried_rate{};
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

// A dynamic source may keep its last price for bookkeeping while the next
// quote is unavailable. The scope boundary belongs to the selected contract.
struct TariffCarry {
  const TariffPeriod* previous{};
  uint64_t from_ms{};
  bool enabled{};
};

struct TariffSchedule {
  const TariffPeriod* periods{};
  size_t count{};
  uint64_t valid_from_ms{};
  TariffCarry carry{};
};

constexpr uint64_t tariff_ms(uint32_t seconds) { return static_cast<uint64_t>(seconds) * 1000U; }

// Only consider prices whose announced interval has already started.
inline const TariffPeriod* latest_tariff_started(const TariffPeriod* periods, size_t count, uint64_t utc_ms) {
  size_t first = 0;
  for (size_t last = count; first < last;) {
    const size_t middle = first + (last - first) / 2U;
    if (tariff_ms(periods[middle].starts_at) <= utc_ms)
      first = middle + 1U;
    else
      last = middle;
  }
  return first ? &periods[first - 1U] : nullptr;
}

// Call only with periods validated on ingestion. A gap can use an earlier
// quote only when the caller supplied a continuation policy for this source.
inline PriceSpan tariff_span(const TariffPeriod* periods, size_t count, uint64_t end_ms, uint32_t elapsed_ms,
                             uint64_t valid_from_ms = 0, TariffCarry carry = {}) {
  PriceSpan span{0, 0, elapsed_ms};
  if (elapsed_ms == 0U || elapsed_ms > MAX_SAMPLE_MS || end_ms < elapsed_ms) return span;
  uint64_t cursor = std::max(end_ms - elapsed_ms, valid_from_ms);
  if (cursor >= end_ms) return span;
  size_t first = 0;
  for (size_t last = count; first < last;) {
    const size_t middle = first + (last - first) / 2U;
    if (tariff_ms(periods[middle].ends_at) <= cursor)
      first = middle + 1U;
    else
      last = middle;
  }

  int32_t first_price = NO_PRICE;
  const auto add = [&](int32_t price, uint64_t start, uint64_t end) {
    if (start >= end) return;
    if (first_price == NO_PRICE) first_price = price;
    span.mixed_rates |= price != first_price;
    const auto overlap = static_cast<uint32_t>(end - start);
    span.priced_ms += overlap;
    span.price_ms += static_cast<int64_t>(price) * overlap;
  };
  const TariffPeriod* previous = first ? &periods[first - 1U] : nullptr;
  const auto fill_gap = [&](uint64_t end) {
    if (!carry.enabled || cursor >= end) return;
    const auto admissible = [&](const TariffPeriod* row) {
      return row && row->price != NO_PRICE && tariff_ms(row->starts_at) <= cursor &&
             tariff_ms(row->ends_at) > carry.from_ms;
    };
    const auto* quote = admissible(previous) ? previous : nullptr;
    if (admissible(carry.previous) && (!quote || carry.previous->starts_at > quote->starts_at)) quote = carry.previous;
    const auto from = std::max(cursor, carry.from_ms);
    if (!quote || from >= end) return;
    add(quote->price, from, end);
    span.carried_rate = true;
  };

  for (size_t i = first; i < count; ++i) {
    const auto& period = periods[i];
    const auto begin = tariff_ms(period.starts_at);
    if (begin >= end_ms) break;
    fill_gap(begin);
    const auto end = std::min(tariff_ms(period.ends_at), end_ms);
    add(period.price, std::max(cursor, begin), end);
    cursor = end;
    previous = &period;
  }
  fill_gap(end_ms);
  return span;
}

// Instantaneous purchase price for control. Unlike tariff_span, this never
// averages back into an earlier booking window.
inline int32_t tariff_at(const TariffSchedule& schedule, uint32_t epoch) {
  size_t first = 0;
  for (size_t last = schedule.count; first < last;) {
    const size_t middle = first + (last - first) / 2U;
    if (schedule.periods[middle].ends_at <= epoch)
      first = middle + 1U;
    else
      last = middle;
  }
  return first < schedule.count && schedule.periods[first].starts_at <= epoch ? schedule.periods[first].price
                                                                              : NO_PRICE;
}

// A newly available tariff must cover a full sample before it can price
// consumption. Once settled, a millis() wrap must not close the window again.
struct TariffWarmup {
  uint32_t first_ready_ms{};
  bool settled{};

  bool ready(uint32_t now_ms) {
    settled |= now_ms - first_ready_ms >= MAX_SAMPLE_MS;
    return settled;
  }
};

class PriceWindow {
 public:
  void reset(uint32_t now, int32_t price) {
    this->last_ms_ = this->start_ms_ = now;
    this->price_ = price;
    changes_ = 0;
    mixed_rates_ = false;
    this->price_ms_ = 0;
    this->priced_ms_ = 0;
  }

  void change(uint32_t now, int32_t price) {
    if (price != this->price_) {
      this->advance_(now);
      previous_price_ = price_;
      change_ms_ = now;
      if (changes_ < 2) ++changes_;
      this->price_ = price;
    }
  }

  // A split inside the current fixed-price window normally needs only the
  // last setting change. For an ambiguous multi-edit window keep the day
  // booking, and explicitly omit both hourly amounts.
  bool suffix(uint32_t now, uint32_t duration, PriceSpan& out) const {
    out = {0, 0, duration};
    const uint32_t age = now - change_ms_;
    if (changes_ > 1 && duration > age) return false;
    const uint32_t recent = changes_ && age < duration ? age : duration;
    auto include = [&](int32_t price, uint32_t ms) {
      if (price >= -MAX_PRICE && price <= MAX_PRICE) {
        out.price_ms += static_cast<int64_t>(price) * ms;
        out.priced_ms += ms;
      }
    };
    include(price_, recent);
    include(previous_price_, duration - recent);
    return true;
  }

  PriceSpan take(uint32_t now) {
    this->advance_(now);
    const PriceSpan span{this->price_ms_, this->priced_ms_, now - this->start_ms_, mixed_rates_};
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
      if (duration != 0U) {
        if (this->priced_ms_ == 0U) first_priced_rate_ = price_;
        mixed_rates_ |= first_priced_rate_ != price_;
      }
      this->priced_ms_ += duration;
      this->price_ms_ += static_cast<int64_t>(this->price_) * duration;
    }
    this->last_ms_ = now;
  }

  int64_t price_ms_{};
  uint32_t priced_ms_{};
  int32_t price_{NO_PRICE};
  int32_t previous_price_{NO_PRICE};
  uint32_t change_ms_{};
  int32_t first_priced_rate_{};
  bool mixed_rates_{};
  uint8_t changes_{};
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

// Amounts stay in pico-euros while an hour is live. The slot stores signed
// milli-euros once per snapshot, with independent coverage for each carrier.
struct HourBooking {
  int64_t electricity{}, gas{};
  uint16_t flags{};

  void accumulate(const HourBooking& sample) {
    auto add = [this](int64_t& sum, int64_t delta, uint16_t gap) {
      if ((delta > 0 && sum > INT64_MAX - delta) || (delta < 0 && sum < INT64_MIN - delta))
        flags |= gap;
      else
        sum += delta;
    };
    add(electricity, sample.electricity, ELECTRICITY_GAP);
    add(gas, sample.gas, GAS_GAP);
    flags |= sample.flags;
  }
};

struct __attribute__((packed)) StoredHour {
  int32_t electricity{}, gas{};
  uint8_t flags{};

  static StoredHour pack(const HourBooking& hour) {
    StoredHour out{};
    out.flags = hour.flags;
    auto milli = [&out](int64_t pico, uint8_t seen, uint8_t gap) -> int32_t {
      constexpr int64_t scale = 1000000000;
      const auto rem = pico % scale;
      const auto value = pico / scale + (rem >= scale / 2) - (rem <= -scale / 2);
      if (value < INT32_MIN || value > INT32_MAX) {
        out.flags = (out.flags & ~seen) | gap;
        return 0;
      }
      return static_cast<int32_t>(value);
    };
    out.electricity = milli(hour.electricity, ELECTRICITY_SEEN, ELECTRICITY_GAP);
    out.gas = milli(hour.gas, GAS_SEEN, GAS_GAP);
    return out;
  }

  HourBooking unpack() const { return {electricity * 1000000000LL, gas * 1000000000LL, flags}; }
};

struct __attribute__((packed)) HourCostExtension {
  static constexpr uint32_t MAGIC = 0x3148434f;  // OCH1
  uint32_t magic{};
  StoredHour hours[24]{};
  uint32_t checksum{};

  uint32_t fingerprint(uint32_t parent_crc) const {
    uint32_t hash = parent_crc;
    const auto* bytes = reinterpret_cast<const uint8_t*>(this);
    for (size_t i = 0; i < offsetof(HourCostExtension, checksum); ++i) hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
  }
  void seal(uint32_t parent_crc) {
    magic = MAGIC;
    checksum = fingerprint(parent_crc);
  }
  bool valid(uint32_t parent_crc) const { return magic == MAGIC && checksum == fingerprint(parent_crc); }
};
static_assert(sizeof(HourCostExtension) == 224);

// Optional precision for the open hour. OCH1 and its milli-euro amounts
// remain readable independently, including when this tail is absent or torn.
struct __attribute__((packed)) OpenHourPrecision {
  static constexpr uint32_t TAG = 0x31504800;  // Version 1, low byte = hour.
  uint32_t tag{};
  int64_t electricity{}, gas{};
  uint32_t checksum{};

  uint32_t fingerprint(uint32_t parent_checksum) const {
    auto hash = parent_checksum;
    const auto* bytes = reinterpret_cast<const uint8_t*>(this);
    for (size_t i = 0; i < offsetof(OpenHourPrecision, checksum); ++i) hash = (hash ^ bytes[i]) * 16777619U;
    return hash;
  }
  void store(uint8_t hour, const HourBooking& booking, uint32_t parent_checksum) {
    tag = TAG | hour;
    electricity = booking.electricity;
    gas = booking.gas;
    checksum = fingerprint(parent_checksum);
  }
  bool matches(uint8_t hour, uint32_t parent_checksum) const {
    return tag == (TAG | hour) && checksum == fingerprint(parent_checksum);
  }
};
static_assert(sizeof(OpenHourPrecision) == 24);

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

  bool add(uint32_t quantity, const PriceSpan& price, Auxiliary source = Auxiliary::NONE,
           HourBooking* current = nullptr, HourBooking* previous = nullptr, const PriceSpan* suffix = nullptr) {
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
    const auto amount_for = [quantity, elapsed](int64_t integral) {
      return static_cast<int64_t>(quantity / elapsed) * integral +
             static_cast<int64_t>(quantity % elapsed) * integral / elapsed;
    };
    int64_t amount = 0;
    if (has_price) {
      amount = amount_for(price.price_ms);
      if ((amount > 0 && cost > INT64_MAX - amount) || (amount < 0 && cost < INT64_MIN - amount)) {
        this->flags |= gap;
        return false;
      }
      this->flags |= uses_gas ? GAS_SEEN : ELECTRICITY_SEEN;
      if ((price.priced_ms != elapsed || price.mixed_rates || price.carried_rate) && quantity != 0U) {
        this->flags |= SPLIT_ESTIMATE;
      }
    }
    auto book = [&](HourBooking* bucket, int64_t portion, uint32_t duration, uint32_t covered, bool split) {
      if (bucket == nullptr || duration == 0) return;
      HourBooking entry{};
      (uses_gas ? entry.gas : entry.electricity) = portion;
      if (covered) entry.flags |= uses_gas ? GAS_SEEN : ELECTRICITY_SEEN;
      if (covered < duration) entry.flags |= gap;
      if (uses_gas) entry.flags |= GAS_ESTIMATE;
      if (source == Auxiliary::ELECTRIC) entry.flags |= ELECTRIC_AUX_ESTIMATE;
      if (quantity && (split || price.mixed_rates || price.carried_rate || (covered && covered < duration)))
        entry.flags |= SPLIT_ESTIMATE;
      bucket->accumulate(entry);
    };
    if (suffix != nullptr && previous != nullptr) {
      // Apply each side's actual price-time integral to the measured quantity.
      // Carry the sub-pico rounding remainder into the earlier segment.
      const auto tail_amount = amount_for(suffix->price_ms);
      book(current, tail_amount, suffix->elapsed_ms, suffix->priced_ms, true);
      book(previous, amount - tail_amount, elapsed - suffix->elapsed_ms, price.priced_ms - suffix->priced_ms, true);
    } else {
      book(current, amount, elapsed, has_price ? price.priced_ms : 0, false);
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
  int32_t fixed_gas_rate() const { return gas_; }
  bool has_gas_boiler() const { return source_ == Auxiliary::GAS; }

  void configure(uint32_t now, int32_t electricity, int32_t gas, Auxiliary source) {
    this->electricity_ = electricity;
    this->gas_ = gas;
    this->electricity_window_.change(now, electricity);
    this->gas_window_.change(now, gas);
    this->source_changed_ |= this->source_ != source;
    this->source_ = source;
  }

  void electricity_quality(bool valid) { this->electricity_invalid_ |= !valid; }

  void auxiliary_quality(bool valid, float power_w = NAN) {
    if (valid) return;
    this->auxiliary_gap_ = true;
    // The daily boiler counter integrates the current (right-hand) power sample.
    // An unverified zero cannot invalidate heat added by other samples.
    this->auxiliary_invalid_ |= power_w != 0.0f;
  }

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
               const TariffSchedule* gas_schedule = nullptr, uint32_t local_day_ms = 0, HourBooking* booking = nullptr,
               HourBooking* previous = nullptr) {
    if (booking) *booking = {};
    if (previous) *previous = {};
    const uint32_t within_hour = local_day_ms % 3600000U;
    PriceSpan electric_tail{}, gas_tail{};
    const bool electric_tail_known = electricity_window_.suffix(now, within_hour, electric_tail);
    const bool gas_tail_known = gas_window_.suffix(now, within_hour, gas_tail);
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
      return tariff_span(forecast.periods, forecast.count, utc_ms, new_day ? local_day_ms : elapsed,
                         forecast.valid_from_ms, forecast.carry);
    };
    if (new_day && known_time && previous && local_day_ms < electric_price.elapsed_ms &&
        electric_price.elapsed_ms <= MAX_SAMPLE_MS && local_day_ms > 0U) {
      if (!electric_schedule) electric_price = electric_tail_known ? electric_tail : PriceSpan{0, 0, local_day_ms};
      if (!gas_schedule) gas_price = gas_tail_known ? gas_tail : PriceSpan{0, 0, local_day_ms};
    }
    if (electric_schedule != nullptr) electric_price = scheduled_price(*electric_schedule, electric_price.elapsed_ms);
    if (gas_schedule != nullptr) gas_price = scheduled_price(*gas_schedule, gas_price.elapsed_ms);
    if (new_day) {
      this->day = {};
      this->date = sample_date;
    }
    const auto gap = [&](uint16_t flags) {
      this->day.flags |= flags;
      if (booking) booking->flags |= flags;
    };
    const auto settle = [&](uint32_t quantity, const PriceSpan& price, Auxiliary source = Auxiliary::NONE) {
      const bool gas = source == Auxiliary::GAS;
      const auto missing_flag = gas ? GAS_GAP : ELECTRICITY_GAP;
      const bool split =
          previous && known_time && !new_day && within_hour < price.elapsed_ms && price.elapsed_ms <= MAX_SAMPLE_MS;
      PriceSpan tail = gas ? gas_tail : electric_tail;
      const auto* schedule = gas ? gas_schedule : electric_schedule;
      bool timed = known_time;
      if (split && schedule)
        tail = schedule_clock_valid ? tariff_span(schedule->periods, schedule->count, utc_ms, within_hour,
                                                  schedule->valid_from_ms, schedule->carry)
                                    : PriceSpan{0, 0, within_hour};
      else if (split)
        timed &= gas ? gas_tail_known : electric_tail_known;
      const bool auxiliary_gap = source != Auxiliary::NONE && this->auxiliary_gap_;
      if (auxiliary_gap) gap(missing_flag);
      if (!timed && booking) booking->flags |= missing_flag;
      if ((!timed || auxiliary_gap) && split) previous->flags |= missing_flag;
      if (!this->day.add(quantity, price, source, timed ? booking : nullptr, timed && split ? previous : nullptr,
                         split ? &tail : nullptr))
        gap(missing_flag);
    };
    const auto unpriced = PriceSpan{0, 0, electric_price.elapsed_ms == 0U ? 1U : electric_price.elapsed_ms};
    const auto prior_electric = this->prior_electricity_;
    const auto prior_heat = this->prior_heat_;
    if (new_day) {
      // The first counter after boot is known, but must never be retroactively
      // billed. Only the compressor input is identified for that earlier period.
      if (!this->electricity_invalid_ && electricity != UNKNOWN_QUANTITY) {
        settle(electricity, sampled && known_time ? electric_price : unpriced);
      } else if (electricity != 0U) {
        gap(ELECTRICITY_GAP);
      }
    } else if (this->electricity_invalid_ || electricity == UNKNOWN_QUANTITY || prior_electric == UNKNOWN_QUANTITY ||
               electricity < prior_electric) {
      gap(ELECTRICITY_GAP);
    } else {
      settle(electricity - prior_electric, known_time ? electric_price : unpriced);
    }

    if (this->source_ != Auxiliary::NONE) {
      const auto source_gap = this->source_ == Auxiliary::GAS ? GAS_GAP : ELECTRICITY_GAP;
      if (this->source_changed_ || this->auxiliary_invalid_ || heat == UNKNOWN_QUANTITY ||
          (!new_day && (prior_heat == UNKNOWN_QUANTITY || heat < prior_heat))) {
        gap(source_gap);
        if (this->source_changed_ && prior_heat != UNKNOWN_QUANTITY && heat > prior_heat) {
          gap(GAS_GAP | ELECTRICITY_GAP);
        }
      } else if (!new_day || sampled) {
        const auto start = new_day ? 0U : prior_heat;
        const auto source = this->source_;
        const auto to_billing_units = [source](uint32_t useful_heat) {
          return source == Auxiliary::GAS ? static_cast<uint32_t>(std::llround(useful_heat / GAS_HEAT_KWH_PER_M3))
                                          : useful_heat;
        };
        if (this->auxiliary_gap_ && heat == start) {
          gap(source_gap);
        } else {
          const auto span = source == Auxiliary::GAS ? gas_price : electric_price;
          settle(to_billing_units(heat) - to_billing_units(start), known_time ? span : unpriced, source);
        }
      } else if (heat != 0U) {
        gap(source_gap);
      }
    } else if (!new_day && heat != UNKNOWN_QUANTITY && prior_heat != UNKNOWN_QUANTITY && heat > prior_heat) {
      // Useful heat without an identified fuel cannot become gas or electricity.
      gap(GAS_GAP | ELECTRICITY_GAP);
    }
    this->prior_electricity_ = electricity;
    this->prior_heat_ = heat;
    this->epoch_ = epoch;
    this->source_changed_ = false;
    this->auxiliary_invalid_ = false;
    this->auxiliary_gap_ = false;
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
  bool auxiliary_gap_{};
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

inline uint32_t crc32_bytes(const uint8_t* bytes, size_t count) {
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0; i < count; ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8U; ++bit) {
      crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? 0xEDB88320U : 0U);
    }
  }
  return ~crc;
}

inline uint32_t checksum(const CostRecord& record) {
  return crc32_bytes(reinterpret_cast<const uint8_t*>(&record), offsetof(CostRecord, checksum));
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
