#pragma once

#include "oq_hp_operation.h"

#include "oq_hp_boot_resume.h"
#include "oq_compressor_frequency_runtime.h"
#include "../service/tasks/oq_manual_hp_logic.h"

#if defined(OQ_TOPOLOGY_DUO)
#include "../sources/oq_source_receipt_runtime.h"

namespace oq_boot_resume_runtime {
inline float minimum_flow_lph = NAN;
inline bool (*ota_hold_reader)(uint8_t hp, uint32_t now) = nullptr;
inline bool ota_hold(bool hp1) { return ota_hold_reader != nullptr && ota_hold_reader(hp1 ? 1U : 2U, millis()); }
struct Sources {
  bool permission_valid{false}, permission_on{false};
  float flow_lph{NAN};
  float supply_c{NAN}, limit_c{NAN};
  bool wait_ot{false}, stop{false}, valid_inputs{false};
  void require_permission(bool ot) {
    stop |= permission_valid && !permission_on && !ot;
    require(permission_valid, ot);
  }
  // Every unavailable input must be selected from OpenTherm to qualify.
  void require(bool valid, bool ot) {
    if (valid) return;
    wait_ot |= ot;
    valid_inputs &= ot;
  }
};
// Installed at boot, called synchronously on the main loop at every write.
// Keep source resolution out of the Modbus guard's dependency graph.
inline Sources (*read_sources)(uint64_t now) = nullptr;
#if OQ_TOPOLOGY_DUO
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp2_##suffix)
#else
#define OQ_RESUME_SECONDARY_ID(suffix) id(hp1_##suffix)
#endif

inline bool cycle_data_fresh(const oq_sources::HeatPumpReceipts& raw, uint64_t now) {
  constexpr auto age = oq_boot_resume::TELEMETRY_FRESH_MS;
  return raw.working_mode.fresh(now, age) && raw.compressor_frequency.fresh(now, age) && raw.defrost.fresh(now, age) &&
         raw.status_2119.fresh(now, age);
}

inline bool protected_cycle(const oq_sources::HeatPumpReceipts& raw, uint64_t now) {
  return cycle_data_fresh(raw, now) && (raw.working_mode.value == 2 || raw.working_mode.value == 4) &&
         (raw.working_mode.value == 4 || raw.defrost.value != 0 ||
          (static_cast<uint16_t>(raw.status_2119.value) & 8U) ||
          (raw.status_2108.fresh(now, oq_boot_resume::TELEMETRY_FRESH_MS) &&
           (static_cast<uint16_t>(raw.status_2108.value) & 64U)));
}

inline oq_boot_resume::Safety capture(bool hp1) {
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
  const bool flow_fresh = std::isfinite(sources.flow_lph);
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
  const auto* boot = id(oq_incident_manager).boot_resume(hp1 ? 1U : 2U);
  const bool pending = boot && boot->pending(millis());
  const bool cycle = pending && protected_cycle(raw, now);
  const bool heating = cycle_data_fresh(raw, now) && raw.working_mode.value == 2 &&
                       raw.compressor_frequency.value > 0.5f && raw.defrost.value == 0 &&
                       !(static_cast<uint16_t>(raw.status_2119.value) & 8U);
  const bool wait_ot = pending && boot->live() && sources.valid_inputs && sources.wait_ot;
  const bool supply = std::isfinite(sources.supply_c) && std::isfinite(sources.limit_c);
  const int level = boot ? boot->level() : 0;
  const auto frequency = oq_frequency_runtime::capture();
  const bool level_allowed = frequency.frequency_allowed(hp1, 2, level);
  // ESPHome Switch::publish_state() does not set EntityBase::has_state().
  const bool enabled = id(oq_enabled).state;
  const bool controls = enabled && !id(oq_commissioning_active) && !oq_manual_hp::owns_control() &&
                        id(oq_control_mode_code) != 5 && id(oq_strategy_active_code) != 1;
  const bool invalid_measurement = (raw.water_in.received && !raw.water_in.valid) ||
                                   (raw.water_out.received && !raw.water_out.valid) ||
                                   (raw.outside.received && !raw.outside.valid);
  const bool explicit_abort =
      !oq_hp_operation::allows(hp1 ? 1U : 2U) || invalid_measurement || !controls || sources.stop ||
      (supply && (sources.supply_c >= sources.limit_c || sources.supply_c < -20)) ||
      (service.loaded() && !service.automatic()) || (permission_valid && !permission_on && !cycle) ||
      id(oq_water_temp_hard_trip_active) || id(oq_lowflow_fault_active) ||
      (flow_fresh && std::isfinite(minimum_flow_lph) && !flow_ok) ||
      (identity && measurements && level > 0 && !level_allowed);
  return {explicit_abort,
          controls && supply &&
              (cycle || (permission_valid && permission_on && sources.valid_inputs && !sources.wait_ot) || wait_ot) &&
              identity && measurements && (heating || cycle) && flow_ok && level_allowed,
          cycle, wait_ot};
}

// Called before enqueue AND dispatch, so an old queued command cannot escape
// the acquisition window. Only the actuator can commit adoption and seed state.
inline int update(bool hp1, bool inputs_ready = false) {
  const unsigned hp = hp1 ? 1U : 2U;
  if (!oq_hp_operation::initialized()) return 0;
  auto* boot = id(oq_incident_manager).boot_resume(hp);
  if (!boot || !boot->pending(millis())) return 0;
  return id(oq_incident_manager).update_boot_resume(hp, capture(hp1), inputs_ready, millis());
}
// Shared output gate. Recheck live evidence on each enqueue and dispatch.
// Only the actuator may submit a regular decision or complete the transfer.
inline bool hold(bool hp1) {
  if (ota_hold(hp1)) return true;
  update(hp1);
  const auto* boot = id(oq_incident_manager).boot_resume(hp1 ? 1 : 2);
  return boot && boot->holding(millis());
}

// The incident snapshot may still predate the stop decided by hold().
template <typename Output>
inline bool stop_required(unsigned hp, const Output& incident) {
  auto& manager = id(oq_incident_manager);
  const auto* boot = manager.boot_resume(hp);
  return boot && boot->needs_stop(millis(), incident) && manager.startup_inhibited(hp);
}

inline bool hold_pump(bool stopping = false) {
  // A repeated POWERON can block adoption before we know whether the compressors stopped.
  // Keep the existing circulation until standby or the acquisition limit. Never block recovery.
  const auto held = [stopping](bool hp1, const oq_sources::HeatPumpReceipts& raw) {
    if (hold(hp1)) return true;
    const auto now = oq_sources::monotonic_ms();
    if (!stopping || now >= oq_boot_resume::SAFETY_ACQUISITION_MS) return false;
    const auto* boot = id(oq_incident_manager).boot_resume(hp1 ? 1 : 2);
    constexpr auto age = oq_boot_resume::TELEMETRY_FRESH_MS;
    return boot && boot->live() &&
           !(raw.working_mode.fresh(now, age) && raw.working_mode.value == 0 &&
             raw.compressor_frequency.fresh(now, age) && raw.compressor_frequency.value == 0);
  };
#if OQ_TOPOLOGY_DUO
  if (held(false, oq_sources::hp2)) return true;
#endif
  return held(true, oq_sources::hp1);
}
#undef OQ_RESUME_SECONDARY_ID
}  // namespace oq_boot_resume_runtime
#endif
