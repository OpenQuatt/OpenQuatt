#pragma once

#include "oq_hp_operation.h"

#include <math.h>
#include <stdint.h>
#include <array>
#include <string>

#ifdef USE_OPENQUATT_BLE
#include "esphome/components/openquatt_ble/openquatt_ble.h"
#endif
#include "oq_api_ingress_runtime.h"
#include "oq_flow_control_logic.h"
#include "oq_flow_pump_logic.h"
#include "oq_heating_supply_target_logic.h"
#include "oq_input_source_logic.h"
#include "oq_schedule_runtime.h"
#include "../sources/oq_resolved_control_input.h"
#include "../sources/oq_resolved_learning_source.h"
#include "../sources/oq_source_receipt_runtime.h"
#include "oq_supply_calibration_logic.h"
#include "oq_supply_hold_logic.h"

namespace oq_sensor_source {

class Runtime {
 public:
  float room_control_temperature() const {
#ifdef USE_OPENQUATT_BLE
    if (id(room_temp_source).has_state() && id(room_temp_source).current_option() == "BLE") {
      const float live = esphome::openquatt_ble::room_temperature(static_cast<uint32_t>(millis()));
      if (resolved_room_.route != oq_sources::LearningSourceRoute::BLE_ROOM || !isfinite(live) ||
          resolved_room_.configuration.endpoint_generation != esphome::openquatt_ble::room_generation())
        return NAN;
    } else if (resolved_room_.route == oq_sources::LearningSourceRoute::BLE_ROOM) {
      return NAN;
    }
#endif
    return id(room_temp_selected).has_state() ? id(room_temp_selected).state : NAN;
  }
#ifdef USE_OPENQUATT_BLE
  oq_input_source::BleRoomDemand ble_room_demand() const {
    if (resolved_room_.route != oq_sources::LearningSourceRoute::BLE_ROOM &&
        (!id(room_temp_source).has_state() || id(room_temp_source).current_option() != "BLE"))
      return {};
    return {isfinite(room_control_temperature()) ? resolved_room_.configuration_generation : 0U, true};
  }
#endif
  oq_sources::ResolvedLearningSource resolved_room_temperature() const {
#ifdef USE_OPENQUATT_BLE
    if (resolved_room_.route == oq_sources::LearningSourceRoute::BLE_ROOM && !isfinite(room_control_temperature()))
      return {};
#endif
    return this->resolved_room_;
  }
  oq_sources::ResolvedLearningSource resolved_room_setpoint() const { return this->resolved_setpoint_; }
  oq_sources::ResolvedLearningSource resolved_outside_temperature() const { return this->resolved_outside_; }
  oq_sources::ResolvedLearningSource resolved_flow_rate() const { return this->resolved_flow_; }

  oq_flow_control::PostflowSample postflow_sample(uint64_t now) const {
    using Route = oq_input_source::FlowRoute;
    const auto selected = flow_selection();
    oq_flow_control::PostflowSample result{};
    result.invalid = selected.invalid_received;
    if (selected.route == Route::NONE || selected.route == Route::PUMPS_STOPPED) return result;
    result.route = static_cast<uint8_t>(selected.route);
    const auto inspect = [&](const oq_sources::HeatPumpReceipts& hp, bool online, uint8_t bit) {
      if (!online || !hp.status_2108.fresh(now, 15000U)) return false;
      if (!(static_cast<uint16_t>(hp.status_2108.value) & 0x0800U)) return true;
      result.pumps |= bit;
      const int pwm = hp.pump_pwm.fresh(now, 45000U) && hp.pump_pwm.value >= oq_flow_control::kMinimumIpwm &&
                              hp.pump_pwm.value <= oq_flow_control::kMaximumIpwm
                          ? static_cast<int>(hp.pump_pwm.value)
                          : 0;
      if (result.pumps == bit)
        result.confirmed_pwm = pwm;
      else if (pwm != result.confirmed_pwm) {
        result.faster_pwm =
            pwm && result.confirmed_pwm ? std::min(pwm, result.confirmed_pwm) : std::max(pwm, result.confirmed_pwm);
        result.confirmed_pwm = 0;
      }
      return true;
    };
    if (!inspect(oq_sources::hp1, id(hp1_is_online), 1U)) return {};
#if OQ_TOPOLOGY_DUO
    if (!inspect(oq_sources::hp2, id(hp2_is_online), 2U)) return {};
#endif
    if (selected.route == Route::AGGREGATE) {
      auto primary = primary_local_flow_receipt_();
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
      if (!id(hp_generation).has_state()) return {};
      if (id(hp_generation).current_option() == "V1") result.route = oq_input_source::V1_AGGREGATE_ROUTE;
#endif
#if OQ_TOPOLOGY_DUO
      const auto& secondary = oq_sources::hp2.flow;
      if (primary.fresh(now, 15000U) && secondary.fresh(now, 15000U)) {
        // Both devices measure the same series circuit. The lower reading
        // supplies the conservative circulation evidence for pump relaxation.
        result.newest_ms = std::max(primary.received_ms, secondary.received_ms);
        result.flow.observe(fminf(primary.value, secondary.value), std::min(primary.received_ms, secondary.received_ms),
                            true);
      } else if (primary.received || secondary.received) {
        result.invalid = true;
      }
#else
      result.flow = primary;
#endif
    } else {
      result.flow = selected_flow_receipt_(selected.route);
    }
    if (!result.newest_ms) result.newest_ms = result.flow.received_ms;
    if (!result.flow.fresh(now, 15000U)) result.flow.valid = false;
    return result;
  }

  // Check the physical producers of the selected route. A display refresh is not a new sample.
  float verified_flow_lph(uint64_t now, uint32_t max_age, float mismatch_threshold_lph) const {
    using Route = oq_input_source::FlowRoute;
    const auto selected = flow_selection();
    if (!selected.valid) return NAN;
    if (selected.route != Route::AGGREGATE)
      return oq_flow_control::fresh_flow_lph(selected_flow_receipt_(selected.route), now, max_age);

    // Recompute from the same receipts that establish freshness. The template can lag a poll.
    const float primary = oq_flow_control::fresh_flow_lph(primary_local_flow_receipt_(), now, max_age);
#if OQ_TOPOLOGY_DUO
    const float secondary = oq_flow_control::fresh_flow_lph(oq_sources::hp2.flow, now, max_age);
    if (!isfinite(primary) || !isfinite(secondary)) return NAN;
    return oq_flow_control::select_local_flow(true, primary, secondary, mismatch_threshold_lph);
#else
    (void)mismatch_threshold_lph;
    return primary;
#endif
  }

  bool selected_meter_fresh(uint64_t now) const {
    const auto selected = flow_selection();
    const auto receipt = selected_flow_receipt_(selected.route);
    return selected.valid && resolved_flow_.valid && flow_route(selected.route) == resolved_flow_.route &&
           oq_sources::same_configuration(resolved_flow_.configuration, flow_configuration_key()) &&
           oq_flow_control::meter_sample_fresh(resolved_flow_.receipt, receipt, now);
  }

