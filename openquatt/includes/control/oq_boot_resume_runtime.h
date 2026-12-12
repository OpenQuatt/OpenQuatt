#pragma once

#include "oq_hp_operation.h"

#include "oq_hp_boot_resume.h"
#include "oq_hp_boot_resume_flow.h"
#include "oq_compressor_frequency_runtime.h"
#include "../service/tasks/oq_manual_hp_logic.h"

#if defined(OQ_TOPOLOGY_DUO)
#include "../sources/oq_source_receipt_runtime.h"

namespace oq_boot_resume_runtime {
inline float minimum_flow_lph = NAN;
inline bool (*ota_hold_reader)(uint8_t hp, uint32_t now) = nullptr;
inline bool ota_hold(bool hp1) { return ota_hold_reader != nullptr && ota_hold_reader(hp1 ? 1U : 2U, millis()); }
// Every non-Auto CM override requests no compressor heat. Treat it as a
// veto before the next supervisory tick can apply or expire the selection.
inline bool stop_override_selected() { return id(oq_cm_override).active_index().value_or(0) != 0; }
struct Sources {
  bool permission_valid{false}, permission_on{false}, flow_fresh{false};
  float flow_lph{NAN};
  bool ot_permission_selected{false};
  oq_boot_resume::OtInput ot{oq_boot_resume::OtInput::BLOCKED};
  bool live_supply_ready{false}, live_supply_unsafe{false};
};
// Installed at boot, called synchronously on the main loop at every write.
// Keep source resolution out of the Modbus guard's dependency graph.
inline Sources (*read_sources)(uint64_t now) = nullptr;
#if OQ_TOPOLOGY_DUO
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp2_##suffix)
#else
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp1_##suffix)
#endif

struct Safety {
  bool abort;
  bool ready;
  const char* cause;
  bool ready_while_awaiting_ot;
  oq_boot_resume::OtInput ot;
  bool live_supply_ready, live_supply_unsafe;
};

inline Safety capture(bool hp1) {
  const auto& raw = hp1 ? oq_sources::hp1
#if OQ_TOPOLOGY_DUO
                        : oq_sources::hp2;
#else
                        : oq_sources::hp1;
#endif
  const uint64_t now = oq_sources::monotonic_ms();
  constexpr auto fresh_ms = oq_boot_resume::TELEMETRY_FRESH_MS;
  const auto sources = read_sources == nullptr ? Sources{} : read_sources(now);
  const bool permission_valid = sources.permission_valid;
  const bool permission_on = sources.permission_on;
  const bool flow_fresh = sources.flow_fresh;
  const bool flow_ok = flow_fresh && std::isfinite(minimum_flow_lph) && sources.flow_lph >= minimum_flow_lph;
  const bool identity = hp1 ? id(hp1_odu_generation_detection_complete) &&
                                  !id(hp1_odu_generation_revalidation_required) &&
                                  !id(hp1_runtime_frequency_revalidation_required)
                            : OQ_RESUME_SECONDARY_ID(odu_generation_detection_complete) &&
                                  !OQ_RESUME_SECONDARY_ID(odu_generation_revalidation_required) &&
                                  !OQ_RESUME_SECONDARY_ID(runtime_frequency_revalidation_required);
  const auto& service = hp1 ? id(hp1_odu_defrost) : OQ_RESUME_SECONDARY_ID(odu_defrost);
  const bool measurements =
      raw.water_in.fresh(now, fresh_ms) && raw.water_out.fresh(now, fresh_ms) && raw.outside.fresh(now, fresh_ms);
  const auto boot = id(oq_incident_manager).boot_resume_decision(hp1 ? 1U : 2U, millis());
  const bool normal_heating = boot.heating && raw.defrost.fresh(now, fresh_ms) &&
                              raw.status_2119.fresh(now, fresh_ms) && raw.defrost.value == 0.0f &&
                              (static_cast<uint16_t>(raw.status_2119.value) & 0x0008U) == 0U;
  const int level = boot.level;
  const auto frequency = oq_frequency_runtime::capture();
  const bool level_allowed = frequency.frequency_allowed(hp1, 2, level);
  // ESPHome Switch::publish_state() does not set EntityBase::has_state().
  const bool enabled = id(oq_enabled).state;
  const bool stop_override = stop_override_selected();
  const bool controls = enabled && !stop_override && !id(oq_commissioning_active) && !oq_manual_hp::owns_control() &&
                        id(oq_control_mode_code) != 5 && id(oq_strategy_active_code) != 1;
  const bool invalid_measurement = (raw.water_in.received && !raw.water_in.valid) ||
                                   (raw.water_out.received && !raw.water_out.valid) ||
                                   (raw.outside.received && !raw.outside.valid);
  const char* cause = nullptr;
  if (!oq_hp_operation::allows(hp1 ? 1U : 2U))
    cause = "unit permission";
  else if (invalid_measurement)
    cause = "invalid temperature receipt";
  else if (stop_override)
    cause = "supervisory stop override";
  else if (!controls || (service.loaded() && !service.automatic()))
    cause = "controller not in automatic heating";
  else if (permission_valid && !permission_on)
    cause = "heating permission withdrawn";
  else if (id(oq_water_temp_hard_trip_active) || id(oq_lowflow_fault_active))
    cause = "water or flow protection";
  else if (flow_fresh && std::isfinite(minimum_flow_lph) && !flow_ok)
    cause = "confirmed flow below minimum";
  else if ((raw.defrost.fresh(now, fresh_ms) && raw.defrost.value != 0.0f) ||
           (raw.status_2119.fresh(now, fresh_ms) && (static_cast<uint16_t>(raw.status_2119.value) & 0x0008U) != 0U))
    cause = "defrost or oil return";
  else if (identity && measurements && level > 0 && !level_allowed)
    cause = "frequency outside configured range";
  const bool physical_ready = controls && identity && measurements && normal_heating && flow_ok && level_allowed;
  const bool permitted = permission_valid && permission_on;
  return {cause != nullptr,
          physical_ready && permitted,
          cause,
          physical_ready && sources.ot == oq_boot_resume::OtInput::MISSING &&
              (permitted || (!permission_valid && sources.ot_permission_selected)),
          sources.ot,
          sources.live_supply_ready,
          sources.live_supply_unsafe};
}

// Called before enqueue AND dispatch, so an old queued command cannot escape
// the acquisition window. Only the actuator can commit adoption and seed state.
inline int update(bool hp1, bool allow_resume = false, bool inputs_ready = false, bool demand_on = true,
                  uint32_t strategy_ms = 0, bool demand_valid = false) {
  const unsigned hp = hp1 ? 1U : 2U;
  if (!oq_hp_operation::initialized()) return 0;
  const auto boot = id(oq_incident_manager).boot_resume_decision(hp, millis());
  if (!boot.pending()) return 0;
  const auto safety = capture(hp1);
  const bool live = boot.live;
  if (live && allow_resume) {
    static oq_boot_resume::LiveDemandGate strategy_gate[OQ_TOPOLOGY_DUO ? 2 : 1];
    inputs_ready =
        strategy_gate[hp1 || !OQ_TOPOLOGY_DUO ? 0 : 1].current(safety.ot, strategy_ms, inputs_ready && demand_valid);
  }
  const bool demand_ended = live && allow_resume && inputs_ready && !demand_on;
  const bool ready = live ? (safety.ready || safety.ready_while_awaiting_ot) && safety.live_supply_ready : safety.ready;
#ifdef ESP_LOGI
  if (safety.cause) ESP_LOGI("openquatt.restart", "HP%u boot acquisition veto: %s", hp, safety.cause);
#endif
  return id(oq_incident_manager)
      .update_boot_resume(hp, safety.abort || demand_ended || (live && safety.live_supply_unsafe), ready, inputs_ready,
                          allow_resume, millis(), safety.ot);
}
#undef OQ_RESUME_SECONDARY_ID
}  // namespace oq_boot_resume_runtime
#endif
