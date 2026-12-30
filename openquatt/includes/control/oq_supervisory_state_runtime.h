#pragma once

#include "oq_hp_operation.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "../boiler/oq_boiler_logic.h"
#include "../boiler/oq_otb_telemetry.h"
#include "../performance/hp_perf_frequency.h"
#include "../performance/oq_energy_logic.h"
#include "../service/oq_service_logic.h"
#include "../service/tasks/oq_manual_hp_logic.h"
#include "../sources/oq_source_receipt_runtime.h"
#include "oq_boiler_defrost_assist_logic.h"
#include "oq_boiler_dispatch_logic.h"
#include "oq_boiler_only_runtime.h"
#include "oq_cold_start_probe.h"
#include "oq_compressor_frequency_runtime.h"
#include "oq_control_mode_log_logic.h"
#include "oq_defrost_logic.h"
#include "esphome/components/openquatt_energy_history/EconomicHeat.h"
#include "oq_hp_candidate_logic.h"
#include "oq_hp_supervisory_logic.h"
#include "oq_heating_curve_runtime.h"
#include "oq_heating_support_logic.h"
#include "oq_power_house_runtime.h"
#include "oq_sensor_source_runtime.h"
#include "oq_supervisory_power_limiter_runtime.h"
#include "oq_supervisory_safety_runtime.h"
#include "oq_supervisory_state_logic.h"
#include "oq_thermal_request_logic.h"
#if defined(OQ_TOPOLOGY_DUO)
namespace oq_supervisory_state_runtime {

struct TickConfig {
  uint32_t loop_s;
  float duo_current_limit_v1_a;
  float duo_current_limit_v2_a;
  float duo_current_limit_v2_max_a;
  float electrical_current_limit_min_a;
  float mains_voltage_v;
  uint32_t power_peak_trip_s;
  uint32_t power_soft_trip_s;
  uint32_t power_recover_s;
  uint32_t power_measurement_stale_s;
  int power_cap_nan_f;
  int power_cap_max_f;
  uint32_t cm_prepost_s;
  float cm_min_flow_lph;
  float low_load_fallback_off_w;
  float low_load_fallback_on_w;
  uint32_t low_load_dyn_cache_max_s;
  uint32_t ph_start_confirm_s;
  uint32_t hp_min_off_s;
  int hp_min_runtime_floor_s;
  uint32_t cm2_idle_exit_s;
  uint32_t cm2_min_run_s;
  uint32_t cm_flow_fault_s;
  uint32_t cm_flow_recover_s;
  float cm_frost_on_c;
  float cm_frost_off_c;
  uint32_t cm_frost_nan_grace_s;
  float hp_cold_start_min_c;
  float hp_cold_start_assist_release_c;
  uint32_t cm_override_max_s;
  bool otb_supported;
  uint32_t boiler_transport_settle_s;
  uint32_t boiler_inlet_timeout_s;
  float cm3_curve_on_delta_c;
  float cm3_curve_off_delta_c;
  uint32_t cm3_promote_s;
  uint32_t cm3_demote_s;
  uint32_t cm3_min_run_s;
  uint32_t cm0_sticky_wait_s;
  uint32_t cm0_sticky_run_s;
  float cm0_pump_stop_ipwm;
  float sticky_pwm;
  uint32_t boiler_defrost_assist_max_s;
  float boiler_defrost_assist_margin_c;
  uint32_t boiler_defrost_assist_confirm_s;
  uint32_t boiler_defrost_assist_min_run_s;
  uint32_t boiler_defrost_assist_rearm_s;
  uint32_t boiler_defrost_assist_release_s;
  uint32_t boiler_defrost_assist_reference_settle_s;
  uint32_t boiler_defrost_assist_ignition_wait_s;
  float boiler_defrost_assist_raise_step_c;
  uint32_t boiler_defrost_assist_raise_interval_s;
  uint32_t boiler_defrost_assist_flame_loss_confirm_s;
  float boiler_defrost_assist_raise_max_c;
  uint32_t otb_field_timeout_s;
  float flow_mismatch_threshold_lph;
};

class Runtime {
 public:
  uint8_t heating_gate_reason() const { return this->heating_gate_reason_; }
  bool compressor_postflow_active() const { return this->compressor_postflow_active_; }
  uint8_t power_house_low_load_hold_hp() const { return this->power_house_low_load_hold_hp_; }
  // The heat pump(s) may heat for external heating support only: the house request itself
  // has not passed the low-load gate.
  bool external_support_only() const { return this->external_support_only_; }
  // The house's own heat request has passed the low-load gate.
  bool house_heating_request() const { return this->house_heating_request_; }
  void tick(const TickConfig& tick) {
    const uint32_t now_ms = (uint32_t)millis();

    const auto override = oq_supervisory_state::control_mode_override(id(oq_cm_override).active_index().value_or(0),
                                                                      tick.cm_override_max_s);
    const bool override_expired = override.expired(now_ms, id(oq_override_since_ms));
    const bool override_active = override.mode != 0 && !override_expired;
    if (override_expired) {
      ESP_LOGI("supervisory", "%s expired after %u s; returning to Auto.", id(oq_cm_override).current_option().c_str(),
               (unsigned int) override.duration_s);
      auto call = id(oq_cm_override).make_call();
      call.set_option("Auto");
      call.perform();
    }

    auto now_time = id(oq_time).now();
    const bool time_valid = now_time.is_valid();
    const auto openquatt_resume_at = id(oq_openquatt_resume_at).state_as_esptime();
    const bool openquatt_resume_scheduled = openquatt_resume_at.year >= 2024 &&
                                            openquatt_resume_at.fields_in_range(false, false) &&
                                            openquatt_resume_at.timestamp != -1;

    if (!id(oq_enabled).state && time_valid && openquatt_resume_scheduled && now_time >= openquatt_resume_at) {
      id(oq_enabled).turn_on();
    }
    oq_supervisory_power_runtime::runtime().tick(
        {now_ms, tick.loop_s, tick.duo_current_limit_v1_a, tick.duo_current_limit_v2_a, tick.duo_current_limit_v2_max_a,
         tick.electrical_current_limit_min_a, tick.mains_voltage_v, tick.power_peak_trip_s, tick.power_soft_trip_s,
         tick.power_recover_s, tick.power_measurement_stale_s, tick.power_cap_nan_f, tick.power_cap_max_f});

    const uint32_t prepost_ms = (uint32_t)(tick.cm_prepost_s * 1000UL);
    const float min_flow_lph = tick.cm_min_flow_lph;
    auto set_select_option = [&](auto& sel, const char* opt) {
      if (!sel.has_state() || sel.current_option() != opt) {
        auto c = sel.make_call();
        c.set_option(opt);
        c.perform();
      }
    };

    auto set_number_value = [&](auto& num, float value, float tol) {
      const float cur = num.state;
      if (isnan(cur) || fabsf(cur - value) > tol) {
        auto c = num.make_call();
        c.set_value(value);
        c.perform();
      }
    };
    auto publish_binary_if_changed = [](auto& bs, bool value) {
      if (!bs.has_state() || bs.state != value) bs.publish_state(value);
    };
    auto publish_text_if_changed = [](auto& ts, const std::string& value, std::string& last_value) {
      if (value != last_value) {
        ts.publish_state(value);
        last_value = value;
      }
    };
    auto cm_code_to_id = [](int cm) -> const char* {
      if (cm == 100) return "CM100";
      if (cm == 98) return "CM98";
      if (cm == 5) return "CM5";
      if (cm == 4) return "CM4";
      if (cm == 3) return "CM3";
      if (cm == 2) return "CM2";
      if (cm == 1) return "CM1";
      return "CM0";
    };
    auto cm_id_to_code = [](const std::string& cm) -> int {
      if (cm == "CM100") return 100;
      if (cm == "CM98") return 98;
      if (cm == "CM5") return 5;
      if (cm == "CM4") return 4;
      if (cm == "CM3") return 3;
      if (cm == "CM2") return 2;
      if (cm == "CM1") return 1;
      return 0;
    };
    auto cm_code_to_label = [&](int cm) -> std::string {
      const char* cm_id = cm_code_to_id(cm);
      if (strcmp(cm_id, "CM100") == 0) return std::string("CM100 - Commissioning");
      if (strcmp(cm_id, "CM0") == 0) return std::string("CM0 - Standby");
      if (strcmp(cm_id, "CM1") == 0) return std::string("CM1 - Preflow/Postflow");
      if (strcmp(cm_id, "CM2") == 0) return std::string("CM2 - Heating - Heat Pump Only");
      if (strcmp(cm_id, "CM3") == 0) return std::string("CM3 - Heating - Heat Pump + Boiler");
      if (strcmp(cm_id, "CM4") == 0) return std::string("CM4 - Heating - Boiler Fallback");
      if (strcmp(cm_id, "CM5") == 0) return std::string("CM5 - Cooling");
      if (strcmp(cm_id, "CM98") == 0) return std::string("CM98 - Anti-Freeze Protection - Water Circulation");
      return std::string("Unknown");
    };
    auto ms_window_active = [&](uint32_t until_ms) -> bool {
      if (until_ms == 0) return false;
      return static_cast<uint32_t>(until_ms - now_ms) < 0x80000000UL;
    };

    const char* cur_cm_state = id(oq_control_mode).state.c_str();
    const bool in_cm2 = strcmp(cur_cm_state, "CM2") == 0;
    const bool openquatt_enabled = id(oq_enabled).state;
    const int strategy_active_code = id(oq_strategy_active_code);
    const bool heating_strategy_active = (strategy_active_code == 2 || strategy_active_code == 3);
    const bool heating_req_raw = heating_strategy_active && id(oq_strategy_heat_request_active);
    const bool cooling_req_raw = id(cooling_enable_selected).has_state() && id(cooling_enable_selected).state &&
                                 id(cooling_request_active).has_state() && id(cooling_request_active).state &&
                                 id(cooling_permitted_core).has_state() && id(cooling_permitted_core).state;
    const bool cooling_req = cooling_req_raw && openquatt_enabled;
    const bool power_house_active = (strategy_active_code == 3);
    const bool heating_curve_active = (strategy_active_code == 2);

    const int hp1_lvl = id(hp1_last_applied_level);
    const int hp1_cmd_lvl =
        id(hp1_compressor_level).has_state() ? (int)id(hp1_compressor_level).active_index().value_or(-1) : -1;
    const float hp1_mode_raw = id(hp1_working_mode).state;
    const bool hp1_mode_valid = !isnan(hp1_mode_raw);
    const bool hp1_heating = hp1_mode_valid && ((int)roundf(hp1_mode_raw) == 2);
    const bool hp1_cooling = hp1_mode_valid && ((int)roundf(hp1_mode_raw) == 1);
    const bool hp1_target_heating =
        id(hp1_set_working_mode).has_state() && id(hp1_set_working_mode).current_option() == "Heating";
    const bool hp1_target_cooling =
        id(hp1_set_working_mode).has_state() && id(hp1_set_working_mode).current_option() == "Cooling";
    const bool hp1_defrost_hold = id(hp1_odu_defrost).holding();
    const bool hp1_defrost_observed = id(hp1_odu_defrost).cycle.observed_active();
    const bool hp1_circulation_active =
        oq_defrost::hp_active(hp1_heating, hp1_cooling, hp1_target_heating, hp1_target_cooling, hp1_lvl,
                              id(hp1_odu_defrost).holds_circulation(), hp1_defrost_observed);
    const bool hp1_active_guard = hp1_circulation_active || hp1_defrost_hold;
#if OQ_TOPOLOGY_DUO
    const int hp2_lvl = id(hp2_last_applied_level);
    const int hp2_cmd_lvl =
        id(hp2_compressor_level).has_state() ? (int)id(hp2_compressor_level).active_index().value_or(-1) : -1;
    const bool both_levels_off = (hp1_lvl <= 0) && (hp2_lvl <= 0);
    const float hp2_mode_raw = id(hp2_working_mode).state;
    const bool hp2_mode_valid = !isnan(hp2_mode_raw);
    const bool hp2_heating = hp2_mode_valid && ((int)roundf(hp2_mode_raw) == 2);
    const bool hp2_cooling = hp2_mode_valid && ((int)roundf(hp2_mode_raw) == 1);
    const bool hp2_target_heating =
        id(hp2_set_working_mode).has_state() && id(hp2_set_working_mode).current_option() == "Heating";
    const bool hp2_target_cooling =
        id(hp2_set_working_mode).has_state() && id(hp2_set_working_mode).current_option() == "Cooling";
    const bool hp2_defrost_hold = id(hp2_odu_defrost).holding();
    const bool hp2_defrost_observed = id(hp2_odu_defrost).cycle.observed_active();
    const bool hp2_circulation_active =
        oq_defrost::hp_active(hp2_heating, hp2_cooling, hp2_target_heating, hp2_target_cooling, hp2_lvl,
                              id(hp2_odu_defrost).holds_circulation(), hp2_defrost_observed);
    const bool hp2_active_guard = hp2_circulation_active || hp2_defrost_hold;
    const bool any_hp_active_guard = hp1_active_guard || hp2_active_guard;
    const bool any_hp_compressor_active = hp1_lvl > 0 || hp2_lvl > 0 || hp1_cmd_lvl > 0 || hp2_cmd_lvl > 0;
#else
    const bool both_levels_off = (hp1_lvl <= 0);
    const bool any_hp_active_guard = hp1_active_guard;
    const bool any_hp_compressor_active = hp1_lvl > 0 || hp1_cmd_lvl > 0;
#endif
    const bool both_units_idle = !any_hp_active_guard;

    const float p_req_w = power_house_active ? id(oq_strategy_requested_power_w) : NAN;
    // Preserve the existing low-load hysteresis/reentry thresholds only. Idle
    // exit and minimum-runtime deferral must see the actual dispatch request.
    const bool current_ph_request = power_house_active && id(oq_strategy_output_valid) &&
                                    id(oq_strategy_output_source_code) == 3 && id(oq_strategy_output_updated_ms) != 0 &&
                                    now_ms - id(oq_strategy_output_updated_ms) <= 30000U;
    const float low_load_req_w =
        current_ph_request ? oq_power_house_runtime::runtime().low_load_request_w(p_req_w) : p_req_w;
    const float outside_c = id(outside_temp_selected).state, supply_c = id(oq_system_supply_temp).state;
    const uint32_t minimum_off_ms = oq_supervisory_state::seconds_to_ms(tick.hp_min_off_s);
    const auto hp1_incidents = id(oq_incident_manager).get_outputs(1);
    const uint64_t telemetry_now_ms = oq_sources::monotonic_ms();
    const auto hp1_postflow = hp1_postflow_guard_.update(hp1_incidents, oq_sources::hp1.compressor_frequency,
                                                         telemetry_now_ms, &oq_sources::hp1.working_mode);
    const bool hp1_circulation_evidence = !hp1_postflow.link_loss_hold_expired;
    this->compressor_postflow_active_ = hp1_postflow.required;
    bool circulation_hp_active = hp1_circulation_evidence && hp1_circulation_active;
    bool circulation_compressor_active = hp1_circulation_evidence && (hp1_lvl > 0 || hp1_cmd_lvl > 0);
    bool actuator_request_active = hp1_circulation_evidence && id(oq_actuator_hp1_req) > 0;
    bool minimum_off_active = oq_supervisory_state::low_load_minimum_off_active(
        hp1_incidents, hp1_lvl, id(oq_incident_manager).minimum_off_remaining_ms(1, now_ms));
#if OQ_TOPOLOGY_DUO
    const auto hp2_incidents = id(oq_incident_manager).get_outputs(2);
    const auto hp2_postflow = hp2_postflow_guard_.update(hp2_incidents, oq_sources::hp2.compressor_frequency,
                                                         telemetry_now_ms, &oq_sources::hp2.working_mode);
    const bool hp2_circulation_evidence = !hp2_postflow.link_loss_hold_expired;
    this->compressor_postflow_active_ = this->compressor_postflow_active_ || hp2_postflow.required;
    circulation_hp_active = circulation_hp_active || (hp2_circulation_evidence && hp2_circulation_active);
    circulation_compressor_active =
        circulation_compressor_active || (hp2_circulation_evidence && (hp2_lvl > 0 || hp2_cmd_lvl > 0));
    actuator_request_active = actuator_request_active || (hp2_circulation_evidence && id(oq_actuator_hp2_req) > 0);
    minimum_off_active =
        minimum_off_active || oq_supervisory_state::low_load_minimum_off_active(
                                  hp2_incidents, hp2_lvl, id(oq_incident_manager).minimum_off_remaining_ms(2, now_ms));
#endif
    // Economic preference uses the same boiler-only request as the manual
    // selector. All handover, timing and actuator permissions remain below.
    update_economic_request_(now_ms, tick.loop_s, oq_supervisory_state::seconds_to_ms(tick.otb_field_timeout_s),
                             tick.boiler_inlet_timeout_s * 1000ULL, strategy_active_code, heating_req_raw,
                             cooling_req || override_active, hp1_incidents
#if OQ_TOPOLOGY_DUO
                             ,
                             hp2_incidents
#endif
    );
    const bool boiler_only_selected = oq_boiler_only_runtime::requested();
    float live_minimum_power_w = NAN;
    if (power_house_active && std::isfinite(outside_c) && std::isfinite(supply_c)) {
      const auto frequency = oq_frequency_runtime::capture();
      auto hp1_candidate = oq_hp_candidate::candidate_state(hp1_incidents, hp1_lvl, oq_hp_operation::allows(1U));
      hp1_candidate.minimum_off_ready =
          oq_hp_candidate::minimum_off_ready(now_ms, id(hp1_last_stop_ms), minimum_off_ms, hp1_lvl);
#if OQ_TOPOLOGY_DUO
      auto hp2_candidate = oq_hp_candidate::candidate_state(hp2_incidents, hp2_lvl, oq_hp_operation::allows(2U));
      hp2_candidate.minimum_off_ready =
          oq_hp_candidate::minimum_off_ready(now_ms, id(hp2_last_stop_ms), minimum_off_ms, hp2_lvl);
#else
      const oq_hp_candidate::HpCandidateState hp2_candidate;
#endif
      const bool allow_low_supply_boundary_estimate = id(oq_cold_start_session_active) && !id(oq_cold_start_hp_blocked);
      const auto model = oq_water_performance::capture(frequency, supply_c,
                                                       id(hp1_4_way_valve).state || id(hp1_defrost).state
#if OQ_TOPOLOGY_DUO
                                                           || id(hp2_4_way_valve).state || id(hp2_defrost).state
#endif
      );
      const auto include_minimum = [&](bool hp1, const oq_hp_candidate::HpCandidateState& candidate) {
        if (!oq_hp_candidate::may_serve_candidate(candidate)) return;
        for (int level = 1; level <= frequency.automatic_level_limit(hp1, 2); ++level) {
          const auto prediction = oq_perf::predict_candidate(frequency, frequency.performance_variant(hp1), hp1, level,
                                                             outside_c, supply_c, allow_low_supply_boundary_estimate);
          if (!prediction.frequency_policy_allowed) continue;
          const auto power = model.unit(hp1, level);
          if (!power.valid() || power.thermal_w <= 0) continue;
          const float power_w = power.thermal_w;
          live_minimum_power_w =
              std::isfinite(live_minimum_power_w) ? std::min(live_minimum_power_w, power_w) : power_w;
        }
      };
      include_minimum(true, hp1_candidate);
#if OQ_TOPOLOGY_DUO
      include_minimum(false, hp2_candidate);
#endif
    }
    const auto low_load = oq_supervisory_state::update_low_load(
        {
            now_ms,
            power_house_active,
            heating_req_raw,
            openquatt_enabled,
            low_load_req_w,
            live_minimum_power_w,
            id(oq_low_load_dyn_off_factor).state,
            id(oq_low_load_dyn_on_factor).state,
            id(oq_low_load_min_hysteresis_w).state,
            tick.low_load_fallback_off_w,
            tick.low_load_fallback_on_w,
            oq_supervisory_state::low_load_cache_duration_ms(
                oq_supervisory_state::seconds_to_ms(tick.low_load_dyn_cache_max_s), minimum_off_ms, minimum_off_active,
                any_hp_compressor_active),
        },
        {
            id(oq_lowload_heat_latch),
            id(oq_low_load_pmin_dyn_lkg_w),
            id(oq_low_load_dyn_last_valid_ms),
            id(oq_cm2_reentry_block_until_ms),
        });
    if (power_house_active)
      oq_power_house_runtime::runtime().record_low_load_stop(now_ms, heating_req_raw, low_load.state.heat_latched,
                                                             low_load_req_w, low_load.off_threshold_w,
                                                             low_load.on_threshold_w);
    id(oq_lowload_heat_latch) = low_load.state.heat_latched;
    id(oq_low_load_pmin_dyn_lkg_w) = low_load.state.cached_minimum_power_w;
    id(oq_low_load_dyn_last_valid_ms) = low_load.state.cached_minimum_power_updated_ms;
    id(oq_cm2_reentry_block_until_ms) = low_load.state.reentry_block_until_ms;
    id(oq_low_load_pmin_dyn_w) = low_load.effective_minimum_power_w;
    id(oq_low_load_off_dyn_w) = low_load.off_threshold_w;
    id(oq_low_load_on_dyn_w) = low_load.on_threshold_w;
    id(oq_low_load_dyn_source_state) = low_load.source_code;
    // Heating support for an external unit (a heating Chill) joins the heating request past
    // the house's low-load gate. Heating enable, flow, cold start, minimum on/off times and
    // every other protection below still apply, and it never reaches the boiler: the boiler
    // follows oq_strategy_heat_request_active only (see oq_heating_support_logic.h).
    // It needs a heat pump that can deliver it: a confirmed link loss, a unit not yet seen or a
    // fault ends it, so it never keeps the loop circulating for nothing. A single missed poll
    // (SUSPECT) does not, just like the house path rides through it.
    const auto hp_can_support = [](const auto& incident) {
      return incident.link_state != oq_incidents::LinkState::BOOTSTRAP && !incident.confirmed_link_loss_active &&
             !incident.fault_active;
    };
#if OQ_TOPOLOGY_DUO
    const bool support_hp_present = hp_can_support(hp1_incidents) || hp_can_support(hp2_incidents);
#else
    const bool support_hp_present = hp_can_support(hp1_incidents);
#endif
    const bool external_heating_support =
        heating_strategy_active && openquatt_enabled && !boiler_only_selected && support_hp_present &&
        oq_heating_support::request_current(id(oq_heating_external_support_request),
                                            id(oq_heating_external_support_updated_ms), now_ms);
    // Support alone (no house heat request) never enters a boiler mode: no boiler fallback,
    // no cold-start boiler assist and no CM3 (see below).
    // The heat-pump minimum power is irrelevant when the boiler is selected.
    const bool house_heating_request = boiler_only_selected ? heating_req_raw : low_load.heating_request;
    const bool external_support_only = external_heating_support && !house_heating_request;
    this->external_support_only_ = external_support_only;
    this->house_heating_request_ = house_heating_request;
    bool heating_req = house_heating_request || external_heating_support;
    bool heating_preflow_req = false;
    const float low_load_off_w = low_load.off_threshold_w;
    bool reentry_block_active = low_load.reentry_block_active;
    if (!power_house_active) id(oq_ph_start_confirm_since_ms) = 0;

    const bool heating_enable_valid_now = id(heating_enable_valid).has_state() && id(heating_enable_valid).state;
    const bool heating_enable_selected_now =
        id(heating_enable_selected).has_state() && id(heating_enable_selected).state;
    heating_req = oq_hp_supervisory::apply_heating_enable_gate(heating_req, heating_enable_valid_now,
                                                               heating_enable_selected_now);

    // Power House startup confirmation:
    // from a non-heating state, demand must stay active briefly before we enter CM1/CM2.
    // This filters short-lived P_req spikes (for example sun on the outside sensor)
    // before they turn into a real compressor start.
    if (power_house_active) {
      const bool start_pending_scope = !in_cm2 && !any_hp_active_guard;
      const auto startup = oq_supervisory_state::power_house_start(
          now_ms, heating_req, start_pending_scope, id(oq_ph_fast_intent_code) != 0,
          oq_supervisory_state::seconds_to_ms(tick.ph_start_confirm_s),
          {id(oq_ph_start_confirm_since_ms) != 0, id(oq_ph_start_confirm_since_ms)});
      id(oq_ph_start_confirm_since_ms) = startup.state.timing ? startup.state.since_ms : 0;
      heating_preflow_req = startup.preflow_request;
      heating_req = startup.heating_request;
    }

    const bool curve_mode_active = (strategy_active_code == 2);
    const uint32_t cm2_startup_grace_ms = oq_supervisory_state::seconds_to_ms(tick.cm2_min_run_s);
    const bool cm2_startup_grace_active =
        in_cm2 && id(oq_cm2_entered_ms) != 0 && ((uint32_t)(now_ms - id(oq_cm2_entered_ms)) < cm2_startup_grace_ms);
    const bool ph_high_load_idle_exit_block =
        power_house_active && !isnan(p_req_w) && !isnan(low_load_off_w) && (p_req_w > low_load_off_w);
    const auto idle_exit = oq_supervisory_state::update_idle_exit(
        {
            now_ms,
            oq_supervisory_state::seconds_to_ms(tick.cm2_idle_exit_s),
            in_cm2,
            heating_req,
            curve_mode_active,
            both_levels_off,
            both_units_idle,
            cm2_startup_grace_active,
            ph_high_load_idle_exit_block,
        },
        {id(oq_cm2_idle_since_ms) != 0, id(oq_cm2_idle_since_ms)});
    id(oq_cm2_idle_since_ms) = idle_exit.state.timing ? idle_exit.state.since_ms : 0;
    const bool cm2_idle_exit_trip = idle_exit.trip;
    if (cm2_idle_exit_trip && !boiler_only_selected) heating_req = false;
    if (power_house_active) {
      const uint32_t reentry_block_ms = (uint32_t)lroundf(id(oq_low_load_reentry_block_s).state) * 1000UL;
      // Pad A behavior: set block only when CM2 idle-exit trips.
      if (cm2_idle_exit_trip && reentry_block_ms > 0) {
        id(oq_cm2_reentry_block_until_ms) = now_ms + reentry_block_ms;
        reentry_block_active = true;
      }
      // During active block, CM2 may not be re-entered from non-CM2 states.
      if (!boiler_only_selected && !in_cm2 && reentry_block_active) {
        heating_req = false;
        heating_preflow_req = false;
      }
    }
    const bool manual_hp_thermal_req =
        oq_manual_hp::owns_control() && ((int)roundf(id(oq_manual_hp1_level).state) > 0 ||
                                         (int)roundf(id(oq_manual_hp2_level).state) > 0 || actuator_request_active);
    const bool heating_flow_req = heating_req || heating_preflow_req;
    const bool thermal_req = heating_flow_req || cooling_req || manual_hp_thermal_req;
    const bool flow_guard_required = oq_supervisory_state::flow_guard_required(
        thermal_req, circulation_compressor_active || this->compressor_postflow_active_, actuator_request_active);

    // -------------------------------------------------
    // 2) Flow interlock status + timers
    // -------------------------------------------------
    const auto safety = oq_supervisory_safety_runtime::runtime().tick(
        {now_ms, flow_guard_required, min_flow_lph, tick.cm_flow_fault_s, tick.cm_flow_recover_s, tick.cm_frost_on_c,
         tick.cm_frost_off_c, tick.cm_frost_nan_grace_s, tick.otb_field_timeout_s, this->compressor_postflow_active_});
    const bool flow_valid = safety.flow_valid;
    const bool flow_low = safety.flow_low;
    const bool flow_ok = safety.flow_ok;
    const bool frost = safety.frost_active;

    // -------------------------------------------------
    // 2b) Cold water start
    //    - below 5°C: keep compressors stopped; CM4 may preheat only
    //      when reserve heating is explicitly allowed
    //    - 5..12°C: HP start is allowed; configured auxiliary assist
    //      remains active until every ODU outlet reaches 12°C
    //    - >=12°C: normal heating logic owns the session
    // -------------------------------------------------
    bool cold_start_blocked = false;
    bool cold_start_below_minimum = false;
    bool cold_start_assist_requested = false;
    bool cold_start_released_now = false;
    // Cold-start outlet samples are only required from currently startable
    // HP's. An unavailable ODU must not block the healthy ODU. Required is
    // re-derived every tick; any false->true edge before the first
    // compressor start re-arms sampling with a new freshness epoch, so a
    // recovered HP cannot release on a pre-recovery measurement.
    static oq_hp_supervisory::ColdStartRequiredSet previous_cold_start_required;
    const bool hp1_cold_start_required = oq_hp_operation::allows(1U) && hp1_incidents.available_for_start;
#if OQ_TOPOLOGY_DUO
    const bool hp2_cold_start_required = oq_hp_operation::allows(2U) && hp2_incidents.available_for_start;
#else
    const bool hp2_cold_start_required = false;
#endif
    const auto cold_start_required =
        oq_hp_supervisory::cold_start_required_set(hp1_cold_start_required, hp2_cold_start_required);
    if (!heating_flow_req) {
      id(oq_cold_start_session_active) = false;
      id(oq_cold_start_pending) = false;
      id(oq_cold_start_sample_after_ms) = 0;
      id(oq_cold_start_hp_blocked) = false;
      id(oq_cold_start_assist_active) = false;
    } else {
      if (!id(oq_cold_start_session_active)) {
        id(oq_cold_start_session_active) = true;
        id(oq_cold_start_pending) = !any_hp_compressor_active;
        id(oq_cold_start_sample_after_ms) = 0;
        id(oq_cold_start_assist_active) = false;
      }

      if (!any_hp_compressor_active &&
          oq_hp_supervisory::cold_start_required_added(previous_cold_start_required, cold_start_required)) {
        // A previously unavailable HP became startable while no compressor
        // runs yet: re-arm sampling and invalidate every earlier sample, so
        // only measurements taken after this edge can release the session.
        // The water probes restart automatically on the new session stamp.
        id(oq_cold_start_pending) = true;
        id(oq_cold_start_sample_after_ms) = flow_ok ? now_ms : 0;
      }

      if (id(oq_cold_start_pending)) {
        // After flow loss, require another sample taken after flow recovers.
        if (!flow_ok) id(oq_cold_start_sample_after_ms) = 0;
        if (flow_ok && id(oq_cold_start_sample_after_ms) == 0) {
          id(oq_cold_start_sample_after_ms) = now_ms;
        }

        const float hp1_raw_c = id(hp1_water_out_temp_raw).state;
        const float hp1_offset_c = id(hp1_water_out_temp_offset).state;
        const float hp1_out_c = isnan(hp1_raw_c) || isnan(hp1_offset_c) ? NAN : hp1_raw_c + hp1_offset_c;
#if OQ_TOPOLOGY_DUO
        const float hp2_raw_c = id(hp2_water_out_temp_raw).state;
        const float hp2_offset_c = id(hp2_water_out_temp_offset).state;
        const float hp2_out_c = isnan(hp2_raw_c) || isnan(hp2_offset_c) ? NAN : hp2_raw_c + hp2_offset_c;
        const oq_hp_supervisory::ColdStartWaterSample hp2_cold_start_sample{cold_start_required.hp2, hp2_out_c,
                                                                            id(hp2_water_out_temp_last_update_ms)};
#else
        const float hp2_out_c = NAN;
        const oq_hp_supervisory::ColdStartWaterSample hp2_cold_start_sample{cold_start_required.hp2, hp2_out_c, 0};
#endif
        const auto cold_start = oq_hp_supervisory::evaluate_cold_start(
            id(oq_cold_start_sample_after_ms),
            oq_hp_supervisory::ColdStartWaterSample{cold_start_required.hp1, hp1_out_c,
                                                    id(hp1_water_out_temp_last_update_ms)},
            hp2_cold_start_sample, tick.hp_cold_start_min_c, tick.hp_cold_start_assist_release_c);

        if (cold_start.released) {
          id(oq_cold_start_pending) = false;
          cold_start_released_now = true;
        } else {
          cold_start_blocked = !any_hp_compressor_active && !cold_start.hp_start_allowed;
          cold_start_below_minimum =
              !any_hp_compressor_active && cold_start.samples_ready && !cold_start.hp_start_allowed;
          cold_start_assist_requested = cold_start.auxiliary_assist_recommended && !external_support_only &&
                                        id(oq_aux_heat_source_present).state && id(oq_boiler_assist_enabled).state;
        }
      }
      id(oq_cold_start_hp_blocked) = cold_start_blocked;
    }
    // Track the required set across ticks in every branch, so the next tick
    // observes any false->true edge exactly once.
    previous_cold_start_required = cold_start_required;
    const bool probe_allowed = heating_flow_req && id(oq_cold_start_pending) && flow_ok &&
                               !id(oq_runtime_polling_paused).state && openquatt_enabled && !override_active &&
                               id(oq_control_mode_code) != 100;
    this->hp1_water_probe_.poll(
        now_ms, id(oq_cold_start_sample_after_ms),
        probe_allowed && hp1_cold_start_required && id(hp1_is_online) && !id(hp1_odu_eeprom_dump).is_active(), &id(hp1),
        &id(hp1_water_out_temp_raw));
#if OQ_TOPOLOGY_DUO
    this->hp2_water_probe_.poll(
        now_ms, id(oq_cold_start_sample_after_ms),
        probe_allowed && hp2_cold_start_required && id(hp2_is_online) && !id(hp2_odu_eeprom_dump).is_active(), &id(hp2),
        &id(hp2_water_out_temp_raw));
#endif
    // -------------------------------------------------
    // 4) CM selection with CM1 timer (pre/postflow) + flow interlock
    // -------------------------------------------------
    const char* cur_cm = id(oq_control_mode).state.c_str();
    std::string cm_transition_reason = "control decision updated";
    // Optional boiler assist during a defrost (opt-in, off by default). It is
    // its own permission: it neither needs nor grants normal boiler assist.
    // The observation stays here: the boiler chain only receives CM3 ownership
    // and the supply reference to hold, as it does for a cold water start.
    const bool any_hp_defrost_reported = oq_supervisory_safety_runtime::heat_pump_defrost_reported();
    const bool heat_pump_heating_mode = strcmp(cur_cm, "CM2") == 0 || strcmp(cur_cm, "CM3") == 0;
    // Boiler heat in the water must not become the pre-defrost reference. After
    // a restart the water may still hold boiler heat from before it.
    const bool boiler_heat_active = this->defrost_assist_first_tick_ || strcmp(cur_cm, "CM3") == 0 ||
                                    strcmp(cur_cm, "CM4") == 0 || id(oq_boiler_output_request) ||
                                    id(boiler_relay).state;
    this->defrost_assist_first_tick_ = false;
    // Flame confirmation needs the heat source's own report, which only
    // OpenTherm gives. Without a fresh status the session keeps its target.
    // Only a command the boiler chain has actually applied counts as waiting
    // for the flame, and a flame for domestic hot water is not heating.
    bool defrost_feedback_available = false;
    bool defrost_command_applied = false;
    bool defrost_source_firing = false;
    bool defrost_source_dhw = false;
    float defrost_boiler_water_c = NAN;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    const uint32_t otb_field_timeout_ms = oq_supervisory_state::seconds_to_ms(tick.otb_field_timeout_s);
    defrost_feedback_available =
        id(oq_boiler_connection).has_state() && id(oq_boiler_connection).current_option() == "OpenTherm" &&
        tick.otb_supported && id(oq_otb_link_available_state) &&
        !(id(otb_fault_indication).has_state() && id(otb_fault_indication).state) &&
        oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, otb_field_timeout_ms);
    defrost_command_applied = id(oq_defrost_assist_active) && strcmp(cur_cm, "CM3") == 0 && id(oq_otb_ch_enable).state;
    defrost_source_dhw = id(otb_dhw_active).has_state() && id(otb_dhw_active).state;
    defrost_source_firing = id(otb_flame_on).has_state() && id(otb_flame_on).state && !defrost_source_dhw;
    if (id(otb_boiler_water_temp).has_state() &&
        oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_BOILER_WATER_TEMPERATURE, now_ms, otb_field_timeout_ms)) {
      defrost_boiler_water_c = id(otb_boiler_water_temp).state;
    }
#endif
    const auto defrost_assist = oq_boiler_defrost_assist::update(
        {now_ms, id(oq_aux_heat_source_present).state && id(oq_defrost_boiler_support_enabled).state,
         heating_req && !external_support_only && heat_pump_heating_mode, any_hp_defrost_reported,
         !id(oq_water_supply_temp_fallback_runtime_active), id(water_supply_temp_selected).state, boiler_heat_active,
         defrost_feedback_available, defrost_command_applied, defrost_source_firing, defrost_source_dhw,
         defrost_boiler_water_c, oq_boiler_dispatch::supply_hold_target_ceiling(id(max_water_temp_limit_c).state)},
        this->defrost_assist_state_,
        {oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_max_s), tick.boiler_defrost_assist_margin_c,
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_confirm_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_min_run_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_rearm_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_release_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_reference_settle_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_ignition_wait_s),
         tick.boiler_defrost_assist_raise_step_c,
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_raise_interval_s),
         oq_supervisory_state::seconds_to_ms(tick.boiler_defrost_assist_flame_loss_confirm_s),
         tick.boiler_defrost_assist_raise_max_c});
    this->defrost_assist_state_ = defrost_assist.state;
    const bool defrost_assist_requested = defrost_assist.requested;
    id(oq_defrost_assist_target_c) = defrost_assist.target_c;
    if (defrost_assist.started) {
      ESP_LOGI("supervisory", "Defrost assist requested: boiler target %.1fC (pre-defrost supply %.1fC)",
               defrost_assist.target_c, defrost_assist.state.reference_supply_c);
    } else if (defrost_assist.expired_now) {
      ESP_LOGW("supervisory", "Defrost assist released: maximum duration of %u s reached",
               (unsigned int)tick.boiler_defrost_assist_max_s);
    } else if (defrost_assist.released) {
      ESP_LOGI("supervisory", "Defrost assist released");
    }
    if (defrost_assist.raised && std::isfinite(defrost_boiler_water_c)) {
      ESP_LOGI("supervisory",
               "Defrost assist: heat source not firing, boiler target raised to %.1fC (boiler water %.1fC)",
               defrost_assist.target_c, defrost_boiler_water_c);
    } else if (defrost_assist.raised) {
      ESP_LOGI("supervisory", "Defrost assist: heat source not firing, boiler target raised to %.1fC",
               defrost_assist.target_c);
    }
    if (defrost_assist.flame_confirmed_now) {
      ESP_LOGI("supervisory", "Defrost assist: heat source fires at boiler target %.1fC", defrost_assist.target_c);
    }
    if (defrost_assist.ceiling_reached_now) {
      ESP_LOGW("supervisory", "Defrost assist: heat source did not fire up to the target ceiling of %.1fC",
               defrost_assist.target_c);
    }
    uint8_t cm1_event_reason = openquatt_decision_log::REASON_UNKNOWN;
    oq_hp_fallback::FallbackDecision fallback_decision;
    bool fallback_requested = false;
    bool boiler_only_allowed = false;
    bool no_hp_available_confirmed = false;
    bool cm3_fallback_handover_wait = false;
    const bool boiler_only_heating = boiler_only_selected && heating_req && !cooling_req;
    const bool was_boiler_only = id(oq_boiler_only_active);
    const bool leaving_boiler_only = was_boiler_only && !boiler_only_heating;
    static oq_hp_supervisory::Cm4ResumeTracker cm4_resume_tracker;
    bool stop_override_active = false;
    uint8_t power_house_low_load_hold_hp = 0;
    auto resolve_desired_cm = [&]() -> int {
      // Helper: start CM1 window
      auto start_cm1 = [&](int next_after) -> void {
        id(oq_cm1_until_ms) = now_ms + prepost_ms;
        id(oq_cm1_next_after) = next_after;  // 0=CM0, 2=CM2, 4=CM4, 5=CM5, 98=CM98
        cm1_event_reason = (next_after == 0) ? openquatt_decision_log::REASON_FLOW_POSTFLOW
                                             : openquatt_decision_log::REASON_FLOW_PREFLOW;
        cm_transition_reason = (next_after == 2)    ? "pre/postflow hold for heating"
                               : (next_after == 4)  ? "preflow hold for boiler fallback"
                               : (next_after == 5)  ? "pre/postflow hold for cooling"
                               : (next_after == 98) ? "pre/postflow hold for frost"
                                                    : "postflow hold for standby";
        ESP_LOGI("supervisory", "CM1 hold started: next_after=%d, heating_req=%d, cooling_req=%d", next_after,
                 (int)heating_req, (int)cooling_req);
      };

      // Determine base target (without CM1 timer)
      int base_target = oq_hp_supervisory::base_control_mode(cooling_req, heating_req, frost);

      if (heating_preflow_req) base_target = 1;

      if (heating_req && cold_start_blocked) {
        base_target = 1;
      }

      // Apply flow interlock: if thermal output is requested but low-flow fault => hold in CM1.
      if (thermal_req && (id(oq_lowflow_fault_active) || flow_low)) {
        base_target = 1;  // force CM1 as safe holding state
      }

      // Handle CM1 window:
      // - If we're currently in CM1 and timer is running, keep CM1 until expiry.
      // - When CM1 expires, move to oq_cm1_next_after (but recompute if heating/frost changed).
      const bool commissioning_in_progress = id(oq_commissioning_request_pending) || id(oq_commissioning_active);
      const int current_cm_code = cm_id_to_code(std::string(cur_cm));
      const uint8_t allowed_hp_mask = oq_hp_operation::allowed_mask();
      const uint8_t available_hp_count = id(oq_incident_manager).available_hp_count(allowed_hp_mask);
      const bool raw_availability_complete = id(oq_incident_manager).availability_complete(allowed_hp_mask);
      const bool every_unavailable_hp_allows_fallback =
          id(oq_incident_manager).all_unavailable_hps_allow_fallback(allowed_hp_mask);
      // Degraded gate (confirmed stops + timed-out link loss). Must match
      // the boiler output controller gate so CM4 selection cannot disagree.
      const bool fallback_outputs_safe = id(oq_incident_manager).all_fallback_output_gates_clear();
      const bool fallback_opentherm_selected =
          id(oq_boiler_connection).has_state() && id(oq_boiler_connection).current_option() == "OpenTherm";
      const bool fallback_transport_available = oq_boiler::transport_available_for_selection(
          !id(oq_runtime_polling_paused).state && !id(oq_boiler_runtime_pause_state), fallback_opentherm_selected,
          tick.otb_supported, id(oq_otb_link_available_state), id(oq_otb_startup_probe_active),
          id(oq_boiler_connection_mismatch_state));
      const bool fallback_transport_settled = oq_boiler::settle_period_elapsed(
          id(oq_boiler_transport_settle_required), now_ms, id(oq_boiler_transport_change_ms),
          (uint32_t)(tick.boiler_transport_settle_s * 1000UL));
      oq_hp_supervisory::FallbackEvaluationInputs fallback_inputs;
      fallback_inputs.current_mode = current_cm_code;
      fallback_inputs.heating_demand = heating_req && !external_support_only;
      fallback_inputs.fallback_enabled =
          id(oq_aux_heat_source_present).state && id(oq_boiler_fault_fallback_enabled).state;
      fallback_inputs.available_hp_count = available_hp_count;
      fallback_inputs.raw_availability_complete = raw_availability_complete;
      fallback_inputs.every_unavailable_hp_has_fallback_cause = every_unavailable_hp_allows_fallback;
      fallback_inputs.all_hp_outputs_safe = fallback_outputs_safe;
      fallback_inputs.cold_start_blocked = cold_start_below_minimum;
      fallback_inputs.flow_valid = flow_valid;
      fallback_inputs.flow_sufficient = flow_ok && !id(oq_lowflow_fault_active);
      if (oq_flow_calibration::runtime().uses_emergency_minimum_flow()) {
        const float measured = id(flow_rate_selected).state;
        fallback_inputs.flow_valid = id(flow_rate_selected).has_state() && std::isfinite(measured);
        fallback_inputs.flow_sufficient =
            fallback_inputs.flow_valid && measured >= min_flow_lph && !id(oq_lowflow_fault_active);
      }
      fallback_inputs.supply_temperature_valid = !isnan(id(water_supply_temp_selected).state);
      fallback_inputs.boiler_guards_clear = !id(oq_water_temp_boiler_inhibit_active) &&
                                            !id(oq_system_water_temp_hard_trip_active) &&
                                            fallback_transport_available && fallback_transport_settled;
      fallback_inputs.cooling_active = cooling_req;
      fallback_inputs.frost_active = frost;
      fallback_inputs.commissioning_active = commissioning_in_progress;
      fallback_inputs.override_active = override_active;
      fallback_inputs.boiler_only_selected = boiler_only_heating;
      if (boiler_only_heating) {
        fallback_inputs.supply_temperature_valid &=
            oq_boiler_only_runtime::supply_measurement_live(fallback_opentherm_selected);
        const float live_flow =
            oq_sensor_source::runtime().circulation_flow_lph(telemetry_now_ms, tick.flow_mismatch_threshold_lph);
        fallback_inputs.flow_valid &= std::isfinite(live_flow);
        fallback_inputs.flow_sufficient &= live_flow >= min_flow_lph;
        fallback_inputs.boiler_guards_clear &=
            id(oq_boiler_connection).has_state() &&
            oq_boiler_only_runtime::boiler_status_allows_takeover(
                fallback_opentherm_selected, now_ms, oq_supervisory_state::seconds_to_ms(tick.otb_field_timeout_s));
        fallback_inputs.boiler_only_outputs_safe =
            !any_hp_active_guard && oq_boiler_only_runtime::heat_pumps_confirmed_stopped();
      }
      const auto fallback_evaluation = oq_hp_supervisory::evaluate_fallback(fallback_inputs);
      fallback_decision = fallback_evaluation.decision;
      boiler_only_allowed = fallback_evaluation.boiler_only_allowed;
      using oq_hp_fallback::FallbackBlockReason;
      const auto boiler_only_block = boiler_only_heating ? fallback_decision.block_reason : FallbackBlockReason::NONE;
      if (boiler_only_block != this->boiler_only_block_) {
        ESP_LOGI("supervisory", "Boiler-only request: %s",
                 oq_hp_fallback::fallback_block_reason_name(boiler_only_block));
        this->boiler_only_block_ = boiler_only_block;
      }
      no_hp_available_confirmed = fallback_evaluation.no_hp_available_confirmed;
      fallback_requested = fallback_evaluation.fallback_requested;
      cm3_fallback_handover_wait = fallback_evaluation.cm3_handover_wait;
      // A CM3 that only the defrost assist owns is an HP-only origin: recovery
      // must not hand it back as normal boiler assist.
      cm4_resume_tracker.observe_fallback_request(
          fallback_requested, id(oq_defrost_assist_active) && current_cm_code == 3 ? 2 : current_cm_code);

      if (!cooling_req && heating_req) {
        if (fallback_decision.cm4_allowed) {
          base_target = 4;
        } else if (boiler_only_heating || no_hp_available_confirmed) {
          // Includes temporary protections without an allowed fallback
          // cause: keep circulation but do not pretend CM2 is available.
          base_target = 1;
        }
      }

      int desired_local = 0;
      if (override_active) {
        stop_override_active = true;
        // Clear transition timers to avoid surprises when returning to Auto
        id(oq_cm1_until_ms) = 0;
        id(oq_cm1_next_after) = 0;
        id(oq_cm3_need_since_ms) = 0;
        id(oq_cm3_demote_since_ms) = 0;
        desired_local = override.target_mode(frost);
        if (frost && override.frost_priority && override.mode != 3) {
          cm_transition_reason = "frost protection during supervisory override";
        } else if (override.mode == 1) {
          cm_transition_reason = "supervisory override: Force CM0";
        } else if (override.mode == 2) {
          cm_transition_reason = "supervisory override: Force CM1";
        } else {
          cm_transition_reason = "supervisory override: Force CM98";
        }
      } else {
        if (commissioning_in_progress) {
          id(oq_cm1_until_ms) = 0;
          id(oq_cm1_next_after) = 0;
          id(oq_cm3_need_since_ms) = 0;
          id(oq_cm3_demote_since_ms) = 0;
          desired_local = 100;
          cm_transition_reason = "commissioning task active";
        } else {
          // Start the 30 s circulation window on the first heating request,
          // while flow and fresh ODU samples are still being acquired.
          if (oq_supervisory_state::start_heating_preflow(heating_flow_req, cooling_req, any_hp_active_guard,
                                                          current_cm_code, id(oq_cm1_until_ms), base_target)) {
            start_cm1(2);
          }
          // Snapshot CM1 timer state (before we touch globals)
          const bool cm1_timer_active = (id(oq_cm1_until_ms) != 0);
          const bool cm1_timer_running = cm1_timer_active && ms_window_active(id(oq_cm1_until_ms));
          const bool cm1_timer_expired = cm1_timer_active && !cm1_timer_running;
          const int cm1_next_after = id(oq_cm1_next_after);

          // 1) If we're in CM1 and timer is still running -> stay CM1
          if (cm1_timer_running && (strcmp(cur_cm, "CM1") == 0 || (id(oq_cm1_next_after) == 2 && heating_flow_req))) {
            desired_local = 1;
            cm_transition_reason = "CM1 hold timer active";

            // 2) If we're in CM1 and timer just expired -> advance to next_after
          } else if (cm1_timer_expired && strcmp(cur_cm, "CM1") == 0) {
            if (heating_req && base_target == 4 && fallback_decision.cm4_allowed) {
              desired_local = 4;
            } else if (heating_req && (boiler_only_heating || no_hp_available_confirmed) && base_target == 1) {
              desired_local = 1;
            } else if (cm1_next_after == 2) {
              if (heating_req && base_target == 2)
                desired_local = 2;
              else if (oq_supervisory_state::hold_expired_heating_preflow(cm1_next_after, heating_flow_req,
                                                                          base_target))
                desired_local = 1;
              else if (base_target == 98)
                desired_local = 98;
              else
                desired_local = 0;
            } else if (cm1_next_after == 4) {
              // Never advance on timer state alone: all incident,
              // stop-confirmation, flow and boiler guards are fresh.
              desired_local = 1;
            } else if (cm1_next_after == 5) {
              if (cooling_req && base_target == 5)
                desired_local = 5;
              else if (base_target == 98)
                desired_local = 98;
              else
                desired_local = 0;
            } else if (cm1_next_after == 0) {
              // Re-evaluate heating/frost when postflow expires.
              // If demand recovered during CM1-postflow, resume CM2/CM5 directly
              // instead of forcing an avoidable CM0 hop (anti-flip/chatter).
              // Scope this behavior to heating-curve strategy only; keep
              // Power House behavior unchanged.
              if (cooling_req && base_target == 5)
                desired_local = 5;
              else if (strategy_active_code == 2 && heating_req && base_target == 2)
                desired_local = 2;
              else if (base_target == 98)
                desired_local = 98;
              else
                desired_local = 0;
            } else if (cm1_next_after == 98) {
              desired_local = 98;
            } else {
              desired_local = (base_target == 5) ? 5 : ((base_target == 2) ? 2 : (base_target == 98 ? 98 : 0));
            }

            cm_transition_reason = (desired_local == 2)    ? "CM1 hold expired -> heating"
                                   : (desired_local == 4)  ? "CM1 hold expired -> boiler fallback"
                                   : (desired_local == 5)  ? "CM1 hold expired -> cooling"
                                   : (desired_local == 98) ? "CM1 hold expired -> frost"
                                                           : "CM1 hold expired -> standby";
            ESP_LOGI("supervisory",
                     "CM1 hold expired: next_after=%d, heating_req=%d, cooling_req=%d, base_target=%d -> desired=%d",
                     cm1_next_after, (int)heating_req, (int)cooling_req, base_target, desired_local);

            // Keep completed preflow while confirmation, flow or fresh water
            // samples are pending. Guards must pass on this tick to enter CM2.
            if (!oq_supervisory_state::hold_expired_heating_preflow(cm1_next_after, heating_flow_req, base_target)) {
              id(oq_cm1_until_ms) = 0;
              id(oq_cm1_next_after) = 0;
            }
          } else {
            // 3) Not in CM1 (or no CM1 window active) -> normal transition logic
            if (cm1_timer_expired) {
              id(oq_cm1_until_ms) = 0;
              id(oq_cm1_next_after) = 0;
            }

            if (cooling_req) {
              if (base_target == 5) {
                if (strcmp(cur_cm, "CM5") == 0) {
                  desired_local = 5;
                  cm_transition_reason = "cooling already active";
                } else {
                  start_cm1(5);
                  desired_local = 1;
                  cm_transition_reason = "cooling request waiting for CM1 hold";
                }
              } else {
                desired_local = 1;  // flow interlock holding state
                // Raw flow is normally still building when the pump first starts.
                // Only call it low flow after the configured fault delay has elapsed.
                cm1_event_reason = id(oq_lowflow_fault_active) ? openquatt_decision_log::REASON_FLOW_TOO_LOW
                                                               : openquatt_decision_log::REASON_FLOW_PREFLOW;
                cm_transition_reason = "cooling request held by flow interlock";
              }
            } else if (heating_preflow_req && !heating_req) {
              if (strcmp(cur_cm, "CM1") != 0) start_cm1(2);
              desired_local = 1;
              cm_transition_reason = "Power House demand confirmation overlaps heating preflow";
            } else if (leaving_boiler_only && heating_req && base_target == 2) {
              start_cm1(2);
              desired_local = 1;
              cm_transition_reason = "preflow after leaving boiler-only heating";
            } else if (heating_req) {
              const auto heating_mode = oq_hp_supervisory::decide_heating_mode({
                  current_cm_code,
                  base_target,
                  cm3_fallback_handover_wait,
                  cm4_resume_tracker.resume_mode(),
                  available_hp_count > 0,
                  power_house_active,
                  id(oq_aux_heat_source_present).state && id(oq_boiler_assist_enabled).state,
              });
              if (heating_mode.start_cm1_for_mode >= 0) {
                start_cm1(heating_mode.start_cm1_for_mode);
              }
              desired_local = heating_mode.desired_mode;
              // Support alone never resumes into CM3 (boiler assist), also not from CM4.
              if (external_support_only && desired_local == 3) desired_local = 2;
              cm_transition_reason = heating_mode.transition_reason;
              if (boiler_only_heating && heating_mode.flow_interlock_hold &&
                  boiler_only_block != FallbackBlockReason::FLOW_UNAVAILABLE &&
                  boiler_only_block != FallbackBlockReason::FLOW_INSUFFICIENT) {
                cm_transition_reason = "waiting for auxiliary-only handover";
                cm1_event_reason = boiler_only_block == FallbackBlockReason::HP_OUTPUT_STATE_UNSAFE
                                       ? openquatt_decision_log::REASON_HP_STOP_UNCONFIRMED
                                       : openquatt_decision_log::REASON_HEATING_REQUEST;
              } else if (heating_mode.flow_interlock_hold) {
                cm1_event_reason = id(oq_lowflow_fault_active) ? openquatt_decision_log::REASON_FLOW_TOO_LOW
                                                               : openquatt_decision_log::REASON_FLOW_PREFLOW;
              }
            } else {
              if (in_cm2 && power_house_active && heating_req_raw && openquatt_enabled && heating_enable_valid_now &&
                  heating_enable_selected_now && flow_ok && !id(oq_lowflow_fault_active) &&
                  !id(oq_water_temp_hard_trip_active) && !id(oq_cold_start_hp_blocked) && std::isfinite(supply_c) &&
                  !oq_manual_hp::owns_control() && id(oq_strategy_output_valid) &&
                  id(oq_strategy_output_source_code) == strategy_active_code &&
                  id(oq_strategy_output_updated_ms) != 0 && now_ms - id(oq_strategy_output_updated_ms) <= 30000U &&
                  !low_load.state.heat_latched) {
                const auto frequency = oq_frequency_runtime::capture();
                const uint64_t receipt_now = oq_sources::monotonic_ms();
                const uint32_t minimum_runtime_ms =
                    oq_supervisory_state::seconds_to_ms(oq_request::minimum_runtime_seconds(
                        id(oq_min_runtime_min).has_state(), id(oq_min_runtime_min).state, tick.hp_min_runtime_floor_s));
                const auto can_hold = [&](uint8_t hp, const auto& incident, const auto& receipts, uint32_t started_ms) {
                  const bool running = incident.running_confirmed && incident.available_for_start &&
                                       !incident.must_stop && receipts.working_mode.fresh(receipt_now, 30000) &&
                                       receipts.working_mode.value == 2.0f &&
                                       receipts.compressor_frequency.fresh(receipt_now, 30000) &&
                                       receipts.compressor_frequency.value > 0.0f;
                  return oq_supervisory_state::defer_power_house_low_load_stop(
                      low_load, p_req_w, frequency.frequency_allowed(hp == 1, 2, 1), running,
                      oq_request::min_runtime_window_active(now_ms, started_ms, minimum_runtime_ms));
                };
                const bool hp1_defrost_active =
                    id(hp1_defrost).state || id(hp1_4_way_valve).state || hp1_defrost_hold || hp1_defrost_observed;
                const bool hp1_can_hold = hp1_lvl > 0 && hp1_cmd_lvl > 0 && id(oq_actuator_hp1_req) > 0 &&
                                          hp1_heating && hp1_target_heating && !hp1_defrost_active &&
                                          can_hold(1, hp1_incidents, oq_sources::hp1, id(hp1_last_real_heat_start_ms));
#if OQ_TOPOLOGY_DUO
                const auto confirmed_idle = [&](const auto& incident, const auto& receipts) {
                  return incident.link_state == oq_incidents::LinkState::HEALTHY && incident.stop_confirmed &&
                         !incident.stop_confirmation_pending && !incident.stop_unconfirmed &&
                         !incident.running_confirmed && receipts.working_mode.fresh(receipt_now, 30000) &&
                         receipts.working_mode.value == 0.0f &&
                         receipts.compressor_frequency.fresh(receipt_now, 30000) &&
                         receipts.compressor_frequency.value == 0.0f;
                };
                const bool hp2_defrost_active =
                    id(hp2_defrost).state || id(hp2_4_way_valve).state || hp2_defrost_hold || hp2_defrost_observed;
                const bool hp2_can_hold = hp2_lvl > 0 && hp2_cmd_lvl > 0 && id(oq_actuator_hp2_req) > 0 &&
                                          hp2_heating && hp2_target_heating && !hp2_defrost_active &&
                                          can_hold(2, hp2_incidents, oq_sources::hp2, id(hp2_last_real_heat_start_ms));
                // A queued start, a stop in flight, or an unconfirmed peer
                // leaves the normal Duo transition in charge.
                const bool hp1_stopped = !hp1_active_guard && !hp1_defrost_active && hp1_cmd_lvl == 0 &&
                                         id(oq_actuator_hp1_req) == 0 && confirmed_idle(hp1_incidents, oq_sources::hp1);
                const bool hp2_stopped = !hp2_active_guard && !hp2_defrost_active && hp2_cmd_lvl == 0 &&
                                         id(oq_actuator_hp2_req) == 0 && confirmed_idle(hp2_incidents, oq_sources::hp2);
                power_house_low_load_hold_hp = oq_supervisory_state::select_power_house_low_load_hold_hp(
                    this->power_house_low_load_hold_hp_, hp1_can_hold, hp2_can_hold, hp1_stopped, hp2_stopped);
#else
                power_house_low_load_hold_hp = hp1_can_hold ? 1 : 0;
#endif
              }
              if (power_house_low_load_hold_hp != 0) {
                desired_local = 2;
                cm_transition_reason = "Power House low load: waiting for minimum runtime";
              } else if (strcmp(cur_cm, "CM2") == 0 || strcmp(cur_cm, "CM3") == 0 || strcmp(cur_cm, "CM4") == 0 ||
                         strcmp(cur_cm, "CM5") == 0) {
                start_cm1(0);  // postflow to CM0
                desired_local = 1;
                cm_transition_reason = "postflow before standby";
              } else {
                desired_local = (base_target == 98) ? 98 : 0;
                cm_transition_reason = (desired_local == 98) ? "frost protection" : "no thermal demand";
              }
            }
          }

          // Safety: never leave CM1 to CM0/CM98 while any HP still reports/targets activity.
          // Keep CM1 (pump-on holding state) until both HPs are effectively idle.
          if (oq_supervisory_state::hold_cm1_until_hp_idle(strcmp(cur_cm, "CM1") == 0, desired_local,
                                                           circulation_hp_active || actuator_request_active)) {
            desired_local = 1;
          }

          // CM3 is the sole boiler-assist owner for both heating strategies.
          // Transport selection affects availability, never strategy intent.
          const int cm_now = (strcmp(cur_cm, "CM4") == 0)    ? 4
                             : (strcmp(cur_cm, "CM3") == 0)  ? 3
                             : (strcmp(cur_cm, "CM2") == 0)  ? 2
                             : (strcmp(cur_cm, "CM5") == 0)  ? 5
                             : (strcmp(cur_cm, "CM1") == 0)  ? 1
                             : (strcmp(cur_cm, "CM98") == 0) ? 98
                                                             : 0;
          const bool boiler_assist_enabled = id(oq_aux_heat_source_present).state && id(oq_boiler_assist_enabled).state;
          const bool opentherm_selected =
              id(oq_boiler_connection).has_state() && id(oq_boiler_connection).current_option() == "OpenTherm";
          const bool boiler_transport_available =
              !opentherm_selected || (tick.otb_supported && id(oq_otb_link_available_state));
          const bool strategy_output_current =
              oq_boiler::strategy_output_is_current(id(oq_strategy_output_valid), id(oq_strategy_output_source_code),
                                                    (uint8_t)strategy_active_code, id(oq_strategy_output_updated_ms));
          const float rated_boiler_w = id(oq_boiler_rated_heat_power).state;
          const bool boiler_strategy_command_available =
              strategy_output_current && (!power_house_active || (!isnan(id(oq_strategy_requested_power_w)) &&
                                                                  !isnan(id(oq_strategy_hp_expected_power_w)) &&
                                                                  !isnan(rated_boiler_w) && rated_boiler_w > 0.0f));
          const bool boiler_assist_available = boiler_assist_enabled && boiler_transport_available &&
                                               (cold_start_assist_requested || boiler_strategy_command_available);
          // The optional defrost assist does not depend on normal boiler
          // assist. With its setting off both values below stay false and
          // every branch that reads them is dead.
          const bool defrost_assist_available = defrost_assist_requested && boiler_transport_available;
          // CM3 that this tick still holds for the defrost assist only.
          const bool defrost_assist_owned = id(oq_defrost_assist_active) && cm_now == 3;
          if (heating_strategy_active && (boiler_assist_available || defrost_assist_available) && !fallback_requested &&
              !boiler_only_heating && !leaving_boiler_only && !no_hp_available_confirmed &&
              power_house_low_load_hold_hp == 0 && !external_support_only) {
            bool need_on = false;
            bool ok_off = true;
            const char* promote_reason = "boiler assist promoted to CM3";
            const char* demote_reason = "boiler assist cleared, demoting to CM2";

            if (!boiler_assist_available) {
              // Defrost assist only: normal assist has no need of its own.
            } else if (cold_start_assist_requested) {
              need_on = true;
              ok_off = false;
              promote_reason = "cold water start promoted to CM3";
              demote_reason = "cold water start released, demoting to CM2";
            } else if (power_house_active) {
              const auto assist = oq_boiler::power_house_assist(id(oq_P_deficit_w), id(oq_cm3_deficit_on_w).state,
                                                                id(oq_cm3_deficit_off_w).state);
              need_on = assist.need_on;
              ok_off = assist.okay_off;
              promote_reason = "power-house deficit promoted to CM3";
              demote_reason = "power-house deficit cleared, demoting to CM2";
            } else if (heating_curve_active) {
              const auto assist = oq_boiler::heating_curve_assist(
                  heating_req, id(oq_strategy_hp_saturated), id(oq_strategy_supply_target_temp),
                  id(oq_system_supply_temp).state, tick.cm3_curve_on_delta_c, tick.cm3_curve_off_delta_c);
              need_on = assist.need_on;
              ok_off = assist.okay_off;
              promote_reason = "heating-curve saturation promoted to CM3";
              demote_reason = "heating-curve target recovered, demoting to CM2";
            }

            const uint32_t T_ON_MS = (uint32_t)(tick.cm3_promote_s * 1000UL);
            const uint32_t T_OFF_MS = (uint32_t)(tick.cm3_demote_s * 1000UL);
            const uint32_t MIN_CM3_MS = (uint32_t)(tick.cm3_min_run_s * 1000UL);
            const uint32_t MIN_CM2_MS = (uint32_t)(tick.cm2_min_run_s * 1000UL);

            if (cold_start_assist_requested && (desired_local == 2 || cm_now == 2 || cm_now == 3 || cm_now == 4)) {
              desired_local = 3;
              id(oq_cold_start_assist_active) = true;
              id(oq_cm3_need_since_ms) = 0;
              id(oq_cm3_demote_since_ms) = 0;
              cm_transition_reason = promote_reason;
            } else if (defrost_assist_available && desired_local == 2 &&
                       ((cm_now == 2 && any_hp_defrost_reported) || defrost_assist_owned ||
                        (cm_now == 3 && !boiler_assist_available))) {
              // The defrost dip is immediate, so the normal promotion delay
              // does not apply. The assist session carries its own
              // anti-cycling instead (confirm, minimum run and rearm time in
              // oq_boiler_defrost_assist). A CM3 that normal assist already
              // owns is left to the normal logic below. Only a current report
              // promotes from CM2: the release time holds a CM3 that the
              // defrost already owns, it never starts the boiler afterwards.
              desired_local = 3;
              id(oq_defrost_assist_active) = true;
              id(oq_cm3_need_since_ms) = 0;
              id(oq_cm3_demote_since_ms) = 0;
              cm_transition_reason = "defrost assist promoted to CM3";
            } else if (defrost_assist_owned) {
              // The assist ended, or an upstream decision chose another mode.
              // Yield at once and keep that decision: a defrost-owned CM3
              // never continues as normal assist, which must meet its own
              // promotion conditions again from CM2.
              id(oq_cm3_need_since_ms) = 0;
              id(oq_cm3_demote_since_ms) = 0;
              if (desired_local == 2) cm_transition_reason = "defrost assist released, demoting to CM2";
            } else if (boiler_assist_available && cm_now == 2) {
              if (now_ms - id(oq_cm_last_change_ms) >= MIN_CM2_MS) {
                if (need_on) {
                  if (id(oq_cm3_need_since_ms) == 0) id(oq_cm3_need_since_ms) = now_ms;
                  if (now_ms - id(oq_cm3_need_since_ms) >= T_ON_MS) {
                    desired_local = 3;
                    id(oq_cm3_need_since_ms) = 0;
                    id(oq_cm3_demote_since_ms) = 0;
                    cm_transition_reason = promote_reason;
                  }
                } else {
                  id(oq_cm3_need_since_ms) = 0;
                }
              }
            } else if (boiler_assist_available && cm_now == 3) {
              const bool minimum_run_elapsed = now_ms - id(oq_cm_last_change_ms) >= MIN_CM3_MS;
              bool demote_confirmation_elapsed = false;
              if (minimum_run_elapsed) {
                if (ok_off) {
                  if (id(oq_cm3_demote_since_ms) == 0) id(oq_cm3_demote_since_ms) = now_ms;
                  demote_confirmation_elapsed = now_ms - id(oq_cm3_demote_since_ms) >= T_OFF_MS;
                } else {
                  id(oq_cm3_demote_since_ms) = 0;
                }
              } else {
                id(oq_cm3_demote_since_ms) = 0;
              }
              if (oq_boiler::cm3_should_hold(minimum_run_elapsed, ok_off, demote_confirmation_elapsed)) {
                desired_local = 3;
              } else if (defrost_assist_available && desired_local == 2) {
                // Normal assist is done while a defrost is still assisted:
                // hand CM3 over without a boiler off/on cycle through CM2.
                desired_local = 3;
                id(oq_defrost_assist_active) = true;
                id(oq_cm3_need_since_ms) = 0;
                id(oq_cm3_demote_since_ms) = 0;
                cm_transition_reason = "normal boiler assist cleared, defrost assist keeps CM3";
              } else {
                desired_local = 2;
                id(oq_cm3_need_since_ms) = 0;
                id(oq_cm3_demote_since_ms) = 0;
                cm_transition_reason = demote_reason;
              }
            } else {
              id(oq_cm3_need_since_ms) = 0;
              id(oq_cm3_demote_since_ms) = 0;
            }
          } else {
            id(oq_cm3_need_since_ms) = 0;
            id(oq_cm3_demote_since_ms) = 0;
            if (cm_now == 3 && heating_req && base_target == 2 && !cm3_fallback_handover_wait) {
              desired_local = 2;
              if (defrost_assist_owned && boiler_transport_available) {
                cm_transition_reason = "defrost assist released, demoting to CM2";
              } else if (!boiler_assist_enabled && !defrost_assist_owned) {
                cm_transition_reason = "boiler/CV assist disabled, returning to CM2";
              } else if (!boiler_transport_available) {
                cm_transition_reason = "selected boiler transport unavailable, returning to CM2";
              } else {
                cm_transition_reason = "heating strategy unavailable for boiler assist, returning to CM2";
              }
            }
          }

          if (!boiler_only_heating && cold_start_released_now && id(oq_cold_start_assist_active) && cm_now == 3) {
            desired_local = 2;
            id(oq_cm3_need_since_ms) = 0;
            id(oq_cm3_demote_since_ms) = 0;
            cm_transition_reason = "cold water start reached release temperature";
          }
          if (!cold_start_assist_requested || desired_local != 3) {
            id(oq_cold_start_assist_active) = false;
          }
          if (!defrost_assist_requested || desired_local != 3) {
            id(oq_defrost_assist_active) = false;
          }
        }
      }
      // Honor the same circulation hold for automatic and forced CM0/CM98.
      // After prolonged link loss, cached feedback and commands cannot keep CM1 latched.
      if (oq_supervisory_state::standby_requires_postflow(
              desired_local, circulation_hp_active || actuator_request_active || this->compressor_postflow_active_)) {
        desired_local = 1;
        cm_transition_reason = "postflow waiting for confirmed compressor stop";
      }
      cm4_resume_tracker.finish_after_decision(heating_req,
                                               cooling_req || frost || commissioning_in_progress || override_active,
                                               fallback_requested, available_hp_count > 0);
      return desired_local;
    };
    const int desired = resolve_desired_cm();
    // Overrides, commissioning and standby paths leave CM3 without passing the
    // assist bookkeeping above, so the ownership flag never outlives CM3.
    if (desired != 3) id(oq_defrost_assist_active) = false;
    if (this->power_house_low_load_hold_hp_ != power_house_low_load_hold_hp) {
      this->power_house_low_load_hold_hp_ = power_house_low_load_hold_hp;
      id(oq_heat_last_loop_ms) = 0;
    }
    this->heating_gate_reason_ = 0;
    if (desired != 2 && desired != 3) {
      if (stop_override_active)
        this->heating_gate_reason_ = openquatt_decision_log::REASON_SUPERVISORY_OVERRIDE;
      else if (thermal_req && (id(oq_lowflow_fault_active) || flow_low))
        this->heating_gate_reason_ = openquatt_decision_log::REASON_HEATING_FLOW_LIMIT;
      else if (desired == 98)
        this->heating_gate_reason_ = openquatt_decision_log::REASON_FROST_PROTECTION;
      else if (cold_start_blocked && heating_req)
        this->heating_gate_reason_ = openquatt_decision_log::REASON_HEATING_CENTRAL_PAUSE;
    }
    const char* desired_cm = cm_code_to_id(desired);
    const bool next_mode_owns_boiler = desired == 3 || desired == 4 ||
                                       (desired == 100 && id(oq_commissioning_active) &&
                                        id(oq_commissioning_task_code) == oq_commissioning::TASK_BOILER_POWER_TEST);
    const bool current_mode_owns_boiler =
        strcmp(cur_cm, "CM3") == 0 || strcmp(cur_cm, "CM4") == 0 ||
        (strcmp(cur_cm, "CM100") == 0 &&
         (id(oq_boiler_command_source_code) == oq_boiler::COMMAND_SOURCE_COMMISSIONING ||
          id(oq_boiler_output_request)));
    const bool boiler_only_active = desired == 4 && boiler_only_allowed;
    if (boiler_only_active) cm_transition_reason = "auxiliary-only heating permitted";
    const bool boiler_only_owner_changed = was_boiler_only != boiler_only_active;
    if ((boiler_only_owner_changed || !next_mode_owns_boiler) &&
        (current_mode_owns_boiler || id(oq_boiler_output_request))) {
      // Withdraw at the ownership edge itself. The staggered dispatcher
      // must not leave R1 or OpenTherm honoring the previous mode for up
      // to another boiler-control cadence.
      id(oq_boiler_command_valid) = false;
      id(oq_boiler_command_demand_present) = false;
      id(oq_boiler_command_heat_request) = false;
      id(oq_boiler_command_requested_power_w) = NAN;
      id(oq_boiler_command_target_temperature_c) = NAN;
      id(oq_boiler_command_source_code) = oq_boiler::COMMAND_SOURCE_NONE;
      id(oq_boiler_command_strategy_code) = 0;
      id(oq_boiler_command_updated_ms) = now_ms;
      if (id(oq_boiler_output_request)) {
        id(oq_boiler_output_last_change_ms) = now_ms;
      }
      id(oq_boiler_output_request) = false;
      id(oq_boiler_output_target_temperature_c) = NAN;
      id(oq_boiler_transport_active) = false;
      id(oq_boiler_block_reason_code) = oq_boiler::BLOCK_NO_HEAT_REQUEST;
      id(boiler_relay).turn_off();
      shutdown_boiler_transport_();
    }
    id(oq_boiler_only_active) = boiler_only_active;
    id(oq_control_mode_code) = desired;
    id(oq_incident_manager)
        .set_fallback_status(fallback_requested, desired == 4 && !boiler_only_active,
                             fallback_requested ? static_cast<uint8_t>(fallback_decision.block_reason)
                                                : static_cast<uint8_t>(oq_hp_fallback::FallbackBlockReason::NONE),
                             boiler_only_active);
    const bool manual_energy_purpose = desired == 100 && oq_manual_hp::owns_control();
    const int manual_hp1_energy_mode = manual_energy_purpose ? id(oq_manual_hp1_mode_code) : 0;
