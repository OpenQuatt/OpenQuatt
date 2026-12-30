#pragma once

#include "oq_hp_operation.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include "esphome/components/openquatt_decision_log/OpenQuattHeatingStop.h"
#include "esphome/components/openquatt_debug_recorder/warmup_diagnostics.h"
#include "esphome/components/openquatt_entities/OpenQuattEntities.h"

#include "../diagnostics/oq_pump_ipwm_feedback.h"
#include "../performance/hp_perf_frequency.h"
#include "../performance/oq_energy_logic.h"
#include "../performance/oq_water_performance_runtime.h"
#include "oq_boiler_only_runtime.h"
#include "oq_compressor_frequency_runtime.h"
#include "oq_heat_intent_runtime.h"
#include "oq_power_house_tick_core.h"
#include "esphome/components/openquatt_incident_manager/OpenQuattRestartHandoff.h"
#include "oq_power_house_demand_logic.h"
#include "oq_power_house_warmup_policy.h"
#include "oq_power_house_dispatch_runtime.h"
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
#include <atomic>
#include "oq_ph_shadow_demand_types.h"
#endif
#include "oq_sensor_source_runtime.h"
#include "oq_power_house_dispatch_logic.h"
#include "../service/tasks/oq_manual_hp_logic.h"
#include "oq_power_house_defrost_recovery_logic.h"
#include "oq_thermal_request_logic.h"
#include "oq_power_house_run_extension_logic.h"
#include "oq_warmup_runtime.h"
#include "oq_supervisory_power_limiter_runtime.h"

#if defined(OQ_TOPOLOGY_DUO)
namespace oq_power_house_runtime {

struct TickConfig {
  uint32_t loop_ms;
  uint32_t minimum_off_ms;
  int minimum_runtime_floor_s;
  uint32_t hp_water_temp_stale_ms;
  float temperature_guard_c;
  float defrost_power_factor;
  float optimizer_penalty_per_w;
  float topology_power_margin_w;
  float topology_heat_advantage_w;
  float defrost_comp_min_house_fraction;
  float defrost_comp_floor_min_house_fraction;
  int defrost_comp_boost_steps;
  bool ot_room_temperature_fresh;
  bool ot_room_setpoint_fresh;
  float water_cp_j_per_kgk;
  float minimum_flow_lph;
};

class Runtime {
 public:
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
  oq_power_house::DemandEvaluationFrame demand_evaluation_frame() const {
    if (this->frame_owner_.load(std::memory_order_acquire) != xTaskGetCurrentTaskHandle()) return {};
    auto frame = this->demand_frame_;
    if (frame.monotonic_ms == 0) return frame;
    const auto generation = id(oq_ph_learning_status_endpoint).shadow_generation();
    if (generation == UINT32_MAX || generation != frame.generation)
      frame.reason = this->frame_invalid_reason_.load(std::memory_order_acquire);
    return frame;
  }

  // State callbacks can originate outside the control owner. Invalidation is
  // atomic only; publication and frame access remain on the main-loop owner.
  void invalidate_demand_evaluation(oq_power_house::ShadowDemandReason reason) {
    this->frame_invalid_reason_.store(reason == oq_power_house::ShadowDemandReason::READY
                                          ? oq_power_house::ShadowDemandReason::INVALID_INPUTS
                                          : reason,
                                      std::memory_order_release);
    id(oq_ph_learning_status_endpoint).invalidate_shadow();
  }

#endif

  std::string response_profile() const {
    const float rise = id(ph_demand_rise_time_min).state;
    const float fall = id(ph_demand_fall_time_min).state;
    if (oq_power_house::matches_response_profile(rise, fall, 12.0f, 5.0f)) return "Calm";
    if (oq_power_house::matches_response_profile(rise, fall, 8.0f, 3.0f)) return "Balanced";
    if (oq_power_house::matches_response_profile(rise, fall, 5.0f, 2.0f)) return "Responsive";
    return "Custom";
  }

  void initialize_running(uint32_t now_ms) {
    // An unobserved oil-return tail could have ended just before boot. Preserve a newer real observation.
    this->dispatch_state_.oil_return.armed = true;
    using namespace esphome::openquatt_incident_manager;
    restart_handoff::PowerHouseResumeState saved{};
    if (!take_power_house_resume(&saved)) return;
    const float room = oq_sensor_source::runtime().room_control_temperature();
    const auto target = oq_warmup_runtime::runtime().control_target(
        id(room_setpoint_selected).state, id(oq_warmup_trigger_c).state, id(oq_warmup_enabled).state, room);
    if (restart_handoff::may_restore_power_house(saved, true, room, target.effective_c))
      this->demand_state_ = {saved.last_w, now_ms - 1U, saved.comfort_memory_c};
  }

  void set_response_profile(const std::string& profile) {
    if (profile == "Calm") {
      this->set_number_(id(ph_demand_rise_time_min), 12.0f);
      this->set_number_(id(ph_demand_fall_time_min), 5.0f);
    } else if (profile == "Balanced") {
      this->set_number_(id(ph_demand_rise_time_min), 8.0f);
      this->set_number_(id(ph_demand_fall_time_min), 3.0f);
    } else if (profile == "Responsive") {
      this->set_number_(id(ph_demand_rise_time_min), 5.0f);
      this->set_number_(id(ph_demand_fall_time_min), 2.0f);
    } else if (profile == "Custom") {
      const float rise = id(ph_demand_rise_time_min).state;
      const float fall = id(ph_demand_fall_time_min).state;
      const auto times = oq_power_house::custom_response_profile_times(rise, fall);
      if (times.rise_time_min != rise || times.fall_time_min != fall) {
        this->set_number_(id(ph_demand_rise_time_min), times.rise_time_min);
        this->set_number_(id(ph_demand_fall_time_min), times.fall_time_min);
      }
    }
  }

  bool warmup_compressor_active() const {
    if (id(oq_heating_external_support_run)) return false;
    const auto confirmed = [](uint8_t hp, int applied) {
      const auto outputs = id(oq_incident_manager).get_outputs(hp);
      return applied > 0 && outputs.running_confirmed && !outputs.stop_confirmed && !outputs.must_stop;
    };
    return confirmed(1, id(hp1_last_applied_level))
#if OQ_TOPOLOGY_DUO
           || confirmed(2, id(hp2_last_applied_level))
#endif
        ;
  }

  oq_power_house_tick_core::NormalStartInput normal_start_input(uint32_t now_ms, bool ot_room_temperature_fresh,
                                                                bool ot_room_setpoint_fresh,
                                                                bool heat_request_active) const {
    const int control_mode = id(oq_control_mode_code);
    const int heat_mode = id(oq_heat_mode_code);
    const bool zero_boiler_only = id(oq_warmup_trigger_c).state == 0.0f && oq_boiler_only_runtime::requested();
    const bool extension_heat_demand =
        !zero_boiler_only && id(oq_warmup_trigger_c).state == 0.0f && id(ph_run_extension_enabled).state &&
        this->warmup_extension_restart_ && heat_request_active &&
        !oq_power_house_run_extension::setpoint_dropped(id(room_setpoint_selected).state,
                                                        this->run_extension_state_.last_setpoint_c);
    // Automatic frost circulation may be followed by an already authorized
    // restart. Do not admit forced CM98 or alter the supervisory start gate.
    const bool automatic_mode =
        ((control_mode >= 0 && control_mode <= 3) || (control_mode == 98 && extension_heat_demand)) && heat_mode == 0;
    const bool no_manual_control = !id(oq_manual_hp_active) && !id(oq_manual_flow_active);
    const bool no_external_demand = id(external_heat_demand_source).current_option() == "Disabled";
    const oq_power_house_tick_core::NormalGateInput gate{
        id(oq_strategy_active_code) == 3,
        control_mode != 5,
        heat_mode != 1,
        !id(oq_heating_external_support_run),
        this->startup_phase_ == oq_power_house::StartupPhase::READY,
        id(oq_warmup_enabled).state && !zero_boiler_only,
        id(oq_enabled).state,
        automatic_mode && id(oq_cm_override).current_option() == "Auto",
        no_manual_control,
        no_external_demand,
        id(oq_warmup_settings_ready),
        extension_heat_demand,
    };
    const bool applied_active = id(hp1_last_applied_level) > 0 ||
#if OQ_TOPOLOGY_DUO
                                id(hp2_last_applied_level) > 0;
#else
                                false;
#endif
    const bool compressor_active = gate.warmup_enabled && id(oq_warmup_trigger_c).state == 0.0f
                                       ? this->warmup_compressor_active()
                                       : applied_active;
    const float room_c = oq_sensor_source::runtime().room_control_temperature();
    const float setpoint_c = id(room_setpoint_selected).state;
    const bool setpoint_fresh = oq_heat_intent_runtime::room_setpoint_fresh(ot_room_setpoint_fresh);
    const bool room_fresh = std::isfinite(room_c) && oq_input_source::room_setpoint_usable(setpoint_c) &&
                            oq_heat_intent_runtime::room_temperature_fresh(ot_room_temperature_fresh) && setpoint_fresh;
    return {gate,
            {now_ms, true, id(heating_enable_valid).has_state() && id(heating_enable_valid).state,
             id(heating_enable_selected).has_state() && id(heating_enable_selected).state, room_fresh, setpoint_fresh,
             compressor_active, oq_heat_intent_runtime::setpoint_source_code(), room_c, setpoint_c,
             std::max(0.0f, id(ph_comfort_band_below_c).state), 10000UL, setpoint_c}};
  }

  oq_power_house_tick_core::NormalGateResult warmup_demand(uint32_t now_ms, bool ot_room_temperature_fresh,
                                                           bool ot_room_setpoint_fresh) const {
    const auto input = this->normal_start_input(now_ms, ot_room_temperature_fresh, ot_room_setpoint_fresh,
                                                id(oq_strategy_heat_request_active));
    return oq_power_house_tick_core::evaluate_normal_gate(input.gate, input.intent, this->intent_state_);
  }

  // Use the current, already released request, not the previously published
  // request bit. The owner tick may not have started the warmup session yet.
  // NAN means the existing request is left alone. Never lift a request here.
  float warmup_extension_minimum_request(uint32_t now_ms, bool ot_room_temperature_fresh, bool ot_room_setpoint_fresh,
                                         float request_w, float minimum_w, bool restart_running) const {
    if (!this->warmup_extension_restart_ || id(oq_warmup_trigger_c).state != 0.0f || !id(oq_warmup_enabled).state ||
        !std::isfinite(request_w) || request_w <= 0.0f || !oq_power_house_run_extension::pmin_valid(minimum_w))
      return NAN;
    const auto input = this->normal_start_input(now_ms, ot_room_temperature_fresh, ot_room_setpoint_fresh, true);
    // A command is not evidence that the compressor has started. Keep the
    // minimum through preflow/minimum-off and the first physical start.
    if (restart_running && !(input.intent.room_c >= input.intent.setpoint_c)) return NAN;
    const auto start = oq_power_house_tick_core::prepare_start(
        input, this->intent_state_, oq_warmup_runtime::runtime(), input.intent.setpoint_c,
        id(oq_warmup_trigger_c).state, id(oq_warmup_enabled).state, input.intent.room_c, id(oq_warmup_step_c).state);
    return start.normal.extension_eligible && start.target.limited ? std::min(request_w, minimum_w) : NAN;
  }

