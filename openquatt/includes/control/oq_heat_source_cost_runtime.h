#pragma once

#include "../boiler/oq_boiler_logic.h"
#include "../service/tasks/oq_manual_hp_logic.h"
#include "../sources/oq_source_receipt_runtime.h"
#include "../tariffs/oq_electricity_tariff_runtime.h"
#include "../tariffs/oq_external_tariff_runtime.h"
#include "oq_heat_source_cost_tariff_adapter.h"

#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
#include "../boiler/oq_otb_telemetry.h"
#endif

namespace oq_heat_source_cost_runtime {

namespace cost = oq_heat_source_cost;
namespace tariffs = oq_electricity_tariffs;
namespace external = oq_external_tariffs;

struct Rates {
  cost::PurchasePrices prices;
  uint32_t epoch;
};

inline Rates rates() {
  const auto clock = id(oq_time).now();
  const uint32_t epoch = clock.is_valid() && clock.timestamp > 0 && static_cast<uint64_t>(clock.timestamp) <= UINT32_MAX
                             ? static_cast<uint32_t>(clock.timestamp)
                             : 0U;
  const auto source = id(oq_electricity_tariff_source).current_option();
  cost::AllInPrice<cost::ElectricityPriceRange> electricity;
  if (source == "Dynamic NL") {
    const float extras = id(oq_electricity_contract_extras).state;
    electricity = cost::electricity_price(tariffs::runtime().current_price(epoch, extras), extras);
  } else if (source == "Manual") {
    const float fixed = id(oq_electricity_fixed_tariff).state;
    electricity = cost::electricity_price(tariffs::resolve_fixed(fixed), fixed);
  } else {
    electricity = cost::external_price<cost::ElectricityPriceRange>(
        external::runtime().current(external::Commodity::ELECTRICITY), external::selected_source(source));
  }
  const auto gas_source = id(oq_gas_tariff_source).current_option();
  const auto gas = gas_source == "Manual" ? cost::fixed_gas_price(id(oq_gas_fixed_tariff).state)
                                          : cost::external_price<cost::GasPriceRange>(
                                                external::runtime().current(external::Commodity::GAS),
                                                external::selected_source(gas_source));
  return {{electricity, gas}, epoch};
}

inline bool power_house() {
  return id(oq_strategy_active_code) == 3 && id(oq_heat_mode_code) != 1 && id(oq_control_mode_code) != 5;
}

inline bool gas_boiler_selected() {
  return id(oq_boiler_history_fuel).has_state() && id(oq_boiler_history_fuel).current_option() == "Gas";
}

#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
inline bool all_heat_pumps_reachable() {
  const auto& manager = id(oq_incident_manager);
  const auto count = manager.configured_hp_count();
  for (uint8_t hp = 1; hp <= count; ++hp) {
    if (manager.get_outputs(hp).link_state != oq_incidents::LinkState::HEALTHY) return false;
  }
  return count != 0;
}
#endif

inline bool automatic_enabled() {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  const bool verified_opentherm = id(oq_boiler_connection).has_state() &&
                                  id(oq_boiler_connection).current_option() == "OpenTherm" &&
                                  !id(oq_boiler_connection_mismatch_state) && id(oq_otb_link_available_state);
  return id(oq_boiler_only_enabled).has_state() &&
         cost::automatic_ownership_allowed(id(oq_boiler_only_enabled).state, verified_opentherm, gas_boiler_selected(),
                                           all_heat_pumps_reachable()) &&
         id(oq_heat_source_optimization_enabled).state && id(oq_electricity_tariffs_enabled).state &&
         id(oq_enabled).state && id(oq_aux_heat_source_present).state && power_house() &&
         id(oq_cm_override).current_option() == "Auto" && !id(oq_runtime_polling_paused).state &&
         !id(oq_boiler_runtime_pause_state) && !id(oq_water_temp_hard_trip_active) && !id(oq_lowflow_fault_active) &&
         !oq_manual_hp::owns_control() && !id(oq_commissioning_active) && !id(oq_commissioning_request_pending);
#else
  return false;
#endif
}

inline bool demand_in_range() {
  const float requested_w = id(oq_strategy_requested_power_w);
  const float boiler_w = id(oq_boiler_rated_heat_power).state;
  return id(oq_strategy_heat_request_active) && cost::positive(requested_w) && cost::positive(boiler_w) &&
         requested_w <= boiler_w;
}

inline cost::BoilerFeedback boiler_feedback(uint32_t now_ms, uint64_t monotonic_ms, uint32_t status_timeout_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  const bool applied = id(oq_boiler_output_request) && id(oq_boiler_transport_active) && id(oq_boiler_only_active) &&
                       id(oq_boiler_command_source_code) == oq_boiler::COMMAND_SOURCE_BOILER_ONLY;
  const auto status = oq_otb::telemetry_state.field_receipt(oq_otb::FIELD_STATUS);
  const uint32_t output_age_ms = now_ms - id(oq_boiler_output_last_change_ms);
  const bool after_apply = status.valid && status.received_ms <= monotonic_ms &&
                           monotonic_ms - status.received_ms < output_age_ms &&
                           monotonic_ms - status.received_ms <= status_timeout_ms;
  return cost::opentherm_feedback(applied && id(oq_otb_ch_enable).state, after_apply, status.value);
#else
  (void)now_ms;
  (void)monotonic_ms;
  (void)status_timeout_ms;
  return cost::BoilerFeedback::NONE;
#endif
}

class Runtime {
 public:
  void publish_model(float cop) { model_cop_ = cop; }

