#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oq_heat_source_cost {

inline constexpr float kUsefulBoilerHeatKwhPerM3 = 8.79f;
inline constexpr uint64_t kMaximumSampleGapMs = 15000;

inline bool positive(float value) { return std::isfinite(value) && value > 0.0f; }

inline bool comparison_mode_allowed(int mode, bool boiler_only_requested, bool boiler_only_active,
                                    bool manual_boiler_selected) {
  return mode == 2 || mode == 3 ||
         (!manual_boiler_selected && ((mode == 1 && boiler_only_requested) || (mode == 4 && boiler_only_active)));
}

inline float feasible_cop(float requested_w, float heat_w, float electrical_w) {
  if (!positive(requested_w) || !positive(heat_w) || !positive(electrical_w) ||
      std::fabs(heat_w - requested_w) > std::max(150.0f, 0.05f * requested_w))
    return NAN;
  return heat_w / electrical_w;
}

enum class Preference : uint8_t { NO_DATA, EQUAL, HEAT_PUMP, BOILER };

struct ElectricityPriceRange {
  float low_eur_kwh{NAN};
  float high_eur_kwh{NAN};
};

struct GasPriceRange {
  float low_eur_m3{NAN};
  float high_eur_m3{NAN};
};

inline bool valid_price_range(ElectricityPriceRange range) {
  return std::isfinite(range.low_eur_kwh) && std::isfinite(range.high_eur_kwh) &&
         range.low_eur_kwh <= range.high_eur_kwh;
}

inline bool valid_price_range(GasPriceRange range) {
  return positive(range.low_eur_m3) && std::isfinite(range.high_eur_m3) && range.low_eur_m3 <= range.high_eur_m3;
}

inline Preference preference(ElectricityPriceRange electricity, GasPriceRange gas, float cop) {
  if (!valid_price_range(electricity) || !valid_price_range(gas) || !positive(cop)) return Preference::NO_DATA;
  const float heat_pump_low = electricity.low_eur_kwh / cop;
  const float heat_pump_high = electricity.high_eur_kwh / cop;
  const float boiler_low = gas.low_eur_m3 / kUsefulBoilerHeatKwhPerM3;
  const float boiler_high = gas.high_eur_m3 / kUsefulBoilerHeatKwhPerM3;
  if (!std::isfinite(heat_pump_low) || !std::isfinite(heat_pump_high)) return Preference::NO_DATA;
  const auto clearly_cheaper = [](float alternative, float current) {
    return current - alternative > std::max(0.015f, 0.10f * std::fabs(current));
  };
  if (clearly_cheaper(boiler_high, heat_pump_low)) return Preference::BOILER;
  if (clearly_cheaper(heat_pump_high, boiler_low)) return Preference::HEAT_PUMP;
  return Preference::EQUAL;
}

struct Timing {
  uint64_t confirmation_ms{7 * 60000};
  uint64_t residence_ms{30 * 60000};
  uint64_t stop_timeout_ms{0};
  uint64_t start_timeout_ms{0};
  uint64_t model_timeout_ms{0};
};

inline uint64_t duration_ms(float minutes, uint64_t fallback) {
  return minutes >= 1.0f && minutes <= 120.0f ? static_cast<uint64_t>(minutes * 60000.0f) : fallback;
}

// The tariff owner supplies validated all-in import prices (including taxes and VAT),
// their interval and uncertainty. Identity is stable across fresh quotes from the same settings.
struct PriceIdentity {
  uint8_t source{0};
  float setting{0.0f};

  bool operator==(const PriceIdentity& other) const { return source == other.source && setting == other.setting; }
};

struct Contract {
  PriceIdentity electricity;
  PriceIdentity gas;

  bool operator==(const Contract& other) const { return electricity == other.electricity && gas == other.gas; }
};

enum class PriceValidity : uint8_t { UNAVAILABLE, FIXED_SETTING, SOURCE_INTERVAL };

