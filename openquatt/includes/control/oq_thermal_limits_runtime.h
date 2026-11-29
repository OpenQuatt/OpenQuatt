#pragma once

#include "oq_thermal_limits_logic.h"
#include "../sources/oq_source_receipt_runtime.h"

#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
#include "oq_sensor_source_runtime.h"
#include "oq_supply_calibration_logic.h"
#include "../boiler/oq_otb_telemetry.h"
#endif

namespace oq_thermal_limits_runtime {

class Runtime {
 public:
  void tick(float minimum_flow_lph, float mismatch_threshold_lph) {
    oq_thermal_limits::Inputs inputs{static_cast<uint32_t>(millis()), id(water_supply_temp_selected).state,
                                     id(max_water_temp_limit_c).state, id(oq_control_mode_code)};
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (id(oq_post_dhw_run_through).state || state_.post_dhw_active || state_.awaiting_supply ||
        state_.odu_water_stop_mask != 0) {
      const uint64_t now = oq_sources::monotonic_ms();
      const auto boiler_connection = id(oq_boiler_connection).current_option();
      const bool open_therm = boiler_connection == "OpenTherm";
      if (open_therm != using_open_therm_) {
        using_open_therm_ = open_therm;
        supply_pulse_ = {};
      }
      const auto source = id(oq_water_supply_temp_current_source_code);
      const bool local =
          source == oq_supply_calibration::SOURCE_LOCAL_PT1000 || source == oq_supply_calibration::SOURCE_LOCAL_DS18B20;
      float offset_c = 0.0f;
      const auto& sources = oq_sensor_source::runtime();
      const auto receipt = sources.system_supply_raw_receipt(offset_c);
      // Local sensors poll every 5 s. Remote inputs need their own recent update;
      // the normal selected sensor can keep showing their value for much longer.
      inputs.supply_observed =
          isfinite(inputs.supply_c) && receipt.fresh(now, local ? 7500 : 15000) && receipt.value >= -20.0f;
      const float latest_c = receipt.value + offset_c;
      const float guarded_c = fmaxf(inputs.supply_c, latest_c);
      if (inputs.supply_observed && may_run_through_(inputs.control_mode) &&
          (open_therm || boiler_connection == "R1") && isfinite(inputs.configured_max_c)) {
        const uint32_t fingerprint = id(oq_water_supply_temp_current_source_fingerprint);
        const auto pulse =
            supply_pulse_.observe(now, receipt.received_ms, fingerprint, latest_c, guarded_c, inputs.configured_max_c);
        if (!open_therm || (id(oq_otb_link_available_state) && oq_otb::telemetry_state.allows_residual_heat_run_through(
                                                                   now, pulse, state_.post_dhw_active))) {
          inputs.supply_pulse_ms = pulse;
        }
      } else {
        supply_pulse_ = {};
      }
      const bool observe_odu = inputs.supply_pulse_ms != 0 || state_.post_dhw_active || state_.odu_water_stop_mask != 0;
      if (inputs.supply_observed && (observe_odu || state_.awaiting_supply)) {
        // Check the newest receipt as well as the last selected update. The
        // producer and the selected sensor publish independently of this loop.
        inputs.supply_c = guarded_c;
        inputs.raw_supply_at_ceiling = receipt.value >= oq_thermal_limits::kPostDhwSystemCeilingC;
      }
      if (observe_odu) {
        const uint8_t applied = applied_units_();
        if (!state_.post_dhw_active) guard_units_ = applied;
        inputs.guard_units = guard_units_;
        observe_water_(inputs, now, guard_units_ | state_.odu_water_stop_mask);
        const float flow = sources.circulation_flow_lph(now, mismatch_threshold_lph);
        inputs.running_heat_pumps &= applied == guard_units_ && std::isfinite(flow) && flow >= minimum_flow_lph;
      }
    } else {
      supply_pulse_ = {};
    }
#else
    (void)minimum_flow_lph;
    (void)mismatch_threshold_lph;
#endif
    const auto result = oq_thermal_limits::update(state_, inputs);
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    id(oq_incident_manager).set_odu_water_stop_mask(state_.odu_water_stop_mask);
#endif
    id(oq_post_dhw_hp_water_c) = state_.post_dhw_active ? result.heat_pump_water_c : NAN;
    id(oq_water_temp_limit_factor) = state_.limit_factor;
    id(oq_water_temp_boiler_inhibit_active) = state_.boiler_inhibit;
    id(oq_water_temp_trip_active) = state_.trip || state_.odu_water_stop_mask != 0;
    id(oq_water_temp_hard_trip_active) = state_.hard_trip;
    id(oq_system_water_temp_hard_trip_active) = state_.hard_trip;
  }