  void tick(const TickConfig& config) {
    const uint32_t now_ms = static_cast<uint32_t>(millis());
    const bool active = id(oq_strategy_active_code) == 3 && id(oq_control_mode_code) != 5 && id(oq_heat_mode_code) != 1;
    if (!active) {
      this->startup_phase_ = oq_power_house::update_startup_phase(this->startup_phase_, now_ms, false);
      id(oq_entities).clear_power_house_snapshot();
      this->reset();
      return;
    }

    const float room_c = oq_sensor_source::runtime().room_control_temperature();
    const auto start_preparation = oq_power_house_tick_core::prepare_start(
        this->normal_start_input(now_ms, config.ot_room_temperature_fresh, config.ot_room_setpoint_fresh,
                                 id(oq_strategy_heat_request_active)),
        this->intent_state_, oq_warmup_runtime::runtime(), id(room_setpoint_selected).state,
        id(oq_warmup_trigger_c).state,
        id(oq_warmup_enabled).state && !(id(oq_warmup_trigger_c).state == 0.0f && oq_boiler_only_runtime::requested()),
        room_c, id(oq_warmup_step_c).state);
    const bool normal_heat_demand = start_preparation.normal.eligible;
    const auto& warmup = start_preparation.target;
    const float effective_target_c = warmup.effective_c;
    bool warming = warmup.limited;
    if (id(oq_strategy_output_source_code) != 3) this->dispatch_state_ = {};
    const bool hp1_valve_defrost = id(hp1_4_way_valve).state;
    const bool hp1_oil_return = id(hp1_prot_oil_return).state;
#if OQ_TOPOLOGY_DUO
    const bool hp2_valve_defrost = id(hp2_4_way_valve).state;
    const bool hp2_oil_return = id(hp2_prot_oil_return).state;
    const int hp2_applied_level = id(hp2_last_applied_level);
    const bool automatic_handoff =
        oq_request::heating_cm_allows_hp(id(oq_control_mode_code)) && !oq_manual_hp::owns_control();
#else
    const bool hp2_valve_defrost = false;
    const bool hp2_oil_return = false;
    const int hp2_applied_level = 0;
    const bool automatic_handoff = false;
#endif
    this->dispatch_state_ = oq_power_house_dispatch::observe_protection(
        this->dispatch_state_, {now_ms, hp1_valve_defrost, hp2_valve_defrost, hp1_oil_return || hp2_oil_return,
                                id(hp1_last_applied_level), hp2_applied_level, automatic_handoff});
#if OQ_TOPOLOGY_DUO
    if (this->dispatch_state_.handoff_incumbent == 0) this->handoff_real_start_ms_ = 0;
#endif

    const auto frequency = oq_frequency_runtime::capture();
    const auto feedback = this->observe_compressor_feedback_(frequency, now_ms);

    const auto cadence = oq_power_house::decide_cadence(now_ms, id(oq_ph_request_last_loop_ms), config.loop_ms);
    if (config.loop_ms == 0 || (!cadence.due && this->startup_phase_ == oq_power_house::StartupPhase::READY)) return;

#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    if (this->frame_owner_.load(std::memory_order_relaxed) == nullptr)
      this->frame_owner_.store(xTaskGetCurrentTaskHandle(), std::memory_order_release);
    const uint64_t now_monotonic_ms = oq_sources::monotonic_ms();
    const auto frame_generation = id(oq_ph_learning_status_endpoint).shadow_generation();
#endif

    const oq_power_house::DemandInput demand_input{
        now_ms,
        id(outside_temp_selected).state,
        id(house_cold_temp_c).state,
        id(house_zero_power_temp_c).state,
        id(house_rated_power_w).state,
        room_c,
        effective_target_c,
        id(external_heat_demand_selected).state,
        id(oq_water_temp_limit_factor),
        id(external_heat_demand_selected).has_state(),
    };
    const oq_power_house::DemandTuning demand_tuning{
        config.temperature_guard_c,        id(ph_kp_w_per_k).state,           id(ph_comfort_band_below_c).state,
        id(ph_comfort_band_above_c).state, id(ph_demand_rise_time_min).state, id(ph_demand_fall_time_min).state,
        id(ph_memory_max_c).state,
    };
    // A heat pump that runs for heating support alone (a heating Chill) is not a house run:
    // it must not arm the run extension, a comfort stop or a fast-start floor.
    const bool support_run = id(oq_heating_external_support_run);
    const int applied_total = support_run ? 0
                                          : std::max(0, static_cast<int>(id(hp1_last_applied_level))) +
                                                std::max(0, static_cast<int>(hp2_applied_level));
    if (applied_total > 0 && this->fast_floor_w_ > 0.0f) {
      this->demand_state_.last_w = std::max(this->demand_state_.last_w, this->fast_floor_w_);
      this->fast_floor_w_ = 0.0f;
    }
    // Temporary targets must not build comfort memory for the final target.
    if (!warming || !this->was_warming_) this->warmup_normal_demand_state_ = this->demand_state_;
    if (warming || this->was_warming_) this->demand_state_.comfort_memory_c = 0.0f;
    this->was_warming_ = warming;
    const auto previous_demand_state = this->demand_state_;
    const auto previous_startup_phase = this->startup_phase_;
    auto demand =
        oq_power_house::decide_startup_demand(demand_input, demand_tuning, this->demand_state_, this->startup_phase_);
    if (this->startup_phase_ != previous_startup_phase) {
      ESP_LOGI("quatt.strategy", "Power House startup inputs %s after %us",
               this->startup_phase_ == oq_power_house::StartupPhase::READY ? "ready" : "timed out",
               static_cast<unsigned>(now_ms / 1000U));
    }
    if (this->startup_phase_ != oq_power_house::StartupPhase::READY) {
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
      this->demand_frame_ = {};
      this->demand_frame_.reason = oq_power_house::ShadowDemandReason::STARTUP;
#endif
      id(oq_entities).clear_power_house_snapshot();
      this->publish_startup_wait_(now_ms, demand.requested_w);
      return;
    }
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    this->demand_frame_ = {};
    this->demand_frame_.monotonic_ms = now_monotonic_ms;
    this->demand_frame_.cadence_ms = config.loop_ms;
    this->demand_frame_.generation = frame_generation;
    this->demand_frame_.input = demand_input;
    this->demand_frame_.tuning = demand_tuning;
    this->demand_frame_.previous = previous_demand_state;
    this->demand_frame_.manual_w = demand.requested_w;
    this->demand_frame_.reason =
        !demand.valid || !oq_heat_intent_runtime::room_temperature_fresh(config.ot_room_temperature_fresh) ||
                !oq_heat_intent_runtime::room_setpoint_fresh(config.ot_room_setpoint_fresh)
            ? oq_power_house::ShadowDemandReason::INVALID_INPUTS
        : warming         ? oq_power_house::ShadowDemandReason::WARMUP_ACTIVE
        : demand.external ? oq_power_house::ShadowDemandReason::EXTERNAL_OVERRIDE
                          : oq_power_house::ShadowDemandReason::READY;
    const auto& sources = oq_sensor_source::runtime();
    this->demand_frame_.source_generation[0] = sources.resolved_room_temperature().configuration_generation;
    this->demand_frame_.source_generation[1] = sources.resolved_room_setpoint().configuration_generation;
    this->demand_frame_.source_generation[2] = sources.resolved_outside_temperature().configuration_generation;
#endif
    id(oq_ph_request_last_loop_ms) = now_ms == 0 ? UINT32_MAX : now_ms;
    float requested_w = demand.requested_w;
    auto request_adjustments = demand.adjustments;
    auto request_contributions = demand.contributions;
    float next_last_w = demand.next.last_w;
    float house_requested_w = requested_w;
    const float room_resume_delta_c = std::max(0.0f, demand_tuning.comfort_below_c);
    // Keep start authorization on the original thermostat target until the
    // compressor is actually running. The low warmup target controls demand;
    // it must not replace the ordinary start gate for a zero-trigger session.
    const float intent_room_c = room_c;
    const float intent_setpoint_c = id(room_setpoint_selected).state;
    const bool intent_setpoint_fresh = oq_heat_intent_runtime::room_setpoint_fresh(config.ot_room_setpoint_fresh);
    const bool intent_room_fresh =
        std::isfinite(intent_room_c) && oq_input_source::room_setpoint_usable(intent_setpoint_c) &&
        oq_heat_intent_runtime::room_temperature_fresh(config.ot_room_temperature_fresh) && intent_setpoint_fresh;
    const bool intent_compressor_active =
        warming && id(oq_warmup_trigger_c).state == 0.0f ? this->warmup_compressor_active() : applied_total > 0;
    const auto intent_result = oq_power_house_tick_core::evaluate_final(
        {now_ms, true, id(heating_enable_valid).has_state() && id(heating_enable_valid).state,
         id(heating_enable_selected).has_state() && id(heating_enable_selected).state, intent_room_fresh,
         intent_setpoint_fresh, intent_compressor_active, oq_heat_intent_runtime::setpoint_source_code(), intent_room_c,
         intent_setpoint_c, room_resume_delta_c, 10000UL, intent_setpoint_c},
        effective_target_c, warming, id(oq_warmup_trigger_c).state, intent_compressor_active ? 1 : 0,
        this->intent_state_);
    const auto& intent = intent_result.decision;
    this->intent_state_ = intent.next;
    // An interrupted recovery re-enters through the normal confirmed path.
    id(oq_ph_fast_intent_code) = intent.fast_start ? static_cast<int>(intent.reason) : 0;

#if OQ_TOPOLOGY_DUO
    const bool lead_is_hp1 = oq_hp_operation::prefer_hp1(id(hp1_minutes) <= id(hp2_minutes));
    constexpr bool duo = true;
#else
    const bool lead_is_hp1 = true;
    constexpr bool duo = false;
#endif
    id(oq_last_lead_hp) = lead_is_hp1 ? 1 : 2;

    const uint32_t minimum_runtime_ms =
        1000UL * static_cast<uint32_t>(oq_request::minimum_runtime_seconds(
                     id(oq_min_runtime_min).has_state(), id(oq_min_runtime_min).state, config.minimum_runtime_floor_s));
    const float outside_c = id(outside_temp_selected).state;
    const float post_dhw_hp_water_c = id(oq_post_dhw_hp_water_c);
    const float system_supply_c =
        std::isfinite(post_dhw_hp_water_c) ? post_dhw_hp_water_c : id(oq_system_supply_temp).state;
    const bool allow_low_supply_boundary_estimate = id(oq_cold_start_session_active) && !id(oq_cold_start_hp_blocked);
    const auto capture_candidate = [](uint8_t hp, int previous) {
      return oq_hp_candidate::candidate_state(id(oq_incident_manager).get_outputs(hp), previous,
                                              oq_hp_operation::allows(hp));
    };
    auto hp1_candidate = capture_candidate(1, id(hp1_last_applied_level));
    hp1_candidate.minimum_off_ready = oq_hp_candidate::minimum_off_ready(
        now_ms, id(hp1_last_stop_ms), config.minimum_off_ms, id(hp1_last_applied_level));
    const bool hp1_defrost_active = id(hp1_defrost).state;
#if OQ_TOPOLOGY_DUO
    auto hp2_candidate = capture_candidate(2, hp2_applied_level);
    hp2_candidate.minimum_off_ready =
        oq_hp_candidate::minimum_off_ready(now_ms, id(hp2_last_stop_ms), config.minimum_off_ms, hp2_applied_level);
    const bool hp2_defrost_active = id(hp2_defrost).state;
#else
    const oq_hp_candidate::HpCandidateState hp2_candidate;
    const bool hp2_defrost_active = false;
#endif

    const auto fresh_hp_outlet = [&](bool online, uint32_t last_update_ms, bool has_state, float value) {
      const bool fresh = online && last_update_ms > 0 &&
                         static_cast<uint32_t>(now_ms - last_update_ms) <= config.hp_water_temp_stale_ms;
      return fresh && has_state && std::isfinite(value) ? value : NAN;
    };
    const float hp1_outlet_c = fresh_hp_outlet(id(hp1_is_online), id(hp1_water_out_temp_last_update_ms),
                                               id(hp1_water_out_temp).has_state(), id(hp1_water_out_temp).state);
#if OQ_TOPOLOGY_DUO
    const float hp2_outlet_c = fresh_hp_outlet(id(hp2_is_online), id(hp2_water_out_temp_last_update_ms),
                                               id(hp2_water_out_temp).has_state(), id(hp2_water_out_temp).state);
#else
    const float hp2_outlet_c = NAN;
#endif
    const auto performance_supply = oq_power_house_dispatch::select_performance_supply(
        {system_supply_c, hp1_outlet_c, hp2_outlet_c, oq_hp_candidate::may_serve_candidate(hp1_candidate),
         duo && oq_hp_candidate::may_serve_candidate(hp2_candidate)});
    const float supply_c = performance_supply.supply_c;
    const auto model = oq_water_performance::capture(
        frequency, supply_c, hp1_valve_defrost || hp2_valve_defrost || hp1_defrost_active || hp2_defrost_active,
        feedback);
    const int retained_hp1 = hp1_candidate.must_stop ? 0 : hp1_candidate.previous_applied_level;
    const int retained_hp2 = hp2_candidate.must_stop ? 0 : hp2_candidate.previous_applied_level;
    const auto current_power = model.pair(retained_hp1, retained_hp2);
    const float peak_limit_w = id(oq_power_limit_peak_w);
    const bool may_settle =
        current_power.valid() && std::isfinite(peak_limit_w) && current_power.electrical_w <= peak_limit_w;
    const bool water_guard_clear = !id(oq_water_temp_hard_trip_active) &&
                                   oq_power_house_run_extension::water_floor_allowed(id(oq_water_temp_limit_factor));
    const bool performance_valid = std::isfinite(outside_c) && (model.coupled || std::isfinite(model.outlet[0]) ||
                                                                (duo && std::isfinite(model.outlet[1])));

    float defrost_factor = config.defrost_power_factor;
    if (!std::isfinite(defrost_factor)) defrost_factor = 0.55f;
    defrost_factor = std::max(0.10f, std::min(1.00f, defrost_factor));
    oq_power_house_dispatch_runtime::BuildInput dispatch_build_input;
    dispatch_build_input.now_ms = now_ms;
    dispatch_build_input.minimum_runtime_ms = minimum_runtime_ms;
    dispatch_build_input.requested_w = requested_w;
    dispatch_build_input.outside_c = outside_c;
    dispatch_build_input.supply_c = supply_c;
    dispatch_build_input.defrost_factor = defrost_factor;
    dispatch_build_input.duo = duo;
    dispatch_build_input.performance_valid = performance_valid;
    dispatch_build_input.lead_hp1 = lead_is_hp1;
    dispatch_build_input.allow_low_supply_boundary_estimate = allow_low_supply_boundary_estimate;
    dispatch_build_input.may_settle = may_settle;
    dispatch_build_input.water_guard_clear = water_guard_clear;
    dispatch_build_input.frequency = &frequency;
    dispatch_build_input.model = &model;
    dispatch_build_input.candidates = {hp1_candidate, hp2_candidate};
    dispatch_build_input.feedback = feedback;
    dispatch_build_input.last_start_ms = {id(hp1_last_real_heat_start_ms),
#if OQ_TOPOLOGY_DUO
                                          id(hp2_last_real_heat_start_ms)
#else
                                          0U
#endif
    };
    dispatch_build_input.defrost = {hp1_defrost_active, hp2_defrost_active};
    dispatch_build_input.valve_defrost = {hp1_valve_defrost, hp2_valve_defrost};
    auto dispatch_build = oq_power_house_dispatch_runtime::build(dispatch_build_input);
    auto& dispatch_input = dispatch_build.dispatch_input;
    oq_power_house_dispatch::DispatchTuning dispatch_tuning{
        id(oq_power_limit_soft_w),        peak_limit_w,
        config.optimizer_penalty_per_w,   config.topology_power_margin_w,
        config.topology_heat_advantage_w, demand_input.rated_w * config.defrost_comp_min_house_fraction,
        config.defrost_comp_boost_steps,
    };
    const float minimum_viable_w = dispatch_build.minimum_viable_w;
    const int minimum_viable_level = dispatch_build.minimum_viable_level;
    namespace diagnostics = esphome::openquatt_debug_recorder;
    diagnostics::WarmupPowerSnapshot warmup_power;
    if (warming) {
      warmup_power.minimum_w = dispatch_input.performance_valid ? minimum_viable_w : NAN;
      if (demand.valid && !(std::isfinite(warmup.boost_baseline_c) && effective_target_c > warmup.boost_baseline_c)) {
        warmup_power.base_w = demand.contributions.selected_feedforward_w + demand.contributions.room_feedback_w;
        warmup_power.extra_w = 0.0f;
      }
      warmup_power.path = demand.external                                       ? diagnostics::WarmupPath::EXTERNAL
                          : !(intent.fast_start || intent.room_recovery_active) ? diagnostics::WarmupPath::NO_RECOVERY
                          : !dispatch_input.performance_valid || !std::isfinite(minimum_viable_w)
                              ? diagnostics::WarmupPath::NO_MODEL
                          : !(id(oq_water_temp_limit_factor) >= 0.999f) ? diagnostics::WarmupPath::WATER_LIMIT
                                                                        : diagnostics::WarmupPath::NO_BOOST;
    }
    // Defrost and oil-return continuity only: a topology-optimizer hold must
    // never count as an active #608 run, otherwise #608 could request Pmin
    // from a true standstill after both compressors already stopped.
    const bool protection_hold = oq_power_house_dispatch::tail_active(this->dispatch_state_.hp1_defrost, now_ms,
                                                                      oq_power_house_dispatch::kDefrostHoldMs) ||
                                 oq_power_house_dispatch::tail_active(this->dispatch_state_.hp2_defrost, now_ms,
                                                                      oq_power_house_dispatch::kDefrostHoldMs) ||
                                 oq_power_house_dispatch::tail_active(this->dispatch_state_.oil_return, now_ms,
                                                                      oq_power_house_dispatch::kOilReturnHoldMs);
    // A missing or zero applied command is not evidence of physical standstill.
    const auto stopped = [&](uint8_t hp, bool online, const oq_sources::HeatPumpReceipts& receipts) {
      const auto incident = id(oq_incident_manager).get_outputs(hp);
      const uint64_t receipt_now = oq_sources::monotonic_ms();
      return online && incident.link_state == oq_incidents::LinkState::HEALTHY && incident.stop_confirmed &&
             !incident.stop_confirmation_pending && !incident.stop_unconfirmed && !incident.running_confirmed &&
             receipts.working_mode.fresh(receipt_now, 30000) && receipts.working_mode.value == 0.0f &&
             receipts.compressor_frequency.fresh(receipt_now, 30000) && receipts.compressor_frequency.value == 0.0f;
    };
    bool ordinary_standstill = applied_total == 0 && stopped(1, id(hp1_is_online), oq_sources::hp1);
#if OQ_TOPOLOGY_DUO
    ordinary_standstill = ordinary_standstill && stopped(2, id(hp2_is_online), oq_sources::hp2);
#endif
    // Fresh post-command heating feedback is required once per restart, not
    // on every modulation update. Do not confuse an applied level with a run.
    const bool restart_feedback = (retained_hp1 > 0 && !feedback[0].missing && feedback[0].actual_hz > 0) ||
                                  (retained_hp2 > 0 && !feedback[1].missing && feedback[1].actual_hz > 0);
    // A confirmed physical stop invalidates the run latch even if the last
    // command is retained. Missing feedback alone does not prove a stop.
    const bool restart_continuity = this->warmup_extension_running_ &&
                                    ((retained_hp1 > 0 && !id(oq_incident_manager).get_outputs(1).stop_confirmed) ||
                                     (retained_hp2 > 0 && !id(oq_incident_manager).get_outputs(2).stop_confirmed));
    const bool restart_running = applied_total > 0 && (restart_continuity || restart_feedback);
    const bool extension_minimum_allowed = !demand.external && dispatch_input.performance_valid && water_guard_clear &&
                                           !protection_hold && !hp1_defrost_active && !hp2_defrost_active &&
                                           !hp1_valve_defrost && !hp2_valve_defrost && !hp1_oil_return &&
                                           !hp2_oil_return;
    const bool extension_pending =
        start_preparation.normal.extension_eligible && !restart_running && extension_minimum_allowed;
    const bool extension_slew = start_preparation.normal.extension_eligible && restart_running &&
                                extension_minimum_allowed && std::isfinite(this->warmup_request_w_) &&
                                intent_room_c < intent_setpoint_c;
    const bool ordinary_slew_allowed = warming && id(oq_warmup_trigger_c).state == 0.0f && !support_run &&
                                       demand.valid && intent_room_fresh && extension_minimum_allowed &&
                                       !start_preparation.normal.extension_eligible &&
                                       (intent.fast_start || intent.room_recovery_active);
    if (this->ordinary_warmup_slew_ && !ordinary_slew_allowed) {
      this->ordinary_warmup_slew_ = false;
      this->warmup_request_w_ = NAN;
    }
    const bool seed_ordinary_warmup =
        ordinary_slew_allowed && start_preparation.normal.eligible && ordinary_standstill && intent.fast_start &&
        !std::isfinite(this->warmup_request_w_) &&
        !(std::isfinite(warmup.boost_baseline_c) && effective_target_c > warmup.boost_baseline_c);
    if (warming && !demand.external && dispatch_input.performance_valid && !extension_pending &&
        (intent.fast_start || intent.room_recovery_active || extension_slew) &&
        ((std::isfinite(warmup.boost_baseline_c) && effective_target_c > warmup.boost_baseline_c) ||
         std::isfinite(this->warmup_request_w_) || seed_ordinary_warmup) &&
        std::isfinite(minimum_viable_w) && minimum_viable_w > 0.0f && id(oq_water_temp_limit_factor) >= 0.999f) {
      // One time advance, with a separate HP slew value. The artificial Pmin
      // lift must never feed the house-demand history or boiler deficit.
      // Start the HP-only history at the current demand, never at the old house history.
      auto hp_state = seed_ordinary_warmup ? oq_power_house::DemandState{} : previous_demand_state;
      if (seed_ordinary_warmup) this->ordinary_warmup_slew_ = true;
      if (std::isfinite(this->warmup_request_w_)) hp_state.last_w = this->warmup_request_w_;
      const auto hp_demand = oq_power_house::decide_demand(demand_input, demand_tuning, hp_state,
                                                           {warmup.boost_baseline_c, minimum_viable_w});
      requested_w = hp_demand.requested_w;
      request_adjustments = hp_demand.adjustments;
      request_contributions = hp_demand.contributions;
      this->warmup_request_w_ = requested_w;
      if (std::isfinite(hp_demand.contributions.warmup_base_w)) {
        warmup_power.base_w = hp_demand.contributions.warmup_base_w;
        warmup_power.extra_w = hp_demand.contributions.warmup_extra_w;
      }
      warmup_power.path = std::isfinite(warmup.boost_baseline_c) && effective_target_c > warmup.boost_baseline_c
                              ? diagnostics::WarmupPath::APPLIED
                              : diagnostics::WarmupPath::FALLING;
    } else {
      this->warmup_request_w_ = NAN;
      this->ordinary_warmup_slew_ = false;
    }
    if (warming) demand.next.comfort_memory_c = 0.0f;
    this->demand_state_ = demand.next;
    id(oq_phouse_last_ms) = demand.next.last_ms;
    id(oq_phouse_comfort_memory_c) = demand.next.comfort_memory_c;
    id(oq_phouse_demand_external) = demand.external;
    // Ordinary room recovery retains a room-demand start until the full setpoint.
    // Controlled warmup also retains an existing run through intermediate steps,
    // until real comfort or session cancellation. Releasing this floor lets normal
    // demand take over; it does not force a stop at the setpoint.
    const bool recovery_floor_active =
        oq_power_house_warmup_policy::recovery_floor_active(intent, minimum_viable_w, id(oq_water_temp_limit_factor));
    const auto recovery_floor = oq_power_house_warmup_policy::apply_recovery_floor(
        {requested_w, house_requested_w, next_last_w, this->fast_floor_w_, this->warmup_request_w_, minimum_viable_w,
         recovery_floor_active, applied_total == 0});
    const float recovery_floor_adjustment_w = recovery_floor_active ? recovery_floor.requested_w - requested_w : 0.0f;
    requested_w = recovery_floor.requested_w;
    house_requested_w = recovery_floor.house_requested_w;
    next_last_w = recovery_floor.next_last_w;
    this->fast_floor_w_ = recovery_floor.fast_floor_w;
    this->warmup_request_w_ = recovery_floor.warmup_request_w;
    // #608 run extension: keep base (house need) and effective (HP target) apart.
    // Power House decides what the house needs; #608 may only decide what the
    // heat pump minimally delivers. The floor is never fed back into the house
    // model and never counts as house deficit for boiler assist.
    const float base_requested_w = requested_w;
    const float base_last_w = next_last_w;
    // Run extension follows the real comfort goal, avoiding an artificial
    // stop/warm-restart latch at every intermediate target. Its floor is Pmin.
    const float setpoint_c = id(room_setpoint_selected).state;
    float stop_margin_c = 0.5f;
    if (id(ph_run_extension_stop_margin_c).has_state() && std::isfinite(id(ph_run_extension_stop_margin_c).state))
      stop_margin_c = std::max(0.1f, std::min(2.0f, id(ph_run_extension_stop_margin_c).state));
    const bool room_inputs_valid = std::isfinite(room_c) && std::isfinite(setpoint_c) &&
                                   oq_heat_intent_runtime::room_temperature_fresh(config.ot_room_temperature_fresh) &&
                                   oq_heat_intent_runtime::room_setpoint_fresh(config.ot_room_setpoint_fresh);
    const bool heating_allowed = id(heating_enable_valid).has_state() && id(heating_enable_valid).state &&
                                 id(heating_enable_selected).has_state() && id(heating_enable_selected).state;
    const bool run_cycle_active = !support_run && (applied_total > 0 || protection_hold || hp1_valve_defrost ||
                                                   hp2_valve_defrost || hp1_oil_return || hp2_oil_return);
    oq_power_house_run_extension::Input run_ext_input;
    run_ext_input.enabled = id(ph_run_extension_enabled).state;
    run_ext_input.cycle_active = run_cycle_active;
    run_ext_input.actual_heating_active = applied_total > 0;
    run_ext_input.inputs_valid = demand.valid && room_inputs_valid;
    run_ext_input.heating_allowed = heating_allowed;
    run_ext_input.room_c = room_c;
    run_ext_input.setpoint_c = setpoint_c;
    run_ext_input.base_requested_w = base_requested_w;
    run_ext_input.minimum_viable_w = minimum_viable_w;
    run_ext_input.minimum_viable_level = minimum_viable_level;
    if (applied_total > 0) {
      const auto active_minimum =
          oq_power_house_dispatch::run_extension_minimum(dispatch_input, dispatch_tuning, base_requested_w,
                                                         &oq_water_performance::CandidateModel::reference_f1_dispatch);
      run_ext_input.minimum_viable_w = active_minimum.thermal_w;
      run_ext_input.minimum_viable_level = active_minimum.comfort_level;
    }
    run_ext_input.water_limit_factor = id(oq_water_temp_limit_factor);
    const auto run_ext_decision = oq_power_house_run_extension::evaluate(
        run_ext_input, {stop_margin_c, id(ph_run_extension_restart_cooldown_c).state, room_resume_delta_c},
        this->run_extension_state_);
    const bool comfort_was_active =
        this->run_extension_state_.phase == oq_power_house_run_extension::Phase::COMFORT_STOP ||
        this->run_extension_state_.phase == oq_power_house_run_extension::Phase::WAIT_WARM_RESTART;
    if (run_ext_decision.next.phase != this->last_run_ext_phase_) {
      ESP_LOGI("quatt.strategy", "ph run extension %s -> %s (room %.2f stop %.2f restart %.2f base %.0f floor %.0f)",
               oq_power_house_run_extension::phase_name(this->last_run_ext_phase_),
               oq_power_house_run_extension::phase_name(run_ext_decision.next.phase), (double)room_c,
               (double)run_ext_decision.comfort_stop_c, (double)run_ext_decision.warm_restart_c,
               (double)base_requested_w, (double)run_ext_decision.floor_w);
      this->last_run_ext_phase_ = run_ext_decision.next.phase;
    }
    const bool extension_setpoint_dropped =
        oq_power_house_run_extension::setpoint_dropped(setpoint_c, this->run_extension_state_.last_setpoint_c);
    this->warmup_extension_restart_ = oq_power_house_tick_core::observe_extension_restart(
        this->warmup_extension_restart_, this->run_extension_state_.phase, run_ext_input, run_ext_decision,
        extension_setpoint_dropped, this->warmup_extension_running_);
    if (this->warmup_extension_restart_) {
      // Validate the automatic context even while waiting for demand. This is
      // only a context check; the real request gate remains at consumption.
      const auto context =
          this->normal_start_input(now_ms, config.ot_room_temperature_fresh, config.ot_room_setpoint_fresh, true);
      this->warmup_extension_restart_ =
          oq_power_house_tick_core::evaluate_normal_gate(context.gate, context.intent, this->intent_state_)
              .extension_eligible;
    }
    this->warmup_extension_running_ = this->warmup_extension_restart_ && restart_running;
    this->run_extension_state_ = run_ext_decision.next;
    this->run_ext_base_w_ = base_requested_w;
    this->run_ext_floor_w_ = run_ext_decision.floor_active ? run_ext_decision.floor_w : 0.0f;
    this->run_ext_comfort_stop_c_ = run_ext_decision.comfort_stop_c;
    this->run_ext_warm_restart_c_ = run_ext_decision.warm_restart_c;
    // Blocked diagnostic: armed below Pmin, but water limiter or missing Pmin
    // prevents the floor from being applied.
    this->run_ext_blocked_ = room_inputs_valid && heating_allowed && this->run_extension_state_.cycle_armed &&
                             !std::isfinite(run_ext_input.minimum_viable_w) && base_requested_w > 0.0f;
    if (room_inputs_valid && heating_allowed && this->run_extension_state_.cycle_armed &&
        oq_power_house_run_extension::pmin_valid(run_ext_input.minimum_viable_w) &&
        base_requested_w < run_ext_input.minimum_viable_w &&
        !oq_power_house_run_extension::water_floor_allowed(id(oq_water_temp_limit_factor)) && std::isfinite(room_c) &&
        std::isfinite(run_ext_decision.comfort_stop_c) && room_c < run_ext_decision.comfort_stop_c)
      this->run_ext_blocked_ = true;
    const float effective_requested_w =
        oq_boiler_only_runtime::requested()
            ? oq_power_house_run_extension::apply_to_boiler_request(
                  run_ext_decision, base_requested_w, demand.valid && room_inputs_valid && heating_allowed, room_c,
                  setpoint_c)
            : oq_power_house_run_extension::apply_to_request(run_ext_decision, base_requested_w);
    const float run_extension_adjustment_w = effective_requested_w - base_requested_w;
    // Limit an authorized restart until a physical run is confirmed, and
    // continue at minimum above the real goal. Below the goal a confirmed
    // run uses the existing warmup slew. Never change extension or safety caps.
    const bool extension_minimum_scope = !oq_boiler_only_runtime::requested() && !extension_setpoint_dropped &&
                                         extension_minimum_allowed && this->warmup_extension_restart_ &&
                                         (!this->warmup_extension_running_ || room_c >= setpoint_c) &&
                                         id(oq_warmup_enabled).state && id(oq_warmup_trigger_c).state == 0.0f;
    const float gentle_minimum_w =
        extension_minimum_scope && applied_total == 0
            ? oq_power_house_dispatch::minimum_restart_request(dispatch_input, dispatch_tuning)
            : run_ext_input.minimum_viable_w;
    const float gentle_requested_w = extension_minimum_scope
                                         ? this->warmup_extension_minimum_request(
                                               now_ms, config.ot_room_temperature_fresh, config.ot_room_setpoint_fresh,
                                               effective_requested_w, gentle_minimum_w, this->warmup_extension_running_)
                                         : NAN;
    const bool extension_minimum_active = std::isfinite(gentle_requested_w);
    requested_w = extension_minimum_active ? gentle_requested_w : effective_requested_w;
    this->run_ext_effective_w_ = effective_requested_w;
    if (extension_minimum_active) {
      warming = true;
      // Controlled warmup caps the request here; a negative run-extension part means a comfort stop.
      request_adjustments.warmup_w += requested_w - effective_requested_w;
      warmup_power.base_w = demand.contributions.selected_feedforward_w + demand.contributions.room_feedback_w;
      warmup_power.minimum_w = gentle_minimum_w;
      warmup_power.extra_w = 0.0f;
      warmup_power.path =
          room_c >= setpoint_c ? diagnostics::WarmupPath::NO_BOOST : diagnostics::WarmupPath::NO_RECOVERY;
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
      if (this->demand_frame_.reason == oq_power_house::ShadowDemandReason::READY)
        this->demand_frame_.reason = oq_power_house::ShadowDemandReason::WARMUP_ACTIVE;
#endif
    }
    id(oq_phouse_req_w) = requested_w;
    id(oq_phouse_last_w) = base_last_w;
    id(oq_ph_run_ext_base_w) = base_requested_w;
    id(oq_ph_run_ext_floor_w) = this->run_ext_floor_w_;
    id(oq_ph_run_ext_state_code) = static_cast<int>(this->run_extension_state_.phase);
    // These normalized diagnostics belong to the other strategies. Never let
    // their previous value participate in Power House control or diagnostics.
    id(oq_demand_raw) = id(oq_demand_filtered) = id(oq_heating_demand_filtered) = 0;
    id(oq_demand_filtered_prev) = 0;
    if (warming) warmup_power.before_caps_w = requested_w;
    float ordinary_start_w = NAN;
    // Qualification controls publication, not advancement of the reference history.
    float normal_reference_w = NAN;
    if (warming && id(oq_warmup_trigger_c).state == 0.0f)
      normal_reference_w = this->ordinary_warmup_start_request(demand_input, demand_tuning, minimum_viable_w);
    if (intent_result.zero_trigger_pending && !start_preparation.normal.extension_eligible && intent.fast_start &&
        demand.valid && !demand.external && dispatch_input.performance_valid && water_guard_clear &&
        room_inputs_valid && heating_allowed && !run_ext_decision.force_comfort_stop && !protection_hold &&
        !hp1_defrost_active && !hp2_defrost_active && !hp1_valve_defrost && !hp2_valve_defrost && !hp1_oil_return &&
        !hp2_oil_return) {
      ordinary_start_w = normal_reference_w;
    }
    const float request_limit_w = oq_supervisory_power_runtime::runtime().request_limit_w(demand_input.rated_w);
    const float before_supervisory_limit_w = requested_w;
    requested_w = oq_supervisory_power::limit_request_w(requested_w, request_limit_w);
    const float supervisory_limit_adjustment_w = requested_w - before_supervisory_limit_w;
    const bool request_active = std::isfinite(requested_w) && requested_w > 0.0f;
    // Hand the actual HP request to the existing warmup slew path when the
    // room falls below the goal. Do not feed this into the house-demand state.
    if (extension_minimum_active || this->ordinary_warmup_slew_)
      this->warmup_request_w_ = request_active ? requested_w : NAN;
    if (!request_active) this->ordinary_warmup_slew_ = false;
    // The artificial HP cap must not become a new low-load start veto. Keep
    // the same pre-warmup request for that existing gate, after the same
    // supervisory ceiling. Never publish a positive override without demand.
    this->publish_warmup_low_load_request(request_active, extension_minimum_active, effective_requested_w,
                                          ordinary_start_w, request_limit_w);
    dispatch_input.requested_w = requested_w;
    // Recovery and run-extension floors formerly rounded upward. Preserve
    // their strict lower defrost boundary without rounding the watt request.
    if (recovery_floor_active || run_ext_decision.floor_active) {
      dispatch_tuning.defrost_boost_min_w = demand_input.rated_w * config.defrost_comp_floor_min_house_fraction;
      dispatch_tuning.defrost_boost_min_exclusive = true;
    }
    if (warming) warmup_power.after_caps_w = requested_w;
    const auto& warmup_runtime = oq_warmup_runtime::runtime();
    const bool log_warmup_power =
        id(oq_debug_recorder)
            .set_warmup_power(diagnostics::warmup_log_key(warming, warmup_runtime.intermediate_target(),
                                                          warmup_runtime.offset(), warmup_power.path),
                              warmup_power);
    oq_power_house_dispatch::PendingSinglePower pending_single;
    const oq_power_house_dispatch::HandoffEvidence* handoff_evidence = nullptr;
#if OQ_TOPOLOGY_DUO
    oq_power_house_dispatch::HandoffEvidence handoff;
    if ((retained_hp1 > 0) != (retained_hp2 > 0)) this->handoff_request_w_ = request_active ? requested_w : NAN;
    if (this->dispatch_state_.handoff_incumbent != 0) {
      const bool hp1_successor = this->dispatch_state_.handoff_incumbent == 2;
      oq_power_house_dispatch::expire_handoff(
          this->dispatch_state_, this->handoff_real_start_ms_, now_ms,
          hp1_successor ? id(hp1_last_start_ms) : id(hp2_last_start_ms),
          hp1_successor ? id(hp1_last_real_heat_start_ms) : id(hp2_last_real_heat_start_ms),
          (hp1_successor ? dispatch_input.hp1 : dispatch_input.hp2).stop_inhibited);
    }
    if (model.coupled && this->dispatch_state_.handoff_incumbent != 0 && retained_hp1 > 0 && retained_hp2 > 0 &&
        request_active && automatic_handoff && water_guard_clear && !id(oq_lowflow_fault_active) && !protection_hold &&
        !hp1_oil_return && !hp2_oil_return && !hp1_defrost_active && !hp2_defrost_active && !hp1_valve_defrost &&
        !hp2_valve_defrost) {
      const uint64_t receipt_now = oq_sources::monotonic_ms();
      const auto capture_handoff_heat = [&](unsigned index, const oq_sources::HeatPumpReceipts& receipts,
                                            uint32_t started_ms, uint32_t real_start_ms) {
        const bool incumbent = this->dispatch_state_.handoff_incumbent == index + 1;
        // A boot-adopted incumbent has a physical run marker without a new start command.
        if (incumbent && started_ms == 0) started_ms = real_start_ms;
        const auto& mode = receipts.working_mode;
        const auto& hz = receipts.compressor_frequency;
        if (started_ms == 0 || !mode.fresh(receipt_now, 30000) || mode.value != 2 || !hz.fresh(receipt_now, 30000) ||
            hz.value <= 0 ||
            receipt_now - std::min(mode.received_ms, hz.received_ms) >= static_cast<uint32_t>(now_ms - started_ms))
          return;
        const auto& response = feedback[index];
        if (!incumbent && (!response.current_level_stable || response.actual_hz != std::lround(hz.value))) return;
        const auto power = model.single_at_frequency(index == 0, static_cast<int>(std::lround(hz.value)));
        if (power.valid()) handoff.heat_w[index] = power.thermal_w;
      };
      capture_handoff_heat(0, oq_sources::hp1, id(hp1_last_start_ms), id(hp1_last_real_heat_start_ms));
      capture_handoff_heat(1, oq_sources::hp2, id(hp2_last_start_ms), id(hp2_last_real_heat_start_ms));
      handoff.request_w = this->handoff_request_w_;
      handoff_evidence = &handoff;
    }
    if (duo && request_active && ((retained_hp1 > 0) != (retained_hp2 > 0))) {
      const bool hp1_running = retained_hp1 > 0;
      const auto& running = hp1_running ? dispatch_input.hp1 : dispatch_input.hp2;
      const auto& response = feedback[hp1_running ? 0 : 1];
      if (response.awaiting_requested_hz && running.feedback_hold_level > 0 && running.candidate.available_for_start &&
          !running.candidate.link_suspect) {
        const auto planned = model.single_at_frequency(hp1_running, response.requested_hz);
        if (planned.valid()) pending_single = {planned.thermal_w, planned.electrical_w};
      }
    }
#endif
    auto dispatch = oq_power_house_dispatch::decide_dispatch(dispatch_input, dispatch_tuning, this->dispatch_state_,
                                                             &oq_water_performance::CandidateModel::confirmed_power,
                                                             pending_single, handoff_evidence);
#if OQ_TOPOLOGY_DUO
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    const auto current_topology = oq_power_house_dispatch::topology(retained_hp1, retained_hp2);
    const auto next_topology = oq_power_house_dispatch::topology(dispatch.hp1_level, dispatch.hp2_level);
    if (current_topology > 0 && next_topology > 0 && current_topology != next_topology && automatic_handoff &&
        this->dispatch_state_.handoff_incumbent == 0 && model.coupled && water_guard_clear &&
        !id(oq_lowflow_fault_active) && demand_input.water_limit_factor >= 0.999f && !id(oq_cold_start_pending) &&
        !id(oq_cold_start_hp_blocked) && !id(oq_cold_start_assist_active) && !protection_hold && !hp1_valve_defrost &&
        !hp2_valve_defrost && !hp1_defrost_active && !hp2_defrost_active && !hp1_candidate.must_stop &&
        !hp2_candidate.must_stop && !hp1_candidate.link_suspect && !hp2_candidate.link_suspect && !warming &&
        heating_allowed && demand.valid && room_inputs_valid && !id(oq_outside_temp_selected_hold_active) &&
        id(flow_source).current_option() == "Outdoor unit" && id(water_supply_source).current_option() == "Local") {
      const auto receipt_now = oq_sources::monotonic_ms();
      const auto& first = oq_sources::hp1;
      const auto& second = oq_sources::hp2;
      const auto supply = oq_sensor_source::runtime().system_supply_receipt();
      const auto pump_power = [&](float raw, uint32_t updated) {
        if (!oq_energy::measurement_fresh(now_ms, updated, kTopologyReceiptAgeMs) || !std::isfinite(raw) ||
            raw < 0.0f || raw > UINT16_MAX)
          return NAN;
        const auto feedback = oq_pump_ipwm::decode(static_cast<uint16_t>(raw));
        return feedback.power_valid ? feedback.power_w : NAN;
      };
      if (first.water_in.fresh(receipt_now, kTopologyReceiptAgeMs) &&
          first.flow.fresh(receipt_now, kTopologyReceiptAgeMs) &&
          first.water_out.fresh(receipt_now, kTopologyReceiptAgeMs) &&
          second.water_out.fresh(receipt_now, kTopologyReceiptAgeMs) &&
          supply.fresh(receipt_now, kTopologyReceiptAgeMs) &&
          topology_feedback_ready_(1U, retained_hp1, feedback[0], now_ms, receipt_now) &&
          topology_feedback_ready_(2U, retained_hp2, feedback[1], now_ms, receipt_now)) {
        const float pump_w = pump_power(id(hp1_pump_ipwm_feedback_raw).state, id(hp1_pump_feedback_last_update_ms)) +
                             pump_power(id(hp2_pump_ipwm_feedback_raw).state, id(hp2_pump_feedback_last_update_ms));
        const auto comparison_levels = [&](size_t index) {
          const auto variant = model.variants[index];
          if (outside_c > 5.0f ||
              (variant != oq_odu::Variant::V2_OLD_MODEL && variant != oq_odu::Variant::V2_NEW_MODEL))
            return UINT32_MAX;
          // Low-frequency V2 heat predictions around freezing can differ
          // substantially from measured output, including after a learned override.
          uint32_t levels = 1U;  // Zero is always available to the comparison.
          for (int level = 1; level <= oq_power_house_dispatch::kMaxLevel; ++level) {
            if (frequency.automatic_frequency_hz(index == 0, 2, level) >= 30 && model.hz[index][level] >= 30 &&
                model.confirmed_hz[index][level] >= 30)
              levels |= 1U << level;
          }
          return levels;
        };
        dispatch = oq_power_house_dispatch::retain_running_topology(
            dispatch_input, dispatch_tuning, dispatch, pump_w, &oq_water_performance::CandidateModel::confirmed_power,
            {comparison_levels(0), comparison_levels(1)});
      }
    }
#endif
#endif
    const bool recovery_measurement_allowed =
        id(ph_defrost_recovery_enabled).state && id(oq_control_mode_code) == 2 && !oq_manual_hp::owns_control() &&
        heating_allowed && room_inputs_valid && demand.valid && request_active && !warming && water_guard_clear &&
        !id(oq_lowflow_fault_active) && !id(oq_outside_temp_selected_hold_active) && !hp1_oil_return &&
        !hp2_oil_return && !hp1_candidate.link_suspect && !hp2_candidate.link_suspect && !hp1_candidate.must_stop &&
        !hp2_candidate.must_stop && (retained_hp1 > 0 || retained_hp2 > 0);
    // A modulation hold can temporarily raise the run-extension floor. Credit
    // measured heat against ordinary demand without stacking another upshift.
    const float recovery_base_w = oq_supervisory_power::limit_request_w(base_requested_w, request_limit_w);
    const float recovery_w = this->update_defrost_recovery_(config, now_ms, recovery_measurement_allowed, retained_hp1,
                                                            retained_hp2, recovery_base_w, room_c, setpoint_c);
    this->defrost_recovery_extra_w_ = oq_power_house_dispatch::apply_defrost_recovery(
        dispatch_input, dispatch_tuning, run_ext_decision.floor_active ? 0.0f : recovery_w, request_limit_w, dispatch);
    if (this->defrost_recovery_extra_w_ > 0.0f) this->defrost_recovery_.recovery_requested = true;
    if (log_warmup_power) {
      ESP_LOGI("quatt.warmup",
               "power path=%s room=%.2f final=%.2f step=%.2f boost=%.2f effective=%.2f kp=%.0f below=%.2f base=%.0f "
               "pmin=%.0f extra=%.0f pre_cap=%.0f post_cap=%.0f hp1=%d hp2=%d",
               diagnostics::warmup_path_name(warmup_power.path), room_c, setpoint_c,
               warmup_runtime.intermediate_target(), warmup_runtime.offset(), effective_target_c,
               demand_tuning.reaction_w_per_k, demand_tuning.comfort_below_c, warmup_power.base_w,
               warmup_power.minimum_w, warmup_power.extra_w, warmup_power.before_caps_w, warmup_power.after_caps_w,
               dispatch.hp1_level, dispatch.hp2_level);
    }
#ifdef USE_OPENQUATT_BLE
    ble_room_request_.dispatch(oq_sensor_source::runtime().ble_room_demand());
#endif
    // No dispatch candidate: do not keep the original-demand override alive
    // merely because the thermal model still asks for heat.
    if (!dispatch.output_valid || (dispatch.hp1_level <= 0 && dispatch.hp2_level <= 0))
      this->warmup_low_load_request_w_ = NAN;
    id(oq_ph_request_hp1_level) = dispatch.hp1_level;
    id(oq_ph_request_hp2_level) = dispatch.hp2_level;
    id(oq_ph_request_owner_hp) = dispatch.owner_hp;
    id(oq_ph_request_reason_code) = static_cast<int>(dispatch.reason);
    id(oq_P_hp_cap_w) = dispatch.capacity_w;
    // House deficit stays on base house need after caps, never on the #608 floor.
    const float base_capped_w = oq_supervisory_power::limit_request_w(house_requested_w, request_limit_w);
    const float house_deficit_w = oq_power_house_run_extension::compute_house_deficit_w(
        base_capped_w, dispatch.capacity_w, dispatch.output_valid,
        std::isfinite(this->warmup_request_w_) ? NAN : dispatch.deficit_w);
    const bool house_saturated = oq_power_house_run_extension::compute_house_saturated(base_capped_w, house_deficit_w);
    id(oq_P_deficit_w) = house_deficit_w;

#if OQ_TOPOLOGY_DUO
    const std::string optimizer_reason(oq_power_house_dispatch::request_reason_name(static_cast<int>(dispatch.reason)));
    if (optimizer_reason != this->last_optimizer_reason_) {
      id(oq_duo_optimizer_reason).publish_state(optimizer_reason.c_str());
      this->last_optimizer_reason_ = optimizer_reason;
    }
#endif

    id(oq_strategy_phase_code) = request_active ? 1 : 0;
    id(oq_strategy_requested_power_w) = requested_w;
    if (demand.valid && std::isfinite(requested_w)) {
      esphome::openquatt_entities::PowerHouseRequestSnapshot snapshot;
      snapshot.captured_ms = now_ms;
      snapshot.external = demand.external;
      snapshot.warmup_active = warming;
      snapshot.outside_c = demand_input.outside_c;
      snapshot.room_c = demand_input.room_c;
      snapshot.setpoint_c = id(room_setpoint_selected).state;
      snapshot.effective_target_c = demand_input.setpoint_c;
      snapshot.comfort_memory_c = demand.next.comfort_memory_c;
      snapshot.kp_w_per_k = demand_tuning.reaction_w_per_k;
      snapshot.memory_max_c = demand_tuning.memory_max_c;
      snapshot.comfort_below_c = demand_tuning.comfort_below_c;
      snapshot.comfort_above_c = demand_tuning.comfort_above_c;
      snapshot.modelled_base_w = request_contributions.modelled_base_w;
      snapshot.selected_feedforward_w = request_contributions.selected_feedforward_w;
      snapshot.room_feedback_w = request_contributions.room_feedback_w;
      snapshot.room_proportional_w = request_contributions.room_proportional_w;
      snapshot.room_integrating_w = request_contributions.room_integrating_w;
      snapshot.adaptive_w = request_contributions.adaptive_w;
      snapshot.composed_w = snapshot.selected_feedforward_w + snapshot.room_feedback_w + snapshot.adaptive_w;
      snapshot.requested_w = requested_w;
      snapshot.warmup_adjustment_w = request_adjustments.warmup_w;
      snapshot.envelope_adjustment_w = request_adjustments.envelope_w;
      snapshot.slew_adjustment_w = request_adjustments.slew_w;
      snapshot.water_limit_adjustment_w = request_adjustments.water_limit_w;
      snapshot.recovery_floor_adjustment_w = recovery_floor_adjustment_w;
      snapshot.run_extension_adjustment_w = run_extension_adjustment_w;
      snapshot.supervisory_limit_adjustment_w = supervisory_limit_adjustment_w;
      snapshot.dispatch_reason_code = static_cast<uint8_t>(dispatch.reason);
      snapshot.hp1_level = static_cast<uint8_t>(dispatch.hp1_level);
      snapshot.hp2_level = static_cast<uint8_t>(dispatch.hp2_level);
      snapshot.warmup_intermediate_c = oq_warmup_runtime::runtime().intermediate_target();
      snapshot.warmup_extra_w = warmup_power.extra_w;
      id(oq_entities).publish_power_house_snapshot(snapshot);
    } else {
      id(oq_entities).clear_power_house_snapshot();
    }
    id(oq_strategy_supply_target_temp) = NAN;
    id(oq_strategy_heat_request_active) = request_active;
    // A clamped/invalid request is not evidence that the house stopped asking for heat.
    this->demand_end_confirmed_ = !request_active && demand.valid && room_inputs_valid &&
                                  effective_requested_w <= 0.0f && id(oq_water_temp_limit_factor) > 0.0f;
    namespace stop = esphome::openquatt_decision_log::heating_stop;
    const uint8_t stop_reason = !demand.valid ? esphome::openquatt_decision_log::REASON_HEATING_INPUT_INVALID
                                : id(oq_water_temp_limit_factor) <= 0.0f
                                    ? esphome::openquatt_decision_log::REASON_HEATING_WATER_LIMIT
                                : run_ext_decision.force_comfort_stop ? stop::comfort_reason(comfort_was_active)
                                : effective_requested_w > 0 && !request_active
                                    ? esphome::openquatt_decision_log::REASON_HEATING_ELECTRICAL_LIMIT
                                    : esphome::openquatt_decision_log::REASON_PH_DEMAND_ZERO;
    if ((!request_active || this->stop_snapshot_.reason != esphome::openquatt_decision_log::REASON_PH_LOW_LOAD) &&
        stop::begin_capture(this->stop_snapshot_, now_ms, stop_reason, !request_active)) {
      auto& stop_snapshot = this->stop_snapshot_;
      stop_snapshot.base_w = demand.valid ? stop::encode(base_requested_w) : stop::UNKNOWN_VALUE;
      stop_snapshot.effective_w = demand.valid ? stop::encode(requested_w) : stop::UNKNOWN_VALUE;
      stop_snapshot.room_c = room_inputs_valid ? stop::encode(room_c, 100.0f) : stop::UNKNOWN_VALUE;
      if (run_ext_decision.force_comfort_stop) {
        stop_snapshot.room_stop_c = stop::encode(run_ext_decision.comfort_stop_c, 100.0f);
        stop_snapshot.room_restart_c = stop::encode(run_ext_decision.warm_restart_c, 100.0f);
      }
      if (stop_reason == esphome::openquatt_decision_log::REASON_HEATING_WATER_LIMIT)
        stop_snapshot.supply_c = stop::encode(id(oq_system_supply_temp).state, 100.0f);
    }
    id(oq_strategy_hp_expected_power_w) = dispatch.expected_w;
    id(oq_strategy_hp_max_power_w) = dispatch.capacity_w;
    id(oq_strategy_hp_saturated) = house_saturated;
    id(oq_strategy_output_valid) = dispatch.output_valid;
    id(oq_strategy_output_source_code) = 3;
    id(oq_strategy_output_updated_ms) = now_ms;
    id(oq_strategy_phase_text).publish_state(request_active ? "heat" : "idle");
    ESP_LOGD("quatt.strategy", "ph preq=%.0f limit=%.0f base=%.0f floor=%.0f ext=%d intent=%s owner=%d reason=%d",
             requested_w, request_limit_w, (double)base_requested_w, (double)this->run_ext_floor_w_,
             static_cast<int>(this->run_extension_state_.phase), oq_heat_intent::reason_name(intent.reason),
             dispatch.owner_hp, static_cast<int>(dispatch.reason));
  }

