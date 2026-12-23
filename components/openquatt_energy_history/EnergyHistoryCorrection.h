#pragma once

#include <array>
#include <optional>

#include "EnergyHistoryCosts.h"

namespace esphome::openquatt_energy_history::correction {

enum class Carrier : uint8_t { ELECTRICITY, GAS };
constexpr size_t MAX_RULES = 16;
constexpr uint32_t MAX_DAYS = 366;

// Local YYYYMMDD keys, not timestamps: a 23- or 25-hour day is still one day.
// 2100-01-01 is only the exclusive end of the last supported archive day.
inline std::optional<uint32_t> day_number(uint32_t key) {
  const auto year = key / 10000U;
  const auto month = key / 100U % 100U;
  const auto day = key % 100U;
  if (key == 21000101U) return 29220U;
  if (year < 2020U || year > 2099U || month < 1U || month > 12U || day < 1U) return {};
  constexpr uint16_t before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};
  const bool leap = year % 4U == 0U;  // 2100 is outside the archive.
  if (day > static_cast<uint32_t>(before[month] - before[month - 1U]) + (leap && month == 2U)) return {};
  const auto years = year - 2020U;
  return years * 365U + (years + 3U) / 4U + before[month - 1U] + (leap && month > 2U) + day - 1U;
}

// These values are stored and sent over HTTP. The former trial IDs 0 and 3 stay unused.
enum class Method : uint8_t {
  FILL = 1,
  AVERAGE,
  DAILY = 4,
  NL,
  REPRICE_FIXED,
  REPRICE_AVERAGE,
  REPRICE_DAILY,
  REPRICE_NL
};

enum class DualBasis : uint8_t { NONE, HOURLY, HOURLY_OR_ESTIMATE };

struct Rule {
  uint32_t from{}, until{};  // [from, until), local dates
  int32_t rate{costs::NO_PRICE};
  Carrier carrier{Carrier::ELECTRICITY};
  bool from_contract{};
  Method method{};
  uint8_t off_start{}, off_end{};
  int32_t off_rate{};
  DualBasis basis{};

  bool dutch_dual() const { return method == Method::NL || method == Method::REPRICE_NL; }
  bool dual() const { return dutch_dual() || method == Method::DAILY || method == Method::REPRICE_DAILY; }
  bool reprice() const { return method >= Method::REPRICE_FIXED && method <= Method::REPRICE_NL; }

  bool operator==(const Rule& other) const {
    return from == other.from && until == other.until && rate == other.rate && carrier == other.carrier &&
           from_contract == other.from_contract && method == other.method && off_start == other.off_start &&
           off_end == other.off_end && off_rate == other.off_rate && basis == other.basis;
  }

  bool valid(uint32_t today) const {
    const auto first = day_number(from), last = day_number(until);
    if (basis > DualBasis::HOURLY_OR_ESTIMATE || dual() != (basis != DualBasis::NONE)) return false;
    if (method < Method::FILL || method > Method::REPRICE_NL || method == static_cast<Method>(3) ||
        ((method == Method::FILL || reprice()) && !from_contract))
      return false;
    if (dual()) {
      if (!from_contract || carrier != Carrier::ELECTRICITY || off_start >= 24 || off_end >= 24 ||
          off_start == off_end || off_rate < -costs::MAX_PRICE || off_rate > costs::MAX_PRICE)
        return false;
    } else if (off_start || off_end || off_rate)
      return false;
    return day_number(today) && first && last && *first < *last && *last - *first <= MAX_DAYS && until <= today &&
           (carrier == Carrier::ELECTRICITY || carrier == Carrier::GAS) && rate >= -costs::MAX_PRICE &&
           rate <= costs::MAX_PRICE;
  }
};

struct Candidate {
  uint32_t date{}, sequence{}, fingerprint{};
  // These must come from the physical archive slot. A newer slot with an
  // identifiable date/sequence but bad CRC remains a candidate, not usable data.
  bool valid_energy{}, partial{};
  uint32_t heatpump_wh{UINT32_MAX};
  const costs::CostRecord* companion{};
  bool cost_expected{};
  int32_t day_rate{costs::NO_PRICE};
  std::optional<int64_t> hourly_pico{};
};

struct Quantity {
  uint64_t units{};
  std::optional<int64_t> pico;
};

