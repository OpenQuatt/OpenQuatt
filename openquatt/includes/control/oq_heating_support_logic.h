#pragma once

#include <math.h>
#include <stdint.h>

// Heat-pump support for external units that heat a room by extracting heat from the
// central-heating loop (for example a reversible Chill room unit in heating mode).
// Such a unit cools the loop while it runs, so the heat pump(s) keep the loop warm
// enough for it:
//
//   - Support starts while at least one unit is set to heat and the loop is cool
//     (or the house itself asks for heat and the loop is not warm), and stops once
//     the loop is warm again or no unit heats any more. The band keeps the heat
//     pump from starting and stopping on every small swing.
//   - The demand is the heat the units draw (a feed-forward per active unit) plus a
//     PI correction that holds the loop near a modest support setpoint. On its own
//     (no house demand) support keeps at least one heat pump at its lowest level.
//
// Support only ever drives the heat pumps. It never becomes part of the strategy's
// heat request, so the boiler never fires for it, and the regular heating path keeps
// every protection (flow, water limits, minimum on/off times, cold start, frost).
//
// Pure logic, exercised by tests/host/oq_heating_support_logic_test.cpp.

namespace oq_heating_support {

// Loop supply band and setpoint (degrees C). Kept close to room temperature: warm
// enough for the units to heat efficiently, cool enough that the house emitters stay
// nearly neutral while only the units need heat.
constexpr float kStartSupplyC = 21.0f;       // start at or below this supply temperature
constexpr float kHouseStartSupplyC = 26.0f;  // with house demand: start at or below this
constexpr float kStopSupplyC = 29.0f;        // stop above this supply temperature
constexpr float kSetpointC = 24.0f;          // PI target while support runs

// Request reason the heating path publishes while it runs a heat pump for support alone.
constexpr const char* kRequestReason = "external_heating_support";

// Heat drawn from the loop by one active unit (feed-forward, W).
constexpr float kFeedForwardPerUnitW = 1500.0f;

// PI correction on the supply error (setpoint - supply).
constexpr float kFeedbackGainWPerK = 400.0f;
constexpr float kIntegralTimeS = 1200.0f;
constexpr float kIntegralMinW = -1500.0f;
constexpr float kIntegralMaxW = 3000.0f;
constexpr uint32_t kFeedbackRampMs = 300000;  // the correction fades in after a start
constexpr uint32_t kMaxStepMs = 30000;        // a longer gap counts as one step

// Demand limits (W): support alone keeps the lowest level, and never asks for more
// than a modest amount however cold the loop is.
constexpr float kMinimumDemandW = 300.0f;
constexpr float kMaximumDemandW = 4000.0f;
// With house demand the request starts at this demand and ends only at zero, so supply
// noise around the setpoint does not toggle it.
constexpr float kRequestOnW = 300.0f;

// A request older than this counts as absent (its producer stopped updating).
constexpr uint32_t kRequestStaleMs = 30000;

// The band stays this far below the configured maximum water temperature, so support
// never runs into the water-temperature limiter or its hard trip.
constexpr float kWaterLimitMarginC = 3.0f;

// After the loop was cooled, heating support waits this long before it may start (and
// cooling support as long after heating support): heating and cooling must not take turns.
constexpr uint32_t kAfterCoolingLockoutMs = 600000;

// Level selection: highest level an automatic heat pump can have, and the margin a
// lower level needs before support steps down to it.
constexpr int kMaxLevels = 20;
constexpr float kStepDownMargin = 1.15f;

struct State {
  bool active = false;
  bool requesting = false;
  uint32_t since_ms = 0;
  uint32_t last_ms = 0;
  float integral_w = 0.0f;
};

struct Input {
  uint32_t now_ms = 0;
  bool allowed = false;       // support enabled and the heat pump(s) may heat
  uint8_t heating_units = 0;  // units set to heat (running or not)
  uint8_t active_units = 0;   // units drawing heat now (feed-forward)
  float supply_c = NAN;       // loop supply temperature
  // supply_c is a unit's water-in in a still loop, not OpenQuatt's circulating supply. It holds
  // no heat pump lift, so only the regular start applies (the house start would restart support
  // right after it stopped).
  bool reading_from_unit = false;
  bool house_demand = false;  // the house strategy itself asks for heat
  float max_supply_c = NAN;   // configured maximum water temperature (NAN: none)
};

struct Output {
  bool active = false;
  // Support asks the heat pump(s) for heat now (active with a positive demand). Only this
  // may enter the heating request: an active band without demand must not hold a heating
  // mode with idle heat pumps.
  bool requesting = false;
  float demand_w = 0.0f;
  float feed_forward_w = 0.0f;
  float feedback_w = 0.0f;
};

inline void reset(State& state) { state = State{}; }

inline Output update(State& state, const Input& in) {
  Output out;
  if (!in.allowed || in.heating_units == 0 || !isfinite(in.supply_c)) {
    reset(state);  // fail closed: no unit, no permission or no supply reading
    return out;
  }
  // A low configured water limit pulls the whole band down.
  float stop_c = kStopSupplyC;
  if (isfinite(in.max_supply_c) && in.max_supply_c - kWaterLimitMarginC < stop_c)
    stop_c = in.max_supply_c - kWaterLimitMarginC;
  const float start_c = kStartSupplyC < stop_c - 1.0f ? kStartSupplyC : stop_c - 1.0f;
  const float house_start_c = kHouseStartSupplyC < stop_c - 1.0f ? kHouseStartSupplyC : stop_c - 1.0f;
  const float setpoint_c = kSetpointC < stop_c - 2.0f ? kSetpointC : stop_c - 2.0f;
  if (!state.active) {
    const bool cool_loop = in.supply_c <= start_c;
    const bool house_start = in.house_demand && !in.reading_from_unit && in.supply_c <= house_start_c;
    if (!cool_loop && !house_start) return out;
    state.active = true;
    state.since_ms = in.now_ms;
    state.last_ms = in.now_ms;
    state.integral_w = 0.0f;
  } else if (in.supply_c > stop_c) {
    reset(state);
    return out;
  }

  uint32_t step_ms = static_cast<uint32_t>(in.now_ms - state.last_ms);
  if (step_ms > kMaxStepMs) step_ms = kMaxStepMs;
  state.last_ms = in.now_ms;

  const float error_c = setpoint_c - in.supply_c;
  state.integral_w += kFeedbackGainWPerK / kIntegralTimeS * error_c * (static_cast<float>(step_ms) / 1000.0f);
  if (state.integral_w < kIntegralMinW) state.integral_w = kIntegralMinW;
  if (state.integral_w > kIntegralMaxW) state.integral_w = kIntegralMaxW;

  const uint32_t running_ms = static_cast<uint32_t>(in.now_ms - state.since_ms);
  const float ramp = running_ms >= kFeedbackRampMs ? 1.0f : static_cast<float>(running_ms) / kFeedbackRampMs;
  float feedback_w = ramp * (kFeedbackGainWPerK * error_c + state.integral_w);
  // With house demand the house strategy owns the loop temperature: support only adds
  // the units' own draw and never pulls the heat pump(s) down.
  if (in.house_demand && feedback_w < 0.0f) feedback_w = 0.0f;
  const float feed_forward_w = kFeedForwardPerUnitW * static_cast<float>(in.active_units);

  float demand_w = feed_forward_w + feedback_w;
  const float floor_w = in.house_demand ? 0.0f : kMinimumDemandW;
  if (demand_w < floor_w) demand_w = floor_w;
  if (demand_w > kMaximumDemandW) demand_w = kMaximumDemandW;

  state.requesting = demand_w >= kRequestOnW || (state.requesting && demand_w > 0.0f);
  out.active = true;
  out.requesting = state.requesting;
  out.demand_w = demand_w;
  out.feed_forward_w = feed_forward_w;
  out.feedback_w = feedback_w;
  return out;
}

// A published request counts only while its producer keeps refreshing it.
inline bool request_current(bool active, uint32_t updated_ms, uint32_t now_ms) {
  return active && updated_ms != 0 && static_cast<uint32_t>(now_ms - updated_ms) <= kRequestStaleMs;
}

// Choose one heat pump's level for a support demand. thermal_w[i] is the expected heat
// output at level i + 1 (not finite or <= 0 when unknown or not allowed). Picks the
// lowest level that covers the demand, the highest known level when none does, and
// level 1 without any model. Steps down only when the lower level covers the demand
// with margin, so a demand near a level boundary does not toggle the level.
inline int select_level(float demand_w, const float* thermal_w, int max_level, int current_level) {
  if (!(demand_w > 0.0f) || max_level <= 0) return 0;
  if (max_level > kMaxLevels) max_level = kMaxLevels;
  int highest = 0;
  int needed = 0;
  int needed_with_margin = 0;
  for (int level = 1; level <= max_level; ++level) {
    const float w = thermal_w[level - 1];
    if (!isfinite(w) || w <= 0.0f) continue;
    highest = level;
    if (needed == 0 && w >= demand_w) needed = level;
    if (needed_with_margin == 0 && w >= demand_w * kStepDownMargin) needed_with_margin = level;
  }
  if (highest == 0) return 1;
  if (needed == 0) needed = highest;
  if (needed_with_margin == 0) needed_with_margin = highest;
  if (current_level > needed && current_level <= max_level) {
    const int down = needed_with_margin > needed ? needed_with_margin : needed;
    return current_level < down ? current_level : down;
  }
  return needed;
}

}  // namespace oq_heating_support