template <typename Range>
struct AllInPrice {
  PriceIdentity identity;
  float point{NAN};
  Range range;
  PriceValidity validity{PriceValidity::UNAVAILABLE};
  uint32_t from{0}, until{0};
  bool estimated{false};

  bool available_at(uint32_t epoch) const {
    return identity.source != 0 && std::isfinite(identity.setting) && std::isfinite(point) &&
           (validity == PriceValidity::FIXED_SETTING ||
            (validity == PriceValidity::SOURCE_INTERVAL && from != 0 && from <= epoch && epoch < until));
  }
};

struct PurchasePrices {
  AllInPrice<ElectricityPriceRange> electricity;
  AllInPrice<GasPriceRange> gas;

  Contract contract() const { return {electricity.identity, gas.identity}; }

  bool usable_for_control(uint32_t epoch) const {
    return electricity.available_at(epoch) && gas.available_at(epoch) && valid_price_range(electricity.range) &&
           valid_price_range(gas.range) && electricity.range.low_eur_kwh <= electricity.point &&
           electricity.point <= electricity.range.high_eur_kwh && gas.range.low_eur_m3 <= gas.point &&
           gas.point <= gas.range.high_eur_m3;
  }
};

inline bool automatic_ownership_allowed(bool manual, bool verified_opentherm, bool gas_boiler,
                                        bool all_heat_pumps_reachable) {
  return !manual && verified_opentherm && gas_boiler && all_heat_pumps_reachable;
}

enum class BoilerFeedback : uint8_t { NONE, CV_FLAME };

// Status bits describe CH, DHW and flame separately. An enabled master output
// or a flame for tap water is insufficient to confirm space heating.
inline BoilerFeedback opentherm_feedback(bool applied, bool status_after_apply, uint16_t status) {
  constexpr uint16_t kChActive = 0x0002;
  constexpr uint16_t kDhwActive = 0x0004;
  constexpr uint16_t kFlameOn = 0x0008;
  return applied && status_after_apply && (status & (kChActive | kDhwActive | kFlameOn)) == (kChActive | kFlameOn)
             ? BoilerFeedback::CV_FLAME
             : BoilerFeedback::NONE;
}

struct Sample {
  uint64_t now_ms;
  bool eligible;  // Opt-in, fresh trusted tariffs, current demand and operating guards.
  Contract contract;
  Preference preference;
  bool heat_pump_heating;
  bool boiler_only_active;  // The shared handover has accepted the stop of all configured heat pumps.
  BoilerFeedback boiler_feedback;
};

enum class Phase : uint8_t { NORMAL, WAITING_FOR_STOP, WAITING_FOR_HEAT, BOILER };

class AutomaticSelection {
 public:
  void cancel(uint64_t now_ms, uint64_t residence_ms) {
    if (phase_ != Phase::NORMAL) {
      retry_after_ms_ = now_ms + residence_ms;
      waiting_for_heat_pump_ = true;
    }
    phase_ = Phase::NORMAL;
    confirming_ = false;
  }

  bool has_request() const { return phase_ != Phase::NORMAL; }

  bool requested(uint64_t now_ms, bool eligible, Contract contract, uint64_t residence_ms) {
    if (!has_request()) return false;
    if (!eligible || now_ms < last_sample_ms_ || now_ms - last_sample_ms_ > kMaximumSampleGapMs ||
        handover_contract_changed_(contract))
      cancel(now_ms, residence_ms);
    return has_request();
  }

