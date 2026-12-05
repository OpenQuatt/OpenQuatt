#pragma once

#include "oq_stooklijn_cost_logic.h"

#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
#include <cstdio>

#include "../boiler/oq_otb_telemetry.h"
#include "../control/oq_compressor_frequency_runtime.h"
#include "../control/oq_defrost_logic.h"
#include "../control/oq_heating_supply_target_logic.h"
#include "../control/oq_hp_candidate_logic.h"
#include "../control/oq_hp_operation.h"
#include "../control/oq_sensor_source_runtime.h"
#include "../service/tasks/oq_manual_hp_logic.h"
#include "../tariffs/oq_electricity_tariff_runtime.h"
#include "oq_stooklijn_cost_model.h"

namespace oq_stooklijn_cost {

inline Unit unit_for(const oq_frequency_runtime::Context& frequency, bool first, bool available) {
  Unit unit;
  unit.variant = frequency.performance_variant(first);
  unit.available = available && unit.variant != oq_odu::Variant::UNKNOWN;
  for (int level = 1; unit.available && level <= frequency.automatic_level_limit(first, 2); ++level) {
    if (frequency.frequency_allowed(first, 2, level))
      unit.hz[level - 1] = frequency.automatic_frequency_hz(first, 2, level);
  }
  return unit;
}

inline bool candidate_available(uint8_t hp, int applied_level) {
  const auto candidate = oq_hp_candidate::candidate_state(id(oq_incident_manager).get_outputs(hp), applied_level,
                                                          oq_hp_operation::allows(hp));
  return !candidate.link_suspect && oq_hp_candidate::may_serve_candidate(candidate);
}

inline void capture_outside(uint64_t now_ms, Measurements& m) {
  using R = oq_sources::LearningSourceRoute;
  const auto outside = oq_sensor_source::runtime().resolved_outside_temperature();
  m.outside_source = outside.configuration_generation;
  m.outside_c = outside.value;
  m.outside_stale = outside.provenance == oq_sources::LearningSourceProvenance::HELD;
  if (!outside.valid || outside.invalid_received || m.outside_stale || outside.route == R::NONE ||
      outside.route == R::OPEN_METEO_OUTSIDE)
    return;
  if (outside.route != R::OUTSIDE_AGGREGATE) {
    // The control resolver already checks the lifetime/validity of external input.
    m.outside_fresh = true;
    return;
  }
  using Local = oq_sources::LocalOutsideRoute;
  const auto& local = oq_sources::local_outside_selection;
  const auto& first = oq_sources::hp1.outside;
#if OQ_TOPOLOGY_DUO
  const auto& second = oq_sources::hp2.outside;
#else
  const oq_sources::RawFloatReceipt second{};
#endif
  const bool needs_first = local.route == Local::HP1 || local.route == Local::COMPOSITE;
  const bool needs_second = local.route == Local::HP2 || local.route == Local::COMPOSITE;
  m.outside_fresh = local.valid && (needs_first || needs_second) &&
                    (!needs_first || first.fresh(now_ms, outside_age_ms)) &&
                    (!needs_second || second.fresh(now_ms, outside_age_ms));
  m.outside_stale = (needs_first && first.received && first.valid && !first.fresh(now_ms, outside_age_ms)) ||
                    (needs_second && second.received && second.valid && !second.fresh(now_ms, outside_age_ms));
}

class Runtime {
 public:
  void update(char* text, size_t size, uint32_t strategy_age_ms, uint32_t boiler_age_ms, float cp) {
    uint32_t expires = 0;
    const auto result = evaluate_(strategy_age_ms, boiler_age_ms, cp, expires);
    if (expires > 0) {
      std::snprintf(text, size, "%s,%lu,%.6g,%.6g,%.5g", status_code(result.status),
                    static_cast<unsigned long>(expires), result.hp_eur_per_kwh_heat, result.boiler_eur_per_kwh_heat,
                    result.cop);
    } else {
      std::snprintf(text, size, "%s", status_code(result.status));
    }
  }