  float circulation_flow_lph(uint64_t now_ms, float mismatch_threshold_lph) const {
    const auto selected = flow_selection();
    constexpr uint64_t max_age_ms = 30000;
    // Calculate the aggregate from current producers. An offline ODU's
    // cached entity state can otherwise make a valid peer flow unusable.
    if (selected.route == oq_input_source::FlowRoute::AGGREGATE) {
      const float primary = oq_flow_control::fresh_flow_lph(primary_local_flow_receipt_(), now_ms, max_age_ms);
#if OQ_TOPOLOGY_DUO
      const float secondary = oq_flow_control::fresh_flow_lph(oq_sources::hp2.flow, now_ms, max_age_ms);
#else
      const float secondary = NAN;
#endif
      return oq_flow_control::select_local_flow(OQ_TOPOLOGY_DUO, primary, secondary, mismatch_threshold_lph);
    }
    if (!selected.valid) return NAN;
    return oq_flow_control::fresh_flow_lph(selected_flow_receipt_(selected.route), now_ms, max_age_ms);
  }

#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
  // Use the selected source and its calibration with the producer's own
  // timestamp. The producer and the display sensor publish independently.
  // Neither an outdoor-unit fallback nor a held value measures after the boiler.
  oq_sources::RawFloatReceipt system_supply_receipt(float* applied_offset_c = nullptr) const {
    float offset_c = 0.0f;
    auto receipt = system_supply_raw_receipt(offset_c);
    if (applied_offset_c) *applied_offset_c = offset_c;
    if (receipt.valid) receipt.value += offset_c;
    return receipt;
  }

  oq_sources::RawFloatReceipt system_supply_raw_receipt(float& offset_c, bool require_selected = true) const {
    offset_c = 0.0f;
    if (!id(oq_water_supply_temp_current_source_ready)) return {};
    const bool available = !id(oq_water_supply_temp_selected_hold_active) &&
                           !id(oq_water_supply_temp_fallback_runtime_active) &&
                           id(water_supply_temp_selected).has_state();
    const auto source = current_calibration_source();
    const auto record = calibration_record(source.code);
    if (oq_supply_calibration::record_matches(record, source)) offset_c = record.offset_c;
    if (require_selected && !available) return {};
    oq_sources::RawFloatReceipt receipt;
    switch (source.code) {
      case oq_supply_calibration::SOURCE_LOCAL_PT1000:
        receipt = oq_sources::local_supply_pt1000;
        break;
      case oq_supply_calibration::SOURCE_LOCAL_DS18B20:
        receipt = oq_sources::local_supply_ds18b20;
        break;
      case oq_supply_calibration::SOURCE_HA_INPUT:
        if (ha_valid(id(water_supply_temp_valid_ha), id(water_supply_temp_ha))) receipt = oq_sources::ha_water_supply;
        break;
      default:
        break;
    }
    return receipt.valid ? receipt : oq_sources::RawFloatReceipt{};
  }

#ifdef USE_OPENQUATT_MEASUREMENT_ARCHIVE
  oq_sources::RawFloatReceipt archive_supply_receipt(float& offset_c) const {
    auto receipt = system_supply_raw_receipt(offset_c, false);
    if (receipt.valid) receipt.value += offset_c;
    return receipt;
  }

  oq_sources::RawFloatReceipt archive_flow_receipt([[maybe_unused]] uint64_t now_ms,
                                                   [[maybe_unused]] uint32_t max_age_ms,
                                                   [[maybe_unused]] oq_sources::ReceiptTimeWindow water_window,
                                                   [[maybe_unused]] float max_flow_lph,
                                                   [[maybe_unused]] float mismatch_threshold_lph,
                                                   oq_sources::LearningSourceRoute& route) const {
    using Route = oq_sources::LearningSourceRoute;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    const auto mode = controller_flow_mode_();
    const bool configured_v1 = id(hp_generation).has_state() && id(hp_generation).current_option() == "V1";
    if (mode == oq_input_source::ControllerFlowMode::LOCAL ||
        (!OQ_TOPOLOGY_DUO && mode == oq_input_source::ControllerFlowMode::AUTO && configured_v1)) {
      route = Route::CONTROLLER_FLOW;
      return oq_sources::current_controller_filtered_flow();
    }
#endif
    route = Route::FLOW_AGGREGATE;
#if OQ_TOPOLOGY_DUO
    const auto outdoor_mode = outdoor_flow_mode_();
    // Store the configured priority so manual changes split archive blocks.
    // Temporary fallback within that priority uses the same series circuit.
    if (outdoor_mode == oq_input_source::OutdoorFlowMode::HP1) {
      route = Route::HP1_FLOW;
      if (oq_flow_control::archive_flow_usable(oq_sources::hp1.flow, now_ms, max_age_ms, water_window, max_flow_lph))
        return oq_sources::hp1.flow;
    } else if (outdoor_mode == oq_input_source::OutdoorFlowMode::HP2) {
      route = Route::HP2_FLOW;
    }
    return oq_flow_control::archive_circuit_flow(primary_local_flow_receipt_(), oq_sources::hp2.flow, now_ms,
                                                 max_age_ms, water_window, max_flow_lph, mismatch_threshold_lph,
                                                 outdoor_mode);
#else
    return primary_local_flow_receipt_();
#endif
  }
#endif

  oq_sources::RawFloatReceipt system_flow_receipt(uint64_t now_ms, uint32_t max_age_ms,
                                                  bool& controller_zero_observed) const {
    controller_zero_observed = false;
    if (!resolved_flow_.valid ||
        !oq_sources::same_configuration(resolved_flow_.configuration, flow_configuration_key()))
      return {};
    const auto selected = flow_selection();
    if (flow_route(selected.route) != resolved_flow_.route) return {};
    // Choose the normal flow route, but read the value and time together
    // from the producer instead of re-timestamping the selected display cache.
    auto receipt = selected_flow_receipt_(selected.route);
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (selected.route == oq_input_source::FlowRoute::CONTROLLER) {
      // The pulse meter publishes zero once after the pulses stop. Keep that
      // evidence separate from a fresh physical receipt for calorimetry.
      controller_zero_observed = selected.valid && selected.value == 0.0f && receipt.valid && receipt.value == 0.0f &&
                                 receipt.received_ms != 0U && receipt.received_ms <= now_ms;
    } else if (selected.route == oq_input_source::FlowRoute::PUMPS_STOPPED &&
               oq_sources::controller_flow.value > 0.0f) {
      // With idle ODU pumps, only fresh pulses prove boiler circulation.
      // A quiet or unconnected input cannot certify zero circuit flow.
      receipt = oq_sources::current_controller_filtered_flow();
    }
#endif
    return receipt.fresh(now_ms, max_age_ms) ? receipt : oq_sources::RawFloatReceipt{};
  }
#endif

  // One coherent selected snapshot, with live producer currentness. Transport
  // details stay here; consumers must not inspect receipts or entity caches.
  oq_sources::RoomControlSnapshot room_control_snapshot(bool ot_room_fresh, bool ot_setpoint_fresh,
                                                        uint32_t ha_stale_s) const {
    return {this->room_control_input_(false, ot_room_fresh, ha_stale_s),
            this->room_control_input_(true, ot_setpoint_fresh, ha_stale_s)};
  }

