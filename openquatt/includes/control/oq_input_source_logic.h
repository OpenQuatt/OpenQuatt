#pragma once

#include <math.h>
#include <stdint.h>

namespace oq_input_source {

enum class Source : uint8_t {
  NONE = 0,
  AUTO,
  LOCAL,
  OUTDOOR,
  HA = 5,  // Slot 4 was used by CiC.
  API,
  MQTT,
  OPENTHERM,
  DISABLED,
  HEATING_CURVE = 11,  // Slot 10 was used by the CiC or HA combination.
  SCHEDULE,
  OPEN_METEO,
  BLE,
};

// A previously calculated request must not start on a different BLE room,
// or after that room lost its fresh temperature during preflow.
struct BleRoomDemand {
  uint32_t generation = 0;
  bool uses_ble = false;
  bool matches(const BleRoomDemand& live) const {
    if (!uses_ble && !live.uses_ble) return true;
    return uses_ble && live.uses_ble && generation != 0 && generation == live.generation;
  }
};

// Dispatch and actuator requests run on separate intervals. A new dispatch
// cannot validate a command that the actuator still holds from an older room.
class BleRoomRequest {
 public:
  void dispatch(BleRoomDemand room) { dispatched_ = room; }
  void publish_actuator_request() { actuator_ = dispatched_; }
  bool start_blocked(BleRoomDemand live, bool request_active = true) const {
    return !actuator_.matches(live) || (actuator_.uses_ble && !request_active);
  }

 private:
  BleRoomDemand dispatched_, actuator_;
};

struct NumericSample {
  float value = NAN;
  bool valid = false;
  bool invalid_received = false;
};

inline NumericSample numeric_sample(bool enabled, bool has_state, float value) {
  return {value, enabled && has_state && isfinite(value), has_state && !isfinite(value)};
}

constexpr float ROOM_SETPOINT_MIN_C = 5.0f;
constexpr float ROOM_SETPOINT_MAX_C = 35.0f;

inline bool room_setpoint_usable(float value) {
  return isfinite(value) && value >= ROOM_SETPOINT_MIN_C && value <= ROOM_SETPOINT_MAX_C;
}

inline NumericSample room_setpoint_sample(bool enabled, bool has_state, float value) {
  return {value, enabled && has_state && room_setpoint_usable(value), has_state && !room_setpoint_usable(value)};
}

struct BinarySample {
  bool value = false;
  bool valid = false;
};

struct TimedState {
  bool has_value = false;
  uint32_t last_update_ms = 0;

  void reset() {
    has_value = false;
    last_update_ms = 0;
  }

