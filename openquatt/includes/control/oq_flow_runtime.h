#pragma once

#include <math.h>
#include <stdint.h>

#include "../sources/oq_source_receipt_runtime.h"
#include "oq_boot_resume_runtime.h"
#include "oq_defrost_logic.h"
#include "oq_flow_control_logic.h"
#include "oq_flow_delta_t_runtime.h"
#include "oq_sensor_source_runtime.h"
#include "../service/oq_service_logic.h"
#include "../service/tasks/oq_manual_hp_logic.h"

namespace oq_flow_runtime {

struct TickConfig {
  float dt_s = 10.0f;
  int startup_hold_s = 20;
  int frost_ipwm = 800;
  float minimum_flow_lph = 400.0f;
  bool compressor_postflow_active = false;
  float mismatch_threshold_lph = 150.0f;
};

class Runtime {
 public:
  float local_flow(float mismatch_threshold_lph) const {
    float hp1_flow_lph = id(hp1_flow).state;
#if OQ_TOPOLOGY_DUO
    const float hp2_flow_lph = id(hp2_flow).state;
#else
    const float hp2_flow_lph = NAN;
#endif
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    auto primary = oq_sources::hp1.flow;
#endif
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (id(hp_generation).has_state() && id(hp_generation).current_option() == "V1") {
      hp1_flow_lph = id(flow_rate_controller).state;
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
      primary = oq_sources::current_controller_filtered_flow();
#endif
    }
#endif
    const auto selected =
        oq_flow_control::local_flow_selection(OQ_TOPOLOGY_DUO, hp1_flow_lph, hp2_flow_lph, mismatch_threshold_lph);
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
#if OQ_TOPOLOGY_DUO
    const auto& secondary = oq_sources::hp2.flow;
#else
    const oq_sources::RawFloatReceipt secondary;
#endif
    oq_sources::local_flow =
        oq_flow_control::local_flow_receipt(selected, primary, hp1_flow_lph, secondary, hp2_flow_lph);
#endif
    return selected.value;
  }

  bool flow_mismatch(float threshold_lph, float hysteresis_lph) {
    const oq_flow::PumpRelayState hp1_pump{id(hp1_is_online) && id(hp1_pump_relay).has_state(),
                                           id(hp1_pump_relay).state};
#if OQ_TOPOLOGY_DUO
    const oq_flow::PumpRelayState hp2_pump{id(hp2_is_online) && id(hp2_pump_relay).has_state(),
                                           id(hp2_pump_relay).state};
    const bool secondary_enabled = true;
    const float hp2_flow_lph = id(hp2_flow).state;
#else
    const oq_flow::PumpRelayState hp2_pump{};
    const bool secondary_enabled = false;
    const float hp2_flow_lph = NAN;
#endif
    return oq_flow_control::update_mismatch(
        mismatch_, {secondary_enabled, hp1_pump, hp2_pump, id(hp1_flow).state, hp2_flow_lph, threshold_lph,
                    hysteresis_lph, (uint32_t)millis(), 30000UL});
  }

  void service_tick() {
    if (id(oq_control_mode_code) != 100) return;
    const int task_code = id(oq_commissioning_task_code);
    const bool air_purge = id(oq_air_purge_active) && task_code == oq_commissioning::TASK_AIR_PURGE;
    const bool quick_flow_test = id(oq_quick_flow_test_active) && task_code == oq_commissioning::TASK_MANUAL_FLOW;
    if (!air_purge && !quick_flow_test) return;

    const int pwm = oq_flow_control::clamp_ipwm(air_purge ? (int)id(oq_air_purge_target_ipwm)
                                                          : (int)id(oq_quick_flow_test_target_ipwm));
    set_output_pwm_(pwm);
    write_pumps_(pwm);
  }

#if OQ_TOPOLOGY_DUO
  esphome::openquatt_incident_manager::restart_handoff::PumpTrial capture_ota_pump_trial() const {
    if (!pump_trial_route_()) return {};
    const auto sample = oq_sensor_source::runtime().postflow_sample(oq_sources::monotonic_ms());
    const int last_good = id(oq_flow_last_good_pwm);
    if (sample.invalid || !sample.flow.valid ||
        sample.flow.value < std::max(500.0f, oq_boot_resume_runtime::minimum_flow_lph) ||
        sample.route != static_cast<uint8_t>(oq_input_source::FlowRoute::AGGREGATE) || sample.pumps != 3U ||
        sample.confirmed_pwm != last_good || last_good <= oq_flow_control::kMinimumIpwm ||
        last_good > oq_flow_control::kMaximumIpwm)
      return {};
    return {0U, static_cast<uint16_t>(last_good), sample.route, sample.pumps};
  }
#endif