  esphome::openquatt_incident_manager::restart_handoff::PowerHouseResumeState restart_state() const {
    if (id(oq_strategy_active_code) != 3 || this->startup_phase_ != oq_power_house::StartupPhase::READY ||
        (id(hp1_last_applied_level) <= 0
#if OQ_TOPOLOGY_DUO
         && id(hp2_last_applied_level) <= 0
#endif
         ))
      return {};
    return {this->demand_state_.last_w, this->demand_state_.comfort_memory_c,
            this->run_extension_state_.last_setpoint_c};
  }

  void reset() {
    this->demand_end_confirmed_ = false;
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    if (this->demand_frame_.monotonic_ms != 0U)
      this->invalidate_demand_evaluation(oq_power_house::ShadowDemandReason::INACTIVE);
    this->demand_frame_ = {};
#endif
    id(oq_debug_recorder).set_warmup_power(0, {});
    this->stop_snapshot_ = {};
    this->dispatch_state_ = {};
#if OQ_TOPOLOGY_DUO
    this->handoff_request_w_ = NAN;
    this->handoff_real_start_ms_ = 0;
#endif
    this->defrost_recovery_ = {};
    this->defrost_recovery_extra_w_ = 0.0f;
    this->compressor_feedback_ = {};
    this->last_optimizer_reason_.clear();
    this->intent_state_ = {};
    this->demand_state_ = {};
    this->warmup_normal_demand_state_ = {};
    this->was_warming_ = false;
    this->ordinary_warmup_slew_ = false;
    this->fast_floor_w_ = 0.0f;
    this->warmup_request_w_ = NAN;
    this->warmup_low_load_request_w_ = NAN;
    this->run_extension_state_ = {};
    this->warmup_extension_restart_ = false;
    this->warmup_extension_running_ = false;
    this->run_ext_blocked_ = false;
    this->run_ext_base_w_ = 0.0f;
    this->run_ext_effective_w_ = 0.0f;
    this->run_ext_floor_w_ = 0.0f;
    this->run_ext_comfort_stop_c_ = NAN;
    this->run_ext_warm_restart_c_ = NAN;
    this->last_run_ext_phase_ = oq_power_house_run_extension::Phase::INACTIVE;
    id(oq_ph_fast_intent_code) = 0;
    id(oq_ph_run_ext_base_w) = 0.0f;
    id(oq_ph_run_ext_floor_w) = 0.0f;
    id(oq_ph_run_ext_state_code) = 0;
    id(oq_ph_request_last_loop_ms) = 0;
    id(oq_ph_request_hp1_level) = 0;
    id(oq_ph_request_hp2_level) = 0;
    id(oq_ph_request_owner_hp) = 0;
    id(oq_ph_request_reason_code) = 0;
    id(oq_phouse_last_ms) = 0;
    id(oq_phouse_last_w) = 0.0f;
    id(oq_phouse_comfort_memory_c) = 0.0f;
    id(oq_phouse_demand_external) = false;
    id(oq_P_hp_cap_w) = 0.0f;
    id(oq_P_deficit_w) = 0.0f;
  }

