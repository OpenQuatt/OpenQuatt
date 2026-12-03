#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oq_heat_source_cost {

inline constexpr float kUsefulBoilerHeatKwhPerM3 = 8.79f;

inline float feasible_cop(float requested_w, float heat_w, float electrical_w) {
  if (!std::isfinite(requested_w) || requested_w <= 0.0f || !std::isfinite(heat_w) || heat_w <= 0.0f ||
      !std::isfinite(electrical_w) || electrical_w <= 0.0f ||
      std::fabs(heat_w - requested_w) > std::max(150.0f, 0.05f * requested_w))
    return NAN;
  return heat_w / electrical_w;
}

enum class Source : uint8_t { HEAT_PUMP, BOILER };
enum class Reason : uint8_t { NO_DATA, HOLD, WATCHING, RESIDENCE, PRICE };

struct Inputs {
  uint64_t now_ms;
  float electricity_eur_kwh;
  float gas_eur_m3;
  float expected_cop;
};

struct Config {
  float minimum_difference_eur_kwh{0.015f};
  float minimum_fraction{0.10f};
  uint64_t confirmation_ms{7 * 60 * 1000};
  uint64_t residence_ms{30 * 60 * 1000};
  uint64_t maximum_sample_gap_ms{15 * 1000};
};

inline Config timing_config(float confirmation_min, float residence_min) {
  const auto duration_ms = [](float minutes, uint64_t fallback) {
    return minutes >= 1.0f && minutes <= 120.0f ? static_cast<uint64_t>(minutes * 60000.0f) : fallback;
  };
  Config config;
  config.confirmation_ms = duration_ms(confirmation_min, config.confirmation_ms);
  config.residence_ms = duration_ms(residence_min, config.residence_ms);
  return config;
}

struct Decision {
  Source preferred{Source::HEAT_PUMP};
  Reason reason{Reason::HOLD};
  float heat_pump_eur_kwh{NAN};
  float boiler_eur_kwh{NAN};
  float break_even_cop{NAN};
};

// Price preference. A physical handover has its own lifecycle and must only
// call confirm_source after the new source is established.
class Selector {
 public:
  void suspend() {
    observed_ = false;
    watching_ = false;
  }

  void confirm_source(Source source, uint64_t now_ms) {
    if (source == incumbent_) return;
    incumbent_ = source;
    committed_at_ms_ = now_ms;
    has_commit_ = true;
    watching_ = false;
  }

  Decision evaluate(const Inputs& in, const Config& config = {}) {
    Decision out;
    out.preferred = incumbent_;
    const bool consecutive =
        observed_ && in.now_ms >= observed_at_ms_ && in.now_ms - observed_at_ms_ <= config.maximum_sample_gap_ms;
    if (!consecutive) watching_ = false;
    if (observed_ && in.now_ms < observed_at_ms_) {
      committed_at_ms_ = in.now_ms;
      has_commit_ = true;
    }
    observed_at_ms_ = in.now_ms;
    observed_ = true;
    const auto stop_watching = [&](Reason reason, Source preferred) {
      watching_ = false;
      out.reason = reason;
      out.preferred = preferred;
      return out;
    };
    if (!std::isfinite(in.electricity_eur_kwh) || !positive(in.gas_eur_m3) ||
        !std::isfinite(config.minimum_difference_eur_kwh) || config.minimum_difference_eur_kwh < 0 ||
        !std::isfinite(config.minimum_fraction) || config.minimum_fraction < 0) {
      return stop_watching(Reason::NO_DATA, Source::HEAT_PUMP);
    }
    out.boiler_eur_kwh = in.gas_eur_m3 / kUsefulBoilerHeatKwhPerM3;
    if (!positive(out.boiler_eur_kwh)) return stop_watching(Reason::NO_DATA, Source::HEAT_PUMP);
    if (in.electricity_eur_kwh > 0) out.break_even_cop = in.electricity_eur_kwh / out.boiler_eur_kwh;
    if (!positive(in.expected_cop)) return stop_watching(Reason::NO_DATA, Source::HEAT_PUMP);
    out.heat_pump_eur_kwh = in.electricity_eur_kwh / in.expected_cop;
    if (!std::isfinite(out.heat_pump_eur_kwh)) return stop_watching(Reason::NO_DATA, Source::HEAT_PUMP);

    const float incumbent_cost = incumbent_ == Source::HEAT_PUMP ? out.heat_pump_eur_kwh : out.boiler_eur_kwh;
    const float alternative_cost = incumbent_ == Source::HEAT_PUMP ? out.boiler_eur_kwh : out.heat_pump_eur_kwh;
    const float margin =
        std::max(config.minimum_difference_eur_kwh, std::fabs(incumbent_cost) * config.minimum_fraction);
    if (!(incumbent_cost - alternative_cost > margin)) return stop_watching(Reason::HOLD, incumbent_);
    if (!watching_) {
      watching_ = true;
      watching_since_ms_ = in.now_ms;
    }
    if (in.now_ms - watching_since_ms_ < config.confirmation_ms) {
      out.reason = Reason::WATCHING;
      return out;
    }
    if (has_commit_ && (in.now_ms < committed_at_ms_ || in.now_ms - committed_at_ms_ < config.residence_ms)) {
      out.reason = Reason::RESIDENCE;
      return out;
    }
    out.preferred = incumbent_ == Source::HEAT_PUMP ? Source::BOILER : Source::HEAT_PUMP;
    out.reason = Reason::PRICE;
    return out;
  }