 private:
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  static bool may_run_through_(int cm) {
    return id(oq_post_dhw_run_through).state && (cm == 2 || cm == 3) && id(oq_heat_mode_code) == 0 &&
           id(oq_strategy_output_source_code) == 3 && !id(oq_commissioning_active) &&
           !id(oq_runtime_polling_paused).state && !id(oq_lowflow_fault_active) &&
           id(oq_aux_heat_source_present).state && !id(oq_otb_startup_probe_active) &&
           !id(oq_boiler_connection_mismatch_state);
  }

  static uint8_t applied_units_() {
    uint8_t units = id(hp1_last_applied_level) > 0 ? 1U : 0U;
#if OQ_TOPOLOGY_DUO
    if (id(hp2_last_applied_level) > 0) units |= 2U;
#endif
    return units;
  }

  static void observe_unit_(oq_thermal_limits::Inputs& inputs, unsigned index, const oq_sources::HeatPumpReceipts& raw,
                            uint64_t now, bool online, bool normal_heating, float in_offset_c, float out_offset_c) {
    // The normal ODU poll is 10 s; allow bus and scheduling jitter but not a missed poll.
    constexpr uint64_t fresh_ms = 15000;
    if ((inputs.guard_units & (1U << index)) != 0) {
      inputs.running_heat_pumps &= online && normal_heating && raw.working_mode.fresh(now, fresh_ms) &&
                                   raw.working_mode.value == 2.0f && raw.compressor_frequency.fresh(now, fresh_ms) &&
                                   raw.compressor_frequency.value > 0.5f;
    }
    const bool in_valid = online && raw.water_in.fresh(now, fresh_ms) && isfinite(in_offset_c);
    const bool out_valid = online && raw.water_out.fresh(now, fresh_ms) && isfinite(out_offset_c);
    auto& water = inputs.odu_water[index];
    water.observed = in_valid && out_valid;
    // A valid hot reading can require a stop even while a different reading is missing.
    if (in_valid) water.max_c = raw.water_in.value + fmaxf(in_offset_c, 0.0f);
    if (out_valid) water.max_c = fmaxf(water.max_c, raw.water_out.value + fmaxf(out_offset_c, 0.0f));
  }

  static void observe_water_(oq_thermal_limits::Inputs& inputs, uint64_t now, uint8_t units) {
    inputs.running_heat_pumps = inputs.guard_units != 0;
    if ((units & 1U) != 0) {
      observe_unit_(inputs, 0, oq_sources::hp1, now, id(hp1_is_online),
                    !id(hp1_defrost).state && !id(hp1_4_way_valve).state && !id(hp1_prot_oil_return).state,
                    id(hp1_water_in_temp_offset).state, id(hp1_water_out_temp_offset).state);
    }
#if OQ_TOPOLOGY_DUO
    if ((units & 2U) != 0) {
      observe_unit_(inputs, 1, oq_sources::hp2, now, id(hp2_is_online),
                    !id(hp2_defrost).state && !id(hp2_4_way_valve).state && !id(hp2_prot_oil_return).state,
                    id(hp2_water_in_temp_offset).state, id(hp2_water_out_temp_offset).state);
    }
#endif
  }

  // Freeze the running units while the pulse is active; stopped units are tracked by the stop mask.
  uint8_t guard_units_ = 0;
  bool using_open_therm_ = false;
  oq_thermal_limits::SupplyPulse supply_pulse_{};
#endif

  oq_thermal_limits::State state_{};
};

inline Runtime& runtime() {
  static Runtime value;
  return value;
}

}  // namespace oq_thermal_limits_runtime
