#pragma once

#include "ContractTariffClock.h"
#include "EnergyHistoryCosts.h"
#include "FixedElectricityTariff.h"

namespace esphome::openquatt_energy_history::costs {

enum class ContractType : uint8_t { FIXED, ENERGYZERO, DUAL_DAILY, DUAL_NL };

struct FixedContract {
  uint32_t starts_at{};
  uint32_t ends_at{};  // 0 = open; a future successor bounds it without changing this field.
  int32_t price{NO_PRICE};
  uint8_t history_only{};
  ContractType type{};
  uint8_t off_start{}, off_end{};
  int32_t off_price{};

  static constexpr uint8_t SCHEDULED = 2U;
  bool scheduled() const { return history_only == SCHEDULED; }

  bool dual() const { return type == ContractType::DUAL_DAILY || type == ContractType::DUAL_NL; }

  FixedElectricityRates rates() const {
    const auto plan = !dual()                         ? FixedElectricityPlan::SINGLE
                      : type == ContractType::DUAL_NL ? FixedElectricityPlan::DUAL_NL
                                                      : FixedElectricityPlan::DUAL_DAILY;
    return {price, off_price, plan, off_start, off_end};
  }

  bool valid_rate() const {
    if (price < -MAX_PRICE || price > MAX_PRICE) return false;
    if (dual())
      return off_price >= -MAX_PRICE && off_price <= MAX_PRICE && off_start < 24 && off_end < 24 &&
             off_start != off_end;
    return !off_price && !off_start && !off_end &&
           (type == ContractType::FIXED || (type == ContractType::ENERGYZERO && price >= 0));
  }

  bool same_rate(const FixedContract& other) const {
    return type == other.type && price == other.price && off_price == other.off_price && off_start == other.off_start &&
           off_end == other.off_end;
  }

  // Een inkoopvergoeding of alleen een normaaltarief is geen vaste dagprijs.
  int32_t flat_rate() const { return type == ContractType::FIXED || (dual() && price == off_price) ? price : NO_PRICE; }
};

// Compile one carrier to the meter's existing UTC schedule. Caller owns the
// bounded buffer. Validate before writing so a rejected edit leaves it intact.
inline bool compile_fixed_contracts(const FixedContract* contracts, size_t count, TariffPeriod* periods,
                                    size_t capacity) {
  if (count > capacity || (count != 0 && (!contracts || !periods))) return false;
  for (size_t i = 0; i < count; ++i) {
    const auto& contract = contracts[i];
    if (contract.starts_at == 0 || contract.starts_at == UINT32_MAX || !contract.valid_rate() ||
        contract.history_only > FixedContract::SCHEDULED ||
        (contract.ends_at != 0 && (contract.ends_at <= contract.starts_at || contract.ends_at == UINT32_MAX)))
      return false;
    if (i > 0) {
      const auto& previous = contracts[i - 1];
      if (contract.starts_at <= previous.starts_at || (contract.starts_at < previous.ends_at && !contract.scheduled()))
        return false;
    }
  }
  for (size_t i = 0; i < count; ++i) {
    const auto& contract = contracts[i];
    const auto next = i + 1 < count ? contracts[i + 1].starts_at : UINT32_MAX;
    const auto end = contract.ends_at ? std::min(contract.ends_at, next) : next;
    periods[i] = {contract.starts_at, end, contract.flat_rate()};
  }
  return true;
}

// A future first contract does not replace the live setting prematurely.
// Once the schedule begins, a finite end with no successor is unpriced, not
// a return to the previous setting. The boundary is proposed to the caller
// to persist before making a new selection visible; it is not a last sample.
struct ContractSelection {
  const TariffSchedule* schedule{};
  uint32_t boundary{};
};

inline ContractSelection select_contract_schedule(const TariffSchedule& timeline, const TariffSchedule* legacy,
                                                  uint64_t utc_ms, ContractClockInterval clock,
                                                  uint32_t activation_floor = 0) {
  static constexpr TariffSchedule unpriced{};
  if (timeline.count == 0) return {activation_floor ? &unpriced : legacy, activation_floor};
  const auto epoch = utc_ms / 1000U;
  if (!clock.permits(activation_floor) || epoch >= UINT32_MAX) return {&unpriced, activation_floor};
  uint32_t boundary = 0;
  for (size_t i = 0; i < timeline.count; ++i) {
    const auto& period = timeline.periods[i];
    if (period.starts_at > epoch) break;
    boundary = period.starts_at;
    if (period.ends_at > epoch) break;
    boundary = period.ends_at;
  }
  if (boundary < activation_floor) return {&unpriced, activation_floor};
  return {boundary == 0 ? legacy : &timeline, boundary};
}

}  // namespace esphome::openquatt_energy_history::costs
