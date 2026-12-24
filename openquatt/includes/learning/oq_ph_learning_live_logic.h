#pragma once

#include "oq_ph_learning_platform.h"

#if OQ_PH_LEARNING_CORE_AVAILABLE

#include "../control/oq_input_source_logic.h"
#include "../boiler/oq_boiler_logic.h"
#include "../boiler/oq_otb_telemetry.h"
#include "../sources/oq_resolved_learning_source.h"
#include "../sources/oq_source_receipt_runtime.h"
#include "oq_ph_learning_source_logic.h"

namespace oq_power_house::learning {

inline bool source_configuration_available(const oq_sources::ResolvedLearningSource sources[4]) {
  for (size_t index = 0; index < 4; ++index)
    if (sources[index].configuration_generation == 0) return false;
  return true;
}

// Resolvers remember intermediate route changes, even if the selected route is
// back to A at the next learner tick. These counters are never persisted.
inline bool observe_source_revisions(uint32_t previous[4], const oq_sources::ResolvedLearningSource sources[4]) {
  bool changed = false;
  for (size_t index = 0; index < 4; ++index) {
    changed = changed || previous[index] != sources[index].configuration_generation;
    previous[index] = sources[index].configuration_generation;
  }
  return changed;
}

// First source resolution during boot is not a change of an observed route.
// Subsequent generations still catch A -> B -> A while another source is absent.
inline bool observe_valid_source_revisions(uint32_t previous[4], const oq_sources::ResolvedLearningSource sources[4]) {
  bool changed = false;
  for (size_t index = 0; index < 4; ++index) {
    if (!sources[index].valid) continue;
    changed = changed || (previous[index] != 0 && previous[index] != sources[index].configuration_generation);
    previous[index] = sources[index].configuration_generation;
  }
  return changed;
}

// These are measurement cadence limits, independent of selected-value holds.
constexpr MeasurementTimingContract kHpLearningTiming{45000, 30000};
constexpr MeasurementTimingContract kRoomLearningTiming{120000, 30000};

// The default boiler option does not prove that a post-boiler sensor exists.
// Once observed, keep requiring it through outages and planned restarts.
inline bool daily_system_heat_enabled(bool boiler_connected, bool& supply_observed,
                                      const oq_sources::RawFloatReceipt& supply, uint64_t now_ms) {
  if (boiler_connected && supply.fresh(now_ms, 30000)) supply_observed = true;
  return boiler_connected && supply_observed;
}

inline void apply_compile_time_topology(LearningSourceInput& input, bool topology_duo) {
  input.topology = topology_duo ? HydronicTopology::DUO_SERIES : HydronicTopology::SINGLE;
}

inline const char* snapshot_source_status_name(SnapshotSourceStatus status) {
  switch (status) {
    case SnapshotSourceStatus::OK:
      return "ok";
    case SnapshotSourceStatus::INVALID_CONFIGURATION:
      return "invalid_configuration";
    case SnapshotSourceStatus::INVALID_TOPOLOGY:
      return "invalid_topology";
    case SnapshotSourceStatus::MISSING_REQUIRED_UNIT:
      return "missing_required_unit";
    case SnapshotSourceStatus::UNEXPECTED_UNIT:
      return "unexpected_unit";
    case SnapshotSourceStatus::MISSING_MEASUREMENT:
      return "missing_measurement";
    case SnapshotSourceStatus::INVALID_VALUE:
      return "invalid_value";
    case SnapshotSourceStatus::UNKNOWN_SOURCE:
      return "unknown_source";
    case SnapshotSourceStatus::SOURCE_UNIT_MISMATCH:
      return "source_unit_mismatch";
    case SnapshotSourceStatus::DUPLICATE_TEMPERATURE_SOURCE:
      return "duplicate_temperature_source";
    case SnapshotSourceStatus::UNTRUSTED_PROVENANCE:
      return "untrusted_provenance";
    case SnapshotSourceStatus::INVALID_TIMING_CONTRACT:
      return "invalid_timing_contract";
    case SnapshotSourceStatus::INVALID_TIMESTAMP:
      return "invalid_timestamp";
    case SnapshotSourceStatus::SOURCE_STALE:
      return "source_stale";
    case SnapshotSourceStatus::TIME_SKEW:
      return "time_skew";
    case SnapshotSourceStatus::INVALID_MODE:
      return "invalid_mode";
    case SnapshotSourceStatus::COOLING_ACTIVE:
      return "cooling_active";
    case SnapshotSourceStatus::INCONSISTENT_ACTIVITY:
      return "inconsistent_activity";
    case SnapshotSourceStatus::PROTECTION_ACTIVE:
      return "protection_active";
    case SnapshotSourceStatus::BOILER_UNKNOWN:
      return "boiler_unknown";
    case SnapshotSourceStatus::BOILER_ACTIVE:
      return "boiler_active";
    case SnapshotSourceStatus::OPERATIONAL_CONTEXT_UNKNOWN:
      return "operational_context_unknown";
    case SnapshotSourceStatus::CONTROL_MODE_BLOCKED:
      return "control_mode_blocked";
    case SnapshotSourceStatus::ACTIVE_LIMIT:
      return "active_limit";
    case SnapshotSourceStatus::SERVICE_OR_OTA_ACTIVE:
      return "service_or_ota_active";
    case SnapshotSourceStatus::SETPOINT_RECOVERY_ACTIVE:
      return "setpoint_recovery_active";
    case SnapshotSourceStatus::COMFORT_UNACCEPTABLE:
      return "comfort_unacceptable";
    case SnapshotSourceStatus::OPERATIONAL_CONTEXT_STALE:
      return "operational_context_stale";
    case SnapshotSourceStatus::CONTEXT_REVISION_MISMATCH:
      return "context_revision_mismatch";
    case SnapshotSourceStatus::FLOW_OUT_OF_RANGE:
      return "flow_out_of_range";
    case SnapshotSourceStatus::BOILER_UNAVAILABLE:
      return "boiler_unavailable";
    case SnapshotSourceStatus::BOILER_COMMAND_STALE:
      return "boiler_command_stale";
    case SnapshotSourceStatus::BOILER_COMMAND_ACTIVE:
      return "boiler_command_active";
    case SnapshotSourceStatus::HEAT_OUT_OF_RANGE:
      return "heat_out_of_range";
  }
  return "unknown";
}

template <typename T>
inline bool live_measurement_fresh(const PhysicalMeasurement<T>& measurement, uint64_t now_ms) {
  return measurement.valid && measurement.source_generation != 0U && measurement.received_monotonic_ms != 0U &&
         measurement.received_monotonic_ms <= now_ms && measurement.timing.max_age_ms != 0U &&
         now_ms - measurement.received_monotonic_ms <= measurement.timing.max_age_ms;
}

inline oq_sources::ReceiptTimeWindow archive_flow_time_window(const LearningSourceInput& input) {
  const uint64_t now_ms = input.monotonic_ms;
  oq_sources::ReceiptTimeWindow window{0, now_ms};
  const auto include = [&](const PhysicalMeasurement<float>& water) {
    if (!live_measurement_fresh(water, now_ms)) return;
    const uint64_t stamp = water.received_monotonic_ms;
    // The flow can precede this temperature by the flow's skew allowance.
    // A later flow receipt is bounded by the temperature's own allowance.
    window.first_ms = std::max(window.first_ms, stamp - std::min<uint64_t>(stamp, kHpLearningTiming.max_skew_ms));
    window.last_ms = std::min(window.last_ms, stamp + std::min<uint64_t>(now_ms - stamp, water.timing.max_skew_ms));
  };
  include(input.hp1.water_in_c);
  if (input.system_heat_enabled) {
    include(input.system_supply_c);
  } else {
    include(input.hp1.water_out_c);
    if (input.topology == HydronicTopology::DUO_SERIES) {
      include(input.hp2.water_in_c);
      include(input.hp2.water_out_c);
    }
  }
  return window;
}

inline bool learning_pump_stopped(const oq_sources::RawFloatReceipt& status, uint64_t now_ms) {
  return status.fresh(now_ms, kHpLearningTiming.max_skew_ms) && status.value >= 0.0f && status.value <= 65535.0f &&
         (static_cast<uint16_t>(status.value) & 0x0800U) == 0U;
}

inline PhysicalMeasurement<float> learning_system_flow(const PhysicalMeasurement<float>& physical,
                                                       const PhysicalMeasurement<float>& selected,
                                                       oq_sources::LearningSourceRoute route,
                                                       const PhysicalMeasurement<BoilerHeatState>& boiler,
                                                       uint64_t now_ms, bool pumps_stopped,
                                                       bool controller_zero_observed) {
  // Stopped ODU pumps alone cannot exclude boiler circulation. Reuse the
  // existing no-boiler contract only for zero flow, never for a missing supply.
  using Route = oq_sources::LearningSourceRoute;
  const bool synthesized_zero = route == Route::SYNTHESIZED_ZERO_FLOW && !physical.valid;
  const bool controller_idle_zero =
      route == Route::CONTROLLER_FLOW && controller_zero_observed && (!physical.valid || physical.value == 0.0f);
  if ((synthesized_zero || controller_idle_zero) && pumps_stopped && selected.value == 0.0f &&
      live_measurement_fresh(selected, now_ms) && live_measurement_fresh(boiler, now_ms) &&
      boiler.value == BoilerHeatState::NO_HEAT)
    return selected;
  return physical;
}

inline void apply_archive_flow(LearningSourceInput& input, const PhysicalMeasurement<float>& physical,
                               bool outdoor_pumps_stopped) {
  const auto use_physical_flow = [&](const PhysicalMeasurement<float>& selected) {
    return live_measurement_fresh(physical, input.monotonic_ms) || !selected.valid || selected.value != 0.0f ||
           selected.provenance == MeasurementProvenance::PHYSICAL_RECEIPT;
  };
  if (use_physical_flow(input.flow_lph)) input.flow_lph = physical;
  using Route = oq_sources::LearningSourceRoute;
  const auto system_route = static_cast<Route>(input.circuit_flow_lph.source.id);
  const bool controller_flow =
      (system_route == Route::CONTROLLER_FLOW || system_route == Route::SYNTHESIZED_ZERO_FLOW) &&
      live_measurement_fresh(input.circuit_flow_lph, input.monotonic_ms);
  // A fresh controller measurement can prove boiler circulation or a qualified
  // zero. A zero from an outdoor meter alone does not prove zero system flow.
  const bool outdoor_zero =
      physical.source.id != static_cast<uint32_t>(Route::CONTROLLER_FLOW) && physical.value == 0.0f;
  const bool keep_system_flow = input.system_heat_enabled && (outdoor_pumps_stopped || controller_flow || outdoor_zero);
  if (!keep_system_flow && use_physical_flow(input.circuit_flow_lph)) input.circuit_flow_lph = physical;
  // Resolver generation can change when a display value becomes invalid.
  input.flow_lph.source_generation = physical.source_generation;
}

template <typename T>
inline bool boot_receipt_hard_failure(const PhysicalMeasurement<T>& measurement, uint64_t now_ms, PhysicalUnit unit,
                                      bool allow_control_contract = false, bool require_unit = true) {
  if (!measurement.valid && measurement.received_monotonic_ms == 0) return false;
  // A received invalid physical value is evidence, unlike a receipt not yet seen.
  if (!measurement.valid && measurement.provenance == MeasurementProvenance::PHYSICAL_RECEIPT) return true;
  auto available = measurement;
  // Check metadata of an unavailable control contract without accepting its value.
  available.valid = true;
  if (require_unit && available.source.unit != unit) return true;
  source_detail::MeasurementMeta metadata[1];
  size_t count = 0;
  const auto status = source_detail::append_measurement(available, now_ms, metadata, count, allow_control_contract);
  return status != SnapshotSourceStatus::OK && status != SnapshotSourceStatus::SOURCE_STALE;
}

inline bool boot_operating_receipts_invalid(const LearningSourceInput& input) {
  const HeatPumpRawMeasurements* pumps[]{&input.hp1, &input.hp2};
  const PhysicalUnit units[]{PhysicalUnit::HP1, PhysicalUnit::HP2};
  for (size_t index = 0; index < 2; ++index) {
    const auto& hp = *pumps[index];
    if (!hp.present) continue;
    if (boot_receipt_hard_failure(hp.mode, input.monotonic_ms, units[index]) ||
        boot_receipt_hard_failure(hp.compressor_active, input.monotonic_ms, units[index]) ||
        boot_receipt_hard_failure(hp.defrost_active, input.monotonic_ms, units[index]) ||
        boot_receipt_hard_failure(hp.valve_transition_active, input.monotonic_ms, units[index]) ||
        boot_receipt_hard_failure(hp.oil_return_active, input.monotonic_ms, units[index]))
      return true;
  }
  return boot_receipt_hard_failure(input.boiler_heat, input.monotonic_ms, PhysicalUnit::SYSTEM,
                                   input.boiler_heat.value == BoilerHeatState::NO_HEAT) ||
         (live_measurement_fresh(input.boiler_heat, input.monotonic_ms) &&
          input.boiler_heat.value == BoilerHeatState::UNKNOWN);
}

inline bool boot_scalar_receipts_invalid(const LearningSourceInput& input, const QualityConfig& quality,
                                         bool system_measurement = false) {
  const auto invalid = [&](const PhysicalMeasurement<float>& value, float low, float high, PhysicalUnit unit,
                           bool require_unit) {
    return (!value.valid && value.received_monotonic_ms != 0U &&
            value.provenance == MeasurementProvenance::SELECTED_VALUE) ||
           source_detail::validate_available_value(value, low, high) != SnapshotSourceStatus::OK ||
           boot_receipt_hard_failure(value, input.monotonic_ms, unit, false, require_unit);
  };
  if (!valid_quality_config(quality) ||
      invalid(input.room_c, quality.room_min_c, quality.room_max_c, PhysicalUnit::SYSTEM, false) ||
      invalid(input.setpoint_c, quality.setpoint_min_c, quality.setpoint_max_c, PhysicalUnit::SYSTEM, false) ||
      invalid(input.outside_c, quality.outside_min_c, quality.outside_max_c, PhysicalUnit::SYSTEM, false) ||
      invalid(system_measurement ? input.circuit_flow_lph : input.flow_lph, 0.0f, kPassiveMaximumFlowLph,
              PhysicalUnit::SYSTEM, false))
    return true;
  if (system_measurement)
    return invalid(input.hp1.water_in_c, quality.water_min_c, quality.water_max_c, PhysicalUnit::HP1, true) ||
           invalid(input.system_supply_c, quality.water_min_c, quality.water_max_c, PhysicalUnit::SYSTEM, true);
  const HeatPumpRawMeasurements* pumps[]{&input.hp1, &input.hp2};
  const PhysicalUnit units[]{PhysicalUnit::HP1, PhysicalUnit::HP2};
  for (size_t index = 0; index < 2; ++index) {
    if (!pumps[index]->present) continue;
    if (invalid(pumps[index]->water_in_c, quality.water_min_c, quality.water_max_c, units[index], true) ||
        invalid(pumps[index]->water_out_c, quality.water_min_c, quality.water_max_c, units[index], true))
      return true;
  }
  const auto calorimetry = evaluate_calorimetry(input, quality);
  // Before UTC/journal restore there is no pending accumulator in which to
  // retain a rejected peak. Do not silently lose that evidence on later SNTP.
  if (calorimetry.status == SnapshotSourceStatus::HEAT_OUT_OF_RANGE && input.epoch_s == 0U) return true;
  // Startup can lack topology/receipts; only an observed hard calorimetry error
  // is sticky. Missing/stale/skewed samples may still recover normally. A
  // separately verified heat plausibility outlier may wait too; the original
  // one-use ticket, elapsed-time and tick guards still require a valid sample.
  return !calorimetry.valid && calorimetry.status != SnapshotSourceStatus::INVALID_CONFIGURATION &&
         !source_detail::daily_measurement_gap_status(calorimetry.status);
}

// Positive operating or scalar evidence invalidates boot recovery even before SNTP.
// Missing boot receipts alone are not evidence of an unsafe operating phase.
inline const char* daily_restart_interruption_reason(const LearningSourceInput& input, bool boiler_heat_observed,
                                                     const QualityConfig& quality = QualityConfig{}) {
  if (input.system_heat_enabled) {
    const auto system = evaluate_system_calorimetry(input, quality);
    if (input.operation.control_mode_valid && input.operation.control_mode != LearningControlMode::HEATING &&
        input.operation.control_mode != LearningControlMode::HEATING_WITH_BOILER)
      return "control_mode";
    if (input.operation.service_or_ota_valid && input.operation.service_or_ota) return "service_or_ota";
    if (source_detail::reports_actual_cooling(input.hp1, PhysicalUnit::HP1, input.monotonic_ms) ||
        source_detail::reports_actual_cooling(input.hp2, PhysicalUnit::HP2, input.monotonic_ms))
      return "hp_mode";
    if (boot_scalar_receipts_invalid(input, quality, true) ||
        (!system.valid && !source_detail::daily_measurement_gap_status(system.status)))
      return "invalid_measurement";
    return nullptr;
  }
  if (boiler_heat_observed) return "boiler_heat";
  if (boot_operating_receipts_invalid(input)) return "invalid_operating_receipt";
  if (boot_scalar_receipts_invalid(input, quality)) return "invalid_measurement";
  if (input.operation.control_mode_valid && input.operation.control_mode != LearningControlMode::HEATING)
    return "control_mode";
  if (input.operation.service_or_ota_valid && input.operation.service_or_ota) return "service_or_ota";
  const HeatPumpRawMeasurements* pumps[]{&input.hp1, &input.hp2};
  for (const auto* hp : pumps) {
    if (!hp->present || !live_measurement_fresh(hp->mode, input.monotonic_ms)) continue;
    const bool daily_defrost = hp->mode.value == HeatPumpMode::COOLING &&
                               live_measurement_fresh(hp->defrost_active, input.monotonic_ms) &&
                               hp->defrost_active.value;
    if (hp->mode.value != HeatPumpMode::OFF && hp->mode.value != HeatPumpMode::HEATING && !daily_defrost)
      return "hp_mode";
    if (hp->mode.value == HeatPumpMode::OFF && live_measurement_fresh(hp->compressor_active, input.monotonic_ms) &&
        hp->compressor_active.value)
      return "off_compressor_active";
  }
  return nullptr;
}

inline bool known_daily_restart_interruption(const LearningSourceInput& input, bool boiler_heat_observed,
                                             const QualityConfig& quality = QualityConfig{}) {
  return daily_restart_interruption_reason(input, boiler_heat_observed, quality) != nullptr;
}

// Only a pending boot checkpoint may wait for initial operating receipts. Every
// available field is checked, so an early missing HP1 field cannot hide HP2 faults.
// The caller still requires a complete valid snapshot within the original deadline.
inline bool daily_boot_sources_pending(const LearningSourceInput& input, const SnapshotBuildResult& batch,
                                       const QualityConfig& quality = QualityConfig{}) {
  if (!valid_quality_config(quality) || !source_detail::daily_measurement_gap_status(batch.status) ||
      known_daily_restart_interruption(input,
                                       live_measurement_fresh(input.boiler_heat, input.monotonic_ms) &&
                                           input.boiler_heat.value == BoilerHeatState::HEAT_ACTIVE,
                                       quality))
    return false;
  source_detail::MeasurementMeta metadata[kMaxSourceMeasurements];
  size_t count = 0;
  const auto scalar = [&](const PhysicalMeasurement<float>& value, float low, float high, PhysicalUnit unit,
                          bool require_unit) {
    if (!value.valid) return true;
    if (source_detail::validate_available_value(value, low, high) != SnapshotSourceStatus::OK ||
        boot_receipt_hard_failure(value, input.monotonic_ms, unit, false, require_unit))
      return false;
    const auto status = source_detail::append_measurement(value, input.monotonic_ms, metadata, count);
    return status == SnapshotSourceStatus::OK || status == SnapshotSourceStatus::SOURCE_STALE;
  };
  if (!scalar(input.room_c, quality.room_min_c, quality.room_max_c, PhysicalUnit::SYSTEM, false) ||
      !scalar(input.setpoint_c, quality.setpoint_min_c, quality.setpoint_max_c, PhysicalUnit::SYSTEM, false) ||
      !scalar(input.outside_c, quality.outside_min_c, quality.outside_max_c, PhysicalUnit::SYSTEM, false))
    return false;
  if (input.system_heat_enabled) {
    return scalar(input.circuit_flow_lph, 0.0f, kPassiveMaximumFlowLph, PhysicalUnit::SYSTEM, false) &&
           scalar(input.hp1.water_in_c, quality.water_min_c, quality.water_max_c, PhysicalUnit::HP1, true) &&
           scalar(input.system_supply_c, quality.water_min_c, quality.water_max_c, PhysicalUnit::SYSTEM, true);
  }
  if (!scalar(input.flow_lph, 0.0f, kPassiveMaximumFlowLph, PhysicalUnit::SYSTEM, false)) return false;
  const PhysicalMeasurement<float>* water[]{&input.hp1.water_in_c, &input.hp1.water_out_c, &input.hp2.water_in_c,
                                            &input.hp2.water_out_c};
  const size_t water_count = input.topology == HydronicTopology::DUO_SERIES ? 4 : 2;
  for (size_t index = 0; index < water_count; ++index) {
    const auto& value = *water[index];
    if (!scalar(value, quality.water_min_c, quality.water_max_c, index < 2 ? PhysicalUnit::HP1 : PhysicalUnit::HP2,
                true))
      return false;
  }
  const auto calorimetry = evaluate_calorimetry(input, quality);
  if (!calorimetry.valid && !source_detail::daily_measurement_gap_status(calorimetry.status)) return false;
  const auto skew = source_detail::validate_skew(metadata, count);
  return skew == SnapshotSourceStatus::OK || skew == SnapshotSourceStatus::TIME_SKEW;
}

template <typename T>
inline PhysicalMeasurement<T> receipt_measurement(const oq_sources::RawFloatReceipt& receipt, T value,
                                                  SourceIdentity identity, uint32_t generation,
                                                  MeasurementTimingContract timing, bool value_valid = true) {
  PhysicalMeasurement<T> result;
  result.value = value;
  result.valid = receipt.received && receipt.valid && isfinite(receipt.value) && value_valid;
  result.source = identity;
  result.source_generation = generation;
  result.received_monotonic_ms = receipt.received_ms;
  result.timing = timing;
  result.provenance = MeasurementProvenance::PHYSICAL_RECEIPT;
  return result;
}

inline bool valid_register_word(float value) {
  return isfinite(value) && value >= 0.0f && value <= 65535.0f && floorf(value) == value;
}

inline HeatPumpMode decode_learning_hp_mode(float value) {
  if (value == 0.0f) return HeatPumpMode::OFF;
  if (value == 2.0f) return HeatPumpMode::HEATING;
  if (value == 1.0f || value == 3.0f) return HeatPumpMode::COOLING;
  return HeatPumpMode::UNKNOWN;
}

inline HeatPumpRawMeasurements learning_hp_measurements(const oq_sources::HeatPumpReceipts& raw, PhysicalUnit unit,
                                                        float inlet_offset_c, float outlet_offset_c,
                                                        uint32_t calibration_generation) {
  HeatPumpRawMeasurements hp;
  hp.present = true;
  const auto source = [unit](uint32_t address) {
    return SourceIdentity{PhysicalSourceKind::MODBUS_REGISTER, address, unit};
  };
  hp.water_in_c = receipt_measurement(raw.water_in, raw.water_in.value + inlet_offset_c, source(2133),
                                      calibration_generation, kHpLearningTiming, isfinite(inlet_offset_c));
  hp.water_out_c = receipt_measurement(raw.water_out, raw.water_out.value + outlet_offset_c, source(2134),
                                       calibration_generation, kHpLearningTiming, isfinite(outlet_offset_c));
  hp.mode = receipt_measurement(raw.working_mode, decode_learning_hp_mode(raw.working_mode.value), source(2099), 1,
                                kHpLearningTiming, valid_register_word(raw.working_mode.value));
  hp.compressor_active = receipt_measurement(
      raw.compressor_frequency, raw.compressor_frequency.value > 0.0f, source(2103), 1, kHpLearningTiming,
      raw.compressor_frequency.value >= 0.0f && raw.compressor_frequency.value <= 120.0f);
  hp.defrost_active = receipt_measurement(raw.defrost, raw.defrost.value != 0.0f, source(2118), 1, kHpLearningTiming,
                                          raw.defrost.value == 0.0f || raw.defrost.value == 1.0f);
  const bool relay_valid = valid_register_word(raw.status_2108.value);
  const bool protection_valid = valid_register_word(raw.status_2119.value);
  hp.valve_transition_active = receipt_measurement(
      raw.status_2108, relay_valid && (static_cast<uint16_t>(raw.status_2108.value) & 0x0040U) != 0U, source(2108), 1,
      kHpLearningTiming, relay_valid);
  hp.oil_return_active = receipt_measurement(
      raw.status_2119, protection_valid && (static_cast<uint16_t>(raw.status_2119.value) & 0x0008U) != 0U, source(2119),
      1, kHpLearningTiming, protection_valid);
  return hp;
}

inline bool learning_hp_protection_clear(const oq_sources::HeatPumpReceipts& raw, uint64_t now_ms) {
  return raw.status_2119.fresh(now_ms, kHpLearningTiming.max_age_ms) && raw.status_2119.value == 0.0f;
}

inline bool learning_strategy_output_current(bool output_valid, uint8_t output_source_code, uint8_t active_source_code,
                                             uint32_t now_ms, uint32_t updated_ms, uint32_t max_age_ms = 15000U) {
  return output_valid && (active_source_code == 2U || active_source_code == 3U) &&
         output_source_code == active_source_code && updated_ms != 0U &&
         static_cast<uint32_t>(now_ms - updated_ms) <= max_age_ms;
}

struct DiagnosticCaptureGate {
  bool continuity_valid = false;
};

struct DiagnosticCaptureDecision {
  bool capture = false;
  bool use_previous = false;
};

inline DiagnosticCaptureDecision diagnostic_capture_decision(DiagnosticCaptureGate& gate, bool opted_in) {
  if (!opted_in) {
    gate.continuity_valid = false;
    return {};
  }
  const DiagnosticCaptureDecision decision{true, gate.continuity_valid};
  gate.continuity_valid = true;
  return decision;
}

inline void pause_diagnostic_capture(DiagnosticCaptureGate& gate) { gate.continuity_valid = false; }

inline void reset_diagnostic_capture(DiagnosticCaptureGate& gate) { gate = {}; }

inline uint32_t diagnostic_coverage_seconds(uint32_t previous_epoch_s, uint32_t epoch_s, bool previous_heat_valid,
                                            bool heat_valid, uint32_t previous_context_revision,
                                            uint32_t context_revision, uint32_t max_interval_ms) {
  if (previous_epoch_s == 0U || epoch_s <= previous_epoch_s || !previous_heat_valid || !heat_valid ||
      previous_context_revision == 0U || previous_context_revision != context_revision || max_interval_ms == 0U)
    return 0U;
  const uint32_t elapsed_s = epoch_s - previous_epoch_s;
  const uint32_t max_interval_s = max_interval_ms / 1000U + (max_interval_ms % 1000U != 0U ? 1U : 0U);
  return elapsed_s <= max_interval_s ? elapsed_s : 0U;
}

namespace live_detail {

inline MeasurementTimingContract selected_timing(oq_sources::LearningSourceRoute route) {
  using oq_sources::LearningSourceRoute;
  switch (route) {
    case LearningSourceRoute::OPENTHERM_ROOM:
    case LearningSourceRoute::OPENTHERM_SETPOINT:
    case LearningSourceRoute::CIC_ROOM:
    case LearningSourceRoute::CIC_SETPOINT:
    case LearningSourceRoute::HA_ROOM:
    case LearningSourceRoute::HA_SETPOINT:
    case LearningSourceRoute::API_ROOM:
    case LearningSourceRoute::API_SETPOINT:
    case LearningSourceRoute::MQTT_ROOM:
    case LearningSourceRoute::MQTT_SETPOINT:
      return kRoomLearningTiming;
    default:
      return kHpLearningTiming;
  }
}

}  // namespace live_detail

// Control has already selected and validated one value per signal. Learning
// uses that value directly, regardless of the selected route.
inline PhysicalMeasurement<float> resolved_learning_measurement(const oq_sources::ResolvedLearningSource& source,
                                                                uint64_t now_ms) {
  PhysicalMeasurement<float> result;
  result.value = source.value;
  result.valid = source.valid && !source.invalid_received && isfinite(source.value) &&
                 source.route != oq_sources::LearningSourceRoute::NONE && source.configuration_generation != 0U &&
                 now_ms != 0U;
  result.source = {PhysicalSourceKind::CONTROL_CONTRACT, static_cast<uint32_t>(source.route), PhysicalUnit::SYSTEM};
  result.source_generation = source.configuration_generation;
  // Selected-value contracts have no physical timestamp. Do not invent receipt
  // evidence for a source that is merely absent during startup.
  result.received_monotonic_ms = source.valid || source.invalid_received ? now_ms : 0U;
  result.timing = live_detail::selected_timing(source.route);
  result.provenance = MeasurementProvenance::SELECTED_VALUE;
  return result;
}

// Idle, pump runout, heating and frost circulation are ordinary measurement
// phases. The mode alone does not prove that the boiler is off.
inline bool learning_control_mode_allows_measurement(int control_mode) {
  return control_mode == 0 || control_mode == 1 || control_mode == 2 || control_mode == 98;
}

inline LearningControlMode learning_control_mode(int heat_mode, int control_mode) {
  if (heat_mode != 0) return LearningControlMode::OTHER;
  if (learning_control_mode_allows_measurement(control_mode)) return LearningControlMode::HEATING;
  if (control_mode == 3 || control_mode == 4) return LearningControlMode::HEATING_WITH_BOILER;
  return LearningControlMode::OTHER;
}

// CM0/CM1 pauses, CM2 heating and CM98 frost circulation exclude boiler demand. Require the current NONE
// command and withdrawn outputs as well: a mode label or R1-off alone is not
// enough during startup, a mode transition or a paused/stale dispatcher.
// This is controller evidence, not a physical heat measurement or a statement
// about solar, internal or independently controlled heat gains.
inline PhysicalMeasurement<BoilerHeatState> learning_no_boiler_heat_contract(
    bool runtime_available, int control_mode, const oq_boiler::BoilerCommand& command, bool output_active,
    bool relay_active, uint64_t now_ms, bool applied_ot_command_active, SnapshotSourceStatus* status = nullptr) {
  PhysicalMeasurement<BoilerHeatState> result;
  result.value = BoilerHeatState::NO_HEAT;
  const auto reason = !runtime_available ? SnapshotSourceStatus::BOILER_UNAVAILABLE
                      : !learning_control_mode_allows_measurement(control_mode)
                          ? SnapshotSourceStatus::CONTROL_MODE_BLOCKED
                      : now_ms == 0U || !oq_boiler::command_is_fresh(command, static_cast<uint32_t>(now_ms), 15000U)
                          ? SnapshotSourceStatus::BOILER_COMMAND_STALE
                      : command.source != oq_boiler::COMMAND_SOURCE_NONE || command.demand_present ||
                              command.heat_request || output_active || relay_active || applied_ot_command_active
                          ? SnapshotSourceStatus::BOILER_COMMAND_ACTIVE
                          : SnapshotSourceStatus::OK;
  result.valid = reason == SnapshotSourceStatus::OK;
  if (status != nullptr) *status = reason;
  result.source = {PhysicalSourceKind::CONTROL_CONTRACT, 2U, PhysicalUnit::SYSTEM};
  result.source_generation = 1U;
  result.received_monotonic_ms = now_ms;
  result.timing = kHpLearningTiming;
  result.provenance = MeasurementProvenance::CONTROL_CONTRACT;
  return result;
}

// A physical OpenTherm Status READ_ACK distinguishes CV heat from DHW-only flame
// only while its owning transport is active. R1 relay commands never enter here.
inline PhysicalMeasurement<BoilerHeatState> learning_boiler_status(float payload, uint64_t received_ms, bool valid,
                                                                   bool transport_active) {
  oq_sources::RawFloatReceipt receipt;
  const bool payload_valid = valid && transport_active && valid_register_word(payload);
  receipt.observe(payload, received_ms, payload_valid);
  const uint16_t status = payload_valid ? static_cast<uint16_t>(payload) : 0U;
  // A flame with no confirmed DHW-only destination remains ambiguous. Never
  // let DHW mask simultaneous CH/CH2 activity or a contradictory cooling state.
  const bool heating = oq_otb::status_may_deliver_cv_heat(status);
  return receipt_measurement(receipt, heating ? BoilerHeatState::HEAT_ACTIVE : BoilerHeatState::NO_HEAT,
                             {PhysicalSourceKind::OPENTHERM_FRAME, 0x10000U, PhysicalUnit::SYSTEM}, 1,
                             {oq_otb::kBoilerStatusFreshMs, 30000});
}

// Heating and its idle/pump phases have no boiler demand. OpenTherm is an optional
// contradiction check, not a required source. Keep the contract identity stable
// when telemetry disappears or activity changes; invalidate only the sample.
inline PhysicalMeasurement<BoilerHeatState> learning_boiler_heat(
    bool opentherm_selected, const PhysicalMeasurement<BoilerHeatState>& contract,
    const PhysicalMeasurement<BoilerHeatState>& telemetry) {
  auto result = contract;
  if (opentherm_selected && live_measurement_fresh(telemetry, contract.received_monotonic_ms) &&
      telemetry.value == BoilerHeatState::HEAT_ACTIVE)
    result.valid = false;
  return result;
}

inline bool learning_boiler_off_since_boot(uint32_t output_last_change_ms, bool heat_observed, bool& boot_heat_seen) {
  boot_heat_seen = boot_heat_seen || heat_observed;
  return output_last_change_ms == 0 && !boot_heat_seen;
}

inline bool learning_boiler_off_between_ticks(uint64_t previous_ms, uint64_t now_ms, bool previous_off,
                                              bool current_off, uint32_t output_last_change_ms,
                                              uint32_t rearm_after_command_ms) {
  if (!previous_off || !current_off || previous_ms == 0 || now_ms <= previous_ms || now_ms - previous_ms > 15000U)
    return false;
  const auto before_interval = [previous_ms, now_ms](uint32_t edge_ms) {
    return (edge_ms == 0 && now_ms <= UINT32_MAX) || static_cast<uint32_t>(now_ms - edge_ms) > now_ms - previous_ms;
  };
  return before_interval(output_last_change_ms) && before_interval(rearm_after_command_ms);
}

inline const QualityConfig& daily_checkpoint_heat_quality(const QualityConfig& hp_quality,
                                                          const QualityConfig& daily_quality,
                                                          const LearningSourceInput& input, bool boiler_output_active,
                                                          uint64_t now_ms) {
  return !boiler_output_active && live_measurement_fresh(input.boiler_heat, now_ms) &&
                 input.boiler_heat.value == BoilerHeatState::NO_HEAT
             ? hp_quality
             : daily_quality;
}

inline QualityConfig daily_restart_heat_quality(const QualityConfig& hp_quality, const QualityConfig& daily_quality,
                                                const LearningSourceInput& input, bool verified_ticket) {
  auto quality = daily_heat_quality(daily_quality, input.system_heat_enabled);
  if (verified_ticket && input.system_heat_enabled && input.boiler_never_started_since_boot &&
      input.monotonic_ms <= kDailyMaximumRestartGapMs &&
      live_measurement_fresh(input.boiler_heat, input.monotonic_ms) &&
      input.boiler_heat.value == BoilerHeatState::NO_HEAT) {
    // Practical short-restart estimate: assume no unobserved boiler contribution.
    // Retained gap floors/peaks still apply; this is not a guaranteed physical maximum.
    quality.max_daily_missing_heat_w = configured_daily_missing_heat_bound_w(hp_quality);
  }
  return quality;
}

}  // namespace oq_power_house::learning

#endif  // OQ_PH_LEARNING_CORE_AVAILABLE
