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

enum class Method : uint8_t { LEGACY, FILL, AVERAGE, COMPARE, DAILY, NL, REPRICE_FIXED = 6, REPRICE_AVERAGE = 7 };

enum class DualBasis : uint8_t { LEGACY, HOURLY, HOURLY_OR_ESTIMATE };

struct Rule {
  uint32_t from{}, until{};  // [from, until), local dates
  int32_t rate{costs::NO_PRICE};
  Carrier carrier{Carrier::ELECTRICITY};
  bool from_contract{};
  Method method{};
  uint8_t off_start{}, off_end{};
  int32_t off_rate{};
  DualBasis basis{};

  bool dual() const { return method == Method::DAILY || method == Method::NL; }
  bool reprice() const { return method == Method::REPRICE_FIXED || method == Method::REPRICE_AVERAGE; }
  bool supplement() const { return method == Method::FILL || method == Method::AVERAGE || dual(); }

  bool operator==(const Rule& other) const {
    return from == other.from && until == other.until && rate == other.rate && carrier == other.carrier &&
           from_contract == other.from_contract && method == other.method && off_start == other.off_start &&
           off_end == other.off_end && off_rate == other.off_rate && basis == other.basis;
  }

  bool valid(uint32_t today) const {
    const auto first = day_number(from), last = day_number(until);
    if (basis > DualBasis::HOURLY_OR_ESTIMATE || (basis != DualBasis::LEGACY && !dual())) return false;
    if (method > Method::REPRICE_AVERAGE || (method == Method::COMPARE && from_contract) ||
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

// In-memory validation only. A future configuration writer must commit the
// validated snapshot atomically and protect preview/confirm with a revision.
class Rules {
 public:
  bool add(const Rule& rule, uint32_t today) { return this->change_(nullptr, rule, today); }

  bool replace(const Rule& expected, const Rule& rule, uint32_t today) { return this->change_(&expected, rule, today); }

  std::optional<Rule> find(Carrier carrier, uint32_t date) const {
    for (size_t i = 0; i < size_; ++i) {
      const auto& rule = rules_[i];
      if (rule.carrier == carrier && rule.from <= date && date < rule.until) return rule;
    }
    return {};
  }

  bool undo(const Rule& expected) {
    for (size_t i = 0; i < size_; ++i) {
      if (!(rules_[i] == expected)) continue;
      rules_[i] = rules_[--size_];
      return true;
    }
    return false;
  }

 private:
  bool change_(const Rule* expected, const Rule& rule, uint32_t today) {
    if (!rule.valid(today)) return false;
    size_t index = size_;
    for (size_t i = 0; i < size_; ++i) {
      const auto& existing = rules_[i];
      if (expected && existing == *expected) {
        index = i;
        continue;
      }
      if (!expected && existing == rule) return true;
      if (existing.carrier == rule.carrier && rule.from < existing.until && existing.from < rule.until) return false;
    }
    if (expected && index == size_) return false;
    if (index == size_) {
      if (size_ == MAX_RULES) return false;
      ++size_;
    }
    rules_[index] = rule;
    return true;
  }

  std::array<Rule, MAX_RULES> rules_{};
  size_t size_{};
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
  bool same_coverage = false;
  // Het energiearchief rondt af op Wh. Het kostenspoor bewaart de
  // hoeveelheid zonder prijs in duizendsten van Wh.
  constexpr uint64_t half_wh = 500U;
  const bool allow_rounding = rule.supplement() || rule.reprice();
  if (rule.carrier == Carrier::ELECTRICITY) {
    if (newest->heatpump_wh != UINT32_MAX) out.measured = price(newest->heatpump_wh * 1000ULL);
    if (c) {
      const bool estimated = c->flags & costs::ELECTRIC_AUX_ESTIMATE;
      if (estimated && c->electric_aux != costs::UNKNOWN_QUANTITY) out.electric_aux_estimate = price(c->electric_aux);
      const uint64_t quantity = (out.measured ? out.measured->units : 0U) +
                                (out.electric_aux_estimate ? out.electric_aux_estimate->units : 0U);
      const bool coherent = (estimated ? out.electric_aux_estimate.has_value() : c->electric_aux == 0U) &&
                            (!out.measured || c->unpriced_electricity <= quantity + (allow_rounding ? half_wh : 0U)) &&
                            ((c->flags & costs::ELECTRICITY_SEEN) || c->electricity_pico == 0);
      if (coherent && (c->flags & costs::ELECTRICITY_SEEN)) out.original = static_cast<int64_t>(c->electricity_pico);
      out.coverage_gap = !coherent || !out.measured || (c->flags & costs::ELECTRICITY_GAP);
      same_coverage =
          !out.coverage_gap && c->unpriced_electricity == 0U && out.measured->units < costs::UNKNOWN_QUANTITY;
    }
    if (out.measured || out.electric_aux_estimate)
      out.corrected = price((out.measured ? out.measured->units : 0U) +
                            (out.electric_aux_estimate ? out.electric_aux_estimate->units : 0U))
                          .pico;
  } else if (c && (c->flags & costs::GAS_ESTIMATE) && c->gas != costs::UNKNOWN_QUANTITY && c->unpriced_gas <= c->gas &&
             ((c->flags & costs::GAS_SEEN) || c->gas_pico == 0)) {
    out.gas_estimate = price(c->gas);
    out.corrected = out.gas_estimate->pico;
    if (c->flags & costs::GAS_SEEN) out.original = static_cast<int64_t>(c->gas_pico);
    out.coverage_gap = c->flags & costs::GAS_GAP;
    same_coverage = !out.coverage_gap && c->unpriced_gas == 0U;
  }
  const bool gas = rule.carrier == Carrier::GAS;
  const auto total = (out.measured ? out.measured->units : 0ULL) +
                     (out.electric_aux_estimate ? out.electric_aux_estimate->units : 0ULL) +
                     (out.gas_estimate ? out.gas_estimate->units : 0ULL);
  const uint64_t missing = c ? (gas ? c->unpriced_gas : c->unpriced_electricity) : total;
  // Bij volledig ongeprijsde stroom is het kostenspoor nauwkeuriger dan het afgeronde dagtotaal.
  const auto priced = total > missing && out.original ? total - missing : 0U;
  if (rule.method != Method::LEGACY) {
    const bool legacy_day = !c && !newest->companion && !newest->cost_expected && !gas;
    const bool rounded = !gas && allow_rounding && missing <= total + half_wh && total <= missing + half_wh;
    const bool usable = (gas ? out.gas_estimate.has_value() : out.measured.has_value()) &&
                        (legacy_day || (c && !out.coverage_gap && (out.original || missing == total || rounded))) &&
                        (missing <= total || rounded) && total < costs::UNKNOWN_QUANTITY &&
                        missing < costs::UNKNOWN_QUANTITY;
    const auto original = out.original;
    out = {};
    if (rule.supplement()) out.original = original;
    if (!usable) return out;
    const bool compare = rule.method == Method::COMPARE;
    // Aanvullen prijst het ontbrekende deel, vergelijken het geboekte deel en vervangen het hele volume.
    const auto volume = rule.reprice() ? priced + missing : compare ? priced : missing;
    // Geen tijdsverdeling voor een gedeeltelijke normaal/daldag.
    if (rule.dual() && missing && (original || (missing != total && !rounded))) return out;
    if (compare && (!original || !volume)) return out;
    const bool hourly = rule.dual() && rule.basis != DualBasis::LEGACY && newest->hourly_pico && volume == total &&
                        newest->heatpump_wh != UINT32_MAX && total == newest->heatpump_wh * 1000ULL;
    out.original = original;
    if ((volume || rule.basis == DualBasis::LEGACY) && rate == costs::NO_PRICE && !hourly) return out;
    out.coverage_gap = false;
    out.priced_units = priced;
    out.unpriced_units = missing;
    if (!volume) return out;
    auto q = price(volume);
    if (hourly) q.pico = newest->hourly_pico;
    out.corrected = q.pico;
    out.estimated =
        !hourly && (gas || rule.dual() || rule.method == Method::AVERAGE || rule.method == Method::REPRICE_AVERAGE ||
                    (c && (c->flags & (costs::ELECTRIC_AUX_ESTIMATE | costs::SPLIT_ESTIMATE))));
    if (hourly) {
      // The applied rate is the effective day rate for display. Keep the exact pico amount.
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
    same_coverage = compare || (rule.reprice() && !missing);
  } else if (!out.coverage_gap && total < costs::UNKNOWN_QUANTITY && (out.original || total == missing)) {
    out.priced_units = priced;
    out.unpriced_units = missing;
  }
  if (out.corrected && out.applied_rate == costs::NO_PRICE) out.applied_rate = rate;
  if (same_coverage && out.corrected && out.original) {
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
    if (rule_.method == Method::COMPARE && comparable_.days && comparable_.days == corrected.days &&
        comparable_.days == original.days && !original.overflow && !corrected.overflow)
      return comparable_.pico;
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