  // Read the configured producers before using a cached start command. A
  // newer input can arrive between publications of the selected sensors.
  std::array<oq_input_source::NumericSample, 2> current_room_inputs(uint32_t now_ms, bool ot_room_fresh,
                                                                    bool ot_setpoint_fresh, uint32_t ha_stale_s,
                                                                    uint32_t api_room_stale_s,
                                                                    uint32_t api_setpoint_stale_s) const {
    if (!id(room_temp_source).has_state() || !id(room_setpoint_source).has_state()) return {};
    const auto room_source = parse_source(id(room_temp_source).current_option());
    const auto setpoint_source = parse_source(id(room_setpoint_source).current_option());
    auto room = oq_input_source::sample_for(room_source, room_sources(ot_room_fresh, false));
    if (room_source == oq_input_source::Source::HA)
      room.valid = room.valid && ha_live_valid(id(room_temp_valid_ha), id(thermostat_room_temp_ha), now_ms, ha_stale_s);
    auto setpoint = oq_input_source::sample_for(setpoint_source, room_sources(ot_setpoint_fresh, true));
    const auto& api = oq_api_ingress::runtime();
    if (room_source == oq_input_source::Source::API)
      room.valid = room.valid && api.fresh(oq_api_ingress::Slot::ROOM_TEMPERATURE, now_ms, api_room_stale_s);
    if (setpoint_source == oq_input_source::Source::API)
      setpoint.valid = setpoint.valid && api.fresh(oq_api_ingress::Slot::ROOM_SETPOINT, now_ms, api_setpoint_stale_s);
    if (room_source == oq_input_source::Source::MQTT)
      room.valid = room.valid && id(oq_mqtt_config).room_input_fresh_for_start(false, now_ms);
    if (setpoint_source == oq_input_source::Source::MQTT)
      setpoint.valid = setpoint.valid && id(oq_mqtt_config).room_input_fresh_for_start(true, now_ms);
    if (room_source == oq_input_source::Source::OPENTHERM) {
      const auto receipt = id(oq_ot_slave_hub).master_room_temperature_receipt();
      room = oq_input_source::numeric_sample(ot_room_fresh && receipt.valid, receipt.received, receipt.value);
    }
    if (setpoint_source == oq_input_source::Source::OPENTHERM) {
      const auto receipt = id(oq_ot_slave_hub).master_room_setpoint_receipt();
      setpoint =
          oq_input_source::room_setpoint_sample(ot_setpoint_fresh && receipt.valid, receipt.received, receipt.value);
    }
    return {room, setpoint};
  }

  // Register this on every source-selector on_value callback. It
  // records even A->B->A changes that occur between periodic sensor updates and
  // invalidates the old selected-source snapshot until control resolves again.
  void source_configuration_changed() {
    this->flow_generation_.observe(flow_configuration_key());
    this->outside_generation_.observe(outside_configuration_key());
    this->room_generation_.observe(room_configuration_key(false));
    this->setpoint_generation_.observe(room_configuration_key(true));
    this->resolved_flow_ = {};
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
    oq_sources::local_flow = {};
#endif
    this->resolved_outside_ = {};
    this->resolved_room_ = {};
    this->resolved_setpoint_ = {};
  }

  void water_source_changed(const std::string& option) {
    if (!id(oq_water_supply_temp_current_source_ready)) return;
    const int32_t current = id(oq_water_supply_temp_current_source_code);
    const bool unchanged = (option == "Local" && (current == oq_supply_calibration::SOURCE_LOCAL_PT1000 ||
                                                  current == oq_supply_calibration::SOURCE_LOCAL_DS18B20)) ||
                           (option == "HA input" && current == oq_supply_calibration::SOURCE_HA_INPUT);
    if (unchanged) return;
    id(oq_water_supply_temp_current_source_ready) = false;
    if (id(oq_hp_water_calibration_active)) id(oq_hp_water_calibration_abort) = true;
    if (option == "Local") id(water_supply_temp_esp).update();
    id(water_supply_temp_selected).update();
  }

  oq_input_source::BinarySample heating_enable() const {
    if (!id(heating_enable_source).has_state()) return {};
    return oq_input_source::select_heating_enable(parse_source(id(heating_enable_source).current_option()),
                                                  heating_enable_sources());
  }

  bool cooling_enable_valid() const {
    if (!id(cooling_enable_source).has_state()) return false;
    return oq_input_source::select_cooling_enable(parse_source(id(cooling_enable_source).current_option()),
                                                  cooling_enable_sources(), false)
        .valid;
  }

  bool cooling_enable_selected() const {
    if (!id(cooling_enable_source).has_state()) return false;
    return oq_input_source::select_cooling_enable(parse_source(id(cooling_enable_source).current_option()),
                                                  cooling_enable_sources(), id(oq_manual_cooling_enable).state)
        .value;
  }

  bool heating_blocked_by_thermostat() const {
    if (!id(heating_enable_source).has_state() ||
        parse_source(id(heating_enable_source).current_option()) == oq_input_source::Source::DISABLED) {
      return false;
    }
    return id(oq_enabled).state && id(oq_strategy_heat_request_active) && !id(heating_enable_selected).state;
  }

  std::string calibration_status() const {
    if (!id(oq_water_supply_temp_current_source_ready)) return "Calibration inactive: source not ready";
    const auto source = current_calibration_source();
    const auto record = calibration_record(source.code);
    if (!oq_supply_calibration::record_present(record)) return "Not calibrated";
    if (!oq_supply_calibration::record_matches(record, source)) {
      return std::string("Recalibration required: ") +
             oq_supply_calibration::source_label(static_cast<int32_t>(source.code));
    }
    return std::string("Calibrated: ") + oq_supply_calibration::source_label(static_cast<int32_t>(source.code));
  }

  std::string heating_effective_source() const {
    if (!id(heating_enable_source).has_state()) return "Unknown";
    const std::string option = id(heating_enable_source).current_option();
    if (parse_source(option) == oq_input_source::Source::DISABLED) return "None";
    return heating_enable().valid ? option : "None";
  }

  std::string configured_room_source() const {
    return id(room_temp_source).has_state() ? std::string(id(room_temp_source).current_option()) : "Unknown";
  }

  std::string configured_setpoint_source() const {
    return id(room_setpoint_source).has_state() ? std::string(id(room_setpoint_source).current_option()) : "Unknown";
  }

  std::string cooling_effective_source() const {
    if (!id(cooling_enable_source).has_state()) return "Unknown";
    const std::string option = id(cooling_enable_source).current_option();
    const auto selected = parse_source(option);
    const bool manual = id(oq_manual_cooling_enable).state;
    const auto sources = cooling_enable_sources();
    std::string automatic = "None";
    if (selected != oq_input_source::Source::DISABLED) {
      const auto value = oq_input_source::binary_for(selected, sources);
      if (value.valid && value.value) automatic = option;
    }
    if (!manual) return automatic;
    return automatic == "None" ? "Manual" : automatic + " + Manual";
  }

  std::string selected_hold_status() const {
    std::string active;
    add_hold(active, id(oq_water_supply_temp_selected_hold_active), "Water supply");
    add_hold(active, id(oq_outside_temp_selected_hold_active), "Outside temp");
    add_hold(active, id(oq_room_temp_selected_hold_active), "Room temp");
    add_hold(active, id(oq_room_setpoint_selected_hold_active), "Room setpoint");
    add_hold(active, id(oq_external_heat_demand_selected_hold_active), "External heat demand");
    add_hold(active, id(oq_heating_supply_target_selected_hold_active), "Heating supply target");
    add_hold(active, id(oq_cooling_dew_point_selected_hold_active), "Cooling dew point");
    return active.empty() ? "None" : active;
  }

