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
inline bool stop_override_selected() { return id(oq_cm_override).active_index().value_or(0) != 0; }
inline bool ota_hold(bool hp1) { return ota_hold_reader != nullptr && ota_hold_reader(hp1 ? 1U : 2U, millis()); }
struct Sources {
  bool permission_valid{false}, permission_on{false}, flow_fresh{false};
  float flow_lph{NAN};
  bool ot_permission_selected{false};
  oq_boot_resume::Input input{oq_boot_resume::Input::BLOCKED};
  bool live_supply_ready{false}, live_supply_unsafe{false};
};
// Installed at boot, called synchronously on the main loop at every write.
// Keep source resolution out of the Modbus guard's dependency graph.
inline Sources (*read_sources)(uint64_t now, bool live) = nullptr;
#if OQ_TOPOLOGY_DUO
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp2_##suffix)
#else
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp1_##suffix)
#endif

struct Safety {
  bool abort;
  bool ready;
  const char* cause;
  bool live_ready;
  oq_boot_resume::Input input;
  oq_boot_resume::Cycle cycle;
  bool protection_ready;
};

inline Safety capture(bool hp1, bool live = false) {
  const auto& raw = hp1 ? oq_sources::hp1
#if OQ_TOPOLOGY_DUO
                        : oq_sources::hp2;
#else
                        : oq_sources::hp1;
#endif
  const uint64_t now = oq_sources::monotonic_ms();
  constexpr auto fresh_ms = oq_boot_resume::TELEMETRY_FRESH_MS;
  const auto sources = read_sources == nullptr ? Sources{} : read_sources(now, live);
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
  const bool mode_fresh = raw.working_mode.fresh(now, fresh_ms);
  const bool frequency_fresh = raw.compressor_frequency.fresh(now, fresh_ms);
  const bool defrost_fresh = raw.defrost.fresh(now, fresh_ms);
  const bool status_fresh = raw.status_2119.fresh(now, fresh_ms);
  const bool protecting = (mode_fresh && raw.working_mode.value == 4.0f) ||
                          (defrost_fresh && raw.defrost.value != 0.0f) ||
                          (status_fresh && (static_cast<uint16_t>(raw.status_2119.value) & 0x0008U) != 0U);
  using Cycle = oq_boot_resume::Cycle;
  auto cycle = Cycle::UNAVAILABLE;
  if (protecting) {
    cycle = Cycle::PROTECTION;
  } else if (mode_fresh && frequency_fresh && raw.compressor_frequency.value >= 0.0f) {
    if (raw.working_mode.value == 0.0f && raw.compressor_frequency.value <= 0.5f)
      cycle = Cycle::STANDBY;
    else if (raw.working_mode.value == 2.0f && raw.compressor_frequency.value > 0.5f && defrost_fresh && status_fresh)
      cycle = Cycle::HEATING;
    else if (raw.working_mode.value == 0.0f || raw.working_mode.value == 2.0f)
      cycle = Cycle::TRANSITION;
  }
  const int level = id(oq_incident_manager).boot_resume_level(hp1 ? 1U : 2U);
  if (cycle == Cycle::HEATING && level == 0) cycle = Cycle::TRANSITION;
  const auto frequency = oq_frequency_runtime::capture();
  const bool level_allowed = frequency.frequency_allowed(hp1, 2, level);
  // ESPHome Switch::publish_state() does not set EntityBase::has_state().
  const bool enabled = id(oq_enabled).state;
  const bool controls = enabled && !stop_override_selected() && !id(oq_commissioning_active) &&
                        !oq_manual_hp::owns_control() && id(oq_control_mode_code) != 5 &&
                        id(oq_strategy_active_code) != 1;
  const bool invalid_measurement = (raw.water_in.received && !raw.water_in.valid) ||
                                   (raw.water_out.received && !raw.water_out.valid) ||
                                   (raw.outside.received && !raw.outside.valid);
  const char* cause = nullptr;
  if (!oq_hp_operation::allows(hp1 ? 1U : 2U))
    cause = "unit permission";
  else if (invalid_measurement)
    cause = "invalid temperature receipt";
  else if (stop_override_selected())
    cause = "supervisory stop override";
  else if (!enabled || id(oq_commissioning_active) || oq_manual_hp::owns_control() || id(oq_control_mode_code) == 5 ||
           id(oq_strategy_active_code) == 1 || (service.loaded() && !service.automatic()))
    cause = "controller not in automatic heating";
  else if (permission_valid && !permission_on && (!protecting || !sources.ot_permission_selected))
    cause = "heating permission withdrawn";
  else if (id(oq_water_temp_hard_trip_active) || id(oq_lowflow_fault_active))
    cause = "water or flow protection";
  else if (flow_fresh && std::isfinite(minimum_flow_lph) && !flow_ok)
    cause = "confirmed flow below minimum";
  else if (!protecting && identity && measurements && level > 0 && !level_allowed)
    cause = "frequency outside configured range";
  const bool physical_ready =
      controls && identity && measurements && cycle == Cycle::HEATING && flow_ok && level_allowed;
  const bool permitted = permission_valid && permission_on;
  const bool allowed_wait =
      sources.input == oq_boot_resume::Input::OT_MISSING && !permission_valid && sources.ot_permission_selected;
  return {cause != nullptr || sources.live_supply_unsafe,
          physical_ready && permitted,
          cause,
          physical_ready && (permitted || allowed_wait) && sources.live_supply_ready &&
              sources.input != oq_boot_resume::Input::BLOCKED,
          sources.input,
          cycle,
          identity && measurements && flow_ok && (!live || sources.live_supply_ready)};
}

