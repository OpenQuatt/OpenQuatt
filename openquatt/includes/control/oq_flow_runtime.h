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
  bool preserve_boot_pump = false;
  bool boot_postflow = false;
};

inline bool boot_postflow_pwm_allowed(unsigned hp, int pwm) {
  const auto& pump = hp == 1U ? oq_sources::hp1.pump_pwm
#if OQ_TOPOLOGY_DUO
                              : oq_sources::hp2.pump_pwm;
#else
                              : oq_sources::hp1.pump_pwm;
#endif
  const auto now = oq_sources::monotonic_ms();
  return oq_flow_control::boot_postflow_fallback_allowed(pwm, oq_boot_resume_runtime::minimum_flow_lph,
                                                         oq_sensor_source::runtime().postflow_sample(now), pump, now,
                                                         oq_boot_resume::COMMAND_FRESH_MS);
}

class Runtime {
 public:
  bool holding_maximum_pump_speed() const { return retained_pump_maximum_; }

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

  void tick(const TickConfig& config) {
    oq_flow_delta_t_runtime::TickScope delta_t_scope;  // ends the Delta T cycle on paths that skip apply()
    const int cm_code = id(oq_control_mode_code);
    const int task_code = id(oq_commissioning_task_code);
    const bool want_manual = id(oq_flow_control_mode).active_index().value_or(0) == 1;
    const bool frost = cm_code == 98;
    if (cm_code == 1 && config.preserve_boot_pump) {
      waiting_for_boot_pump_ |= pump_boot_resume_pending_(millis());
      publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
      return;
    }
    const bool postflow = cm_code == 1 && config.compressor_postflow_active;
    if (!postflow) postflow_recovery_ = {};
    if (postflow && config.boot_postflow) {
      // Only the unresolved boot episode uses a last-good fallback instead
      // of the ordinary postflow recovery. Never slow a proven faster pump.
      const int pwm = last_auto_target_is_cooling_ ? id(oq_flow_last_good_pwm_cooling) : id(oq_flow_last_good_pwm);
      auto& intent = oq_flow_control::pump_intent;
      intent.enter(oq_flow_control::PumpOwner::POSTFLOW);
      intent.pwm[0] = intent.pwm[1] = -1;
      const auto apply = [&](unsigned hp, auto& pump, bool online) {
        if (!online || !boot_postflow_pwm_allowed(hp, pwm)) return;
        intent.pwm[hp - 1U] = pwm;
        write_pump_if_changed_(pump, pwm, true);
      };
      apply(1U, id(hp1_pump_speed), id(hp1_is_online));
#if OQ_TOPOLOGY_DUO
      apply(2U, id(hp2_pump_speed), id(hp2_is_online));
#endif
      publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
      return;
    }
    if (postflow) retained_pump_maximum_ = false;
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
      retained_pump_maximum_ = false;
      if (!pump_boot_resume_pending_(millis())) waiting_for_boot_pump_ = false;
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
    if (waiting_for_boot_pump_) {
      waiting_for_boot_pump_ = false;
      if (!want_manual && !frost) {
        const auto resumed = resumed_pump_(millis(), 0);
        const int seed = resumed.pwm ? resumed.pwm
                                     : oq_flow_control::compute_start_pwm(false, 400, id(oq_flow_last_good_pwm), false,
                                                                          0, oq_flow_control::kMinimumIpwm);
        start_auto_(config, "boot handoff", seed);
        // Handoff seeds the regulator, but must not replay even a confirmed 50.
        publish_mode_(oq_flow_control::ExecutionMode::AUTO_STARTING);
        return;
      }
    }
    int pwm = oq_flow_control::clamp_ipwm((int)id(oq_flow_last_pwm));
    oq_flow_control::PostflowSample circulation{};
    int postflow_limit = 0;
    if (postflow) {
      circulation = oq_sensor_source::runtime().postflow_sample(oq_sources::monotonic_ms());
      circulation.invalid |= id(oq_lowflow_fault_active) || id(oq_water_temp_hard_trip_active);
      const int old_limit = postflow_recovery_.limit;
      postflow_limit = postflow_recovery_.update(circulation, config.minimum_flow_lph, !want_manual);
      if (old_limit && !postflow_limit) {
        pi_ = {};
        pwm = circulation.confirmed_pwm;
      }
    }
    oq_flow_control::ExecutionMode mode = oq_flow_control::ExecutionMode::AUTO;
    bool active_pi_increase = false;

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
      oq_flow_control::PiInputs inputs{flow_lph,   setpoint_lph, pwm, id(oq_flow_kp).state, id(oq_flow_ki).state,
                                       config.dt_s};
      const auto result = oq_flow_control::update_pi(pi_, inputs);
      pwm = result.pwm;
      active_pi_increase = !result.in_startup_hold && !result.failsafe && result.error > 0.0f;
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
    if (mode == oq_flow_control::ExecutionMode::MANUAL || frost) retained_pump_maximum_ = false;
    if (oq_flow_control::allow_pump_write_after_handoff(retained_pump_maximum_, pwm, active_pi_increase))
      write_pumps_(pwm, postflow, postflow_limit == oq_flow_control::kMinimumIpwm);
    publish_mode_(mode, true, cm_code, want_manual, pi_.pi_failsafe, pi_.startup_hold, pwm);
  }