  float water_supply(uint32_t now_ms, uint32_t local_hold_ms, uint32_t ha_hold_ms, uint32_t ha_stale_s,
                     uint32_t fallback_stale_ms, const char* ha_entity_id) {
    const std::string option =
        id(water_supply_source).has_state() ? id(water_supply_source).current_option() : std::string();
    const auto source = supply_source(option, ha_entity_id);
    if (selected_supply_hold_.has_value() && !selected_supply_hold_.matches_source(source)) clear_supply_hold();

    bool calibration_required = false;
    if (source.ready) {
      const auto record = calibration_record(source.code);
      calibration_required = oq_supply_calibration::calibration_required(record, source);
      if (calibration_required) clear_supply_hold();
      id(oq_water_supply_temp_current_source_code) = static_cast<int32_t>(source.code);
      id(oq_water_supply_temp_current_source_fingerprint) = source.fingerprint;
      id(oq_water_supply_temp_current_source_ready) = true;
      const float offset = oq_supply_calibration::record_matches(record, source) ? record.offset_c : 0.0f;
      if (!id(water_supply_temp_calibration_offset).has_state() ||
          fabsf(id(water_supply_temp_calibration_offset).state - offset) > 0.0001f) {
        id(water_supply_temp_calibration_offset).publish_state(offset);
      }
    } else {
      id(oq_water_supply_temp_current_source_code) = 0;
      id(oq_water_supply_temp_current_source_fingerprint) = 0;
      id(oq_water_supply_temp_current_source_ready) = false;
    }
    id(oq_water_supply_temp_calibration_required).publish_state(calibration_required);
    id(oq_water_supply_temp_calibration_status).update();

    float selected_c = NAN;
    if (option == "HA input" &&
        ha_live_valid(id(water_supply_temp_valid_ha), id(water_supply_temp_ha), now_ms, ha_stale_s))
      selected_c = id(water_supply_temp_ha).state;
    else if (option == "Local" && id(water_supply_temp_esp).has_state())
      selected_c = id(water_supply_temp_esp).state;

    if (isfinite(selected_c)) {
      const auto record = calibration_record(source.code);
      if (oq_supply_calibration::record_matches(record, source)) selected_c += record.offset_c;
      if (source.ready)
        selected_supply_hold_.remember(selected_c, now_ms, source);
      else
        clear_supply_hold();
      id(oq_water_supply_temp_selected_hold_active) = false;
      id(oq_water_supply_temp_fallback_runtime_active) = false;
      publish_supply_source(local_supply_label(option));
      return selected_c;
    }

    id(oq_water_supply_temp_selected_hold_active) = false;
    const uint32_t hold_ms = oq_supply_hold::timeout_ms(source, local_hold_ms, ha_hold_ms);
    const bool may_hold = selected_supply_hold_.available(source, now_ms, hold_ms);
    if (!may_hold) clear_supply_hold();
    const auto fallback = fallback_supply(now_ms, fallback_stale_ms);
    if (fallback.valid) {
      id(oq_water_supply_temp_fallback_runtime_active) = true;
      publish_supply_source(fallback.label);
      return fallback.value;
    }
    id(oq_water_supply_temp_fallback_runtime_active) = false;
    if (may_hold) {
      id(oq_water_supply_temp_selected_hold_active) = true;
      publish_supply_source(std::string(oq_supply_calibration::source_label(selected_supply_hold_.source_code)) +
                            " (held)");
      return selected_supply_hold_.last_valid_c;
    }
    publish_supply_source("Unavailable");
    return NAN;
  }

  oq_input_source::FlowSelection flow_selection() const {
    if (!id(flow_source).has_state()) return {};
    oq_input_source::FlowInputs input;
    input.selected = parse_source(id(flow_source).current_option());
    input.aggregate = sample(true, id(flow_rate_hp_avg));
    // A template may publish NaN before its physical sources have ever arrived.
    // Keep that absence separate from an actually received invalid value.
    bool primary_flow_invalid = oq_sources::hp1.flow.invalid_value_received();
    bool primary_flow_present = isfinite(id(hp1_flow).state);
    input.q_hardware = OQ_HARDWARE_HEATPUMP_CONTROLLER_Q;
    input.duo = OQ_TOPOLOGY_DUO;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    const bool hp1_uses_controller = id(hp_generation).has_state() && id(hp_generation).current_option() == "V1";
    input.controller_mode = controller_flow_mode_();
    input.hp_generation_v1 = hp1_uses_controller;
    input.controller = sample(true, id(flow_rate_controller));
    input.controller.invalid_received = oq_sources::controller_flow.invalid_value_received();
    if (hp1_uses_controller) {
      primary_flow_invalid = oq_sources::controller_flow.invalid_value_received();
      primary_flow_present = isfinite(id(flow_rate_controller).state);
    }
#endif
    const oq_flow::PumpRelayState hp1{id(hp1_is_online) && id(hp1_pump_relay).has_state(), id(hp1_pump_relay).state};
#if OQ_TOPOLOGY_DUO
    const oq_flow::PumpRelayState hp2{id(hp2_is_online) && id(hp2_pump_relay).has_state(), id(hp2_pump_relay).state};
    input.hp1 = sample(true, id(hp1_flow));
    input.hp2 = sample(true, id(hp2_flow));
    input.hp1.invalid_received = oq_sources::hp1.flow.invalid_value_received();
    input.hp2.invalid_received = oq_sources::hp2.flow.invalid_value_received();
    input.aggregate.invalid_received =
        ((!input.aggregate.valid || primary_flow_present) && primary_flow_invalid) ||
        ((!input.aggregate.valid || isfinite(id(hp2_flow).state)) && oq_sources::hp2.flow.invalid_value_received());
    input.outdoor_mode = outdoor_flow_mode_();
#else
    const oq_flow::PumpRelayState hp2{};
    input.aggregate.invalid_received = primary_flow_invalid;
#endif
    input.all_relevant_pumps_stopped = oq_flow::all_relevant_pumps_stopped(OQ_TOPOLOGY_DUO, hp1, hp2);
    return oq_input_source::select_flow(input);
  }

  float flow() const {
    if (!id(flow_source).has_state()) {
      this->resolved_flow_ = {};
      return NAN;
    }
    const auto selected = flow_selection();
    const auto configuration = flow_configuration_key();
    const uint32_t generation = this->flow_generation_.observe(configuration);
    this->resolved_flow_ = resolve_flow(selected, generation);
    this->resolved_flow_.receipt = selected_flow_receipt_(selected.route);
    this->resolved_flow_.configuration = configuration;
    this->resolved_flow_.configuration_generation = this->flow_generation_.observe_resolution(this->resolved_flow_);
    return selected.valid ? selected.value : NAN;
  }

  std::string flow_route() const {
    if (!id(flow_source).has_state()) return "Unavailable";
    return oq_input_source::flow_route_name(flow_selection().route);
  }

  float outside_safety_temperature() const {
    if (this->outside_safety_uses_baseline_) return this->outside_safety_temperature_;
    return id(outside_temp_selected).has_state() ? id(outside_temp_selected).state : NAN;
  }
  uint8_t outside_effective_source_code() const { return static_cast<uint8_t>(this->outside_effective_source_); }

