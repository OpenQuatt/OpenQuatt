#pragma once

#include "../service/tasks/oq_manual_hp_logic.h"
#include "../sources/oq_source_receipt_runtime.h"
#include "oq_heat_source_cost_runtime.h"

#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
#include "../boiler/oq_otb_telemetry.h"
#endif

namespace oq_boiler_only_runtime {

// The source selector supplies a request here. Supervisory control owns the
// handover, and the boiler output controller rechecks permission and safety.
inline bool requested(uint32_t now_ms) {
  return id(oq_enabled).state && id(oq_aux_heat_source_present).has_state() && id(oq_aux_heat_source_present).state &&
         id(oq_boiler_only_enabled).has_state() &&
         (id(oq_boiler_only_enabled).state || oq_heat_source_cost_runtime::runtime().requested(now_ms));
}

inline bool boiler_status_allows_takeover(bool opentherm_selected, uint32_t now_ms, uint32_t field_timeout_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  if (opentherm_selected) {
    return oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, field_timeout_ms) &&
           id(otb_fault_indication).has_state() && !id(otb_fault_indication).state;
  }
#else
  (void)now_ms;
  (void)field_timeout_ms;
#endif
  return !opentherm_selected;
}

inline bool domestic_hot_water_active(bool opentherm_selected) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  return opentherm_selected && id(otb_dhw_active).has_state() && id(otb_dhw_active).state;
#else
  (void)opentherm_selected;
  return false;
#endif
}

inline bool heat_pumps_confirmed_stopped(uint32_t now_ms) {
  const bool hp1_defrost_active = id(hp1_odu_defrost).holding() || id(hp1_4_way_valve).state || id(hp1_defrost).state;
#if OQ_TOPOLOGY_DUO
  const bool hp2_defrost_active = id(hp2_odu_defrost).holding() || id(hp2_4_way_valve).state || id(hp2_defrost).state;
#else
  const bool hp2_defrost_active = false;
#endif
  // The Modbus entity may filter an invalid frequency update before it
  // reaches the incident manager. An invalid raw response revokes the proof.
  if (oq_manual_hp::owns_control() || hp1_defrost_active || hp2_defrost_active || id(oq_actuator_hp1_req) > 0 ||
      oq_sources::hp1.compressor_frequency.invalid_value_received())
    return false;
#if OQ_TOPOLOGY_DUO
  if (id(oq_actuator_hp2_req) > 0 || oq_sources::hp2.compressor_frequency.invalid_value_received()) return false;
#endif
  return id(oq_incident_manager).all_confirmed_stopped_for_boiler_only(now_ms);
}

inline bool supply_measurement_live(bool opentherm_selected) {
  return !id(oq_water_supply_temp_selected_hold_active) &&
         (opentherm_selected ||
          (id(water_supply_source).current_option() == "Local" && id(oq_water_supply_temp_current_source_ready) &&
           !id(oq_water_supply_temp_fallback_runtime_active)));
}

}  // namespace oq_boiler_only_runtime