 private:
  Comparison evaluate_(uint32_t strategy_age_ms, uint32_t boiler_age_ms, float cp, uint32_t& expires) {
    if (!id(oq_electricity_tariffs_enabled).state) {
      had_dynamic_price_ = false;
      return reset_(Status::DISABLED);
    }
    if (id(oq_strategy_active_code) != 2 || id(oq_heat_mode_code) != 1 || !id(oq_enabled).state)
      return reset_(Status::IDLE);
    if (!id(oq_boiler_history_fuel).has_state() || id(oq_boiler_history_fuel).current_option() != "Gas")
      return reset_(Status::NO_BOILER);
    const auto electricity_source = id(oq_electricity_tariff_source).current_option();
    if ((electricity_source != "Manual" && electricity_source != "Dynamic NL") ||
        id(oq_gas_tariff_source).current_option() != "Manual") {
      had_dynamic_price_ = false;
      return reset_(Status::UNSUPPORTED_TARIFF);
    }
    const auto connection = id(oq_boiler_connection).current_option();
    const bool opentherm = connection == "OpenTherm";
    if (!id(oq_aux_heat_source_present).state || !id(oq_boiler_connection).has_state() ||
        (connection != "R1" && !opentherm) || id(oq_boiler_connection_mismatch_state) ||
        (opentherm && !id(oq_otb_link_available_state)))
      return reset_(Status::NO_BOILER);

    const uint64_t now_ms = oq_sources::monotonic_ms();
    const uint32_t now = millis();
    const auto boiler_status = oq_otb::telemetry_state.field_receipt(oq_otb::FIELD_STATUS);
    const int mode = id(oq_control_mode_code);
    const int regime = id(oq_strategy_phase_code);
    const auto& hp1 = oq_sources::hp1;
    const bool hp1_online = id(hp1_is_online);
    const auto protected_now = [&](const auto& hp, bool online) {
      return online && ((!hp.status_2108.fresh(now_ms, water_age_ms) && !hp.defrost.fresh(now_ms, water_age_ms)) ||
                        oq_defrost::duo_staging_observation(online, hp.status_2108, hp.defrost, now_ms).active);
    };
    const auto producing_now = [&](const auto& hp) {
      return hp.compressor_frequency.fresh(now_ms, water_age_ms) && hp.compressor_frequency.value > 0;
    };
    bool protection = protected_now(hp1, hp1_online) || id(hp1_prot_oil_return).state;
    const bool boiler_heating =
        opentherm ? boiler_status.valid && (boiler_status.value & 0x000AU) == 0x000AU : id(oq_boiler_transport_active);
    uint8_t heat_sources = (producing_now(hp1) ? 1U : 0U) | (boiler_heating ? 4U : 0U);
#if OQ_TOPOLOGY_DUO
    const auto& hp2 = oq_sources::hp2;
    const bool hp2_online = id(hp2_is_online);
    protection = protection || protected_now(hp2, hp2_online) || id(hp2_prot_oil_return).state;
    if (producing_now(hp2)) heat_sources |= 2U;
#endif
    if ((mode != 2 && mode != 3) || (regime != 1 && regime != 2) || !id(oq_strategy_heat_request_active) ||
        !heat_sources || id(oq_water_temp_hard_trip_active) || id(oq_lowflow_fault_active) ||
        id(oq_boiler_runtime_pause_state) || id(oq_runtime_polling_paused).state ||
        id(oq_cm_override).current_option() != "Auto" || oq_manual_hp::owns_control() || id(oq_commissioning_active) ||
        id(oq_commissioning_request_pending) || protection ||
        (opentherm && (!boiler_status.valid || boiler_status.received_ms > now_ms ||
                       now_ms - boiler_status.received_ms > boiler_age_ms || (boiler_status.value & 0x0004U))))
      return reset_(Status::IDLE);

    const uint32_t strategy_at = id(oq_strategy_output_updated_ms);
    if (id(oq_strategy_output_source_code) != 2 || !id(oq_strategy_output_valid) || !strategy_at)
      return reset_(Status::MISSING_COP);
    if (now - strategy_at > strategy_age_ms) return reset_(Status::STALE_COP);
    const float external_c =
        id(heating_supply_target_selected).has_state() ? id(heating_supply_target_selected).state : NAN;
    const float max_water_c = id(max_water_temp_limit_c).has_state() ? id(max_water_temp_limit_c).state : NAN;
    const auto effective = oq_heating_supply::select_effective_target(id(oq_supply_target_temp).state, external_c,
                                                                      std::isfinite(external_c), 20.0f,
                                                                      std::isfinite(max_water_c) ? max_water_c : 70.0f);
    const float strategy_target_c = id(oq_strategy_supply_target_temp);
    if (!std::isfinite(effective.supply_target_c) || !std::isfinite(strategy_target_c) ||
        std::abs(effective.supply_target_c - strategy_target_c) > 0.1f ||
        (effective.external && id(oq_heating_supply_target_selected_hold_active)))
      return reset_(Status::STALE_COP);

    const auto& sources = oq_sensor_source::runtime();
    Measurements m;
    bool controller_zero = false;
    m.inlet = hp1.water_in;
    m.inlet.value += id(hp1_water_in_temp_offset).state;
    m.supply = sources.system_supply_receipt();
    m.flow = sources.system_flow_receipt(now_ms, water_age_ms, controller_zero);
    m.target_c = effective.supply_target_c;
    m.supply_source = id(oq_water_supply_temp_current_source_fingerprint);
    m.flow_source = sources.resolved_flow_rate().configuration_generation;
    m.regime = static_cast<uint8_t>(regime);
    m.source_mode = static_cast<uint8_t>(mode * 8 + heat_sources);
    m.external_target = effective.external;
    capture_outside(now_ms, m);
    const auto load = load_.update(now_ms, m, cp);

    const auto clock = id(oq_time).now();
    const uint32_t epoch =
        clock.is_valid() && clock.timestamp > 0 && static_cast<uint64_t>(clock.timestamp) <= UINT32_MAX
            ? static_cast<uint32_t>(clock.timestamp)
            : 0U;
    const auto& tariff_source = id(oq_electricity_tariff_source);
    const bool dynamic = tariff_source.has_state() && tariff_source.current_option() == "Dynamic NL";
    tariffs::ResolvedPrice electricity;
    if (dynamic) {
      const auto& extras = id(oq_electricity_contract_extras);
      if (extras.has_state() && (extras.state == 0.0f || tariffs::has_contract_extras(extras.state))) {
        electricity = tariffs::runtime().current_price(epoch, extras.state);
        had_dynamic_price_ |= electricity.valid_at(epoch);
      } else {
        had_dynamic_price_ = false;
      }
    } else {
      had_dynamic_price_ = false;
      if (tariff_source.has_state() && tariff_source.current_option() == "Manual" &&
          id(oq_electricity_fixed_tariff).has_state())
        electricity = tariffs::resolve_fixed(id(oq_electricity_fixed_tariff).state);
    }
    const float gas = id(oq_gas_fixed_tariff).state;
    if (!id(oq_gas_fixed_tariff).has_state() || !valid_gas_price(gas)) return {Status::MISSING_GAS};
    const auto prices = price_status(electricity, epoch, had_dynamic_price_);
    if (prices != Status::READY) return {prices};
    if (load.status != Status::READY) return {load.status};
    if (!id(oq_boiler_rated_heat_power).has_state() || !(load.watts <= id(oq_boiler_rated_heat_power).state))
      return {Status::MISSING_COP};

    const auto frequency = oq_frequency_runtime::capture();
    const auto first = unit_for(frequency, true, hp1_online && candidate_available(1, id(hp1_last_applied_level)));
#if OQ_TOPOLOGY_DUO
    const auto second = unit_for(frequency, false, hp2_online && candidate_available(2, id(hp2_last_applied_level)));
#else
    const Unit second{};
#endif
    const auto model = model_at_load(first, second, m.outside_c, m.target_c, load.watts, m.flow.value, cp);
    constexpr double relative_cost_error = 0.10;
    const auto result = compare(load.watts, model.electric_w, model.alternate_electric_w, electricity,
                                gas / useful_boiler_heat_kwh_per_m3, relative_cost_error);
    if (!positive(result.cop) || epoch > UINT32_MAX - 12) return {Status::MISSING_COP};
    expires = dynamic ? std::min(electricity.valid_until, epoch + 12U) : epoch + 12U;
    return result;
  }

  Comparison reset_(Status status) {
    load_.reset();
    return {status};
  }

  StableLoad load_;
  bool had_dynamic_price_{false};
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_stooklijn_cost
#endif
