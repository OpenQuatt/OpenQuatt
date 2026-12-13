#pragma once
#include "oq_compressor_command_guard.h"
#include "oq_cooling_limiter_logic.h"
#include "oq_boot_resume_runtime.h"
#include "oq_compressor_frequency_runtime.h"
#include "../service/tasks/oq_manual_hp_logic.h"

#if defined(OQ_TOPOLOGY_DUO)
namespace oq_command_runtime {
// Updated by the actuator on the same ESPHome loop before defrost acceptance.
inline float minimum_defrost_flow_lph = NAN;
inline bool (*pump_command_allowed)(uint8_t hp, uint16_t address, int value) = nullptr;
#if OQ_TOPOLOGY_DUO
#define OQ_COMMAND_SECONDARY_ID(suffix) id(hp2_##suffix)
#else
#define OQ_COMMAND_SECONDARY_ID(suffix) id(hp1_##suffix)
#endif

// Select transforms may replace a rejected safety command with zero after the
// SDK cleared its pending write. Boot/OTA ownership still blocks every write.
inline bool guarded_write(bool hp1, uint16_t address, int value, bool queued = false, bool* safety_stop = nullptr) {
  if (safety_stop != nullptr) *safety_stop = false;
  const unsigned hp = hp1 ? 1U : 2U;
  if (!oq_hp_operation::initialized() || oq_boot_resume_runtime::ota_hold(hp1)) return false;
  oq_boot_resume_runtime::update(hp1);
  if (id(oq_incident_manager).boot_resume_pending(hp, millis())) return false;
  if (address == 2010 || address == 2015) {
#if OQ_TOPOLOGY_DUO
    // A stopped peer can own the shared circulation during running acquisition.
    oq_boot_resume_runtime::update(!hp1);
    if (id(oq_incident_manager).boot_resume_pending(hp1 ? 2U : 1U, millis())) return false;
#endif
    if (oq_boot_resume_runtime::ota_hold(!hp1)) return false;
    return pump_command_allowed != nullptr && pump_command_allowed(hp, address, value);
  }
  // Silent mode is independent of compressor mode and level ownership.
  if (address == 2006) return true;
  auto& incidents = id(oq_incident_manager);
  const auto incident = incidents.get_outputs(hp);
  const bool hard_stop = id(oq_water_temp_hard_trip_active) || id(oq_lowflow_fault_active) || incident.must_stop ||
                         incident.run_state == oq_incidents::RunState::STOPPING ||
                         incident.run_state == oq_incidents::RunState::STOP_UNCONFIRMED;
  auto& service = hp1 ? id(hp1_odu_defrost) : OQ_COMMAND_SECONDARY_ID(odu_defrost);
  const bool fault = hard_stop || service.cycle.telemetry_fault(millis());
  if (incidents.boot_handoff_provisional(hp)) {
    const bool live = incidents.live_boot_resume(hp);
    const auto safety = oq_boot_resume_runtime::capture(hp1, live);
    using Action = oq_boot_resume::ProvisionalAction;
    const auto action = oq_boot_resume::provisional_action(
        safety.cycle, incidents.boot_protection_hold(hp, millis()), fault || safety.abort,
        live ? safety.live_ready && safety.input == oq_boot_resume::Input::READY : safety.ready,
        safety.protection_ready);
    if (action == Action::STOP) {
      incidents.stop_boot_handoff(hp);
    } else if (action == Action::HOLD) {
      incidents.set_boot_regular_level(hp, 0);
      return false;
    }
    if (!incidents.boot_regular_command_allowed(hp, address, value)) return false;
  }
  const bool boot_stop = incidents.boot_resume_stop_required(hp, millis());
  // The write guard itself can cancel adoption before the incident snapshot refreshes.
  const bool force_stop =
      (boot_stop && incidents.startup_inhibited(hp)) ||
      (oq_boot_resume_runtime::stop_override_selected() && (boot_stop || incidents.boot_protection_hold(hp, millis())));
  if (value != 0 && (!oq_hp_operation::allows(hp) || force_stop)) return false;
  if (safety_stop != nullptr) *safety_stop = fault && !queued;
  if (queued && address == 3999 && value == 4) {
    const bool online = hp1 ? id(hp1_is_online) : OQ_COMMAND_SECONDARY_ID(is_online);
    const bool identity =
        hp1 ? id(hp1_odu_generation_detection_complete) && !id(hp1_odu_generation_revalidation_required)
            : OQ_COMMAND_SECONDARY_ID(odu_generation_detection_complete) &&
                  !OQ_COMMAND_SECONDARY_ID(odu_generation_revalidation_required);
    const float hz = hp1 ? id(hp1_compressor_frequency).state : OQ_COMMAND_SECONDARY_ID(compressor_frequency).state;
    const bool flow = id(flow_rate_selected).has_state() &&
                      oq_defrost::minimum_flow_ready(id(flow_rate_selected).state, minimum_defrost_flow_lph);
#if OQ_TOPOLOGY_DUO
    const auto& peer = hp1 ? id(hp2_odu_defrost) : id(hp1_odu_defrost);
    const bool peer_ready = !peer.busy() && !peer.cycle.observed_active() && peer.cycle.fresh(millis());
#else
    const bool peer_ready = true;
#endif
    return !fault && online && identity && service.forced_write_pending(millis()) && flow && peer_ready &&
           service.automatic() && !id(oq_commissioning_active) && incident.running_confirmed &&
           !id(oq_incident_manager).startup_inhibited(hp) && service.sample_fresh(0, millis()) && std::isfinite(hz) &&
           hz > 0 && (service.cycle.mode == 2 || service.cycle.mode == 3);
  }
  // A dispatch callback must not call normal_write_allowed: its safety-stop
  // branch clears queues and would invalidate the currently selected frame.
  if (queued) {
    if (!(value == 0 && fault) &&
        (!service.cycle.fresh(millis()) || service.cycle.observed_active() || service.holding()))
      return false;
  } else if (!service.normal_write_allowed(fault ? 0 : value, fault))
    return false;
  if (value == 0) return true;  // Stops never depend on temperature data.
  if (fault) return false;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
  if (isfinite(id(oq_post_dhw_hp_water_c)) && !incident.running_confirmed) return false;
#endif
  auto& mode = hp1 ? id(hp1_set_working_mode) : OQ_COMMAND_SECONDARY_ID(set_working_mode);
  auto& level = hp1 ? id(hp1_compressor_level) : OQ_COMMAND_SECONDARY_ID(compressor_level);
  const auto selected = level.active_index();
  if (address == 1999 && queued && (!selected.has_value() || value != static_cast<int>(selected.value()))) return false;
  const int mode_code =
      mode.has_state() ? (mode.current_option() == "Heating" ? 2 : (mode.current_option() == "Cooling" ? 1 : 0)) : 0;
  if (address == 3999 && queued && value != mode_code) return false;
  const int active_mode = address == 3999 ? value : mode_code;
  if (active_mode != 1 && active_mode != 2) return false;
  // Revalidate queued positive cooling frames after a confirmed dew stop.
  // This callback only reads state; queue invalidation remains with the actuator.
  if (active_mode == 1)
    return oq_manual_hp::positive_cooling_request(hp1) ||
           !oq_cooling::confirmed_dew_stop_requires_off(id(oq_cooling_stop_reason_code), true);
  const auto snapshot = oq_odu::decode_runtime_frequency_snapshot(
      hp1 ? id(hp1_runtime_frequency_snapshot_storage) : OQ_COMMAND_SECONDARY_ID(runtime_frequency_snapshot_storage));
  // Preserve mapping/identity validation independently of any temperature model.
  const bool online = hp1 ? id(hp1_is_online) : OQ_COMMAND_SECONDARY_ID(is_online);
  const bool identity =
      hp1 ? id(hp1_odu_generation_detection_complete) : OQ_COMMAND_SECONDARY_ID(odu_generation_detection_complete);
  const bool revalidating = hp1 ? id(hp1_runtime_frequency_revalidation_required)
                                : OQ_COMMAND_SECONDARY_ID(runtime_frequency_revalidation_required);
  const int variant = hp1 ? id(hp1_generation_variant_code) : OQ_COMMAND_SECONDARY_ID(generation_variant_code);
  if (!online || !identity || revalidating || oq_odu::confirmed_variant(identity, variant) != snapshot.variant ||
      snapshot.variant == oq_odu::Variant::UNKNOWN || !snapshot.heating.valid ||
      !oq_odu::validate_frequency_table(snapshot.heating))
    return false;
  if (address == 3999) {
    if (!queued) return true;
    if (!selected.has_value() || selected.value() == 0) return false;
    value = static_cast<int>(selected.value());
  }
  if (value <= 0 || value >= snapshot.heating.level_count) return false;
  // Manual service keeps its existing user-frequency policy. Temperature
  // dependent frequency regulation remains owned by the ODU.
  if (oq_manual_hp::owns_control()) return true;
  const bool silent = id(oq_silent_active).state;
  return oq_frequency_policy::frequency_allowed(oq_odu::frequency_for_physical_level(snapshot.heating, value),
                                                oq_frequency_runtime::active_cap_hz(silent),
                                                oq_frequency_runtime::effective_excluded_range(hp1, silent));
}

inline bool queued_command(bool hp1, const uint8_t* pdu, size_t size) {
  const bool allowed = oq_command_guard::allows(
      pdu, size, [=](uint16_t address, uint16_t value) { return guarded_write(hp1, address, value, true); });
  if (!allowed)
    (hp1 ? id(hp1_compressor_command_revalidation_required)
         : OQ_COMMAND_SECONDARY_ID(compressor_command_revalidation_required)) = true;
  return allowed;
}
inline bool queued_address(uint8_t address, const uint8_t* pdu, size_t size) {
  if (address == id(hp1).device_address()) return queued_command(true, pdu, size);
#if OQ_TOPOLOGY_DUO
  if (address == id(hp2).device_address()) return queued_command(false, pdu, size);
#endif
  return true;
}
#undef OQ_COMMAND_SECONDARY_ID
}  // namespace oq_command_runtime
#endif