  bool demand_end_confirmed() const { return this->demand_end_confirmed_; }

  std::string run_extension_status() const {
    if (this->run_ext_blocked_) return "blocked";
    return std::string(oq_power_house_run_extension::phase_name(this->run_extension_state_.phase));
  }

  float run_extension_base_w() const { return this->run_ext_base_w_; }
  const esphome::openquatt_decision_log::heating_stop::Snapshot& stop_snapshot() const { return this->stop_snapshot_; }
  void record_low_load_stop(uint32_t now_ms, bool raw_request, bool latched, float power_w, float off_w, float on_w) {
    namespace stop = esphome::openquatt_decision_log::heating_stop;
    if (raw_request && !latched &&
        stop::begin_capture(this->stop_snapshot_, now_ms, esphome::openquatt_decision_log::REASON_PH_LOW_LOAD, true)) {
      auto& current = this->stop_snapshot_;
      current.base_w = stop::encode(this->run_ext_base_w_);
      current.effective_w = stop::encode(power_w);
      // For low-load stops the WATER record carries watt thresholds, not temperatures.
      current.supply_stop_c = stop::encode(off_w);
      current.supply_restart_c = stop::encode(on_w);
    } else if (raw_request && latched &&
               this->stop_snapshot_.reason == esphome::openquatt_decision_log::REASON_PH_LOW_LOAD) {
      this->stop_snapshot_ = {};
    }
  }
  float defrost_recovery_balance_wh() const { return std::max(0.0f, this->defrost_recovery_.balance_wh); }
  float defrost_recovery_extra_w() const { return this->defrost_recovery_extra_w_; }
  float run_extension_floor_w() const { return this->run_ext_floor_w_; }
  float run_extension_effective_w() const { return this->run_ext_effective_w_; }
  float ordinary_warmup_start_request(oq_power_house::DemandInput input, const oq_power_house::DemandTuning& tuning,
                                      float minimum_w) {
    input.setpoint_c = id(room_setpoint_selected).state;
    const auto normal = oq_power_house::decide_demand(input, tuning, this->warmup_normal_demand_state_);
    this->warmup_normal_demand_state_ = normal.next;
    if (!normal.valid || normal.external) return NAN;
    if (std::isfinite(minimum_w) && input.water_limit_factor >= 0.999f) return std::max(normal.requested_w, minimum_w);
    return normal.requested_w;
  }
  void publish_warmup_low_load_request(bool request_active, bool extension_minimum_active, float effective_requested_w,
                                       float ordinary_start_w, float request_limit_w) {
    this->warmup_low_load_extension_ = extension_minimum_active;
    this->warmup_low_load_request_w_ =
        request_active ? oq_supervisory_power::limit_request_w(
                             extension_minimum_active ? effective_requested_w : ordinary_start_w, request_limit_w)
                       : NAN;
  }
  void clear_warmup_low_load_request() { this->warmup_low_load_request_w_ = NAN; }
  float low_load_request_w(float hp_request_w) const {
    if (!id(oq_warmup_enabled).state || id(oq_warmup_trigger_c).state != 0.0f ||
        (this->warmup_low_load_extension_ && !id(ph_run_extension_enabled).state))
      return hp_request_w;
    return std::isfinite(hp_request_w) && hp_request_w > 0.0f && std::isfinite(this->warmup_low_load_request_w_)
               ? this->warmup_low_load_request_w_
               : hp_request_w;
  }
  float run_extension_comfort_stop_c() const { return this->run_ext_comfort_stop_c_; }
  float run_extension_warm_restart_c() const { return this->run_ext_warm_restart_c_; }

#ifdef USE_OPENQUATT_BLE
  void publish_ble_actuator_request() { ble_room_request_.publish_actuator_request(); }
  bool ble_room_start_blocked() const {
    return !id(oq_heating_external_support_run) &&
           ble_room_request_.start_blocked(oq_sensor_source::runtime().ble_room_demand());
  }
#endif