  void tick(const TickConfig& config) {
    oq_flow_delta_t_runtime::TickScope delta_t_scope;  // ends the Delta T cycle on paths that skip apply()
    const int cm_code = id(oq_control_mode_code);
    const int task_code = id(oq_commissioning_task_code);
    const bool want_manual = id(oq_flow_control_mode).active_index().value_or(0) == 1;
    const bool frost = cm_code == 98;
    const bool postflow = cm_code == 1 && config.compressor_postflow_active;
    if (!postflow) {
      postflow_recovery_ = {};
#if OQ_TOPOLOGY_DUO
      pump_trial_started_ms_ = 0;
#endif
    }
    const bool cm100_idle = cm_code == 100 && task_code == oq_commissioning::TASK_NONE;
    const bool flow_idle = cm_code == 0 || cm100_idle;
    const bool cm100_task_started =
        cm_code == 100 && task_code != oq_commissioning::TASK_NONE &&
        (last_cm_code_ != 100 || last_task_code_ == oq_commissioning::TASK_NONE || last_task_code_ != task_code);

    if ((was_flow_idle_ && !flow_idle) || cm100_task_started) {
      auto_after_frost_ = false;
      start_auto_(config, cm100_task_started ? "CM100-task" : "idle->*");
    }
    was_flow_idle_ = flow_idle;
    last_cm_code_ = cm_code;
    last_task_code_ = task_code;

    const bool auto_target_is_cooling = cm_code == 5;
    if (flow_idle) {
      was_manual_ = want_manual;
      last_auto_target_is_cooling_ = auto_target_is_cooling;
      pi_.stable_cnt = 0;
      pi_.startup_hold = 0;
      pi_.sp_f = NAN;
      pi_.last_e = 0.0f;
      publish_mode_(cm100_idle ? oq_flow_control::ExecutionMode::CM100_IDLE : oq_flow_control::ExecutionMode::CM0);
      return;
    }

    const int fixed_mode = frost ? 2 : 0;
    if (fixed_mode != last_fixed_mode_) {
      reset_pi_();
    }
    if (!want_manual && !frost && !auto_after_frost_ && auto_target_is_cooling != last_auto_target_is_cooling_) {
      ESP_LOGI("flow", "AUTO target switched to %s flow setpoint", auto_target_is_cooling ? "cooling" : "normal");
      start_auto_(config, auto_target_is_cooling ? "AUTO->cooling" : "AUTO->normal");
    }
    last_auto_target_is_cooling_ = auto_target_is_cooling;
    last_fixed_mode_ = fixed_mode;

    if (id(oq_flow_autotune_active) && cm_code == 100 && task_code == oq_commissioning::TASK_FLOW_AUTOTUNE && !frost) {
      const int pwm = oq_flow_control::clamp_ipwm((int)id(oq_flow_autotune_pwm));
      set_output_pwm_(pwm);
      pi_.stable_cnt = 0;
      pi_.pi_failsafe = false;
      write_pumps_(pwm);
      publish_mode_(oq_flow_control::ExecutionMode::AUTOTUNE);
      return;
    }
    if (id(oq_air_purge_active) && cm_code == 100 && task_code == oq_commissioning::TASK_AIR_PURGE && !frost) {
      set_output_pwm_(oq_flow_control::clamp_ipwm((int)id(oq_air_purge_target_ipwm)));
      pi_.stable_cnt = 0;
      pi_.pi_failsafe = false;
      publish_mode_(oq_flow_control::ExecutionMode::AIR_PURGE);
      return;
    }
    if (id(oq_quick_flow_test_active) && cm_code == 100 && task_code == oq_commissioning::TASK_MANUAL_FLOW && !frost) {
      set_output_pwm_(oq_flow_control::clamp_ipwm((int)id(oq_quick_flow_test_target_ipwm)));
      pi_.stable_cnt = 0;
      pi_.pi_failsafe = false;
      publish_mode_(oq_flow_control::ExecutionMode::QUICK_FLOW_TEST);
      return;
    }

    if (was_manual_ && !want_manual) start_auto_(config, "MANUAL->AUTO");
    was_manual_ = want_manual;

    const bool manual_flow_pi =
        id(oq_manual_flow_active) && cm_code == 100 && task_code == oq_commissioning::TASK_MANUAL_FLOW;
    const bool hp_water_calibration_pi = id(oq_hp_water_calibration_active) && cm_code == 100 &&
                                         task_code == oq_commissioning::TASK_HP_WATER_CALIBRATION;
    // The write guard preserves the actual circulation during acquisition. Do
    // not advance AUTO from a command that neither ODU could have received.
    if (!want_manual && !frost && !auto_after_frost_ && pump_boot_resume_pending_(millis())) {
      waiting_for_boot_pump_ = true;
      publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
      return;
    }
    PumpResume boot_pump{};
    if (waiting_for_boot_pump_) {
      waiting_for_boot_pump_ = false;
      if (!want_manual && !frost) {
        const auto resumed = resumed_pump_(millis(), 0);
        if (resumed.pwm) {
          boot_pump = resumed;
          start_auto_(config, "boot handoff", resumed.pwm);
        }
      }
    }
    int pwm = oq_flow_control::clamp_ipwm((int)id(oq_flow_last_pwm));
    oq_flow_control::PostflowSample circulation{};
    int postflow_limit = 0;
    bool postflow_released = false;
    if (postflow) {
      circulation = oq_sensor_source::runtime().postflow_sample(oq_sources::monotonic_ms());
      circulation.invalid |= id(oq_lowflow_fault_active) || id(oq_water_temp_hard_trip_active);
#if OQ_TOPOLOGY_DUO
      if (pump_trial_started_ms_) {
        if (!circulation.flow.valid || circulation.flow.received_ms <= pump_trial_started_ms_) {
          postflow_recovery_.limit = oq_flow_control::kMinimumIpwm;
          postflow_recovery_.previous = {};
        }
        pump_trial_started_ms_ = 0;
      }
#endif
      const int old_limit = postflow_recovery_.limit;
      postflow_limit = postflow_recovery_.update(circulation, config.minimum_flow_lph, !want_manual);
      postflow_released = old_limit && !postflow_limit;
      if (postflow_released) pwm = circulation.confirmed_pwm;
#if OQ_TOPOLOGY_DUO
      const auto trial = esphome::openquatt_incident_manager::take_pump_trial();
      if (trial.valid()) {
        const bool start_trial = !want_manual && postflow_limit == oq_flow_control::kMinimumIpwm &&
                                 try_ota_pump_trial_(circulation, config.minimum_flow_lph);
        ESP_LOGI("flow", "Web timeout pump trial: %s iPWM=%u", start_trial ? "start" : "ineligible", trial.pwm);
        if (start_trial) {
          postflow_recovery_ = {};
          postflow_recovery_.route = trial.route;
          postflow_recovery_.pumps = trial.pumps;
          postflow_recovery_.limit = trial.pwm;
          postflow_limit = pwm = trial.pwm;
          publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
          postflow_recovery_.applied = pwm;
          pump_trial_started_ms_ = oq_sources::monotonic_ms();
          set_output_pwm_(pwm);
          write_pumps_(pwm, true);
          return;
        }
      }
#endif
    }
    oq_flow_control::ExecutionMode mode = oq_flow_control::ExecutionMode::AUTO;

    if (want_manual && !manual_flow_pi && !hp_water_calibration_pi && !frost) {
      auto_after_frost_ = false;
      pwm = oq_flow_control::clamp_ipwm((int)roundf(id(oq_flow_manual_pwm).state));
      reset_pi_();
      pi_.pi_failsafe = false;
      mode = oq_flow_control::ExecutionMode::MANUAL;
    } else if (frost) {
      auto_after_frost_ = true;
      pwm = oq_flow_control::clamp_ipwm(config.frost_ipwm);
      pi_.stable_cnt = 0;
      pi_.pi_failsafe = false;
      pi_.last_e = 0.0f;
      mode = oq_flow_control::ExecutionMode::FROST;
    } else {
      const bool cooling_target = oq_flow_control::uses_cooling_setpoint(
          cm_code, oq_manual_hp::owns_control(), id(oq_manual_hp1_mode_code), id(oq_manual_hp2_mode_code));
      float flow_lph =
          postflow ? (circulation.flow.valid ? circulation.flow.value : NAN) : id(flow_rate_selected).state;
      if (boot_pump.pwm) flow_lph = boot_pump.flow_lph;
      if (auto_after_frost_) {
        const uint32_t now_ms = millis();
        // Leave the physical pump commands in place until the boot handoff resolves.
        if (pump_boot_resume_pending_(now_ms)) {
          publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
          return;
        }
        const int frost_pwm = oq_flow_control::clamp_ipwm(config.frost_ipwm);
        const auto resumed = cooling_target ? PumpResume{} : resumed_pump_(now_ms, frost_pwm);
        // Use the checked flow sample even when a rejected readback falls back to a saved seed.
        if (std::isfinite(resumed.flow_lph)) flow_lph = resumed.flow_lph;
        start_auto_(config, "CM98->AUTO", resumed.pwm);
        pwm = id(oq_flow_last_pwm);
        auto_after_frost_ = false;
      }
      float setpoint_lph =
          oq_flow_control::select_flow_setpoint(manual_flow_pi, id(oq_manual_flow_setpoint_lph).state, cooling_target,
                                                id(oq_cooling_flow_setpoint_lph).state, id(oq_flow_setpoint_lph).state);
      setpoint_lph = oq_flow_delta_t_runtime::apply(setpoint_lph, cm_code);
      if (postflow_released) oq_flow_control::begin_postflow_pi(pi_, flow_lph, setpoint_lph, config.minimum_flow_lph);
      oq_flow_control::PiInputs inputs{flow_lph,   setpoint_lph, pwm, id(oq_flow_kp).state, id(oq_flow_ki).state,
                                       config.dt_s};
      const auto result = oq_flow_control::update_pi(pi_, inputs);
      pwm = result.pwm;
      if (result.failsafe) {
        ESP_LOGW("flow", "Flow PI failsafe engaged: sp=%0.1f pv=%0.1f -> forcing iPWM=%d", setpoint_lph, inputs.pv,
                 pwm);
      }
      if (!postflow_limit) track_last_good_(cooling_target, pwm, result.stable_ready);
      if (pi_.pi_failsafe) {
        mode = oq_flow_control::ExecutionMode::AUTO_FAILSAFE;
      } else if (pi_.startup_hold > 0) {
        mode = oq_flow_control::ExecutionMode::AUTO_STARTING;
      } else if (manual_flow_pi) {
        mode = oq_flow_control::ExecutionMode::MANUAL_FLOW;
      } else if (hp_water_calibration_pi) {
        mode = oq_flow_control::ExecutionMode::HP_WATER_CALIBRATION;
      }
    }

    if (postflow_limit) {
      pwm = std::min(pwm, postflow_limit);
      postflow_recovery_.applied = pwm;
      pi_.integral = 0.0f;
    }
    pwm = oq_flow_control::clamp_ipwm(pwm);
    set_output_pwm_(pwm);
    write_pumps_(pwm, postflow_limit == oq_flow_control::kMinimumIpwm);
    publish_mode_(mode, true, cm_code, want_manual, pi_.pi_failsafe, pi_.startup_hold, pwm);
  }

