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
#include "esphome/components/openquatt_incident_manager/OpenQuattRestartHandoff.h"
#include "oq_power_house_demand_logic.h"
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
#include <atomic>
#include "oq_ph_shadow_demand_types.h"
#endif
#include "oq_sensor_source_runtime.h"
#include "oq_power_house_dispatch_logic.h"
#include "../service/tasks/oq_manual_hp_logic.h"
#include "oq_power_house_defrost_recovery_logic.h"
#include "oq_power_house_hydronic_correction_logic.h"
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
  float flow_mismatch_threshold_lph;
};

struct HydronicCorrection {
  float scale = 1.0f;
  float measured_w = NAN;
  float modelled_w = NAN;
  bool applied = false;
};

struct HydronicCorrectionHistory {
  bool valid = false;
  float scale = NAN;
  float measured_w = NAN;
  float model_before_w = NAN;
  float model_after_w = NAN;
  int hp1_level = 0;
  int hp2_level = 0;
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
    const auto warmup = oq_warmup_runtime::runtime().control_target(
        id(room_setpoint_selected).state, id(oq_warmup_trigger_c).state, id(oq_warmup_enabled).state, room_c);
    const float effective_target_c = warmup.effective_c;
    const bool warming = warmup.limited;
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
    if (config.loop_ms == 0) {
      this->hydronic_correction_active_ = false;
      this->level_selection_error_gap_w_ = NAN;
      this->level_selection_incumbent_retained_ = false;
      this->hp1_feedback_hold_level_ = this->hp2_feedback_hold_level_ = 0;
      return;
    }
    if (!cadence.due && this->startup_phase_ == oq_power_house::StartupPhase::READY) return;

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
      this->hydronic_correction_active_ = false;
      this->level_selection_error_gap_w_ = NAN;
      this->level_selection_incumbent_retained_ = false;
      this->hp1_feedback_hold_level_ = this->hp2_feedback_hold_level_ = 0;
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
    const auto intent = oq_heat_intent_runtime::evaluate(
        now_ms, applied_total > 0, room_resume_delta_c, 10000UL, config.ot_room_temperature_fresh,
        config.ot_room_setpoint_fresh, this->intent_state_, effective_target_c, warming);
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
    bool hp1_model_available = false;
    bool hp2_model_available = false;
    bool hp1_runnable_candidate = false;
    bool hp2_runnable_candidate = false;
    const auto build_hp = [&](oq_power_house_dispatch::HpInput& result, bool hp1,
                              const oq_hp_candidate::HpCandidateState& candidate, bool defrost, bool valve_defrost) {
      result.candidate = candidate;
      uint32_t last_start_ms = id(hp1_last_real_heat_start_ms);
#if OQ_TOPOLOGY_DUO
      if (!hp1) last_start_ms = id(hp2_last_real_heat_start_ms);
#endif
      const bool peer_valve_defrost = duo && (hp1 ? hp2_valve_defrost : hp1_valve_defrost);
      result.feedback_hold_level = feedback[hp1 ? 0 : 1].hold_level(
          candidate.previous_applied_level, frequency.frequency_allowed(hp1, 2, candidate.previous_applied_level),
          may_settle, water_guard_clear && !peer_valve_defrost);
      result.stop_inhibited = candidate.previous_applied_level > 0 && !candidate.must_stop &&
                              (oq_request::min_runtime_window_active(now_ms, last_start_ms, minimum_runtime_ms));
      result.defrost = defrost;
      result.valve_defrost = valve_defrost;
      result.levels[0] = {true, true, true, 0.0f, 0.0f};
      for (int level = 1; level <= frequency.automatic_level_limit(hp1, 2); ++level) {
        const auto prediction = oq_perf::predict_candidate(frequency, frequency.performance_variant(hp1), hp1, level,
                                                           outside_c, supply_c, allow_low_supply_boundary_estimate);
        const bool allowed = prediction.frequency_policy_allowed;
        const auto power = model.unit(hp1, level);
        float thermal_w = performance_valid ? power.thermal_w : NAN;
        float electrical_w = performance_valid ? power.electrical_w : NAN;
        if (valve_defrost && std::isfinite(thermal_w)) thermal_w *= defrost_factor;
        const bool thermal_valid = std::isfinite(thermal_w) && thermal_w >= 0.0f;
        const bool electrical_valid = std::isfinite(electrical_w) && electrical_w >= 0.0f;
        result.levels[level] = {allowed,          thermal_valid,
                                electrical_valid, thermal_w,
                                electrical_w,     static_cast<uint8_t>(std::max(0, model.hz[hp1 ? 0 : 1][level]))};
        bool& model_available = hp1 ? hp1_model_available : hp2_model_available;
        bool& runnable_candidate = hp1 ? hp1_runnable_candidate : hp2_runnable_candidate;
        model_available |= prediction.runtime_frequency_known && power.valid();
        runnable_candidate |= allowed && thermal_valid && electrical_valid;
      }
    };