  float outside(uint32_t now_ms, uint32_t hold_ms, uint32_t ha_stale_s, float open_meteo = NAN) {
    if (!id(outside_temp_source).has_state()) {
      this->resolved_outside_ = {};
      this->outside_safety_uses_baseline_ = false;
      this->outside_effective_source_ = oq_input_source::Source::NONE;
      return NAN;
    }
    oq_input_source::NumericSources sources;
    sources.outdoor = sample(true, id(outside_temp_hp_avg));
#if OQ_TOPOLOGY_DUO
    sources.outdoor.invalid_received =
        oq_sources::local_outside_selection.invalid_received(oq_sources::hp1.outside, oq_sources::hp2.outside);
#else
    sources.outdoor.invalid_received = oq_sources::local_outside_selection.invalid_received(oq_sources::hp1.outside);
#endif
    sources.ha =
        sample(ha_live_valid(id(outside_temp_valid_ha), id(outside_temp_ha), now_ms, ha_stale_s), id(outside_temp_ha));
    sources.api = sample(api_valid(id(api_input_outside_temperature_valid), id(api_input_outside_temperature)),
                         id(api_input_outside_temperature));
    sources.mqtt = sample(mqtt_valid(id(mqtt_outside_temperature_valid), id(mqtt_outside_temperature)),
                          id(mqtt_outside_temperature));
    const auto configured = parse_source(id(outside_temp_source).current_option());
    sources.open_meteo = {open_meteo, std::isfinite(open_meteo)};
    const auto selected = oq_input_source::select_outside(configured, sources, now_ms, hold_ms, outside_hold_);
    // Keep the existing protective reference when a model supplies control.
    this->outside_safety_uses_baseline_ = selected.route == oq_input_source::Source::OPEN_METEO;
    if (this->outside_safety_uses_baseline_)
      this->outside_safety_temperature_ = oq_input_source::select_lowest_outside(sources, false).value;
    this->outside_effective_source_ = selected.valid ? selected.route : oq_input_source::Source::NONE;
    id(oq_outside_temp_selected_hold_active) = selected.held;
    const oq_sources::SourceConfigurationKey configuration{static_cast<uint8_t>(configured), 0U, 0U, 0U};
    const uint32_t generation = this->outside_generation_.observe(configuration);
    this->resolved_outside_ = resolve_outside(selected, generation);
    this->resolved_outside_.configuration = configuration;
    this->resolved_outside_.configuration_generation =
        this->outside_generation_.observe_resolution(this->resolved_outside_);
    return selected.valid ? selected.value : NAN;
  }

  float room_temperature(uint32_t now_ms, uint32_t hold_ms, uint32_t ha_stale_s, bool opentherm_fresh) {
    if (!id(room_temp_source).has_state()) {
      this->resolved_room_ = {};
      return NAN;
    }
    const auto configured = parse_source(id(room_temp_source).current_option());
    auto sources = room_sources(opentherm_fresh, false);
    // Live input: a constant room temperature stays usable while the HA
    // ingress heartbeat arrives, and goes stale when the link drops.
    sources.ha = sample(ha_live_valid(id(room_temp_valid_ha), id(thermostat_room_temp_ha), now_ms, ha_stale_s),
                        id(thermostat_room_temp_ha));
    const auto selected = oq_input_source::select_direct(configured, sources, true, now_ms, hold_ms, room_hold_);
    id(oq_room_temp_selected_hold_active) = selected.held;
    const auto configuration = room_configuration_key(false);
    const uint32_t generation = this->room_generation_.observe(configuration);
    this->resolved_room_ = resolve_room(selected, false, generation);
    this->resolved_room_.configuration = configuration;
    this->resolved_room_.configuration_generation = this->room_generation_.observe_resolution(this->resolved_room_);
    return selected.valid ? selected.value : NAN;
  }

  // Stateful input: a room setpoint of 20.0 °C may stay unchanged for weeks
  // without expiring, so only plain entity validity applies (mirrors the
  // API/MQTT room setpoint stale_s = 0 semantics).
  float room_setpoint(uint32_t now_ms, uint32_t hold_ms, bool opentherm_fresh) {
    if (!id(room_setpoint_source).has_state()) {
      this->resolved_setpoint_ = {};
      return NAN;
    }
    const auto configured = parse_source(id(room_setpoint_source).current_option());
    const auto sources = room_sources(opentherm_fresh, true);
    const auto selected = oq_input_source::select_direct(configured, sources, true, now_ms, hold_ms, setpoint_hold_);
    id(oq_room_setpoint_selected_hold_active) = selected.held;
    const oq_sources::SourceConfigurationKey configuration{static_cast<uint8_t>(configured), 0U, 0U, 0U};
    const uint32_t generation = this->setpoint_generation_.observe(configuration);
    this->resolved_setpoint_ = resolve_room(selected, true, generation);
    this->resolved_setpoint_.configuration = configuration;
    this->resolved_setpoint_.configuration_generation =
        this->setpoint_generation_.observe_resolution(this->resolved_setpoint_);
    return selected.valid ? selected.value : NAN;
  }

  float external_heat_demand(uint32_t now_ms, uint32_t hold_ms, uint32_t ha_stale_s) {
    if (!id(external_heat_demand_source).has_state()) return NAN;
    oq_input_source::NumericSources sources;
    sources.ha =
        sample(ha_live_valid(id(external_heat_demand_valid_ha), id(external_heat_demand_ha), now_ms, ha_stale_s),
               id(external_heat_demand_ha));
    sources.api = sample(api_valid(id(api_input_external_heat_demand_valid), id(api_input_external_heat_demand)),
                         id(api_input_external_heat_demand));
    const auto selected = oq_input_source::select_direct(parse_source(id(external_heat_demand_source).current_option()),
                                                         sources, true, now_ms, hold_ms, demand_hold_);
    id(oq_external_heat_demand_selected_hold_active) = selected.held;
    return selected.valid ? selected.value : NAN;
  }

  // Central HA ingress heartbeat: proves Home Assistant, the
  // dynamic-sources package and the HA -> ESPHome link are actively
  // delivering updates. Observed once per heartbeat (about every minute),
  // shared by all live HA inputs instead of one freshness clock per sensor.
  void observe_ha_ingress(uint32_t now_ms) { ha_ingress_state_.observe(now_ms); }

  // Heating Supply Target already had per-value freshness before the shared
  // heartbeat existed. Keep observing that clock during migration so an old
  // HA package cannot turn a frozen target into an indefinitely valid target.
  void observe_heating_supply_target_ha(uint32_t now_ms) { ha_supply_target_legacy_state_.observe(now_ms); }

  bool ha_ingress_seen() const { return ha_ingress_state_.has_value; }

  float ha_ingress_age_s(uint32_t now_ms) const {
    if (!ha_ingress_state_.has_value) return NAN;
    return static_cast<float>(now_ms - ha_ingress_state_.last_update_ms) / 1000.0f;
  }

  bool ha_ingress_fresh(uint32_t now_ms, uint32_t stale_s) const {
    return oq_input_source::evaluate_freshness(ha_ingress_state_, now_ms, stale_s, true).valid;
  }

  // Live HA inputs are valid while their proxy entities are valid AND the HA
  // ingress heartbeat is fresh (issue #698). Backward compatibility with
  // pre-heartbeat HA packages and custom proxies: while this boot never
  // received a heartbeat, plain entity validity applies, so an OTA never
  // suddenly rejects existing HA ingress.
  template <typename B, typename S>
  bool ha_live_valid(const B& valid, const S& value, uint32_t now_ms, uint32_t stale_s) const {
    return oq_input_source::ha_live_valid_with_legacy(ha_valid(valid, value), ha_ingress_state_, now_ms, stale_s);
  }

