#pragma once

#include <cstddef>

#include "includes/control/oq_boiler_output_logic.h"
#include "includes/incidents/oq_hp_incident_engine.h"

namespace esphome {
namespace openquatt_incident_manager {

// The supervisor owns selected CM4 before the boiler loop has a command.
inline uint8_t diagnostic_boiler_role(bool selected_cm4, uint8_t command_role) {
  constexpr auto selected = static_cast<uint8_t>(oq_boiler::BoilerRole::SELECTED_CM4);
  if (selected_cm4) return selected;
  return command_role == selected ? static_cast<uint8_t>(oq_boiler::BoilerRole::OFF) : command_role;
}

inline const char* system_action_name(uint8_t control_mode, bool fallback_requested, bool fallback_active,
                                      uint8_t block_reason, bool boiler_command_active, uint8_t boiler_role) {
  if (control_mode == 4U && boiler_role == static_cast<uint8_t>(oq_boiler::BoilerRole::SELECTED_CM4)) return "none";
  if ((fallback_active || control_mode == 4U) && boiler_command_active) {
    return "boiler_fallback";
  }
  if ((fallback_requested || control_mode == 4U) && (!boiler_command_active || block_reason != 0U)) {
    return "fallback_blocked";
  }
  if (control_mode == 3U && boiler_command_active) return "boiler_assist";
  return "none";
}

inline bool link_round_timeout_elapsed(uint32_t now_ms, uint32_t last_round_ms, uint32_t timeout_ms) {
  return static_cast<uint32_t>(now_ms - last_round_ms) >= timeout_ms;
}

inline bool restored_credit_acquisition_active(bool credit_pending, bool transport_seen, bool transport_online,
                                               uint32_t now_ms, uint32_t pending_since_ms,
                                               uint32_t acquisition_timeout_ms) {
  return credit_pending && (!transport_seen || transport_online) &&
         static_cast<uint32_t>(now_ms - pending_since_ms) < acquisition_timeout_ms;
}

inline bool feedback_generation_is_newer(uint32_t generation, uint32_t baseline) {
  return static_cast<int32_t>(generation - baseline) > 0;
}

inline bool post_command_feedback_complete(uint32_t mode_generation, uint32_t mode_baseline,
                                           uint32_t frequency_generation, uint32_t frequency_baseline) {
  return feedback_generation_is_newer(mode_generation, mode_baseline) &&
         feedback_generation_is_newer(frequency_generation, frequency_baseline);
}

inline bool run_observation_is_fresh(bool waiting_for_start, bool waiting_for_stop,
                                     bool stop_confirmation_requires_command, bool stop_feedback_armed,
                                     bool post_command_feedback) {
  if (waiting_for_start) return post_command_feedback;
  if (waiting_for_stop && (stop_confirmation_requires_command || stop_feedback_armed)) {
    return stop_feedback_armed && post_command_feedback;
  }
  return true;
}

enum class HpThermalCommand : uint8_t {
  UNKNOWN = 0,
  HEATING = 1,
  COOLING = 2,
};

inline HpThermalCommand thermal_command_for_expected_mode(uint8_t expected_mode) {
  // Current ODU mode 1 and legacy mode 3 both represent cooling.
  if (expected_mode == 1U || expected_mode == 3U) {
    return HpThermalCommand::COOLING;
  }
  if (expected_mode == 2U) {
    return HpThermalCommand::HEATING;
  }
  return HpThermalCommand::UNKNOWN;
}

inline bool should_emit_start_confirmation(bool start_feedback_armed, bool previous_running_confirmed,
                                           bool current_running_confirmed) {
  return start_feedback_armed && !previous_running_confirmed && current_running_confirmed;
}

inline bool should_emit_stop_confirmation(bool stop_feedback_armed, bool previous_stop_confirmed,
                                          bool current_stop_confirmed) {
  return stop_feedback_armed && !previous_stop_confirmed && current_stop_confirmed;
}

inline bool should_emit_operator_stop_confirmation(bool stop_confirmation_edge,
                                                   bool run_seen_since_last_confirmed_stop) {
  return stop_confirmation_edge && run_seen_since_last_confirmed_stop;
}

inline bool availability_baseline_ready(oq_incidents::LinkState link_state, bool persistence_initialization_pending) {
  if (persistence_initialization_pending) return false;
  return link_state == oq_incidents::LinkState::HEALTHY || link_state == oq_incidents::LinkState::LOST;
}

// Telemetry only: identify a restart guard without attributing another safety
// gate or a blocking incident to minimum off-time. Non-blocking ODU statuses
// may still be primary while the engine itself permits a start.
inline int16_t restart_wait_log_seconds(const oq_incidents::DerivedOutputs& engine_outputs,
                                        const oq_incidents::DerivedOutputs& published_outputs, uint32_t remaining_ms) {
  if (remaining_ms == 0U || remaining_ms == UINT32_MAX || !engine_outputs.available_for_start ||
      published_outputs.available_for_start || published_outputs.must_stop ||
      oq_incidents::has_effect(published_outputs.active_effects, oq_incidents::IncidentEffect::BLOCK_START) ||
      published_outputs.link_state != oq_incidents::LinkState::HEALTHY ||
      published_outputs.run_state != oq_incidents::RunState::STOPPED) {
    return 0;
  }
  const uint32_t seconds = remaining_ms / 1000U + (remaining_ms % 1000U != 0U ? 1U : 0U);
  return static_cast<int16_t>(seconds > 32767U ? 32767U : seconds);
}

inline oq_incidents::StartFailureResetResult perform_start_failure_retry(oq_incidents::HpIncidentEngine* engine,
                                                                         uint32_t now_ms) {
  if (engine == nullptr) {
    return oq_incidents::StartFailureResetResult::HP_NOT_CONFIGURED;
  }
  const oq_incidents::StartFailureResetResult status = engine->start_failure_reset_status();
  if (status != oq_incidents::StartFailureResetResult::READY) {
    return status;
  }
  return engine->clear_start_failure(now_ms) ? oq_incidents::StartFailureResetResult::CLEARED
                                             : engine->start_failure_reset_status();
}

inline bool all_unavailable_hps_allow_fallback(const oq_incidents::DerivedOutputs* outputs, size_t configured_count,
                                               uint8_t allowed_mask = 3U) {
  if (outputs == nullptr) return false;
  bool any_allowed = false;
  for (size_t index = 0U; index < configured_count; ++index) {
    if (oq_incidents::has_effect(outputs[index].active_effects, oq_incidents::IncidentEffect::BLOCK_BOILER))
      return false;
    if ((allowed_mask & (1U << index)) == 0U) continue;
    any_allowed = true;
    if (outputs[index].available_for_start || !outputs[index].fallback_cause_present) return false;
  }
  // A zero permission mask is itself a fallback cause. Keep the veto above
  // for every configured unit. The supervisor still checks the output gates.
  return any_allowed || (configured_count != 0U && allowed_mask == 0U);
}

inline bool all_hp_outputs_safe_for_fallback(const oq_incidents::DerivedOutputs* outputs, size_t configured_count) {
  if (outputs == nullptr || configured_count == 0U) {
    return false;
  }
  for (size_t index = 0U; index < configured_count; ++index) {
    if (!outputs[index].stop_confirmed || outputs[index].stop_unconfirmed) {
      return false;
    }
  }
  return true;
}

inline bool hp_fallback_output_gate_clear(const oq_incidents::DerivedOutputs& output) {
  // An explicit hard boiler veto always dominates, including the degraded
  // link-loss route below.
  if (oq_incidents::has_effect(output.active_effects, oq_incidents::IncidentEffect::BLOCK_BOILER)) {
    return false;
  }

  // Normal route: a freshly confirmed stop with no pending unconfirmed state.
  if (output.stop_confirmed && !output.stop_unconfirmed) {
    return true;
  }

  // Degraded route for confirmed link loss only: the current STOP_UNCONFIRMED
  // was itself produced by this link-loss revalidation (never a stop failure
  // predating the loss), the regular stop-confirmation timeout has elapsed,
  // telemetry cannot confirm the stop because the HP is unreachable, and
  // link loss itself is a valid fallback cause. Fresh proof of a running
  // compressor clears the engine provenance and closes this route again.
  // All other supervisory guards (flow, temperature, boiler, topology)
  // still apply.
  const bool degraded_link_loss = output.stop_unconfirmed_due_to_link_loss && !output.available_for_start &&
                                  output.fallback_cause_present && output.stop_unconfirmed &&
                                  !output.stop_confirmation_pending;
  return degraded_link_loss;
}

inline bool hp_confirmed_stopped_for_selected_boiler(const oq_incidents::DerivedOutputs& output) {
  return output.link_state == oq_incidents::LinkState::HEALTHY && output.stop_confirmed &&
         !output.stop_confirmation_pending && hp_fallback_output_gate_clear(output);
}

inline bool all_hp_fallback_output_gates_clear(const oq_incidents::DerivedOutputs* outputs, size_t configured_count) {
  if (outputs == nullptr || configured_count == 0U) {
    return false;
  }
  for (size_t index = 0U; index < configured_count; ++index) {
    if (!hp_fallback_output_gate_clear(outputs[index])) {
      return false;
    }
  }
  return true;
}

inline oq_incidents::DerivedOutputs incident_storage_failure_outputs() {
  oq_incidents::DerivedOutputs outputs{};
  outputs.protection_state = oq_incidents::ProtectionState::FAULT_ACTIVE;
  outputs.active_effects = oq_incidents::IncidentEffect::DISPLAY | oq_incidents::IncidentEffect::BLOCK_START |
                           oq_incidents::IncidentEffect::STOP_COMPRESSOR |
                           oq_incidents::IncidentEffect::MARK_HP_UNAVAILABLE |
                           oq_incidents::IncidentEffect::BLOCK_BOILER;
  outputs.must_stop = true;
  outputs.fault_active = true;
  outputs.protection_active = true;
  outputs.stop_unconfirmed = true;
  return outputs;
}

inline oq_incidents::DerivedOutputs apply_persistence_safety_gate(oq_incidents::DerivedOutputs outputs,
                                                                  bool persistence_blocks) {
  if (!persistence_blocks) return outputs;

  outputs.available_for_start = false;
  outputs.fallback_eligible = false;
  outputs.fault_active = true;
  outputs.active_effects |= oq_incidents::IncidentEffect::DISPLAY | oq_incidents::IncidentEffect::BLOCK_START |
                            oq_incidents::IncidentEffect::MARK_HP_UNAVAILABLE |
                            oq_incidents::IncidentEffect::BLOCK_BOILER;
  outputs.active_incident_count = outputs.active_incident_count == UINT8_MAX
                                      ? outputs.active_incident_count
                                      : static_cast<uint8_t>(outputs.active_incident_count + 1U);
  if (outputs.primary_incident_id == oq_incidents::kNoIncident) {
    outputs.primary_incident_id = oq_incidents::kPersistenceFailureIncidentId;
  }
  if (outputs.protection_state == oq_incidents::ProtectionState::CLEAR ||
      outputs.protection_state == oq_incidents::ProtectionState::LIMITED) {
    outputs.protection_state = oq_incidents::ProtectionState::START_BLOCKED;
  }
  return outputs;
}

inline oq_incidents::DerivedOutputs apply_persistence_initialization_gate(oq_incidents::DerivedOutputs outputs,
                                                                          bool initialization_pending) {
  if (!initialization_pending) return outputs;

  outputs.available_for_start = false;
  outputs.fallback_eligible = false;
  outputs.active_effects |= oq_incidents::IncidentEffect::BLOCK_START | oq_incidents::IncidentEffect::BLOCK_BOILER;
  if (outputs.protection_state == oq_incidents::ProtectionState::CLEAR ||
      outputs.protection_state == oq_incidents::ProtectionState::LIMITED) {
    outputs.protection_state = oq_incidents::ProtectionState::START_BLOCKED;
  }
  return outputs;
}

}  // namespace openquatt_incident_manager
}  // namespace esphome