    oq_power_house_dispatch::DispatchInput dispatch_input{now_ms, requested_w, duo, performance_valid, lead_is_hp1};
    build_hp(dispatch_input.hp1, true, hp1_candidate, hp1_defrost_active, hp1_valve_defrost);
#if OQ_TOPOLOGY_DUO
    build_hp(dispatch_input.hp2, false, hp2_candidate, hp2_defrost_active, hp2_valve_defrost);
#endif
    this->hp1_feedback_hold_level_ = dispatch_input.hp1.feedback_hold_level;
    this->hp2_feedback_hold_level_ = dispatch_input.hp2.feedback_hold_level;
    // A single infeasible working point can still have valid alternatives.
    const bool active_model_missing =
        (retained_hp1 > 0 && !hp1_model_available) || (duo && retained_hp2 > 0 && !hp2_model_available);
    const bool any_servable_candidate =
        (oq_hp_candidate::may_serve_candidate(hp1_candidate) && hp1_runnable_candidate) ||
        (duo && oq_hp_candidate::may_serve_candidate(hp2_candidate) && hp2_runnable_candidate);
    dispatch_input.performance_valid =
        performance_valid && !active_model_missing && (model.coupled || any_servable_candidate);
    dispatch_input.pair_context = &model;
    if (model.coupled) {
      dispatch_input.pair_power = &oq_water_performance::CandidateModel::dispatch;
      dispatch_input.pair_context = &model;
    }
#if OQ_TOPOLOGY_DUO
    const bool flow_measurement_consistent = !id(oq_flow_mismatch).state;
#else
    const bool flow_measurement_consistent = true;
#endif
    const bool protection_hold = oq_power_house_dispatch::tail_active(this->dispatch_state_.hp1_defrost, now_ms,
                                                                      oq_power_house_dispatch::kDefrostHoldMs) ||
                                 oq_power_house_dispatch::tail_active(this->dispatch_state_.hp2_defrost, now_ms,
                                                                      oq_power_house_dispatch::kDefrostHoldMs) ||
                                 oq_power_house_dispatch::tail_active(this->dispatch_state_.oil_return, now_ms,
                                                                      oq_power_house_dispatch::kOilReturnHoldMs);
    const bool hydronic_correction_allowed =
        id(oq_control_mode_code) == 2 && demand.valid && !warming && std::isfinite(requested_w) && requested_w > 0.0f &&
        !support_run && !oq_manual_hp::owns_control() && water_guard_clear && !hp1_defrost_active &&
        !hp2_defrost_active && !hp1_valve_defrost && !hp2_valve_defrost && !hp1_oil_return && !hp2_oil_return &&
        !id(oq_lowflow_fault_active) && id(heating_enable_valid).has_state() && id(heating_enable_valid).state &&
        id(heating_enable_selected).has_state() && id(heating_enable_selected).state && flow_measurement_consistent &&
        !id(oq_cold_start_pending) && !id(oq_cold_start_hp_blocked) && !id(oq_cold_start_assist_active) &&
        !id(oq_outside_temp_selected_hold_active) && !protection_hold && !hp1_candidate.must_stop &&
        !hp2_candidate.must_stop && !hp1_candidate.link_suspect && !hp2_candidate.link_suspect;
    const bool hydronic_correction_strategy_enabled = id(ph_hydronic_correction_enabled).state;
    const auto hydronic_correction =
        hydronic_correction_(config, retained_hp1, retained_hp2, model, feedback, hydronic_correction_strategy_enabled,
                             dispatch_input.performance_valid && hydronic_correction_allowed);
    oq_power_house_dispatch::DispatchTuning dispatch_tuning{
        id(oq_power_limit_soft_w),        peak_limit_w,
        config.optimizer_penalty_per_w,   config.topology_power_margin_w,
        config.topology_heat_advantage_w, demand_input.rated_w * config.defrost_comp_min_house_fraction,
        config.defrost_comp_boost_steps,
    };
    float minimum_viable_w = NAN;
    int minimum_viable_level = 0;
    const auto include_minimum = [&](const oq_power_house_dispatch::HpInput& hp) {
      if (!oq_hp_candidate::may_serve_candidate(hp.candidate)) return;
      for (int level = 1; level <= oq_power_house_dispatch::kMaxLevel; ++level) {
        const auto& estimate = hp.levels[level];
        if (!estimate.allowed || !estimate.thermal_valid || !std::isfinite(estimate.thermal_w) ||
            estimate.thermal_w <= 0.0f)
          continue;
        if (!std::isfinite(minimum_viable_w) || estimate.thermal_w < minimum_viable_w ||
            (estimate.thermal_w == minimum_viable_w && level < minimum_viable_level)) {
          minimum_viable_w = estimate.thermal_w;
          minimum_viable_level = level;
        }
      }
    };
    include_minimum(dispatch_input.hp1);
#if OQ_TOPOLOGY_DUO
    include_minimum(dispatch_input.hp2);
#endif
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
    if (warming && !demand.external && dispatch_input.performance_valid &&
        (intent.fast_start || intent.room_recovery_active) &&
        ((std::isfinite(warmup.boost_baseline_c) && effective_target_c > warmup.boost_baseline_c) ||
         std::isfinite(this->warmup_request_w_)) &&
        std::isfinite(minimum_viable_w) && minimum_viable_w > 0.0f && id(oq_water_temp_limit_factor) >= 0.999f) {
      // One time advance, with a separate HP slew value. The artificial Pmin
      // lift must never feed the house-demand history or boiler deficit.
      auto hp_state = previous_demand_state;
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
    } else
      this->warmup_request_w_ = NAN;
    if (warming) demand.next.comfort_memory_c = 0.0f;
    this->demand_state_ = demand.next;
    id(oq_phouse_last_ms) = demand.next.last_ms;
    id(oq_phouse_comfort_memory_c) = demand.next.comfort_memory_c;
    id(oq_phouse_demand_external) = demand.external;
    // Ordinary room recovery retains a room-demand start until the full setpoint.
    // Controlled warmup also retains an existing run through intermediate steps,
    // until real comfort or session cancellation. Releasing this floor lets normal
    // demand take over; it does not force a stop at the setpoint.
    const bool recovery_floor_active = (intent.fast_start || intent.room_recovery_active) &&
                                       std::isfinite(minimum_viable_w) && id(oq_water_temp_limit_factor) >= 0.999f;
    float recovery_floor_adjustment_w = 0.0f;
    if (recovery_floor_active) {
      const float before_recovery_floor_w = requested_w;
      requested_w = std::max(requested_w, minimum_viable_w);
      recovery_floor_adjustment_w = requested_w - before_recovery_floor_w;
      house_requested_w = std::max(house_requested_w, minimum_viable_w);
      next_last_w = std::max(next_last_w, house_requested_w);
      this->fast_floor_w_ = house_requested_w;
      if (std::isfinite(this->warmup_request_w_)) this->warmup_request_w_ = requested_w;
    } else if (applied_total == 0) {
      this->fast_floor_w_ = 0.0f;
    }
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
    // Defrost and oil-return continuity only: a topology-optimizer hold must
    // never count as an active #608 run, otherwise #608 could request Pmin
    // from a true standstill after both compressors already stopped.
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
    this->run_ext_effective_w_ = effective_requested_w;
    requested_w = effective_requested_w;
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
    const float request_limit_w = oq_supervisory_power_runtime::runtime().request_limit_w(demand_input.rated_w);
    const float before_supervisory_limit_w = requested_w;
    requested_w = oq_supervisory_power::limit_request_w(requested_w, request_limit_w);
    const float supervisory_limit_adjustment_w = requested_w - before_supervisory_limit_w;
    const bool request_active = std::isfinite(requested_w) && requested_w > 0.0f;
    dispatch_input.requested_w = requested_w;
    const bool oil_return_hold_active = oq_power_house_dispatch::tail_active(this->dispatch_state_.oil_return, now_ms,
                                                                             oq_power_house_dispatch::kOilReturnHoldMs);
    const float selection_thermal_scale =
        oq_power_house_dispatch::eligible_thermal_selection_scale(hydronic_correction.scale, oil_return_hold_active);
    const bool hydronic_correction_active = hydronic_correction.applied && selection_thermal_scale != 1.0f;
    this->hydronic_correction_active_ = hydronic_correction_active;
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
                                                             pending_single, handoff_evidence, selection_thermal_scale);
    const bool run_extension_correction_guard =
        this->run_extension_state_.cycle_armed && selection_thermal_scale != 1.0f;
    oq_power_house_dispatch::DispatchDecision uncorrected_baseline;
    if (run_extension_correction_guard) {
      uncorrected_baseline = oq_power_house_dispatch::decide_dispatch(
          dispatch_input, dispatch_tuning, this->dispatch_state_,
          &oq_water_performance::CandidateModel::confirmed_power, pending_single, handoff_evidence);
    }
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
            {comparison_levels(0), comparison_levels(1)}, selection_thermal_scale);
        if (run_extension_correction_guard)
          uncorrected_baseline = oq_power_house_dispatch::retain_running_topology(
              dispatch_input, dispatch_tuning, uncorrected_baseline, pump_w,
              &oq_water_performance::CandidateModel::confirmed_power, {comparison_levels(0), comparison_levels(1)});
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
    if (run_extension_correction_guard) {
      oq_power_house_dispatch::apply_defrost_recovery(dispatch_input, dispatch_tuning,
                                                      run_ext_decision.floor_active ? 0.0f : recovery_w,
                                                      request_limit_w, uncorrected_baseline);
      dispatch = oq_power_house_dispatch::limit_run_extension_correction_upshift(dispatch, uncorrected_baseline,
                                                                                 selection_thermal_scale);
    }
    this->level_selection_error_gap_w_ = dispatch.level_selection_error_gap_w;
    this->level_selection_incumbent_retained_ = dispatch.level_selection_incumbent_retained;
    if (hydronic_correction_active) {
      this->last_hydronic_correction_.valid = true;
      this->last_hydronic_correction_.scale = hydronic_correction.scale;
      if (std::isfinite(hydronic_correction.measured_w) && std::isfinite(hydronic_correction.modelled_w)) {
        this->last_hydronic_correction_.measured_w = hydronic_correction.measured_w;
        this->last_hydronic_correction_.model_before_w = hydronic_correction.modelled_w;
        this->last_hydronic_correction_.model_after_w = hydronic_correction.modelled_w * hydronic_correction.scale;
      }
      this->last_hydronic_correction_.hp1_level = dispatch.hp1_level;
      this->last_hydronic_correction_.hp2_level = dispatch.hp2_level;
    } else {
      this->last_hydronic_correction_.valid = false;
    }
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
    this->hydronic_correction_active_ = false;
    this->hydronic_correction_state_ = {};
    this->last_hydronic_correction_ = {};
    this->level_selection_error_gap_w_ = NAN;
    this->level_selection_incumbent_retained_ = false;
    this->hp1_feedback_hold_level_ = this->hp2_feedback_hold_level_ = 0;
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
    this->was_warming_ = false;
    this->fast_floor_w_ = 0.0f;
    this->warmup_request_w_ = NAN;
    this->run_extension_state_ = {};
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
  float hydronic_correction_scale_factor() const {
    return this->last_hydronic_correction_.valid ? this->last_hydronic_correction_.scale : NAN;
  }
  bool hydronic_correction_active() const { return this->hydronic_correction_active_; }
  float level_selection_error_gap_w() const { return this->level_selection_error_gap_w_; }
  bool level_selection_incumbent_retained() const { return this->level_selection_incumbent_retained_; }
  int hp1_feedback_hold_level() const { return this->hp1_feedback_hold_level_; }
  int hp2_feedback_hold_level() const { return this->hp2_feedback_hold_level_; }
  float hydronic_correction_measured_w() const {
    return this->last_hydronic_correction_.valid ? this->last_hydronic_correction_.measured_w : NAN;
  }
  float hydronic_correction_model_before_w() const {
    return this->last_hydronic_correction_.valid ? this->last_hydronic_correction_.model_before_w : NAN;
  }
  float hydronic_correction_model_after_w() const {
    return this->last_hydronic_correction_.valid ? this->last_hydronic_correction_.model_after_w : NAN;
  }
  float hydronic_correction_hp1_level() const {
    return this->last_hydronic_correction_.valid ? static_cast<float>(this->last_hydronic_correction_.hp1_level) : NAN;
  }
  float hydronic_correction_hp2_level() const {
    return this->last_hydronic_correction_.valid ? static_cast<float>(this->last_hydronic_correction_.hp2_level) : NAN;
  }
  float run_extension_floor_w() const { return this->run_ext_floor_w_; }
  float run_extension_effective_w() const { return this->run_ext_effective_w_; }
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
  HydronicCorrection hydronic_correction_(const TickConfig& config, int hp1_level, int hp2_level,
                                          const oq_water_performance::CandidateModel& model,
                                          const std::array<oq_compressor_feedback::Snapshot, 2>& feedback,
                                          bool strategy_enabled, bool allowed) {
    namespace correction = oq_power_house_hydronic_correction;
    HydronicCorrection result;
    if (!strategy_enabled) {
      correction::reset(this->hydronic_correction_state_);
      return result;
    }

    const uint64_t now = oq_sources::monotonic_ms();
    const auto& sensor_runtime = oq_sensor_source::runtime();
    const auto resolved_flow = sensor_runtime.resolved_flow_rate();
    correction::Sample sample;
    sample.now_ms = now;
    sample.context_valid = true;
    sample.eligible = allowed && model.coupled && hp1_level + hp2_level > 0;
    sample.compressor_stable = true;
    sample.topology_key = static_cast<uint8_t>((hp1_level > 0 ? 1U : 0U) | (hp2_level > 0 ? 2U : 0U));
    sample.compressor_level_key =
        static_cast<uint16_t>((static_cast<uint16_t>(hp1_level) << 5U) | static_cast<uint16_t>(hp2_level));
    sample.flow_generation = resolved_flow.configuration_generation;
    sample.flow_route = static_cast<uint8_t>(resolved_flow.route);

    const auto append_receipt = [&](const oq_sources::RawFloatReceipt& receipt, bool temperature) {
      if (sample.receipt_count >= correction::kMaximumReceiptCount) {
        sample.eligible = false;
        return;
      }
      sample.receipt_ms[sample.receipt_count++] = receipt.received_ms;
      if (temperature)
        ++sample.temperature_receipt_count;
      else
        ++sample.flow_receipt_count;
      if (!receipt.received || !receipt.valid || !receipt.fresh(now, correction::kMaximumMeasurementAgeMs))
        sample.eligible = false;
    };
    const auto append_flow_receipts = [&]() {
      using Route = oq_sources::LearningSourceRoute;
      switch (resolved_flow.route) {
        case Route::CONTROLLER_FLOW:
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
          append_receipt(oq_sources::current_controller_filtered_flow(), false);
#else
          sample.eligible = false;
#endif
          break;
        case Route::HP1_FLOW:
          append_receipt(oq_sources::hp1.flow, false);
          break;
        case Route::HP2_FLOW:
#if OQ_TOPOLOGY_DUO
          append_receipt(oq_sources::hp2.flow, false);
#else
          sample.eligible = false;
#endif
          break;
        case Route::FLOW_AGGREGATE: {
          oq_sources::RawFloatReceipt primary;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
          if (id(hp_generation).has_state() && id(hp_generation).current_option() == "V1")
            primary = oq_sources::current_controller_filtered_flow();
          else
#endif
            primary = oq_sources::hp1.flow;
          append_receipt(primary, false);
#if OQ_TOPOLOGY_DUO
          append_receipt(oq_sources::hp2.flow, false);
#endif
          break;
        }
        default:
          sample.eligible = false;
          break;
      }
    };
    sample.flow_lph =
        sensor_runtime.verified_flow_lph(now, config.hp_water_temp_stale_ms, config.flow_mismatch_threshold_lph);
    if (!std::isfinite(sample.flow_lph) || sample.flow_lph < config.minimum_flow_lph || sample.flow_lph > 3000.0f)
      sample.eligible = false;

    bool readings_valid = true;
    float measured_w = 0.0f;
    const auto measure_unit = [&](bool hp1, int level) {
      if (level <= 0) return;
      const auto* receipts = &oq_sources::hp1;
      bool online = id(hp1_is_online);
      float inlet_offset = id(hp1_water_in_temp_offset).state;
      float outlet_offset = id(hp1_water_out_temp_offset).state;
#if OQ_TOPOLOGY_DUO
      if (!hp1) {
        receipts = &oq_sources::hp2;
        online = id(hp2_is_online);
        inlet_offset = id(hp2_water_in_temp_offset).state;
        outlet_offset = id(hp2_water_out_temp_offset).state;
      }
#else
      if (!hp1) {
        readings_valid = false;
        return;
      }
#endif
      const auto& response = feedback[hp1 ? 0 : 1];
      sample.temperature_offsets_c[sample.offset_count++] = inlet_offset;
      sample.temperature_offsets_c[sample.offset_count++] = outlet_offset;
      append_receipt(receipts->water_in, true);
      append_receipt(receipts->water_out, true);
      sample.compressor_stable = sample.compressor_stable && response.current_level_stable;
      const bool valid =
          online && response.current_level_stable && std::isfinite(inlet_offset) && std::isfinite(outlet_offset) &&
          receipts->working_mode.fresh(now, 30000U) && receipts->working_mode.value == 2.0f &&
          receipts->compressor_frequency.fresh(now, 30000U) && receipts->compressor_frequency.value > 3.0f &&
          receipts->water_in.fresh(now, config.hp_water_temp_stale_ms) &&
          receipts->water_out.fresh(now, config.hp_water_temp_stale_ms) && std::isfinite(sample.flow_lph);
      if (!valid) {
        readings_valid = false;
        return;
      }
      const float heat_w = oq_energy::hp_heating_power(
          receipts->working_mode.value, receipts->water_in.value + inlet_offset,
          receipts->water_out.value + outlet_offset, sample.flow_lph, config.water_cp_j_per_kgk);
      if (!std::isfinite(heat_w) || heat_w <= 0.0f) {
        readings_valid = false;
        return;
      }
      measured_w += heat_w;
    };

    measure_unit(true, hp1_level);
    measure_unit(false, hp2_level);
    append_flow_receipts();
    const auto modelled = model.pair(hp1_level, hp2_level);
    sample.measured_w = readings_valid ? measured_w : NAN;
    sample.modelled_w = modelled.valid() ? modelled.thermal_w : NAN;
    sample.eligible = sample.eligible && readings_valid && modelled.valid();
    result.scale = correction::update(this->hydronic_correction_state_, sample);
    result.measured_w = sample.measured_w;
    result.modelled_w = sample.modelled_w;
    result.applied = std::fabs(result.scale - 1.0f) > 0.0001f;
    return result;
  }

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
    const uint8_t route =
        oq_flow_calibration::runtime().selected_from_curve() ? UINT8_MAX : static_cast<uint8_t>(flow.route);
    const float offset_c = outlet_offset_c - id(hp1_water_in_temp_offset).state;
    // HP1 inlet to the last outdoor unit's outlet encloses the heating circuit.
    const float net_w = oq_power_house_defrost_recovery::measured_heat_w(
        hp1.water_in, outlet, id(flow_rate_selected).state, receipt_now, config.loop_ms, offset_c,
        config.water_cp_j_per_kgk, config.minimum_flow_lph);
    return oq_power_house_defrost_recovery::update(
        this->defrost_recovery_, {now_ms, valid, defrost, heating, normal_w, net_w, room_c, setpoint_c,
                                  flow.configuration_generation, route, offset_c});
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
    // No stale strategy request or boiler-assist output may survive acquisition.
    // The independent actuator/incident safety gates keep owning compressor stops.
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
  oq_power_house_hydronic_correction::State hydronic_correction_state_;
  HydronicCorrectionHistory last_hydronic_correction_;
  bool hydronic_correction_active_{false}, level_selection_incumbent_retained_{false};
  float level_selection_error_gap_w_{NAN};
  uint8_t hp1_feedback_hold_level_{0}, hp2_feedback_hold_level_{0};
#if OQ_TOPOLOGY_DUO
  float handoff_request_w_ = NAN;
  uint32_t handoff_real_start_ms_ = 0;
#endif
  oq_power_house_defrost_recovery::State defrost_recovery_;
  float defrost_recovery_extra_w_ = 0.0f;
  std::array<oq_compressor_feedback::Observer, 2> compressor_feedback_{};
  bool was_warming_ = false;
  oq_heat_intent::State intent_state_;
#ifdef USE_OPENQUATT_BLE
  oq_input_source::BleRoomRequest ble_room_request_;
#endif
  oq_power_house::DemandState demand_state_;
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
  oq_power_house::DemandEvaluationFrame demand_frame_;
  std::atomic<TaskHandle_t> frame_owner_{nullptr};
  std::atomic<oq_power_house::ShadowDemandReason> frame_invalid_reason_{
      oq_power_house::ShadowDemandReason::SETTINGS_CHANGED};
#endif
  float fast_floor_w_{0.0f};
  float warmup_request_w_ = NAN;  // HP slew only; never house history or restart state.
  std::string last_optimizer_reason_;
  oq_power_house_run_extension::State run_extension_state_;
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