 private:
  static bool positive(float value) { return std::isfinite(value) && value > 0; }

  Source incumbent_{Source::HEAT_PUMP};
  uint64_t committed_at_ms_{0};
  uint64_t observed_at_ms_{0};
  uint64_t watching_since_ms_{0};
  bool has_commit_{false};
  bool observed_{false};
  bool watching_{false};
};

struct AdvisoryInputs {
  uint64_t now_ms;
  bool enabled, boiler_available, power_house, fresh, heat_demand;
  float requested_w, boiler_capacity_w;
  float electricity_eur_kwh, gas_eur_m3, expected_cop;
  bool dynamic_electricity{false}, electricity_configured{true};
};

class Advisory {
 public:
  const char* update(const AdvisoryInputs& in, const Config& config = {}) {
    if (!in.enabled) return clear_("disabled");
    if (!in.boiler_available) return clear_("no_boiler");
    if (!in.power_house) return clear_("power_house_required");
    if (in.dynamic_electricity != dynamic_electricity_) {
      dynamic_electricity_ = in.dynamic_electricity;
      selector_.suspend();
    }
    if (!in.fresh) return suspend_("waiting_prediction");
    if (!in.heat_demand) return suspend_("idle");
    if (!in.electricity_configured || !(in.gas_eur_m3 > 0) ||
        (!in.dynamic_electricity && !(in.electricity_eur_kwh > 0)))
      return clear_("configure_tariffs");
    if (in.dynamic_electricity && !std::isfinite(in.electricity_eur_kwh)) return suspend_("waiting_tariff");
    if (!std::isfinite(in.expected_cop) || !std::isfinite(in.boiler_capacity_w) ||
        !(in.requested_w > 0 && in.requested_w <= in.boiler_capacity_w))
      return suspend_("waiting_prediction");

    // The timer holds the published recommendation. It cannot grant a heat request.
    const auto decision =
        selector_.evaluate({in.now_ms, in.electricity_eur_kwh, in.gas_eur_m3, in.expected_cop}, config);
    if (decision.reason == Reason::NO_DATA) return clear_("configure_tariffs");
    selector_.confirm_source(decision.preferred, in.now_ms);
    if (decision.preferred == Source::BOILER) return "boiler";
    if (decision.reason == Reason::WATCHING || decision.reason == Reason::RESIDENCE) return "checking";
    return "heat_pump";
  }

 private:
  const char* suspend_(const char* status) {
    selector_.suspend();
    return status;
  }

  const char* clear_(const char* status) {
    selector_ = {};
    return status;
  }

  Selector selector_;
  bool dynamic_electricity_{false};
};

