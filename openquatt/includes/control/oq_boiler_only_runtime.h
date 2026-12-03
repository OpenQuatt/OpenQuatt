#pragma once

#include <stdint.h>

#include "../boiler/oq_otb_telemetry.h"

namespace oq_boiler_only_runtime {

inline bool boiler_status_allows_takeover(bool opentherm_selected, uint32_t now_ms, uint32_t field_timeout_ms) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  if (opentherm_selected) {
    return oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_STATUS, now_ms, field_timeout_ms) &&
           id(otb_fault_indication).has_state() && !id(otb_fault_indication).state;
  }
#endif
  return !opentherm_selected;
}

inline bool requested(uint32_t now_ms) {
  if (!id(oq_enabled).state || !id(oq_aux_heat_source_present).state) return false;
  if (id(oq_boiler_only_enabled).state) return true;
  const uint32_t updated_ms = id(oq_heat_source_auto_updated_ms);
  return id(oq_heat_source_advice_enabled).state && id(oq_heat_source_optimization_enabled).state &&
         id(oq_strategy_active_code) == 3 && !id(oq_runtime_polling_paused).state &&
         id(oq_heat_source_auto_boiler_request) && updated_ms != 0U && now_ms - updated_ms <= 15000U;
}

}  // namespace oq_boiler_only_runtime