  bool pending_setpoint_restart_blocked(uint32_t now_ms, bool ot_room_fresh, bool ot_setpoint_fresh,
                                        uint32_t ha_stale_s, uint32_t api_room_stale_s,
                                        uint32_t api_setpoint_stale_s) const {
    if (!id(ph_run_extension_enabled).state ||
        this->run_extension_state_.phase != oq_power_house_run_extension::Phase::WARM_RESTART ||
        !this->run_extension_state_.stop_at_setpoint)
      return false;
    const auto [room, setpoint] = oq_sensor_source::runtime().current_room_inputs(
        now_ms, ot_room_fresh, ot_setpoint_fresh, ha_stale_s, api_room_stale_s, api_setpoint_stale_s);
    return oq_power_house_run_extension::pending_setpoint_restart_blocked(
        this->run_extension_state_, room.valid && setpoint.valid, room.value, setpoint.value,
        {0.0f, id(ph_run_extension_restart_cooldown_c).state, std::max(0.0f, id(ph_comfort_band_below_c).state)});
  }

 private:
  float update_defrost_recovery_(const TickConfig& config, uint32_t now_ms, bool measurement_allowed, int hp1_level,
                                 int hp2_level, float normal_w, float room_c, float setpoint_c) {
    if (!measurement_allowed || !id(hp1_is_online)) {
      this->defrost_recovery_ = {};
      return 0.0f;
    }

    const uint64_t receipt_now = oq_sources::monotonic_ms();
    constexpr uint32_t max_age_ms = oq_power_house_defrost_recovery::kMaximumMeasurementAgeMs;
    const auto& hp1 = oq_sources::hp1;
    const auto unit_fresh = [&](const oq_sources::HeatPumpReceipts& hp) {
      return hp.defrost.fresh(receipt_now, max_age_ms) && hp.status_2108.fresh(receipt_now, max_age_ms) &&
             hp.working_mode.fresh(receipt_now, max_age_ms) && hp.compressor_frequency.fresh(receipt_now, max_age_ms);
    };
    const auto defrosting = [](const oq_sources::HeatPumpReceipts& hp) {
      return hp.defrost.value > 0.0f || (static_cast<uint16_t>(std::lround(hp.status_2108.value)) & 0x0040U) != 0;
    };
    const auto normal_heating = [](const oq_sources::HeatPumpReceipts& hp, int level) {
      return level > 0 ? hp.working_mode.value == 2.0f && hp.compressor_frequency.value > 3.0f
                       : hp.compressor_frequency.value == 0.0f;
    };

    bool valid = unit_fresh(hp1);
    bool defrost = valid && defrosting(hp1);
    bool heating = normal_heating(hp1, hp1_level);
#if OQ_TOPOLOGY_DUO
    const auto& hp2 = oq_sources::hp2;
    valid = valid && id(hp2_is_online) && unit_fresh(hp2);
    defrost = valid && (defrost || defrosting(hp2));
    heating = heating && normal_heating(hp2, hp2_level);
    const auto& outlet = hp2.water_out;
    const float outlet_offset_c = id(hp2_water_out_temp_offset).state;
#else
    (void)hp2_level;
    const auto& outlet = hp1.water_out;
    const float outlet_offset_c = id(hp1_water_out_temp_offset).state;
#endif

    const auto flow = oq_sensor_source::runtime().resolved_flow_rate();
    const float selected_flow_lph = id(flow_rate_selected).has_state() ? id(flow_rate_selected).state : NAN;
    const float offset_c = outlet_offset_c - id(hp1_water_in_temp_offset).state;
    // HP1 inlet to the last outdoor unit's outlet encloses the heating circuit.
    const float net_w = oq_power_house_defrost_recovery::measured_heat_w(
        hp1.water_in, outlet, selected_flow_lph, receipt_now, config.loop_ms, offset_c, config.water_cp_j_per_kgk,
        config.minimum_flow_lph);
    return oq_power_house_defrost_recovery::update(
        this->defrost_recovery_, {now_ms, valid, defrost, heating, normal_w, net_w, room_c, setpoint_c,
                                  flow.configuration_generation, static_cast<uint8_t>(flow.route), offset_c});
  }

#if OQ_TOPOLOGY_DUO
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
  static constexpr uint32_t kTopologyReceiptAgeMs = 25000;