 private:
#if OQ_TOPOLOGY_DUO
  static bool pump_trial_route_() {
    return oq_hp_operation::mode() == oq_hp_operation::Mode::AUTO &&
           id(flow_source).current_option() == "Outdoor unit" &&
           id(oq_duo_outdoor_flow_mode).current_option() == "Local aggregate HP1/HP2" &&
           id(hp_generation).current_option() == "V1.5";
  }

  static bool try_ota_pump_trial_(const oq_flow_control::PostflowSample& sample, float minimum) {
    if (!pump_trial_route_() || !id(hp1_is_online) || !id(hp2_is_online) || sample.invalid ||
        id(oq_lowflow_fault_active) || id(oq_water_temp_hard_trip_active))
      return false;
    const auto& manager = id(oq_incident_manager);
    const auto hp1 = manager.get_outputs(1U);
    const auto hp2 = manager.get_outputs(2U);
    if (hp1.fault_active || hp1.protection_active || hp1.confirmed_link_loss_active || hp2.fault_active ||
        hp2.protection_active || hp2.confirmed_link_loss_active)
      return false;
    const auto route = oq_sensor_source::runtime().flow_selection().route;
    if (route != oq_input_source::FlowRoute::AGGREGATE && route != oq_input_source::FlowRoute::PUMPS_STOPPED)
      return false;
    const auto now = oq_sources::monotonic_ms();
    const auto special_operation = [now](const oq_sources::HeatPumpReceipts& hp) {
      return (hp.defrost.fresh(now, 15000U) && hp.defrost.value != 0.0f) ||
             (hp.status_2119.fresh(now, 15000U) && (static_cast<uint16_t>(hp.status_2119.value) & 0x0008U));
    };
    const auto& first = oq_sources::hp1;
    const auto& second = oq_sources::hp2;
    const auto stopped = [now](const oq_sources::HeatPumpReceipts& hp) {
      return hp.pump_pwm.fresh(now, 15000U) && hp.pump_pwm.value == 1000.0f;
    };
    const bool stopped_by_pwm =
        stopped(first) && stopped(second) && id(hp1_pump_speed).state == 1000.0f && id(hp2_pump_speed).state == 1000.0f;
    ESP_LOGI("flow", "Web timeout pump evidence: flow=%.1f/%.1f R2015=%.0f/%.0f stopped=%u", first.flow.value,
             second.flow.value, first.pump_pwm.value, second.pump_pwm.value, stopped_by_pwm);
    return !special_operation(first) && !special_operation(second) &&
           oq_flow_control::paired_pumps_ready_for_web_trial(first.status_2108, first.flow, second.status_2108,
                                                             second.flow, now, minimum, stopped_by_pwm);
  }
#endif