// Separate from advice: this timer follows an actual source handover.
class AutomaticSelection {
 public:
  bool update(const AdvisoryInputs& in, bool allow_control, bool boiler_mode, bool boiler_output_active,
              uint64_t model_grace_ms, uint64_t stop_grace_ms, const Config& config = {}) {
    if (!allow_control || !in.enabled || !in.boiler_available || !in.power_house || !in.fresh || !in.heat_demand ||
        !in.electricity_configured || !std::isfinite(in.electricity_eur_kwh) ||
        (!in.dynamic_electricity && in.electricity_eur_kwh <= 0.0f) || !std::isfinite(in.gas_eur_m3) ||
        in.gas_eur_m3 <= 0.0f || !std::isfinite(in.boiler_capacity_w) ||
        !(in.requested_w > 0.0f && in.requested_w <= in.boiler_capacity_w)) {
      return withdraw_(in.now_ms, config.residence_ms);
    }
    if (in.now_ms < last_update_ms_) {
      *this = {};
    } else if ((last_update_ms_ && in.now_ms - last_update_ms_ > config.maximum_sample_gap_ms) ||
               in.dynamic_electricity != dynamic_electricity_) {
      withdraw_(in.now_ms, config.residence_ms);
    }
    last_update_ms_ = in.now_ms;
    dynamic_electricity_ = in.dynamic_electricity;

    if (requested_boiler_ && boiler_mode) {
      if (!boiler_mode_seen_) {
        boiler_mode_entered_ms_ = in.now_ms;
        last_handover_ms_ = in.now_ms;
      }
      boiler_mode_seen_ = true;
      if (boiler_output_active) {
        selector_.confirm_source(Source::BOILER, in.now_ms);
        established_ = true;
      }
      if (established_) last_handover_ms_ = in.now_ms;
    }
    const uint64_t handover_grace_ms = boiler_mode_seen_ ? model_grace_ms : stop_grace_ms;
    if (requested_boiler_ && in.now_ms - last_handover_ms_ >= handover_grace_ms) {
      // A blocked handover must restore heat pump control and give it a full
      // residence window before making another boiler request.
      return withdraw_(in.now_ms, config.residence_ms);
    }
    if (!requested_boiler_) {
      if (boiler_mode || in.now_ms < retry_after_ms_) return false;
      boiler_mode_seen_ = established_ = false;
      boiler_mode_entered_ms_ = 0;
      selector_.confirm_source(Source::HEAT_PUMP, in.now_ms);
    }

    if (!std::isfinite(in.expected_cop) || in.expected_cop <= 0.0f) {
      selector_.suspend();
      // A voluntary stop briefly removes the compressor as a model candidate.
      // Hold the selection through that gap while all other inputs stay valid.
      if (requested_boiler_ && in.now_ms - std::max(last_model_ms_, boiler_mode_entered_ms_) >= handover_grace_ms) {
        return withdraw_(in.now_ms, config.residence_ms);
      }
      return requested_boiler_;
    }
    last_model_ms_ = in.now_ms;
    const auto decision =
        selector_.evaluate({in.now_ms, in.electricity_eur_kwh, in.gas_eur_m3, in.expected_cop}, config);
    if (decision.reason == Reason::PRICE) {
      if (!requested_boiler_ && decision.preferred == Source::BOILER) last_handover_ms_ = in.now_ms;
      requested_boiler_ = decision.preferred == Source::BOILER;
    } else if (requested_boiler_ && decision.reason == Reason::HOLD && !established_ &&
               decision.preferred == Source::HEAT_PUMP) {
      return withdraw_(in.now_ms, config.residence_ms);
    }
    return requested_boiler_;
  }

 private:
  bool withdraw_(uint64_t now_ms, uint64_t residence_ms) {
    uint64_t retry_after = now_ms < last_update_ms_ ? 0 : retry_after_ms_;
    if (requested_boiler_ || established_) retry_after = std::max(retry_after, now_ms + residence_ms);
    *this = {};
    retry_after_ms_ = retry_after;
    last_update_ms_ = now_ms;
    return false;
  }

  Selector selector_;
  uint64_t last_update_ms_{0};
  uint64_t last_model_ms_{0};
  uint64_t last_handover_ms_{0};
  uint64_t boiler_mode_entered_ms_{0};
  uint64_t retry_after_ms_{0};
  bool requested_boiler_{false};
  bool boiler_mode_seen_{false};
  bool established_{false};
  bool dynamic_electricity_{false};
};

}  // namespace oq_heat_source_cost