  float heating_supply_target(uint32_t now_ms, uint32_t hold_ms, uint32_t ha_stale_s, bool opentherm_fresh) {
    if (!id(heating_supply_target_source).has_state()) return NAN;
    const auto selected_source = parse_source(id(heating_supply_target_source).current_option());
    if (selected_source == oq_input_source::Source::HEATING_CURVE) {
      supply_target_hold_.reset();
      id(oq_heating_supply_target_selected_hold_active) = false;
      return NAN;
    }
    // An explicitly switched-off HA validity flag revokes the cached target
    // immediately instead of replaying it for the hold window (issue #649).
    if (selected_source == oq_input_source::Source::HA &&
        oq_heating_supply::ha_hold_revoked(id(heating_supply_target_valid_ha).has_state(),
                                           id(heating_supply_target_valid_ha).state)) {
      supply_target_hold_.reset();
    }
    oq_input_source::NumericSources sources;
    // With the new HA package, the shared ingress heartbeat is authoritative.
    // Before the first heartbeat, preserve the pre-#700 per-target freshness
    // timer instead of timeless legacy validity.
    const bool ha_entity_valid = ha_valid(id(heating_supply_target_valid_ha), id(heating_supply_target_ha));
    const bool ha_fresh = oq_input_source::ha_live_valid_with_legacy_freshness(
        ha_entity_valid, ha_ingress_state_, ha_supply_target_legacy_state_, now_ms, ha_stale_s);
    sources.ha = sample(ha_fresh && oq_heating_supply::external_target_in_range(id(heating_supply_target_ha).state),
                        id(heating_supply_target_ha));
    sources.api = sample(api_valid(id(api_input_heating_supply_target_valid), id(api_input_heating_supply_target)),
                         id(api_input_heating_supply_target));
    sources.mqtt = sample(mqtt_valid(id(mqtt_heating_supply_target_valid), id(mqtt_heating_supply_target)),
                          id(mqtt_heating_supply_target));
    // Only a fresh TSet inside the heating range counts: TSet=0 (thermostat
    // without heat demand) falls back to the curve. Deliberately not gated on
    // CH-enable: Heating Enable stays a separate input (issue #649).
    const bool ot_usable = opentherm_fresh && id(ot_thermostat_control_setpoint).has_state() &&
                           oq_heating_supply::external_target_in_range(id(ot_thermostat_control_setpoint).state);
    sources.opentherm = sample(ot_usable, id(ot_thermostat_control_setpoint));
    const auto selected =
        oq_input_source::select_direct(selected_source, sources, true, now_ms, hold_ms, supply_target_hold_);
    id(oq_heating_supply_target_selected_hold_active) = selected.held;
    return selected.valid ? selected.value : NAN;
  }

  bool heating_curve_modifier_ha_valid(uint32_t now_ms, uint32_t ha_stale_s) const {
    return ha_ingress_fresh(now_ms, ha_stale_s) &&
           ha_valid(id(heating_curve_modifier_valid_ha), id(heating_curve_modifier_ha));
  }

  float heating_curve_modifier(uint32_t now_ms, uint32_t ha_stale_s) const {
    if (!id(heating_curve_modifier_source).has_state()) return 0.0f;
    const auto source = parse_source(id(heating_curve_modifier_source).current_option());
    if (source == oq_input_source::Source::HA && heating_curve_modifier_ha_valid(now_ms, ha_stale_s))
      return oq_heating_supply::curve_modifier_or_zero(id(heating_curve_modifier_ha).state, true);
    if (source == oq_input_source::Source::API &&
        api_valid(id(api_input_heating_curve_modifier_valid), id(api_input_heating_curve_modifier)))
      return oq_heating_supply::curve_modifier_or_zero(id(api_input_heating_curve_modifier).state, true);
    if (source == oq_input_source::Source::MQTT &&
        mqtt_valid(id(mqtt_heating_curve_modifier_valid), id(mqtt_heating_curve_modifier)))
      return oq_heating_supply::curve_modifier_or_zero(id(mqtt_heating_curve_modifier).state, true);
    return 0.0f;
  }

 private:
  struct SupplyFallback {
    bool valid = false;
    float value = NAN;
    const char* label = "Unavailable";
  };

  oq_supply_hold::State selected_supply_hold_;
  oq_input_source::HoldState outside_hold_;
  oq_input_source::HoldState room_hold_;
  oq_input_source::HoldState setpoint_hold_;
  oq_input_source::HoldState demand_hold_;
  mutable oq_sources::SourceConfigurationGeneration flow_generation_;
  oq_sources::SourceConfigurationGeneration outside_generation_;
  oq_sources::SourceConfigurationGeneration room_generation_;
  oq_sources::SourceConfigurationGeneration setpoint_generation_;
  mutable oq_sources::ResolvedLearningSource resolved_flow_;
  oq_sources::ResolvedLearningSource resolved_outside_;
  float outside_safety_temperature_ = NAN;
  bool outside_safety_uses_baseline_ = false;
  oq_input_source::Source outside_effective_source_ = oq_input_source::Source::NONE;
  oq_sources::ResolvedLearningSource resolved_room_;
  oq_sources::ResolvedLearningSource resolved_setpoint_;
  oq_input_source::HoldState supply_target_hold_;
  oq_input_source::TimedState ha_ingress_state_;
  oq_input_source::TimedState ha_supply_target_legacy_state_;

  template <typename T>
  static oq_input_source::Source parse_source(const T& option) {
    if (option == "Auto" || option == "Lowest valid") return oq_input_source::Source::AUTO;
    if (option == "Local") return oq_input_source::Source::LOCAL;
    if (option == "Outdoor unit") return oq_input_source::Source::OUTDOOR;
    if (option == "HA input") return oq_input_source::Source::HA;
    if (option == "API input") return oq_input_source::Source::API;
    if (option == "MQTT") return oq_input_source::Source::MQTT;
    if (option == "OT thermostat") return oq_input_source::Source::OPENTHERM;
    if (option == "Disabled") return oq_input_source::Source::DISABLED;
    if (option == "Heating curve") return oq_input_source::Source::HEATING_CURVE;
    if (option == "Schedule") return oq_input_source::Source::SCHEDULE;
    if (option == "Open-Meteo") return oq_input_source::Source::OPEN_METEO;
#ifdef USE_OPENQUATT_BLE
    if (option == "BLE") return oq_input_source::Source::BLE;
#endif
    return oq_input_source::Source::NONE;
  }

  static oq_sources::RawFloatReceipt primary_local_flow_receipt_() {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (id(hp_generation).has_state() && id(hp_generation).current_option() == "V1")
      return oq_sources::current_controller_filtered_flow();
#endif
    return oq_sources::hp1.flow;
  }

  static oq_sources::RawFloatReceipt selected_flow_receipt_(oq_input_source::FlowRoute route) {
    using Route = oq_input_source::FlowRoute;
    switch (route) {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
      case Route::CONTROLLER:
        return oq_sources::current_controller_filtered_flow();
#endif
      case Route::HP1:
        return oq_sources::hp1.flow;
#if OQ_TOPOLOGY_DUO
      case Route::HP2:
        return oq_sources::hp2.flow;
#endif
#if defined(OQ_POWER_HOUSE_LEARNING_TARGET) && OQ_POWER_HOUSE_LEARNING_TARGET == 1
      case Route::AGGREGATE:
        return oq_sources::local_flow;
#endif
      default:
        return {};
    }
  }

  static oq_input_source::ControllerFlowMode controller_flow_mode_() {
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    if (id(oq_q_flow_source).has_state()) {
      const auto option = id(oq_q_flow_source).current_option();
      if (option == "Local") return oq_input_source::ControllerFlowMode::LOCAL;
      if (option == "Auto") return oq_input_source::ControllerFlowMode::AUTO;
    }
#endif
    return oq_input_source::ControllerFlowMode::OTHER;
  }

  static oq_input_source::OutdoorFlowMode outdoor_flow_mode_() {
#if OQ_TOPOLOGY_DUO
    // Compressor permission does not change the configured flowmeter.
    if (id(oq_duo_outdoor_flow_mode).has_state()) {
      const auto option = id(oq_duo_outdoor_flow_mode).current_option();
      if (option == "Flowmeter HP1") return oq_input_source::OutdoorFlowMode::HP1;
      if (option == "Flowmeter HP2") return oq_input_source::OutdoorFlowMode::HP2;
    }
#endif
    return oq_input_source::OutdoorFlowMode::AGGREGATE;
  }