  bool topology_feedback_ready_(uint8_t hp, int applied, const oq_compressor_feedback::Snapshot& feedback,
                                uint32_t now_ms, uint64_t receipt_now) const {
    const auto& receipts = hp == 1 ? oq_sources::hp1 : oq_sources::hp2;
    if (!receipts.working_mode.fresh(receipt_now, kTopologyReceiptAgeMs) ||
        !receipts.compressor_frequency.fresh(receipt_now, kTopologyReceiptAgeMs))
      return false;
    const auto incident = id(oq_incident_manager).get_outputs(hp);
    if (applied <= 0)
      return incident.link_state == oq_incidents::LinkState::HEALTHY && incident.stop_confirmed &&
             !incident.stop_confirmation_pending && !incident.stop_unconfirmed && !incident.running_confirmed &&
             receipts.working_mode.value == 0.0f && receipts.compressor_frequency.value == 0.0f;
    constexpr uint32_t stable_run_ms = 400000;
    return incident.running_confirmed && receipts.working_mode.value == 2.0f &&
           receipts.compressor_frequency.value > 3.0f && !feedback.missing && feedback.qualified_run &&
           this->compressor_feedback_[hp - 1].running_for(now_ms, stable_run_ms);
  }
#endif
#endif
  std::array<oq_compressor_feedback::Snapshot, 2> observe_compressor_feedback_(
      const oq_frequency_runtime::Context& frequency, uint32_t now_ms) {
    const auto capture_feedback = [&](bool hp1, int applied, bool defrost, bool valve_defrost) {
      const uint64_t receipt_now = oq_sources::monotonic_ms();
      const auto* receipts = &oq_sources::hp1;
      bool online = id(hp1_is_online);
#if OQ_TOPOLOGY_DUO
      if (!hp1) {
        receipts = &oq_sources::hp2;
        online = id(hp2_is_online);
      }
#endif
      const auto& raw = *receipts;
      const uint8_t hp = hp1 ? 1U : 2U;
      std::array<uint8_t, oq_compressor_feedback::kLevels> nominal{};
      for (unsigned level = 1; level < nominal.size(); ++level) {
        const int hz = frequency.automatic_frequency_hz(hp1, 2, level);
        nominal[level] = hz > 0 && hz <= 120 ? static_cast<uint8_t>(hz) : 0;
      }
      const bool fresh =
          online && raw.working_mode.fresh(receipt_now, 30000) && raw.compressor_frequency.fresh(receipt_now, 30000);
      float outlet_offset = id(hp1_water_out_temp_offset).state;
#if OQ_TOPOLOGY_DUO
      if (!hp1) outlet_offset = id(hp2_water_out_temp_offset).state;
#endif
      const float outlet_c = online && raw.water_out.fresh(receipt_now, 30000) && std::isfinite(outlet_offset)
                                 ? raw.water_out.value + outlet_offset
                                 : NAN;
      const float response_outside_c = raw.outside.fresh(receipt_now, 30000) ? raw.outside.value : NAN;
      const bool transient = defrost || valve_defrost ||
                             oq_power_house_dispatch::tail_active(
                                 hp1 ? this->dispatch_state_.hp1_defrost : this->dispatch_state_.hp2_defrost, now_ms,
                                 oq_power_house_dispatch::kDefrostHoldMs) ||
                             oq_power_house_dispatch::tail_active(this->dispatch_state_.oil_return, now_ms,
                                                                  oq_power_house_dispatch::kOilReturnHoldMs);
      uint32_t applied_ms = id(hp1_last_level_change_ms);
      uint32_t started_ms = id(hp1_last_real_heat_start_ms);
#if OQ_TOPOLOGY_DUO
      if (!hp1) {
        applied_ms = id(hp2_last_level_change_ms);
        started_ms = id(hp2_last_real_heat_start_ms);
      }
#endif
      const bool may_learn = raw.status_2108.fresh(receipt_now, 30000) && raw.status_2119.fresh(receipt_now, 30000) &&
                             (static_cast<uint16_t>(std::lround(raw.status_2119.value)) & 0x0048U) == 0 && !transient &&
                             // session_active spans the entire heating request, including normal running.
                             !id(oq_cold_start_pending) && !id(oq_cold_start_hp_blocked) &&
                             !id(oq_cold_start_assist_active) && started_ms > 0 &&
                             static_cast<uint32_t>(now_ms - started_ms) >= oq_compressor_feedback::kStartupMs;
      const auto snapshot = this->compressor_feedback_[hp1 ? 0 : 1].observe(
          nominal, static_cast<uint8_t>(frequency.performance_variant(hp1)),
          {now_ms, applied, fresh ? static_cast<int>(raw.working_mode.value) : 0, raw.compressor_frequency.value,
           response_outside_c, outlet_c, fresh, defrost || valve_defrost, may_learn,
           static_cast<uint32_t>(raw.compressor_frequency.received_ms), applied_ms,
           fresh ? static_cast<uint32_t>(receipt_now - raw.compressor_frequency.received_ms) : UINT32_MAX});
      if (snapshot.response_changed)
        ESP_LOGI("quatt.strategy", "HP%u compressor response confirmed: request %u Hz, measured %u Hz", hp,
                 snapshot.requested_hz, snapshot.actual_hz);
      return snapshot;
    };
    return {capture_feedback(true, id(hp1_last_applied_level), id(hp1_defrost).state, id(hp1_4_way_valve).state),
#if OQ_TOPOLOGY_DUO
            capture_feedback(false, id(hp2_last_applied_level), id(hp2_defrost).state, id(hp2_4_way_valve).state)
#else
            {}
#endif
    };
  }

