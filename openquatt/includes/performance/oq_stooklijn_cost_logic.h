#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "../sources/oq_raw_receipt.h"
#include "../tariffs/oq_electricity_tariff_schedule.h"
#include "oq_energy_logic.h"

namespace oq_stooklijn_cost {

namespace tariffs = oq_electricity_tariffs;
inline constexpr double useful_boiler_heat_kwh_per_m3 = 8.79;
inline constexpr uint64_t water_age_ms = 30000;
inline constexpr uint64_t outside_age_ms = 60000;
inline constexpr uint64_t observation_gap_ms = 8000;
inline constexpr uint64_t stable_load_ms = 60000;

enum class Status : uint8_t {
  READY,
  DISABLED,
  NO_BOILER,
  IDLE,
  UNSUPPORTED_TARIFF,
  MISSING_GAS,
  MISSING_PRICE,
  STALE_PRICE,
  UNBOUNDED_PRICE,
  MISSING_COP,
  STALE_COP,
  WAITING_STABLE,
  EQUAL,
  HEAT_PUMP,
  BOILER
};

inline const char* status_code(Status status) {
  switch (status) {
    case Status::READY:
      return "missing_cop";
    case Status::DISABLED:
      return "disabled";
    case Status::NO_BOILER:
      return "no_boiler";
    case Status::IDLE:
      return "idle";
    case Status::UNSUPPORTED_TARIFF:
      return "unsupported_tariff";
    case Status::MISSING_GAS:
      return "missing_gas";
    case Status::MISSING_PRICE:
      return "missing_price";
    case Status::STALE_PRICE:
      return "stale_price";
    case Status::UNBOUNDED_PRICE:
      return "unbounded_price";
    case Status::MISSING_COP:
      return "missing_cop";
    case Status::STALE_COP:
      return "stale_cop";
    case Status::WAITING_STABLE:
      return "waiting_stable";
    case Status::EQUAL:
      return "equal";
    case Status::HEAT_PUMP:
      return "heat_pump";
    case Status::BOILER:
      return "boiler";
  }
  return "missing_cop";
}

inline bool positive(double value) { return std::isfinite(value) && value > 0.0; }

inline bool valid_gas_price(double price) { return price > 0.0 && price <= 25.0; }

inline Status price_status(const tariffs::ResolvedPrice& price, uint32_t epoch, bool had_dynamic_price) {
  using Source = tariffs::PriceSource;
  const bool fixed = price.source == Source::FIXED_CONTRACT;
  const bool dynamic = price.source == Source::DYNAMIC_CONTRACT || price.source == Source::DYNAMIC_ESTIMATE;
  if (price.source == Source::UNAVAILABLE) return had_dynamic_price ? Status::STALE_PRICE : Status::MISSING_PRICE;
  if ((!fixed && !dynamic) || !std::isfinite(price.eur_kwh) ||
      (fixed && tariffs::resolve_fixed(price.eur_kwh).source == Source::UNAVAILABLE))
    return Status::MISSING_PRICE;
  if (!epoch || (dynamic && !price.valid_from) || !price.valid_at(epoch)) return Status::STALE_PRICE;
  const auto [low, high] = price.range;
  if (!std::isfinite(low) || !std::isfinite(high) || low > price.eur_kwh || high < price.eur_kwh)
    return Status::UNBOUNDED_PRICE;
  return Status::READY;
}

struct Band {
  double low;
  double high;
};

inline Band cost_band(Band prices, double fraction) {
  return {prices.low - std::abs(prices.low) * fraction, prices.high + std::abs(prices.high) * fraction};
}

struct Comparison {
  Status status{Status::MISSING_COP};
  double cop{NAN};
  double hp_eur_per_kwh_heat{NAN};
  double boiler_eur_per_kwh_heat{NAN};
  Band hp_range{NAN, NAN};
  Band boiler_range{NAN, NAN};
};

inline Comparison compare(double heat_w, double electric_w, double alternate_w, const tariffs::ResolvedPrice& price,
                          double boiler_heat_price, double relative_error) {
  if (!positive(heat_w) || !positive(electric_w) || !positive(boiler_heat_price) || !std::isfinite(price.eur_kwh) ||
      price.range.low_eur_kwh > price.eur_kwh || price.range.high_eur_kwh < price.eur_kwh ||
      !(relative_error > 0.0 && relative_error < 1.0))
    return {};
  const double cop = heat_w / electric_w;
  const auto price_band = [&](double power_w) {
    const double input_per_heat = power_w / heat_w;
    return cost_band({price.range.low_eur_kwh * input_per_heat, price.range.high_eur_kwh * input_per_heat},
                     relative_error);
  };
  auto hp = price_band(electric_w);
  if (positive(alternate_w)) {
    const auto alternate = price_band(alternate_w);
    hp = {std::min(hp.low, alternate.low), std::max(hp.high, alternate.high)};
  }
  const auto boiler = cost_band({boiler_heat_price, boiler_heat_price}, relative_error);
  if (!positive(cop) || !std::isfinite(hp.low) || !std::isfinite(hp.high) || !std::isfinite(boiler.high)) return {};
  const auto status = hp.high < boiler.low ? Status::HEAT_PUMP : boiler.high < hp.low ? Status::BOILER : Status::EQUAL;
  return {status, cop, price.eur_kwh / cop, boiler_heat_price, hp, boiler};
}

struct Measurements {
  oq_sources::RawFloatReceipt inlet, supply, flow;
  float target_c{NAN};
  float outside_c{NAN};
  uint32_t supply_source{0}, flow_source{0}, outside_source{0};
  uint8_t regime{0}, source_mode{0};
  bool external_target{false};
  bool outside_fresh{false};
  bool outside_stale{false};
};

struct Load {
  Status status{Status::MISSING_COP};
  float watts{NAN};
};

class StableLoad {
 public:
  void reset() { last_ms_ = 0; }