  bool requested(uint32_t now_ms) {
    if (!selector_.has_request()) return false;
    const auto sample = rates();
    const bool eligible = automatic_enabled() && strategy_fresh_(now_ms) && demand_in_range() &&
                          sample.prices.usable_for_control(sample.epoch);
    return selector_.requested(oq_sources::monotonic_ms(), eligible, sample.prices.contract(), timing_().residence_ms);
  }

  void cancel() { selector_.cancel(oq_sources::monotonic_ms(), timing_().residence_ms); }

  const char* update(uint32_t strategy_loop_ms, uint32_t hp_min_off_ms, uint32_t hp_min_run_ms,
                     uint32_t boiler_min_off_ms, uint32_t status_timeout_ms, bool boiler_available,
                     bool shared_guards_clear, bool heat_pump_heating) {
    const uint32_t now_ms = millis();
    const auto monotonic_ms = oq_sources::monotonic_ms();
    strategy_max_age_ms_ = strategy_loop_ms + cost::kMaximumSampleGapMs;
    const auto sample = rates();
    const auto& electricity = sample.prices.electricity;
    const auto& gas = sample.prices.gas;
    const bool fresh = strategy_fresh_(now_ms);
    const bool heating_demand = demand_in_range();
    const float cop = fresh && heating_demand ? model_cop_ : NAN;
    const bool usable_prices = sample.prices.usable_for_control(sample.epoch);
    const auto control_preference =
        usable_prices ? cost::preference(electricity.range, gas.range, cop) : cost::Preference::NO_DATA;
    auto timing = timing_();
    timing.model_timeout_ms = hp_min_off_ms + 2ULL * strategy_loop_ms;
    timing.stop_timeout_ms = timing.model_timeout_ms + hp_min_run_ms;
    timing.start_timeout_ms = boiler_min_off_ms + 2ULL * strategy_loop_ms;
    selector_.update(
        {monotonic_ms,
         automatic_enabled() && boiler_available && shared_guards_clear && fresh && heating_demand && usable_prices,
         sample.prices.contract(), control_preference, heat_pump_heating, id(oq_boiler_only_active),
         boiler_feedback(now_ms, monotonic_ms, status_timeout_ms)},
        timing);

    if (!id(oq_electricity_tariffs_enabled).state) return "disabled";
    if (!power_house()) return "power_house_required";
    if (!boiler_available) return "no_boiler";
    if (!gas_boiler_selected()) return "gas_boiler_required";
    if (!fresh) return "waiting_prediction";
    if (!id(oq_strategy_heat_request_active)) return "idle";
    const bool gas_available = gas.available_at(sample.epoch);
    if (!gas_available || !cost::positive(gas.point)) {
      if (id(oq_gas_tariff_source).current_option() == "Manual") return "configure_gas";
      return gas_available ? "invalid_gas_tariff" : "waiting_gas_tariff";
    }
    if (!electricity.available_at(sample.epoch)) return "waiting_tariff";
    const bool estimated = electricity.estimated || gas.estimated;
    const bool advice_only = estimated && !usable_prices;
    const auto recommendation =
        advice_only ? cost::preference({electricity.point, electricity.point}, {gas.point, gas.point}, cop)
                    : control_preference;
    switch (recommendation) {
      case cost::Preference::BOILER:
        return advice_only ? "advice_boiler" : estimated ? "estimated_boiler" : "boiler";
      case cost::Preference::HEAT_PUMP:
        return advice_only ? "advice_heat_pump" : estimated ? "estimated_heat_pump" : "heat_pump";
      case cost::Preference::EQUAL:
        return advice_only ? "advice_equal" : estimated ? "estimated_equal" : "equal";
      case cost::Preference::NO_DATA:
        return "waiting_prediction";
    }
    return "waiting_prediction";
  }

 private:
  bool strategy_fresh_(uint32_t now_ms) const {
    const uint32_t updated_ms = id(oq_strategy_output_updated_ms);
    return power_house() && !id(oq_runtime_polling_paused).state && id(oq_strategy_output_source_code) == 3 &&
           updated_ms != 0 && now_ms - updated_ms <= strategy_max_age_ms_;
  }

  static cost::Timing timing_() {
    cost::Timing timing;
    timing.confirmation_ms =
        cost::duration_ms(id(oq_heat_source_advice_confirmation_min).state, timing.confirmation_ms);
    timing.residence_ms = cost::duration_ms(id(oq_heat_source_advice_residence_min).state, timing.residence_ms);
    return timing;
  }

  cost::AutomaticSelection selector_;
  uint32_t strategy_max_age_ms_{0};
  float model_cop_{NAN};
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_heat_source_cost_runtime