struct Day {
  std::optional<Quantity> measured, electric_aux_estimate, gas_estimate;
  std::optional<int64_t> original, corrected, difference;
  // Positive evidence of an incomplete correction; lack of a cost companion
  // leaves auxiliary coverage unknown, even when WP electricity is usable.
  bool coverage_gap{true}, corrected_overflow{}, estimated{};
  int32_t applied_rate{costs::NO_PRICE};
  uint64_t priced_units{}, unpriced_units{};
};

// Keep quantity evidence even if its signed cost cannot be represented.
inline Day project_day(const Rule& rule, uint32_t today, uint32_t date, const Candidate* candidates, size_t count) {
  Day out{};
  if (!rule.valid(today) || !day_number(date) || date < rule.from || date >= rule.until || (count && !candidates))
    return out;
  const Candidate* newest = nullptr;
  bool ambiguous = false;
  for (size_t i = 0; i < count; ++i) {
    const auto& candidate = candidates[i];
    if (candidate.date != date) continue;
    if (!newest || candidate.sequence > newest->sequence) {
      newest = &candidate;
      ambiguous = false;
    } else if (candidate.sequence == newest->sequence) {
      ambiguous = true;
    }
  }
  if (!newest || ambiguous || !newest->valid_energy || newest->partial) return out;
  const int32_t rate = rule.dual() ? newest->day_rate : rule.rate;
  const auto price = [rate, &out](uint64_t q) {
    if (rate == costs::NO_PRICE) return Quantity{q, {}};
    const auto magnitude = static_cast<uint32_t>(rate < 0 ? -rate : rate);
    if (magnitude && q > static_cast<uint64_t>(INT64_MAX) / magnitude) {
      out.corrected_overflow = true;
      return Quantity{q, {}};
    }
    return Quantity{q, static_cast<int64_t>(q) * rate};
  };
  const auto* c = newest->companion;
  if (c && !costs::valid(*c, newest->sequence, newest->fingerprint, date)) c = nullptr;
  // Het energiearchief rondt af op Wh. Het kostenspoor bewaart duizendsten van Wh.
  constexpr uint64_t half_wh = 500U;
  const bool gas = rule.carrier == Carrier::GAS;
  std::optional<uint64_t> measured, auxiliary;
  if (!gas) {
    if (newest->heatpump_wh != UINT32_MAX) measured = newest->heatpump_wh * 1000ULL;
    if (c) {
      const bool estimated = c->flags & costs::ELECTRIC_AUX_ESTIMATE;
      if (estimated && c->electric_aux != costs::UNKNOWN_QUANTITY) auxiliary = c->electric_aux;
      const auto quantity = measured.value_or(0) + auxiliary.value_or(0);
      const bool coherent = (estimated ? auxiliary.has_value() : c->electric_aux == 0U) &&
                            (!measured || c->unpriced_electricity <= quantity + half_wh) &&
                            ((c->flags & costs::ELECTRICITY_SEEN) || c->electricity_pico == 0);
      if (coherent && (c->flags & costs::ELECTRICITY_SEEN)) out.original = static_cast<int64_t>(c->electricity_pico);
      out.coverage_gap = !coherent || !measured || (c->flags & costs::ELECTRICITY_GAP);
    }
  } else if (c && (c->flags & costs::GAS_ESTIMATE) && c->gas != costs::UNKNOWN_QUANTITY && c->unpriced_gas <= c->gas &&
             ((c->flags & costs::GAS_SEEN) || c->gas_pico == 0)) {
    auxiliary = c->gas;
    if (c->flags & costs::GAS_SEEN) out.original = static_cast<int64_t>(c->gas_pico);
    out.coverage_gap = c->flags & costs::GAS_GAP;
  }
  const auto total = measured.value_or(0) + auxiliary.value_or(0);
  const uint64_t missing = c ? (gas ? c->unpriced_gas : c->unpriced_electricity) : total;
  const auto priced = total > missing && out.original ? total - missing : 0U;
  // Older energy days can contain measured electricity without a companion cost record.
  const bool energy_only = !c && !newest->companion && !newest->cost_expected && !gas;
  const bool rounded = !gas && missing <= total + half_wh && total <= missing + half_wh;
  const bool usable = (gas ? auxiliary.has_value() : measured.has_value()) &&
                      (energy_only || (c && !out.coverage_gap && (out.original || missing == total || rounded))) &&
                      (missing <= total || rounded) && total < costs::UNKNOWN_QUANTITY &&
                      missing < costs::UNKNOWN_QUANTITY;
  const auto original = out.original;
  out = {};
  if (!rule.reprice()) out.original = original;
  if (!usable) return out;
  const auto volume = rule.reprice() ? priced + missing : missing;
  // Adding a dual-rate charge to a partly billed day would require knowing
  // which hours were billed. Replacing prices uses the full verified volume.
  if (rule.dual() && !rule.reprice() && missing && (original || (missing != total && !rounded))) return out;
  const bool hourly = rule.dual() && newest->hourly_pico && volume == total && newest->heatpump_wh != UINT32_MAX &&
                      total == newest->heatpump_wh * 1000ULL;
  out.original = original;
  if ((volume || !rule.dual()) && rate == costs::NO_PRICE && !hourly) return out;
  out.coverage_gap = false;
  out.priced_units = priced;
  out.unpriced_units = missing;
  if (!volume) return out;
  const auto q = hourly ? Quantity{volume, newest->hourly_pico} : price(volume);
  out.corrected = q.pico;
  out.estimated =
      !hourly && (gas || rule.dual() || rule.method == Method::AVERAGE || rule.method == Method::REPRICE_AVERAGE ||
                  (c && (c->flags & (costs::ELECTRIC_AUX_ESTIMATE | costs::SPLIT_ESTIMATE))));
  if (hourly) {
    const auto n = static_cast<int64_t>(volume);
    const auto pico = *q.pico;
    out.applied_rate = static_cast<int32_t>((pico + (pico < 0 ? -n : n) / 2) / n);
  }
  if (gas)
    out.gas_estimate = q;
  else if (out.estimated)
    out.electric_aux_estimate = q;
  else
    out.measured = q;
  if (out.corrected && out.applied_rate == costs::NO_PRICE) out.applied_rate = rate;
  if (rule.reprice() && !missing && out.corrected && out.original) {
    const int64_t a = *out.corrected, b = *out.original;
    if (!(b > 0 && a < INT64_MIN + b) && !(b < 0 && a > INT64_MAX + b)) out.difference = a - b;
  }
  return out;
}