  static oq_sources::SourceConfigurationKey room_configuration_key(bool setpoint) {
    const auto& selector = setpoint ? id(room_setpoint_source) : id(room_temp_source);
    const auto configured =
        selector.has_state() ? parse_source(selector.current_option()) : oq_input_source::Source::NONE;
#ifdef USE_OPENQUATT_BLE
    if (configured == oq_input_source::Source::BLE)
      return {static_cast<uint8_t>(configured), 0U, 0U, esphome::openquatt_ble::room_generation()};
#endif
    return {static_cast<uint8_t>(configured), 0U, 0U, 0U};
  }

  static oq_sources::SourceConfigurationKey outside_configuration_key() {
    const auto configured = id(outside_temp_source).has_state() ? parse_source(id(outside_temp_source).current_option())
                                                                : oq_input_source::Source::NONE;
    return {static_cast<uint8_t>(configured), 0U, 0U, 0U};
  }

  static oq_sources::SourceConfigurationKey flow_configuration_key() {
    const auto configured =
        id(flow_source).has_state() ? parse_source(id(flow_source).current_option()) : oq_input_source::Source::NONE;
    const auto controller_mode = controller_flow_mode_();
    const auto outdoor_mode = outdoor_flow_mode_();
    return {static_cast<uint8_t>(configured), static_cast<uint8_t>(controller_mode), static_cast<uint8_t>(outdoor_mode),
            0U};
  }

  static oq_sources::LearningSourceRoute room_route(oq_input_source::Source source, bool setpoint) {
    using oq_sources::LearningSourceRoute;
    switch (source) {
      case oq_input_source::Source::OPENTHERM:
        return setpoint ? LearningSourceRoute::OPENTHERM_SETPOINT : LearningSourceRoute::OPENTHERM_ROOM;
      case oq_input_source::Source::HA:
        return setpoint ? LearningSourceRoute::HA_SETPOINT : LearningSourceRoute::HA_ROOM;
      case oq_input_source::Source::API:
        return setpoint ? LearningSourceRoute::API_SETPOINT : LearningSourceRoute::API_ROOM;
      case oq_input_source::Source::MQTT:
        return setpoint ? LearningSourceRoute::MQTT_SETPOINT : LearningSourceRoute::MQTT_ROOM;
      case oq_input_source::Source::BLE:
        return setpoint ? LearningSourceRoute::NONE : LearningSourceRoute::BLE_ROOM;
      default:
        return LearningSourceRoute::NONE;
    }
  }

  static oq_sources::LearningSourceRoute outside_route(oq_input_source::Source source) {
    using oq_sources::LearningSourceRoute;
    switch (source) {
      case oq_input_source::Source::OUTDOOR:
      case oq_input_source::Source::AUTO:
        return LearningSourceRoute::OUTSIDE_AGGREGATE;
      case oq_input_source::Source::HA:
        return LearningSourceRoute::HA_OUTSIDE;
      case oq_input_source::Source::API:
        return LearningSourceRoute::API_OUTSIDE;
      case oq_input_source::Source::MQTT:
        return LearningSourceRoute::MQTT_OUTSIDE;
      case oq_input_source::Source::OPEN_METEO:
        return LearningSourceRoute::OPEN_METEO_OUTSIDE;
      default:
        return LearningSourceRoute::NONE;
    }
  }

  static oq_sources::LearningSourceRoute flow_route(oq_input_source::FlowRoute route) {
    using oq_sources::LearningSourceRoute;
    switch (route) {
      case oq_input_source::FlowRoute::CONTROLLER:
        return LearningSourceRoute::CONTROLLER_FLOW;
      case oq_input_source::FlowRoute::HP1:
        return LearningSourceRoute::HP1_FLOW;
      case oq_input_source::FlowRoute::HP2:
        return LearningSourceRoute::HP2_FLOW;
      case oq_input_source::FlowRoute::AGGREGATE:
        return LearningSourceRoute::FLOW_AGGREGATE;
      case oq_input_source::FlowRoute::PUMPS_STOPPED:
        return LearningSourceRoute::SYNTHESIZED_ZERO_FLOW;
      default:
        return LearningSourceRoute::NONE;
    }
  }

  oq_sources::ResolvedControlInput room_control_input_(bool setpoint, bool ot_fresh, uint32_t ha_stale_s) const {
    const auto& resolved = setpoint ? this->resolved_setpoint_ : this->resolved_room_;
    const bool configured = setpoint ? id(room_setpoint_source).has_state() : id(room_temp_source).has_state();
    if (!configured) return {};
    const auto source =
        parse_source(setpoint ? id(room_setpoint_source).current_option() : id(room_temp_source).current_option());
    const auto producer = oq_input_source::sample_for(source, room_sources(ot_fresh, setpoint));
    bool current = producer.valid;
#ifdef USE_OPENQUATT_BLE
    if (source == oq_input_source::Source::BLE && (!current || !isfinite(room_control_temperature()))) return {};
#endif
    if (!setpoint && source == oq_input_source::Source::HA) {
      current = current && ha_live_valid(id(room_temp_valid_ha), id(thermostat_room_temp_ha),
                                         static_cast<uint32_t>(millis()), ha_stale_s);
    }
    const float published = setpoint ? id(room_setpoint_selected).state : id(room_temp_selected).state;
    return oq_sources::control_input(resolved, published, current);
  }

  static oq_sources::ResolvedLearningSource resolve_room(const oq_input_source::NumericSelection& selected,
                                                         bool setpoint, uint32_t generation) {
    return oq_sources::selected_source(selected.value, selected.valid, room_route(selected.route, setpoint), generation,
                                       selected.held ? oq_sources::LearningSourceProvenance::HELD
                                                     : oq_sources::LearningSourceProvenance::SELECTED_VALUE,
                                       {}, selected.invalid_received);
  }

  static oq_sources::ResolvedLearningSource resolve_outside(const oq_input_source::NumericSelection& selected,
                                                            uint32_t generation) {
    return oq_sources::selected_source(selected.value, selected.valid, outside_route(selected.route), generation,
                                       selected.held ? oq_sources::LearningSourceProvenance::HELD
                                                     : oq_sources::LearningSourceProvenance::SELECTED_VALUE,
                                       {}, selected.invalid_received);
  }

  static oq_sources::ResolvedLearningSource resolve_flow(const oq_input_source::FlowSelection& selected,
                                                         uint32_t generation) {
    return oq_sources::selected_source(selected.value, selected.valid, flow_route(selected.route), generation,
                                       oq_sources::LearningSourceProvenance::SELECTED_VALUE, {},
                                       selected.invalid_received);
  }

  template <typename T>
  static oq_input_source::NumericSample sample(bool enabled, const T& entity) {
    return oq_input_source::numeric_sample(enabled, entity.has_state(), entity.state);
  }

  template <typename T>
  static oq_input_source::NumericSample room_setpoint_sample(bool enabled, const T& entity) {
    return oq_input_source::room_setpoint_sample(enabled, entity.has_state(), entity.state);
  }

  template <typename B, typename S>
  static bool ha_valid(const B& valid, const S& value) {
    return valid.has_state() && valid.state && value.has_state() && isfinite(value.state);
  }

  template <typename B, typename S>
  static bool api_valid(const B& valid, const S& value) {
    return valid.has_state() && valid.state && value.has_state() && isfinite(value.state);
  }

  template <typename B, typename S>
  static bool mqtt_valid(const B& valid, const S& value) {
    return valid.has_state() && valid.state && value.has_state() && isfinite(value.state);
  }