  void observe(uint32_t now_ms) {
    has_value = true;
    last_update_ms = now_ms;
  }
};

struct Freshness {
  float age_s = NAN;
  bool valid = false;
};

inline uint32_t seconds_to_millis(uint32_t seconds) {
  constexpr uint32_t max_seconds = UINT32_MAX / 1000U;
  return seconds > max_seconds ? UINT32_MAX : seconds * 1000U;
}

inline Freshness evaluate_freshness(const TimedState& state, uint32_t now_ms, uint32_t stale_s, bool entity_valid) {
  if (!state.has_value || !entity_valid) return {};
  const uint32_t age_ms = now_ms - state.last_update_ms;
  return {static_cast<float>(age_ms) / 1000.0f, stale_s == 0U || age_ms <= seconds_to_millis(stale_s)};
}

// Single definition of validity for live HA inputs: the proxy entities must
// be valid AND the central HA ingress heartbeat must be fresh. A constant
// proxy value therefore stays usable while the heartbeat keeps arriving, and
// goes stale when the HA -> ESPHome link stops delivering updates. Stateful
// HA inputs (room setpoint, heating/cooling enable) intentionally keep plain
// entity validity instead, so they never expire on a constant value.
template <typename B, typename S>
inline bool ha_live_valid(const B& valid_entity, const S& value_entity, const TimedState& ingress, uint32_t now_ms,
                          uint32_t stale_s) {
  const bool entity_valid =
      valid_entity.has_state() && valid_entity.state && value_entity.has_state() && isfinite(value_entity.state);
  return evaluate_freshness(ingress, now_ms, stale_s, entity_valid).valid;
}

// Legacy-aware variant of the live-HA rule above, used for the firmware
// member wrapper: while this boot never received a heartbeat (pre-heartbeat
// HA package or custom proxies without one), plain entity validity applies
// so an OTA never suddenly rejects existing HA ingress. After the first
// heartbeat, freshness gating is permanent for that boot.
inline bool ha_live_valid_with_legacy(bool entity_valid, const TimedState& ingress, uint32_t now_ms, uint32_t stale_s) {
  if (!ingress.has_value) return entity_valid;
  return evaluate_freshness(ingress, now_ms, stale_s, entity_valid).valid;
}

/**
 * Migration helper for a live HA input that already had its own freshness
 * timer before the shared ingress heartbeat existed. Until the first shared
 * heartbeat is seen, preserve that old timer. Once a heartbeat has been seen,
 * the shared ingress clock remains authoritative for the rest of the boot.
 */
inline bool ha_live_valid_with_legacy_freshness(bool entity_valid, const TimedState& ingress,
                                                const TimedState& legacy_freshness, uint32_t now_ms, uint32_t stale_s) {
  const TimedState& freshness = ingress.has_value ? ingress : legacy_freshness;
  return evaluate_freshness(freshness, now_ms, stale_s, entity_valid).valid;
}

struct NumericSources {
  NumericSample local;
  NumericSample outdoor;
  NumericSample ha;
  NumericSample api;
  NumericSample mqtt;
  NumericSample opentherm;
  NumericSample open_meteo;
  NumericSample ble;
};

inline NumericSample sample_for(Source source, const NumericSources& sources) {
  switch (source) {
    case Source::LOCAL:
      return sources.local;
    case Source::OUTDOOR:
      return sources.outdoor;
    case Source::HA:
      return sources.ha;
    case Source::API:
      return sources.api;
    case Source::MQTT:
      return sources.mqtt;
    case Source::OPENTHERM:
      return sources.opentherm;
    case Source::OPEN_METEO:
      return sources.open_meteo;
    case Source::BLE:
      return sources.ble;
    default:
      return {};
  }
}

struct NumericSelection {
  float value = NAN;
  Source route = Source::NONE;
  bool valid = false;
  bool held = false;
  bool invalid_received = false;
};

struct HoldState {
  bool has_value = false;
  float value = NAN;
  uint32_t last_valid_ms = 0;
  Source source = Source::NONE;

  void reset() {
    has_value = false;
    value = NAN;
    last_valid_ms = 0;
    source = Source::NONE;
  }

  void remember(float current, uint32_t now_ms, Source current_source) {
    if (!isfinite(current) || current_source == Source::NONE) {
      reset();
      return;
    }
    has_value = true;
    value = current;
    last_valid_ms = now_ms;
    source = current_source;
  }

