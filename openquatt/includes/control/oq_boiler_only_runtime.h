#pragma once

#include "esphome/components/openquatt_incident_manager/OpenQuattIncidentPolicy.h"

#include "../service/tasks/oq_manual_hp_logic.h"
#include "../sources/oq_source_receipt_runtime.h"

#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
#include "../boiler/oq_otb_telemetry.h"
#endif

namespace oq_boiler_only_runtime {

enum class EconomicRequest { NONE, HOLD, HEAT };
inline EconomicRequest economic_request = EconomicRequest::NONE;

inline bool economic_selected() {
  return id(oq_heating_source_choice).has_state() && id(oq_heating_source_choice).current_option() == "Lowest cost";
}

// The source selector supplies a request here. Supervisory control owns the
// handover, and the boiler output controller rechecks permission and safety.
inline bool requested() {
  return id(oq_enabled).state && id(oq_aux_heat_source_present).has_state() && id(oq_aux_heat_source_present).state &&
         id(oq_heating_source_choice).has_state() &&
         (id(oq_heating_source_choice).current_option() == "Auxiliary only" ||
          (economic_selected() && economic_request != EconomicRequest::NONE));
}

inline bool output_requested() {
  return requested() && (!economic_selected() || economic_request == EconomicRequest::HEAT);
}

inline bool boiler_fault_free(bool opentherm_selected) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  if (opentherm_selected) return id(otb_fault_indication).has_state() && !id(otb_fault_indication).state;
#endif
  return !opentherm_selected;
}

inline bool boiler_status_allows_takeover(bool opentherm_selected, uint32_t now_ms, uint32_t field_timeout_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  if (opentherm_selected && !oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, field_timeout_ms))
    return false;
#else
  (void)now_ms;
  (void)field_timeout_ms;
#endif
  return boiler_fault_free(opentherm_selected);
}

inline bool domestic_hot_water_active(bool opentherm_selected) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  return opentherm_selected && id(otb_dhw_active).has_state() && id(otb_dhw_active).state;
#else
  (void)opentherm_selected;
  return false;
#endif
}

inline bool heat_pumps_confirmed_stopped() {
  const uint64_t now_ms = oq_sources::monotonic_ms();
  const auto hp_stopped = [&](uint8_t index, const auto& receipts, bool defrosting, int requested_level) {
    constexpr uint64_t max_age_ms = 15000;
    return !defrosting && requested_level == 0 && receipts.working_mode.fresh(now_ms, max_age_ms) &&
           receipts.working_mode.value == 0.0f && receipts.compressor_frequency.fresh(now_ms, max_age_ms) &&
           receipts.compressor_frequency.value <= 0.5f &&
           esphome::openquatt_incident_manager::hp_confirmed_stopped_for_selected_boiler(
               id(oq_incident_manager).get_outputs(index));
  };
  if (oq_manual_hp::owns_control() ||
      !hp_stopped(1, oq_sources::hp1,
                  id(hp1_odu_defrost).holding() || id(hp1_4_way_valve).state || id(hp1_defrost).state,
                  id(oq_actuator_hp1_req))) {
    return false;
  }
#if OQ_TOPOLOGY_DUO
  return hp_stopped(2, oq_sources::hp2,
                    id(hp2_odu_defrost).holding() || id(hp2_4_way_valve).state || id(hp2_defrost).state,
                    id(oq_actuator_hp2_req));
#else
  return true;
#endif
}

// Water between the last outdoor unit and the supplemental heat source.
// Reject invalid raw readings even when the displayed sensor holds a last value.
inline float power_house_inlet_c(uint64_t stale_ms) {
#if OQ_TOPOLOGY_DUO
  const auto& inlet = oq_sources::hp2.water_out;
  const bool online = id(hp2_is_online);
  const float offset = id(hp2_water_out_temp_offset).state;
#else
  const auto& inlet = oq_sources::hp1.water_out;
  const bool online = id(hp1_is_online);
  const float offset = id(hp1_water_out_temp_offset).state;
#endif
  return online && inlet.fresh(oq_sources::monotonic_ms(), stale_ms) ? inlet.value + offset : NAN;
}

inline bool supply_measurement_live(bool opentherm_selected) {
  return !id(oq_water_supply_temp_selected_hold_active) &&
         (opentherm_selected ||
          (id(water_supply_source).current_option() == "Local" && id(oq_water_supply_temp_current_source_ready) &&
           !id(oq_water_supply_temp_fallback_runtime_active)));
}

}  // namespace oq_boiler_only_runtime