  static bool pump_boot_resume_pending_(uint32_t now_ms) {
    const auto& incidents = id(oq_incident_manager);
#if OQ_TOPOLOGY_DUO
    if (incidents.boot_resume_pending(2U, now_ms)) return true;
#endif
    return incidents.boot_resume_pending(1U, now_ms);
  }

  struct PumpResume {
    int pwm{0};
    float flow_lph{NAN};
  };

  PumpResume resumed_pump_(uint32_t now_ms, int frost_pwm) {
    const auto& incidents = id(oq_incident_manager);
    bool resumed = incidents.boot_protection_hold(1U, now_ms);
    const oq_sources::RawFloatReceipt* peer = nullptr;
#if OQ_TOPOLOGY_DUO
    resumed = resumed || incidents.boot_protection_hold(2U, now_ms);
    if (!id(hp2_is_online)) return {};
    peer = &oq_sources::hp2.pump_pwm;
#endif
    if (!resumed || !id(hp1_is_online) || id(oq_lowflow_fault_active) ||
        oq_boot_resume_runtime::read_sources == nullptr)
      return {};

    const uint64_t now_monotonic_ms = oq_sources::monotonic_ms();
    const auto sources = oq_boot_resume_runtime::read_sources(now_monotonic_ms);
    if (!sources.flow_fresh ||
        !oq_defrost::minimum_flow_ready(sources.flow_lph, oq_boot_resume_runtime::minimum_flow_lph))
      return {};

    // A fresh read can contain a frost command queued after boot acquisition ended.
    const int pwm = oq_flow_control::confirmed_common_pump_pwm(oq_sources::hp1.pump_pwm, peer, now_monotonic_ms,
                                                               oq_boot_resume::COMMAND_FRESH_MS, frost_pwm);
    return {pwm, sources.flow_lph};
  }