  bool available(Source current_source, uint32_t now_ms, uint32_t hold_ms) const {
    return has_value && source == current_source && isfinite(value) && hold_ms > 0U && now_ms - last_valid_ms < hold_ms;
  }
};

inline NumericSelection select_direct(Source selected, const NumericSources& sources, bool hold_ha, uint32_t now_ms,
                                      uint32_t hold_ms, HoldState& hold) {
  if (!hold_ha || selected != Source::HA) hold.reset();
  const auto sample = sample_for(selected, sources);
  if (sample.valid) {
    if (hold_ha && selected == Source::HA)
      hold.remember(sample.value, now_ms, selected);
    else
      hold.reset();
    return {sample.value, selected, true, false, sample.invalid_received};
  }
  if (hold_ha && selected == Source::HA && hold.available(selected, now_ms, hold_ms)) {
    return {hold.value, selected, true, true, sample.invalid_received};
  }
  return {NAN, selected, false, false, sample.invalid_received};
}

inline NumericSelection select_lowest_outside(const NumericSources& sources, bool include_open_meteo = true) {
  NumericSelection selected;
  const auto take = [&](Source route, const NumericSample& sample) {
    if (sample.valid && (!selected.valid || sample.value < selected.value)) {
      selected = {sample.value, route, true, false, sample.invalid_received};
    }
  };
  take(Source::HA, sources.ha);
  take(Source::OUTDOOR, sources.outdoor);
  take(Source::API, sources.api);
  take(Source::MQTT, sources.mqtt);
  // Keep the established route on equal values.
  if (include_open_meteo) take(Source::OPEN_METEO, sources.open_meteo);
  if (!selected.valid)
    selected.invalid_received = sources.ha.invalid_received || sources.outdoor.invalid_received ||
                                sources.api.invalid_received || sources.mqtt.invalid_received ||
                                (include_open_meteo && sources.open_meteo.invalid_received);
  return selected;
}

inline NumericSelection select_outside(Source selected, const NumericSources& sources, uint32_t now_ms,
                                       uint32_t hold_ms, HoldState& hold) {
  if (selected == Source::AUTO) {
    hold.reset();
    return select_lowest_outside(sources);
  }
  return select_direct(selected, sources, true, now_ms, hold_ms, hold);
}

struct EnableSources {
  BinarySample opentherm;
  BinarySample ha;
  BinarySample api;
  BinarySample mqtt;
  BinarySample schedule;
};

inline BinarySample valid_binary(const BinarySample& sample) { return {sample.valid && sample.value, sample.valid}; }

inline BinarySample binary_for(Source source, const EnableSources& sources) {
  switch (source) {
    case Source::OPENTHERM:
      return valid_binary(sources.opentherm);
    case Source::HA:
      return valid_binary(sources.ha);
    case Source::API:
      return valid_binary(sources.api);
    case Source::MQTT:
      return valid_binary(sources.mqtt);
    case Source::SCHEDULE:
      return valid_binary(sources.schedule);
    default:
      return {};
  }
}

inline BinarySample select_heating_enable(Source selected, const EnableSources& sources) {
  if (selected == Source::DISABLED) return {true, true};
  return binary_for(selected, sources);
}

inline BinarySample select_cooling_enable(Source selected, const EnableSources& sources, bool manual_enabled) {
  if (manual_enabled) return {true, true};
  if (selected == Source::DISABLED) return {false, true};
  return binary_for(selected, sources);
}

enum class FlowRoute : uint8_t { NONE = 0, CONTROLLER = 2, HP1, HP2, AGGREGATE, PUMPS_STOPPED };
constexpr uint8_t V1_AGGREGATE_ROUTE = static_cast<uint8_t>(FlowRoute::AGGREGATE) | 0x80U;

enum class ControllerFlowMode : uint8_t { OTHER = 0, LOCAL, AUTO };
enum class OutdoorFlowMode : uint8_t { AGGREGATE = 0, HP1, HP2 };
enum class FlowAggregateOperation : uint8_t { NONE = 0, ARITHMETIC_MEAN, MAXIMUM };

inline const char* flow_route_name(FlowRoute route) {
  switch (route) {
    case FlowRoute::CONTROLLER:
      return "Controller";
    case FlowRoute::HP1:
      return "HP1";
    case FlowRoute::HP2:
      return "HP2";
    case FlowRoute::AGGREGATE:
      return "Aggregate";
    case FlowRoute::PUMPS_STOPPED:
      return "Pumps stopped";
    case FlowRoute::NONE:
    default:
      return "Unavailable";
  }
}

struct FlowInputs {
  Source selected = Source::NONE;
  bool q_hardware = false;
  bool duo = false;
  bool hp_generation_v1 = false;
  bool all_relevant_pumps_stopped = false;
  ControllerFlowMode controller_mode = ControllerFlowMode::OTHER;
  OutdoorFlowMode outdoor_mode = OutdoorFlowMode::AGGREGATE;
  NumericSample controller;
  NumericSample hp1;
  NumericSample hp2;
  NumericSample aggregate;
};

struct FlowSelection {
  float value = NAN;
  FlowRoute route = FlowRoute::NONE;
  bool valid = false;
  FlowAggregateOperation aggregate_operation = FlowAggregateOperation::NONE;
  bool invalid_received = false;
};

inline FlowSelection flow_sample(const NumericSample& sample, FlowRoute route) {
  return {sample.valid ? sample.value : NAN, route, sample.valid, FlowAggregateOperation::NONE,
          sample.invalid_received};
}

inline FlowAggregateOperation observed_flow_aggregate_operation(const FlowInputs& input) {
  if (!input.duo || !input.aggregate.valid || !input.hp1.valid || !input.hp2.valid) return {};
  const float average = 0.5f * (input.hp1.value + input.hp2.value);
  const float maximum = fmaxf(input.hp1.value, input.hp2.value);
  if (fabsf(input.aggregate.value - average) <= 0.01f) return FlowAggregateOperation::ARITHMETIC_MEAN;
  if (fabsf(input.aggregate.value - maximum) <= 0.01f) return FlowAggregateOperation::MAXIMUM;
  return {};
}

inline FlowSelection select_flow(const FlowInputs& input) {
  if (input.selected != Source::OUTDOOR) return {};
  const bool controller_only =
      input.q_hardware && (input.controller_mode == ControllerFlowMode::LOCAL ||
                           (!input.duo && input.controller_mode == ControllerFlowMode::AUTO && input.hp_generation_v1));
  if (controller_only) return flow_sample(input.controller, FlowRoute::CONTROLLER);
  if (input.all_relevant_pumps_stopped) return {0.0f, FlowRoute::PUMPS_STOPPED, true};
  if (input.duo && input.outdoor_mode == OutdoorFlowMode::HP1) return flow_sample(input.hp1, FlowRoute::HP1);
  if (input.duo && input.outdoor_mode == OutdoorFlowMode::HP2) return flow_sample(input.hp2, FlowRoute::HP2);
  auto result = flow_sample(input.aggregate, FlowRoute::AGGREGATE);
  result.aggregate_operation = observed_flow_aggregate_operation(input);
  return result;
}

// Presentation only: a V1 uses the shared water circuit flow, while an ODU
// with its own meter must keep that reading (including a genuine zero).
enum class DisplayFlowGeneration : uint8_t { UNKNOWN, V1, WITH_ODU_METER };

// Keep the selected route, but drop stale Modbus values even when the sensor still caches them.
inline float display_selected_flow(const FlowSelection& selected, float hp1, float hp2, float local) {
  if (!selected.valid) return NAN;
  switch (selected.route) {
    case FlowRoute::HP1:
      return hp1;
    case FlowRoute::HP2:
      return hp2;
    case FlowRoute::AGGREGATE:
      return local;
    default:
      return selected.value;
  }
}

inline float heat_pump_display_flow(bool configured_v1, bool duo, DisplayFlowGeneration generation, float odu_flow,
                                    float selected_flow, float controller_flow, float local_flow) {
  const auto valid = [](float value) { return isfinite(value) && value >= 0.0f; };
  if (!configured_v1 || (duo && generation == DisplayFlowGeneration::WITH_ODU_METER))
    return valid(odu_flow) ? odu_flow : NAN;

  // A positive reading on an as-yet unidentified unit in a V1 Duo can be
  // its own meter. Zero alone is not evidence that such a meter exists.
  if (duo && generation == DisplayFlowGeneration::UNKNOWN && valid(odu_flow) && odu_flow > 0.0f) return odu_flow;

  if (valid(selected_flow)) return selected_flow;
  if (valid(controller_flow)) return controller_flow;
  if (valid(local_flow)) return local_flow;
  return !duo && valid(odu_flow) ? odu_flow : NAN;
}

}  // namespace oq_input_source