  bool demand_end_confirmed_{false};
  esphome::openquatt_decision_log::heating_stop::Snapshot stop_snapshot_;
  void publish_startup_wait_(uint32_t now_ms, float requested_w) {
    this->demand_end_confirmed_ = false;
    this->ordinary_warmup_slew_ = false;
    this->warmup_request_w_ = NAN;
    // No stale strategy request or boiler-assist output may survive acquisition.
    // The independent actuator/incident safety gates keep owning compressor stops.
    this->warmup_low_load_request_w_ = NAN;
    id(oq_ph_request_hp1_level) = id(oq_ph_request_hp2_level) = id(oq_ph_request_owner_hp) = 0;
    id(oq_ph_request_reason_code) = 0;
    id(oq_ph_fast_intent_code) = 0;
    id(oq_phouse_req_w) = requested_w;
    id(oq_demand_raw) = id(oq_demand_filtered) = id(oq_heating_demand_filtered) = 0;
    id(oq_demand_filtered_prev) = 0;
    id(oq_P_hp_cap_w) = id(oq_P_deficit_w) = NAN;
    id(oq_strategy_phase_code) = 0;
    id(oq_strategy_requested_power_w) = requested_w;
    id(oq_strategy_supply_target_temp) = NAN;
    id(oq_strategy_heat_request_active) = false;
    id(oq_strategy_hp_expected_power_w) = id(oq_strategy_hp_max_power_w) = NAN;
    id(oq_strategy_hp_saturated) = id(oq_strategy_output_valid) = false;
    id(oq_strategy_output_source_code) = 3;
    id(oq_strategy_output_updated_ms) = now_ms;
    id(oq_strategy_phase_text)
        .publish_state(this->startup_phase_ == oq_power_house::StartupPhase::WAITING_INPUTS ? "waiting_inputs"
                                                                                            : "input_timeout");
  }