struct Sum {
  std::optional<int64_t> pico;
  uint32_t days{};
  bool overflow{};

  void add(std::optional<int64_t> value) {
    if (!value) return;
    ++days;
    if (overflow) return;
    const auto sum = pico.value_or(0), v = *value;
    if ((v > 0 && sum > INT64_MAX - v) || (v < 0 && sum < INT64_MIN - v)) {
      overflow = true;
      pico.reset();
    } else {
      pico = sum + v;
    }
  }
};

class Projection {
 public:
  Projection(const Rule& rule, uint32_t today) : rule_(rule), today_(today) {
    if (rule.valid(today)) expected_ = *day_number(rule.until) - *day_number(rule.from);
  }

  // Stream in increasing local-date order; absent days are not priced.
  bool add(uint32_t date, const Candidate* candidates, size_t count, Day& result) {
    if (!expected_ || date <= last_ || !day_number(date) || date < rule_.from || date >= rule_.until ||
        (count && !candidates))
      return false;
    last_ = date;
    result = project_day(rule_, today_, date, candidates, count);
    original.add(result.original);
    corrected.add(result.corrected);
    if (result.corrected) {
      (result.estimated ? estimated_charge : measured_charge).add(result.corrected);
      measured_units += result.measured ? result.measured->units : 0U;
      estimated_units += result.electric_aux_estimate ? result.electric_aux_estimate->units
                         : result.gas_estimate        ? result.gas_estimate->units
                                                      : 0U;
    }
    if (result.corrected_overflow) {
      ++corrected.days;
      corrected.overflow = true;
      corrected.pico.reset();
    }
    comparable_.add(result.difference);
    if (!result.coverage_gap) {
      ++covered_;
      priced_units += result.priced_units;
      unpriced_units += result.unpriced_units;
    }
    return true;
  }

  std::optional<int64_t> difference() const {
    if (!expected_ || comparable_.days != expected_ || original.overflow || corrected.overflow) return {};
    return comparable_.pico;
  }

  uint32_t expected() const { return expected_; }
  uint32_t covered() const { return covered_; }
  Sum original, corrected, measured_charge, estimated_charge;
  uint64_t measured_units{}, estimated_units{};
  uint64_t priced_units{}, unpriced_units{};

 private:
  Rule rule_;
  uint32_t today_{}, last_{}, expected_{}, covered_{};
  Sum comparable_;
};

}  // namespace esphome::openquatt_energy_history::correction