  void start_auto_(const TickConfig& config, const char* reason, int resumed_pwm = 0) {
    const int cm_code = id(oq_control_mode_code);
    const bool cooling_target = cm_code == 5;
    const bool commissioning_start = cm_code == 100 && id(oq_commissioning_task_code) != oq_commissioning::TASK_NONE;
    const int last_good = cooling_target ? id(oq_flow_last_good_pwm_cooling) : id(oq_flow_last_good_pwm);
    // Older firmware could learn the fixed frost command while pump writes were blocked at boot.
    const int ignored_pwm = auto_after_frost_ ? oq_flow_control::clamp_ipwm(config.frost_ipwm) : 0;
    const int pwm = resumed_pwm > 0 ? resumed_pwm
                                    : oq_flow_control::compute_start_pwm(
                                          commissioning_start, 400, id(oq_flow_last_good_pwm), cooling_target,
                                          id(oq_flow_last_good_pwm_cooling), ignored_pwm);
    ESP_LOGI("flow",
             "AUTO start(%s): iPWM=%d (last_good=%d source=%s fallback=%d commissioning=%s hold %ds, fixed iPWM)",
             reason, pwm, last_good, resumed_pwm > 0 ? "pump readback" : (cooling_target ? "cooling" : "normal"),
             oq_flow_control::kAutoStartFallbackIpwm, commissioning_start ? "yes" : "no", config.startup_hold_s);
    set_output_pwm_(pwm);
    pi_ = {};
    pi_.startup_hold = config.startup_hold_s <= 0 ? 0 : (int)roundf((float)config.startup_hold_s / config.dt_s);
  }