#if OQ_TOPOLOGY_DUO
    const int manual_hp2_energy_mode = manual_energy_purpose ? id(oq_manual_hp2_mode_code) : 0;
#else
    const int manual_hp2_energy_mode = 0;
#endif
    id(oq_cooling_energy_session_active) =
        oq_energy::cooling_energy_purpose(id(oq_cooling_energy_session_active), desired, id(oq_cm1_next_after),
                                          heating_req, cooling_req, manual_hp1_energy_mode, manual_hp2_energy_mode);
    // -------------------------------------------------
    // 5) Publish CM (writes-only-on-change)
    // -------------------------------------------------
    static uint32_t cm1_hold_started_ms = 0;
    static uint8_t cm1_hold_reason = openquatt_decision_log::REASON_UNKNOWN;
    static bool cm_event_baseline_ready = false;
    // A normal preflow can turn into a real low-flow block while CM1 remains
    // active. Preserve that promotion so the eventual clear event explains
    // that a start blockade was lifted instead of reporting a normal preflow.
    if (id(oq_control_mode).state == "CM1" && id(oq_lowflow_fault_active) &&
        cm1_hold_reason == openquatt_decision_log::REASON_FLOW_PREFLOW) {
      cm1_hold_reason = openquatt_decision_log::REASON_FLOW_TOO_LOW;
    }
    if (id(oq_control_mode).state != desired_cm) {
      const std::string previous_cm = id(oq_control_mode).state;
      const int previous_cm_code = cm_id_to_code(previous_cm);
      id(oq_control_mode).publish_state(desired_cm);
      ESP_LOGI("supervisory", "ControlMode transition: %s -> %s (%s)",
               previous_cm.empty() ? "(unset)" : previous_cm.c_str(), desired_cm, cm_transition_reason.c_str());
      if (cm_event_baseline_ready && !previous_cm.empty()) {
        static const oq_hp_supervisory::ControlModeLogCodes log_codes{
            {
                openquatt_decision_log::REASON_UNKNOWN,
                openquatt_decision_log::REASON_BOILER_FALLBACK,
                openquatt_decision_log::REASON_HP_RECOVERED,
                openquatt_decision_log::REASON_FALLBACK_BLOCKED,
                openquatt_decision_log::REASON_COMMISSIONING,
                openquatt_decision_log::REASON_SUPERVISORY_OVERRIDE,
                openquatt_decision_log::REASON_FROST_PROTECTION,
                openquatt_decision_log::REASON_COOLING_REQUEST,
                openquatt_decision_log::REASON_HEATING_REQUEST,
                openquatt_decision_log::REASON_COOLING_REQUEST_CLEARED,
                openquatt_decision_log::REASON_HEATING_REQUEST_CLEARED,
                openquatt_decision_log::REASON_HP_RECOVERY_WAIT,
            },
            {
                openquatt_decision_log::SEVERITY_NORMAL,
                openquatt_decision_log::SEVERITY_LIMITED,
                openquatt_decision_log::SEVERITY_FAULT,
            },
            {
                openquatt_decision_log::STATE_IDLE,
                openquatt_decision_log::STATE_STANDBY,
                openquatt_decision_log::STATE_ACTIVE,
                openquatt_decision_log::STATE_FALLBACK,
            },
        };
        const auto transition_log = oq_hp_supervisory::classify_control_mode_transition(
            {
                previous_cm_code,
                desired,
                fallback_requested,
                cm_transition_reason.rfind("supervisory override", 0) == 0,
                cm1_event_reason,
                was_boiler_only,
                id(oq_boiler_only_active),
            },
            log_codes);
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_CONTROL_MODE_CHANGE, openquatt_decision_log::SUBJECT_SYSTEM,
                  transition_log.reason, transition_log.severity, (uint8_t)desired, transition_log.from_state,
                  transition_log.to_state, (int16_t)previous_cm_code, (int16_t)desired);
      }
      // DEBUG-RUNTIME: anchor CM dwell timers on actual mode transitions.
      id(oq_cm_last_change_ms) = now_ms;
      if (desired == 2) {
        id(oq_cm2_entered_ms) = now_ms;
      }
      auto is_cm1_log_reason = [](uint8_t reason) -> bool {
        return reason == openquatt_decision_log::REASON_FLOW_PREFLOW ||
               reason == openquatt_decision_log::REASON_FLOW_POSTFLOW ||
               reason == openquatt_decision_log::REASON_FLOW_TOO_LOW;
      };
      const bool was_cm1 = (previous_cm == "CM1");
      const bool is_cm1 = (desired == 1);
      if (!was_cm1 && is_cm1 && is_cm1_log_reason(cm1_event_reason)) {
        cm1_hold_started_ms = now_ms;
        cm1_hold_reason = cm1_event_reason;
        const uint8_t hold_severity = cm1_hold_reason == openquatt_decision_log::REASON_FLOW_TOO_LOW
                                          ? openquatt_decision_log::SEVERITY_LIMITED
                                          : openquatt_decision_log::SEVERITY_NORMAL;
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_FLOW_HOLD_START, openquatt_decision_log::SUBJECT_SYSTEM,
                  cm1_hold_reason, hold_severity, 1, openquatt_decision_log::STATE_STANDBY,
                  openquatt_decision_log::STATE_LIMITED, (int16_t)id(oq_cm1_next_after));
      } else if (was_cm1 && !is_cm1 && is_cm1_log_reason(cm1_hold_reason)) {
        uint16_t duration_s = 0;
        if (cm1_hold_started_ms != 0) {
          const uint32_t elapsed_s = (now_ms - cm1_hold_started_ms) / 1000UL;
          duration_s = elapsed_s > UINT16_MAX ? UINT16_MAX : (uint16_t)elapsed_s;
        }
        const uint8_t next_state =
            desired == 0 ? openquatt_decision_log::STATE_STANDBY : openquatt_decision_log::STATE_ACTIVE;
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_FLOW_HOLD_CLEAR, openquatt_decision_log::SUBJECT_SYSTEM,
                  cm1_hold_reason, openquatt_decision_log::SEVERITY_NORMAL, 1, openquatt_decision_log::STATE_LIMITED,
                  next_state, (int16_t)desired, 0, 0, duration_s);
        cm1_hold_started_ms = 0;
        cm1_hold_reason = openquatt_decision_log::REASON_UNKNOWN;
      }
      static uint32_t cm98_started_ms = 0;
      const bool was_cm98 = (previous_cm == "CM98");
      const bool is_cm98 = (desired == 98);
      if (!was_cm98 && is_cm98) {
        cm98_started_ms = now_ms;
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_FROST_PROTECTION_START, openquatt_decision_log::SUBJECT_SYSTEM,
                  openquatt_decision_log::REASON_FROST_PROTECTION, openquatt_decision_log::SEVERITY_LIMITED, 98,
                  openquatt_decision_log::STATE_STANDBY, openquatt_decision_log::STATE_ACTIVE);
      } else if (was_cm98 && !is_cm98) {
        uint16_t duration_s = 0;
        if (cm98_started_ms != 0) {
          const uint32_t elapsed_s = (now_ms - cm98_started_ms) / 1000UL;
          duration_s = elapsed_s > UINT16_MAX ? UINT16_MAX : (uint16_t)elapsed_s;
        }
        cm98_started_ms = 0;
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_FROST_PROTECTION_CLEAR, openquatt_decision_log::SUBJECT_SYSTEM,
                  openquatt_decision_log::REASON_FROST_PROTECTION, openquatt_decision_log::SEVERITY_NORMAL, 98,
                  openquatt_decision_log::STATE_ACTIVE, openquatt_decision_log::STATE_STANDBY, 0, 0, 0, duration_s);
      }
    }
    cm_event_baseline_ready = true;
    static std::string last_control_mode_label;
    publish_text_if_changed(id(oq_control_mode_label),
                            id(oq_boiler_only_active) ? "CM4 - Heating - Boiler only" : cm_code_to_label(desired),
                            last_control_mode_label);

    auto apply_silent_window = [&]() -> void {
      // Silent window + diagnostics + low-noise mode selection.
      bool silent_active = false;
      const std::string silent_override =
          id(oq_silent_mode_override).active_index().has_value()
              ? id(oq_silent_mode_override).at(id(oq_silent_mode_override).active_index().value()).value()
              : std::string("Schedule");

      std::string now_hhmm = "invalid";
      if (time_valid) {
        char buf[8];
        snprintf(buf, sizeof(buf), "%02d:%02d", now_time.hour, now_time.minute);
        now_hhmm = std::string(buf);
      }
      static std::string last_now_hhmm;
      publish_text_if_changed(id(oq_time_now_hhmm), now_hhmm, last_now_hhmm);

      auto s = id(oq_silent_start_time).state_as_esptime();
      auto e = id(oq_silent_end_time).state_as_esptime();
      char win_buf[16];
      snprintf(win_buf, sizeof(win_buf), "%02d:%02d-%02d:%02d", s.hour, s.minute, e.hour, e.minute);
      std::string window_hhmm(win_buf);
      static std::string last_window_hhmm;
      publish_text_if_changed(id(oq_silent_window_hhmm), window_hhmm, last_window_hhmm);

      const oq_supervisory_state::SilentOverride override_mode =
          silent_override == "On"    ? oq_supervisory_state::SilentOverride::ON
          : silent_override == "Off" ? oq_supervisory_state::SilentOverride::OFF
                                     : oq_supervisory_state::SilentOverride::SCHEDULE;
      const auto silent =
          oq_supervisory_state::silent_window(time_valid, now_time.hour * 60 + now_time.minute, s.hour * 60 + s.minute,
                                              e.hour * 60 + e.minute, override_mode);
      silent_active = silent.active;
      const std::string silent_status(silent.status);

      static std::string last_silent_status;
      publish_text_if_changed(id(oq_silent_status), silent_status, last_silent_status);

      static bool last_time_valid = false;
      if (time_valid && !last_time_valid) {
        id(oq_silent_active).publish_state(silent_active);
      }
      last_time_valid = time_valid;

      if (id(oq_silent_active).state != silent_active) {
        id(oq_silent_active).publish_state(silent_active);
      }

      // Manual HP service must exercise the requested compressor behavior
      // without the scheduled low-noise policy. Restore it automatically
      // when the service task releases ownership.
      const bool hp_silent_active = silent_active && !oq_manual_hp::owns_control();
      const char* silent_opt = hp_silent_active ? "On" : "Off";
      set_select_option(id(hp1_low_noise_mode), silent_opt);
#if OQ_TOPOLOGY_DUO
      set_select_option(id(hp2_low_noise_mode), silent_opt);
#endif
    };

    auto apply_sticky_pump_policy = [&]() -> void {
      // Sticky Pump Protection (CM0-only) + pump/PWM ownership.
      const bool in_cm0 = (strcmp(desired_cm, "CM0") == 0);
      const uint32_t sticky_wait_ms = oq_supervisory_state::seconds_to_ms(tick.cm0_sticky_wait_s);
      const uint32_t sticky_run_ms = oq_supervisory_state::seconds_to_ms(tick.cm0_sticky_run_s);
      const auto sticky = oq_supervisory_state::update_sticky_pump(
          now_ms, in_cm0, sticky_wait_ms, sticky_run_ms,
          {id(oq_cm0_since_ms) != 0, id(oq_cm0_since_ms), id(oq_sticky_until_ms)});
      id(oq_cm0_since_ms) = sticky.state.cm0_timing ? sticky.state.cm0_since_ms : 0;
      id(oq_sticky_until_ms) = sticky.state.active_until_ms;
      if (sticky.started) {
        const uint32_t sticky_duration_s_raw = sticky_run_ms / 1000UL;
        const uint16_t sticky_duration_s =
            sticky_duration_s_raw > UINT16_MAX ? UINT16_MAX : (uint16_t)sticky_duration_s_raw;
        id(oq_decision_log)
            .emit(openquatt_decision_log::EVENT_STICKY_PUMP_RUN, openquatt_decision_log::SUBJECT_PUMP,
                  openquatt_decision_log::REASON_STICKY_PROTECTION, openquatt_decision_log::SEVERITY_NORMAL, 0,
                  openquatt_decision_log::STATE_STANDBY, openquatt_decision_log::STATE_ACTIVE, 0, 0, 0,
                  sticky_duration_s);
      }
      if (in_cm0) publish_binary_if_changed(id(oq_sticky_active), sticky.active);

      const bool sticky_active = in_cm0 && sticky.active;
      const bool cm100_task_active =
          (strcmp(desired_cm, "CM100") == 0) && (id(oq_commissioning_task_code) != oq_commissioning::TASK_NONE);
      // Pump failsafe: never stop circulation while any HP is still active.
      // CM100 idle is a service stand, not an active circulation mode.
      const bool pump_on = (strcmp(desired_cm, "CM0") != 0 && strcmp(desired_cm, "CM100") != 0) || cm100_task_active ||
                           sticky_active || (in_cm0 ? circulation_hp_active : any_hp_active_guard);
      set_select_option(id(hp1_set_pump_mode), pump_on ? "On" : "Off");
#if OQ_TOPOLOGY_DUO
      set_select_option(id(hp2_set_pump_mode), pump_on ? "On" : "Off");
#endif

      if (strcmp(desired_cm, "CM0") == 0) {
        // Active HP/defrost keeps the relay On in CM0, so PWM must circulate too.
        const float target_pwm =
            oq_defrost::cm0_pump_target(sticky_active, circulation_hp_active, tick.sticky_pwm, tick.cm0_pump_stop_ipwm);
        set_number_value(id(hp1_pump_speed), target_pwm, 1.0f);
#if OQ_TOPOLOGY_DUO
        set_number_value(id(hp2_pump_speed), target_pwm, 1.0f);
#endif
      } else {
        publish_binary_if_changed(id(oq_sticky_active), false);
      }
    };

    apply_silent_window();
    apply_sticky_pump_policy();
  }

 private:
  template <typename Incident>
  void update_economic_request_(uint32_t now_ms, uint32_t loop_s, uint32_t otb_timeout_ms, uint64_t inlet_timeout_ms,
                                int strategy, bool heat_request, bool other_mode, const Incident& hp1
#if OQ_TOPOLOGY_DUO
                                ,
                                const Incident& hp2
#endif
  ) {
    using Request = oq_boiler_only_runtime::EconomicRequest;
    auto& request = oq_boiler_only_runtime::economic_request;
    request = Request::NONE;
    if (!oq_boiler_only_runtime::economic_selected() || !id(oq_enabled).state ||
        !id(oq_aux_heat_source_present).state || (strategy != 2 && strategy != 3) || other_mode ||
        (id(heating_enable_valid).state && !id(heating_enable_selected).state) || id(oq_commissioning_active) ||
        id(oq_commissioning_request_pending) || oq_manual_hp::owns_control()) {
      economic_choice_.reset();
      return;
    }
    const bool opentherm = id(oq_boiler_connection).current_option() == "OpenTherm";
    if (!id(oq_boiler_connection).has_state() || !id(heating_enable_valid).state ||
        id(oq_runtime_polling_paused).state || id(oq_boiler_runtime_pause_state) ||
        id(oq_boiler_connection_mismatch_state) || (opentherm && !id(oq_otb_link_available_state)) ||
        id(oq_lowflow_fault_active) || id(oq_water_temp_boiler_inhibit_active) ||
        id(oq_system_water_temp_hard_trip_active) ||
        oq_heating_support::request_current(id(oq_heating_external_support_request),
                                            id(oq_heating_external_support_updated_ms), now_ms) ||
        (strategy == 2 && !id(oq_strategy_output_valid)) || id(oq_strategy_output_source_code) != strategy ||
        now_ms - id(oq_strategy_output_updated_ms) > (loop_s + 30U) * 1000U ||
        !oq_boiler_only_runtime::boiler_fault_free(opentherm)) {
      economic_choice_.block();
      return;
    }

    const auto rates = id(oq_energy_history_endpoint).current_heating_rates();
    const bool rates_available =
        rates.electricity != oq_economic_heat::costs::NO_PRICE && rates.gas != oq_economic_heat::costs::NO_PRICE;
    const bool defrosting = oq_supervisory_safety_runtime::heat_pump_defrost_reported();
    const bool gas_active = id(oq_boiler_only_active);
    if (id(oq_outside_temp_selected_hold_active) || !oq_boiler_only_runtime::supply_measurement_live(opentherm) ||
        !oq_boiler_only_runtime::boiler_status_allows_takeover(opentherm, now_ms, otb_timeout_ms)) {
      if (heat_request && rates_available && !defrosting) {
        if (economic_choice_.wait_for_measurement(now_ms, gas_active)) request = Request::HOLD;
      } else {
        economic_choice_.block();
      }
      return;
    }

    if (!heat_request) {
      // A dispatch-valid snapshot can still lack a confirmed demand decision.
      const bool confirmed = strategy == 2 ? oq_heating_curve_runtime::runtime().demand_end_confirmed()
                                           : oq_power_house_runtime::runtime().demand_end_confirmed();
      economic_choice_.no_demand(confirmed);
      return;
    }

    if (!rates_available) {
      economic_choice_.block();
      return;
    }

    const float outside = id(outside_temp_selected).state;
    const float supply = strategy == 2 ? id(oq_strategy_supply_target_temp) : id(oq_system_supply_temp).state;
    const float demand = strategy == 3 ? id(oq_strategy_requested_power_w) : 0.0f;
    if (!std::isfinite(outside) || !std::isfinite(supply) || !std::isfinite(demand) ||
        (strategy == 3 && (demand <= 0.0f || !(demand <= id(oq_boiler_rated_heat_power).state) ||
                           !std::isfinite(oq_boiler_only_runtime::power_house_inlet_c(inlet_timeout_ms))))) {
      economic_choice_.block();
      return;
    }

    const auto frequency = oq_frequency_runtime::capture();
    const auto best_point = [&](bool first, const auto& incident, int index, float target) {
      oq_water_performance::Prediction best;
      if (!oq_hp_operation::allows(index) || incident.link_state == oq_incidents::LinkState::BOOTSTRAP ||
          incident.confirmed_link_loss_active || incident.fault_active)
        return best;
      for (int level = 1; level <= frequency.automatic_level_limit(first, 2); ++level) {
        if (!frequency.frequency_allowed(first, 2, level)) continue;
        const auto candidate = oq_water_performance::observed(
            frequency.performance_variant(first), frequency.automatic_frequency_hz(first, 2, level), outside, supply);
        if (!candidate.valid() || candidate.thermal_w <= 0 || candidate.electrical_w <= 0) continue;
        // For Stooklijn, compare at its water target and the most efficient
        // permitted point. Power House additionally needs comparable capacity.
        if (target > 0) {
          if (candidate.thermal_w >= target && (!best.valid() || candidate.electrical_w < best.electrical_w))
            best = candidate;
        } else if (!best.valid() || candidate.thermal_w / candidate.electrical_w > best.thermal_w / best.electrical_w) {
          best = candidate;
        }
      }
      return best;
    };

    const auto first = best_point(true, hp1, 1, demand);
    const auto cop = [](const auto& point) { return point.valid() ? point.thermal_w / point.electrical_w : 0.0f; };
    float reference_cop = cop(first);
#if OQ_TOPOLOGY_DUO
    const auto second = best_point(false, hp2, 2, demand);
    reference_cop = std::max(reference_cop, cop(second));
    if (demand > 0.0f) {
      const auto a = best_point(true, hp1, 1, demand * 0.5f);
      const auto b = best_point(false, hp2, 2, demand * 0.5f);
      if (a.valid() && b.valid())
        reference_cop = std::max(reference_cop, (a.thermal_w + b.thermal_w) / (a.electrical_w + b.electrical_w));
    }
#endif
    // Keep counting a valid price advantage during defrost. The normal
    // handover still requires fresh confirmation that all heat pumps stopped.
    const bool defer_gas = defrosting || (!gas_active && oq_boiler_only_runtime::domestic_hot_water_active(opentherm));
    if (economic_choice_.select(now_ms, rates.electricity, rates.gas, reference_cop, defer_gas))
      request = Request::HEAT;
  }

  oq_economic_heat::SourceChoice economic_choice_;
  uint8_t heating_gate_reason_{0};
  oq_boiler_defrost_assist::State defrost_assist_state_;
  bool defrost_assist_first_tick_{true};
  bool compressor_postflow_active_{false};
  oq_supervisory_state::CompressorPostflowGuard hp1_postflow_guard_;
#if OQ_TOPOLOGY_DUO
  oq_supervisory_state::CompressorPostflowGuard hp2_postflow_guard_;
#endif
  uint8_t power_house_low_load_hold_hp_{0};
  oq_hp_fallback::FallbackBlockReason boiler_only_block_{oq_hp_fallback::FallbackBlockReason::NONE};
  bool external_support_only_{false};
  bool house_heating_request_{false};
  oq_cold_start::WaterProbe hp1_water_probe_;
#if OQ_TOPOLOGY_DUO
  oq_cold_start::WaterProbe hp2_water_probe_;
#endif
  static void shutdown_boiler_transport_() {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    id(oq_otb_ch_enable).turn_off();
    auto call = id(oq_otb_t_set_command).make_call();
    call.set_value(0.0f);
    call.perform();
#endif
  }
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_supervisory_state_runtime
#endif