  static oq_input_source::EnableSources heating_enable_sources() {
    return {{id(ot_thermostat_status_valid).has_state() && id(ot_thermostat_status_valid).state &&
                 id(ot_thermostat_ch_enable).has_state() && id(ot_thermostat_ch_enable).state,
             id(ot_thermostat_status_valid).has_state() && id(ot_thermostat_status_valid).state &&
                 id(ot_thermostat_ch_enable).has_state()},
            {id(heating_enable_ha).has_state() && id(heating_enable_ha).state,
             id(heating_enable_valid_ha).has_state() && id(heating_enable_valid_ha).state &&
                 id(heating_enable_ha).has_state()},
            {id(api_input_heating_enable).state,
             id(api_input_heating_enable_valid).has_state() && id(api_input_heating_enable_valid).state},
            {id(mqtt_heating_enable).has_state() && id(mqtt_heating_enable).state,
             id(mqtt_heating_enable_valid).has_state() && id(mqtt_heating_enable_valid).state &&
                 id(mqtt_heating_enable).has_state()}};
  }

  static oq_input_source::EnableSources cooling_enable_sources() {
    const auto schedule = oq_schedule::cooling_window();
    return {{id(ot_thermostat_status_valid).has_state() && id(ot_thermostat_status_valid).state &&
                 id(ot_thermostat_cooling_enable).has_state() && id(ot_thermostat_cooling_enable).state,
             id(ot_thermostat_status_valid).has_state() && id(ot_thermostat_status_valid).state &&
                 id(ot_thermostat_cooling_enable).has_state()},
            {id(cooling_enable_ha).has_state() && id(cooling_enable_ha).state,
             id(cooling_enable_valid_ha).has_state() && id(cooling_enable_valid_ha).state &&
                 id(cooling_enable_ha).has_state()},
            {id(api_input_cooling_enable).state,
             id(api_input_cooling_enable_valid).has_state() && id(api_input_cooling_enable_valid).state},
            {id(mqtt_cooling_enable).has_state() && id(mqtt_cooling_enable).state,
             id(mqtt_cooling_enable_valid).has_state() && id(mqtt_cooling_enable_valid).state &&
                 id(mqtt_cooling_enable).has_state()},
            {schedule.active, schedule.valid}};
  }

  static oq_input_source::NumericSources room_sources(bool opentherm_fresh, bool setpoint) {
    oq_input_source::NumericSources sources;
    if (setpoint) {
      sources.ha = room_setpoint_sample(ha_valid(id(room_setpoint_valid_ha), id(thermostat_setpoint_ha)),
                                        id(thermostat_setpoint_ha));
      sources.opentherm = room_setpoint_sample(opentherm_fresh, id(ot_thermostat_room_setpoint));
      sources.api = room_setpoint_sample(api_valid(id(api_input_room_setpoint_valid), id(api_input_room_setpoint)),
                                         id(api_input_room_setpoint));
      sources.mqtt = room_setpoint_sample(mqtt_valid(id(mqtt_room_setpoint_valid), id(mqtt_room_setpoint)),
                                          id(mqtt_room_setpoint));
    } else {
#ifdef USE_OPENQUATT_BLE
      if (id(room_temp_source).has_state() && id(room_temp_source).current_option() == "BLE") {
        const float value = esphome::openquatt_ble::room_temperature(static_cast<uint32_t>(millis()));
        sources.ble = {value, isfinite(value), !isfinite(value)};
      }
#endif
      sources.ha = sample(ha_valid(id(room_temp_valid_ha), id(thermostat_room_temp_ha)), id(thermostat_room_temp_ha));
      sources.opentherm = sample(opentherm_fresh, id(ot_thermostat_room_temp));
      sources.api = sample(api_valid(id(api_input_room_temperature_valid), id(api_input_room_temperature)),
                           id(api_input_room_temperature));
      sources.mqtt =
          sample(mqtt_valid(id(mqtt_room_temperature_valid), id(mqtt_room_temperature)), id(mqtt_room_temperature));
    }
    return sources;
  }

  static oq_supply_calibration::SourceIdentity current_calibration_source() {
    return {static_cast<oq_supply_calibration::SourceCode>(id(oq_water_supply_temp_current_source_code)),
            id(oq_water_supply_temp_current_source_fingerprint), true};
  }

  static oq_supply_calibration::CalibrationRecord calibration_record(oq_supply_calibration::SourceCode code) {
    switch (code) {
      case oq_supply_calibration::SOURCE_LOCAL_PT1000:
        return oq_supply_calibration::load_record(id(oq_water_supply_temp_calibration_pt1000_record));
      case oq_supply_calibration::SOURCE_LOCAL_DS18B20:
        return oq_supply_calibration::load_record(id(oq_water_supply_temp_calibration_ds18b20_record));
      case oq_supply_calibration::SOURCE_HA_INPUT:
        return oq_supply_calibration::load_record(id(oq_water_supply_temp_calibration_ha_input_record));
      default:
        return {};
    }
  }

  static oq_supply_calibration::SourceIdentity supply_source(const std::string& option, const char* ha_entity_id) {
    std::string local_source;
    bool local_ready = false;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    local_ready = id(oq_local_supply_temp_source).has_state();
    if (local_ready) local_source = id(oq_local_supply_temp_source).current_option();
#endif
    return oq_supply_calibration::source_identity(option.c_str(), OQ_HARDWARE_HEATPUMP_CONTROLLER_Q,
                                                  local_source.c_str(), local_ready, ha_entity_id);
  }

  static std::string local_supply_label(const std::string& option) {
    if (option != "Local") return option;
#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q
    return id(oq_local_supply_temp_source).has_state()
               ? std::string("Local - ") + id(oq_local_supply_temp_source).current_option()
               : "Local";
#else
    return "Local - DS18B20";
#endif
  }

  static SupplyFallback fallback_supply(uint32_t now_ms, uint32_t stale_ms) {
#if OQ_TOPOLOGY_DUO
    if (oq_hp_operation::mode() != oq_hp_operation::Mode::HP1) {
      const uint32_t last_update_ms = id(hp2_water_out_temp_last_update_ms);
      const bool valid = id(hp2_is_online) && last_update_ms > 0 && now_ms - last_update_ms <= stale_ms &&
                         id(hp2_water_out_temp).has_state() && isfinite(id(hp2_water_out_temp).state);
      return {valid, valid ? id(hp2_water_out_temp).state : NAN, "hp2 water out (fallback)"};
    }
#endif
    const uint32_t last_update_ms = id(hp1_water_out_temp_last_update_ms);
    const bool valid = id(hp1_is_online) && last_update_ms > 0 && now_ms - last_update_ms <= stale_ms &&
                       id(hp1_water_out_temp).has_state() && isfinite(id(hp1_water_out_temp).state);
    return {valid, valid ? id(hp1_water_out_temp).state : NAN, "hp1 water out (fallback)"};
  }

  void clear_supply_hold() {
    selected_supply_hold_.reset();
    id(oq_water_supply_temp_selected_hold_active) = false;
  }

  static void publish_supply_source(const std::string& source) {
    if (!id(oq_water_supply_temp_effective_source).has_state() ||
        id(oq_water_supply_temp_effective_source).state != source) {
      id(oq_water_supply_temp_effective_source).publish_state(source);
    }
  }

  static void add_hold(std::string& active, bool enabled, const char* label) {
    if (!enabled) return;
    if (!active.empty()) active += ", ";
    active += label;
  }
};

inline Runtime& runtime() {
  static Runtime instance;
  return instance;
}

}  // namespace oq_sensor_source