  bool update(const Sample& in, const Timing& timing) {
    if (observed_ && in.now_ms < last_sample_ms_) {
      *this = {};
    } else if (observed_ && in.now_ms - last_sample_ms_ > kMaximumSampleGapMs) {
      cancel(in.now_ms, timing.residence_ms);
    }
    observed_ = true;
    last_sample_ms_ = in.now_ms;

    if (!in.eligible || handover_contract_changed_(in.contract)) return withdraw_(in.now_ms, timing);
    if (!(contract_ == in.contract) || confirmation_ms_ != timing.confirmation_ms ||
        residence_ms_ != timing.residence_ms)
      confirming_ = false;
    contract_ = in.contract;
    confirmation_ms_ = timing.confirmation_ms;
    residence_ms_ = timing.residence_ms;
    if (in.preference != Preference::NO_DATA) last_model_ms_ = in.now_ms;
    if (phase_ != Phase::NORMAL && in.preference == Preference::NO_DATA &&
        in.now_ms - last_model_ms_ >= timing.model_timeout_ms)
      return withdraw_(in.now_ms, timing);

    switch (phase_) {
      case Phase::NORMAL:
        if (in.boiler_only_active || !in.heat_pump_heating) {
          confirming_ = false;
          return false;
        }
        if (waiting_for_heat_pump_) {
          waiting_for_heat_pump_ = false;
          retry_after_ms_ = in.now_ms + timing.residence_ms;
        }
        if (!confirmed_(in.now_ms, in.preference == Preference::BOILER, timing.confirmation_ms) ||
            in.now_ms < retry_after_ms_)
          return false;
        enter_(Phase::WAITING_FOR_STOP, in.now_ms);
        break;

      case Phase::WAITING_FOR_STOP:
        if (in.now_ms - phase_since_ms_ >= timing.stop_timeout_ms) return withdraw_(in.now_ms, timing);
        if (!in.boiler_only_active) {
          if (price_reversal_(in.preference)) return withdraw_(in.now_ms, timing);
          break;
        }
        enter_(Phase::WAITING_FOR_HEAT, in.now_ms);
        [[fallthrough]];

      case Phase::WAITING_FOR_HEAT:
        if (!in.boiler_only_active || in.now_ms - phase_since_ms_ >= timing.start_timeout_ms)
          return withdraw_(in.now_ms, timing);
        // A fresh flame starts residence even when the economic preference changes in this sample.
        if (in.boiler_feedback == BoilerFeedback::CV_FLAME)
          enter_(Phase::BOILER, in.now_ms);
        else if (price_reversal_(in.preference))
          return withdraw_(in.now_ms, timing);
        break;

      case Phase::BOILER:
        if (!in.boiler_only_active) return withdraw_(in.now_ms, timing);
        if (confirmed_(in.now_ms, in.preference == Preference::HEAT_PUMP, timing.confirmation_ms) &&
            in.now_ms - phase_since_ms_ >= timing.residence_ms)
          return withdraw_(in.now_ms, timing);
        break;
    }
    return true;
  }

  Phase phase() const { return phase_; }

 private:
  bool handover_contract_changed_(const Contract& contract) const {
    return (phase_ == Phase::WAITING_FOR_STOP || phase_ == Phase::WAITING_FOR_HEAT) && !(contract_ == contract);
  }

  static bool price_reversal_(Preference price) { return price == Preference::HEAT_PUMP || price == Preference::EQUAL; }

  bool withdraw_(uint64_t now_ms, const Timing& timing) {
    cancel(now_ms, timing.residence_ms);
    return false;
  }

  bool confirmed_(uint64_t now_ms, bool advantageous, uint64_t confirmation_ms) {
    if (advantageous && !confirming_) confirming_since_ms_ = now_ms;
    confirming_ = advantageous;
    return confirming_ && now_ms - confirming_since_ms_ >= confirmation_ms;
  }

  void enter_(Phase phase, uint64_t now_ms) {
    phase_ = phase;
    phase_since_ms_ = now_ms;
    confirming_ = false;
  }

  Contract contract_{};
  Phase phase_{Phase::NORMAL};
  uint64_t confirmation_ms_{0};
  uint64_t residence_ms_{0};
  uint64_t phase_since_ms_{0};
  uint64_t last_model_ms_{0};
  uint64_t last_sample_ms_{0};
  uint64_t confirming_since_ms_{0};
  uint64_t retry_after_ms_{0};
  bool observed_{false};
  bool confirming_{false};
  bool waiting_for_heat_pump_{false};
};

}  // namespace oq_heat_source_cost