// Called before enqueue AND dispatch, so an old queued command cannot escape
// the acquisition window. Only the actuator can commit adoption and seed state.
inline bool handoff_active(uint32_t now, bool live_acquisition_only = false) {
  const auto& incidents = id(oq_incident_manager);
  const auto active = [&](unsigned hp) {
    return incidents.boot_handoff_provisional(hp) ||
           (incidents.boot_resume_pending(hp, now) && (!live_acquisition_only || incidents.live_boot_resume(hp)));
  };
  return active(1U) || (OQ_TOPOLOGY_DUO && active(2U));
}

inline oq_boot_resume::ProvisionalAction revalidate_provisional(bool hp1, bool independent_stop,
                                                                bool demand_stop = false) {
  using oq_boot_resume::ProvisionalAction;
  const unsigned hp = hp1 ? 1U : 2U;
  auto& incidents = id(oq_incident_manager);
  const bool live = incidents.live_boot_resume(hp);
  const auto safety = capture(hp1, live);
  const auto action = oq_boot_resume::provisional_action(
      safety.cycle, incidents.boot_protection_hold(hp, millis()),
      independent_stop || safety.abort || (demand_stop && safety.cycle != oq_boot_resume::Cycle::PROTECTION),
      live ? safety.live_ready && safety.input == oq_boot_resume::Input::READY : safety.ready, safety.protection_ready);
  if (action == ProvisionalAction::STOP) incidents.stop_boot_handoff(hp);
  if (action == ProvisionalAction::HOLD) incidents.set_boot_regular_level(hp, 0);
  return action;
}

inline int update(bool hp1, bool allow_resume = false, bool inputs_ready = false,
                  oq_boot_resume::Demand demand = oq_boot_resume::Demand::WAIT_COMMAND) {
  const unsigned hp = hp1 ? 1U : 2U;
  if (!oq_hp_operation::initialized()) return 0;
  if (demand == oq_boot_resume::Demand::STOP && id(oq_incident_manager).boot_handoff_provisional(hp))
    revalidate_provisional(hp1, false, true);
  if (!id(oq_incident_manager).boot_resume_pending(hp, millis())) return 0;
  const bool live = id(oq_incident_manager).live_boot_resume(hp);
  const auto safety = capture(hp1, live);
#ifdef ESP_LOGI
  if (safety.cause) ESP_LOGI("openquatt.restart", "HP%u boot acquisition veto: %s", hp, safety.cause);
#endif
  if (live && safety.input == oq_boot_resume::Input::OT_MISSING) demand = oq_boot_resume::Demand::WAIT_OT;
  return id(oq_incident_manager)
      .update_boot_resume(hp, safety.abort || safety.cycle == oq_boot_resume::Cycle::PROTECTION,
                          live ? safety.live_ready : safety.ready, inputs_ready, allow_resume, millis(), demand);
}
#undef OQ_RESUME_SECONDARY_ID
}  // namespace oq_boot_resume_runtime
#endif