 private:
  static bool pump_boot_resume_pending_(uint32_t now_ms) {
    const auto& incidents = id(oq_incident_manager);
#if OQ_TOPOLOGY_DUO
    if (incidents.boot_resume_pending(2U, now_ms) || incidents.boot_handoff_provisional(2U)) return true;
#endif
    return incidents.boot_resume_pending(1U, now_ms) || incidents.boot_handoff_provisional(1U);
  }

  struct PumpResume {
    int pwm{0};
    float flow_lph{NAN};
  };

  PumpResume resumed_pump_(uint32_t now_ms, int frost_pwm) {
    const auto& incidents = id(oq_incident_manager);
    bool resumed = incidents.boot_handoff_retained(1U, now_ms);
    const oq_sources::RawFloatReceipt* peer = nullptr;
#if OQ_TOPOLOGY_DUO
    resumed = resumed || incidents.boot_handoff_retained(2U, now_ms);
    if (!id(hp2_is_online)) return {};
    peer = &oq_sources::hp2.pump_pwm;
#endif
    if (!resumed || !id(hp1_is_online) || id(oq_lowflow_fault_active) ||
        oq_boot_resume_runtime::read_sources == nullptr)
      return {};

    const uint64_t now_monotonic_ms = oq_sources::monotonic_ms();
    const auto sources = oq_boot_resume_runtime::read_sources(now_monotonic_ms, false);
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
    if (resumed_pwm == oq_flow_control::kMinimumIpwm) retained_pump_maximum_ = true;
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

  static void write_pumps_(int pwm, bool postflow = false, bool confirm_fallback = false) {
    const uint64_t now = oq_sources::monotonic_ms();
    auto& intent = oq_flow_control::pump_intent;
    intent.enter(oq_flow_control::pump_owner(id(oq_control_mode_code), postflow, false));
    const auto retry = [&](bool online, const oq_sources::RawFloatReceipt& readback) {
      return confirm_fallback && online && (!readback.fresh(now, 45000U) || readback.value != pwm);
    };
    intent.pwm[0] = pwm;
    write_pump_if_changed_(id(hp1_pump_speed), pwm, retry(id(hp1_is_online), oq_sources::hp1.pump_pwm));
#if OQ_TOPOLOGY_DUO
    intent.pwm[1] = pwm;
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
  oq_flow_control::PostflowRecovery postflow_recovery_{};
  bool retained_pump_maximum_{false};
  bool have_published_mode_ = false;
  oq_flow_control::ExecutionMode published_mode_ = oq_flow_control::ExecutionMode::CM0;
};

inline Runtime& runtime() {
  static Runtime value;
  return value;
}

}  // namespace oq_flow_runtime