  Load update(uint64_t now_ms, const Measurements& m, float cp) {
    const std::array receipts{m.inlet, m.supply, m.flow};
    uint64_t earliest = now_ms, latest = 0;
    for (const auto& receipt : receipts) {
      if (!receipt.fresh(now_ms, water_age_ms))
        return unavailable_(receipt.received && receipt.valid ? Status::STALE_COP : Status::MISSING_COP);
      earliest = std::min(earliest, receipt.received_ms);
      latest = std::max(latest, receipt.received_ms);
    }
    if (!m.outside_fresh) return unavailable_(m.outside_stale ? Status::STALE_COP : Status::MISSING_COP);
    if (latest - earliest > 15000 || !std::isfinite(m.target_c) || !std::isfinite(m.outside_c) ||
        !(m.flow.value >= 300.0f && m.flow.value <= 3000.0f) ||
        !(m.inlet.value >= 5.0f && m.inlet.value < m.supply.value && m.supply.value <= 75.0f))
      return unavailable_(Status::MISSING_COP);
    if (std::abs(m.supply.value - m.target_c) > 2.0f) return unavailable_(Status::WAITING_STABLE);
    const float heat_w = oq_energy::hydronic_heat_power(m.inlet.value, m.supply.value, m.flow.value, cp);
    if (!positive(heat_w)) return unavailable_(Status::MISSING_COP);
    const Context context{m.supply_source, m.flow_source, m.outside_source, m.regime, m.source_mode, m.external_target};
    if (!last_ms_ || now_ms <= last_ms_ || now_ms - last_ms_ > observation_gap_ms || !(context == context_) ||
        std::abs(m.target_c - target_c_) > 0.25f || std::abs(m.supply.value - supply_c_) > 1.0f ||
        std::abs(m.outside_c - outside_c_) > 1.0f || std::abs(heat_w - heat_w_) > 0.15f * heat_w_) {
      since_ms_ = now_ms;
      context_ = context;
      target_c_ = m.target_c;
      supply_c_ = m.supply.value;
      outside_c_ = m.outside_c;
      heat_w_ = heat_w;
    }
    last_ms_ = now_ms;
    return now_ms - since_ms_ < stable_load_ms ? Load{Status::WAITING_STABLE} : Load{Status::READY, heat_w};
  }

 private:
  struct Context {
    uint32_t supply, flow, outside;
    uint8_t regime, source_mode;
    bool external_target;

    bool operator==(const Context& other) const {
      return supply == other.supply && flow == other.flow && outside == other.outside && regime == other.regime &&
             source_mode == other.source_mode && external_target == other.external_target;
    }
  } context_{};

  Load unavailable_(Status status) {
    reset();
    return {status};
  }

  uint64_t since_ms_{0}, last_ms_{0};
  float target_c_{NAN}, supply_c_{NAN}, outside_c_{NAN}, heat_w_{NAN};
};

}  // namespace oq_stooklijn_cost