  void reset_pi_() {
    pi_.integral = 0.0f;
    pi_.sp_f = NAN;
    pi_.last_e = 0.0f;
    pi_.stable_cnt = 0;
  }

  void track_last_good_(bool cooling_target, int pwm, bool stable_ready) {
    if (!stable_ready) return;
    int& last_good = cooling_target ? id(oq_flow_last_good_pwm_cooling) : id(oq_flow_last_good_pwm);
    if (abs(last_good - pwm) >= 10) last_good = pwm;
  }

  static void set_output_pwm_(int pwm) {
    const bool changed = !id(oq_flow_output_ipwm).has_state() || id(oq_flow_last_pwm) != pwm;
    id(oq_flow_last_pwm) = pwm;
    if (changed) id(oq_flow_output_ipwm).publish_state((float)pwm);
  }

  template <typename T>
  static void write_pump_if_changed_(T& number, int pwm, bool retry = false) {
    const float current = number.state;
    if (!retry && !isnan(current) && fabsf(current - pwm) <= 1.0f) return;
    auto call = number.make_call();
    call.set_value(pwm);
    call.perform();
  }

  static void write_pumps_(int pwm, bool confirm_fallback = false) {
    const uint64_t now = oq_sources::monotonic_ms();
    const auto retry = [&](bool online, const oq_sources::RawFloatReceipt& readback) {
      return confirm_fallback && online && (!readback.fresh(now, 45000U) || readback.value != pwm);
    };
    write_pump_if_changed_(id(hp1_pump_speed), pwm, retry(id(hp1_is_online), oq_sources::hp1.pump_pwm));
#if OQ_TOPOLOGY_DUO
    write_pump_if_changed_(id(hp2_pump_speed), pwm, retry(id(hp2_is_online), oq_sources::hp2.pump_pwm));
#endif
  }

  void publish_mode_(oq_flow_control::ExecutionMode mode, bool log = false, int cm_code = 0, bool manual = false,
                     bool failsafe = false, int hold = 0, int pwm = 0) {
    if (have_published_mode_ && mode == published_mode_) return;
    const char* text = oq_flow_control::execution_mode_text(mode);
    id(oq_flow_mode).publish_state(text);
    if (log) {
      ESP_LOGI("flow", "Flow mode changed: %s (cm=%s manual=%d failsafe=%d hold=%d pwm=%d)", text,
               id(oq_control_mode).state.c_str(), (int)manual, (int)failsafe, hold, pwm);
    }
    published_mode_ = mode;
    have_published_mode_ = true;
  }

  oq_flow_control::State pi_{};
  oq_flow_control::MismatchState mismatch_{};
  bool was_flow_idle_ = true;
  bool was_manual_ = false;
  bool auto_after_frost_ = false;
  bool last_auto_target_is_cooling_ = false;
  int last_cm_code_ = 0;
  int last_task_code_ = 0;
  int last_fixed_mode_ = 0;
  bool waiting_for_boot_pump_{false};
#if OQ_TOPOLOGY_DUO
  uint64_t pump_trial_started_ms_{0};
#endif
  oq_flow_control::PostflowRecovery postflow_recovery_{};
  bool have_published_mode_ = false;
  oq_flow_control::ExecutionMode published_mode_ = oq_flow_control::ExecutionMode::CM0;
};

inline Runtime& runtime() {
  static Runtime value;
  return value;
}

}  // namespace oq_flow_runtime