  template <typename T>
  static void set_number_(T& number, float value) {
    auto call = number.make_call();
    call.set_value(value);
    call.perform();
  }

  oq_power_house_dispatch::DispatchState dispatch_state_;
#if OQ_TOPOLOGY_DUO
  float handoff_request_w_ = NAN;
  uint32_t handoff_real_start_ms_ = 0;
#endif
  oq_power_house_defrost_recovery::State defrost_recovery_;
  float defrost_recovery_extra_w_ = 0.0f;
  std::array<oq_compressor_feedback::Observer, 2> compressor_feedback_{};
  bool was_warming_ = false;
  bool ordinary_warmup_slew_ = false;
  oq_heat_intent::State intent_state_;
#ifdef USE_OPENQUATT_BLE
  oq_input_source::BleRoomRequest ble_room_request_;
#endif
  oq_power_house::DemandState demand_state_;
  oq_power_house::DemandState warmup_normal_demand_state_;
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
  oq_power_house::DemandEvaluationFrame demand_frame_;
  std::atomic<TaskHandle_t> frame_owner_{nullptr};
  std::atomic<oq_power_house::ShadowDemandReason> frame_invalid_reason_{
      oq_power_house::ShadowDemandReason::SETTINGS_CHANGED};
#endif
  float fast_floor_w_{0.0f};
  float warmup_request_w_ = NAN;           // HP slew only; never house history or restart state.
  float warmup_low_load_request_w_ = NAN;  // Original capped demand for the low-load gate only.
  bool warmup_low_load_extension_ = false;
  std::string last_optimizer_reason_;
  oq_power_house_run_extension::State run_extension_state_;
  bool warmup_extension_restart_ = false;
  bool warmup_extension_running_ = false;
  oq_power_house_run_extension::Phase last_run_ext_phase_{oq_power_house_run_extension::Phase::INACTIVE};
  // One-shot boot deadline: strategy resets must not re-arm the grace period.
  oq_power_house::StartupPhase startup_phase_{oq_power_house::StartupPhase::WAITING_INPUTS};
  bool run_ext_blocked_{false};
  float run_ext_base_w_{0.0f};
  float run_ext_effective_w_{0.0f};
  float run_ext_floor_w_{0.0f};
  float run_ext_comfort_stop_c_{NAN};
  float run_ext_warm_restart_c_{NAN};
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_power_house_runtime
#endif
