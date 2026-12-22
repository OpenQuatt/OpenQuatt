#pragma once

#include <math.h>
#include <stdint.h>

// Coordination logic for one or more external Quatt Chill room units that share
// the central-heating water loop with the heat pump(s). A Chill cools or heats its
// room and uses the loop as heat sink/source. OpenQuatt is the master: it owns the
// single system mode (heating and cooling are mutually exclusive in the
// supervisory control-mode owner, which is the interlock this logic relies on)
// and decides when each Chill may run.
//
// This header is pure decision logic with no ESPHome dependency, exercised by
// tests/host/oq_chill_coordination_logic_test.cpp. It speaks only an abstract
// command/status contract; the Chill's RS485/Modbus register protocol lives in
// the separate Chill controller firmware and never appears here.

namespace oq_chill {

// System mode as owned by OpenQuatt's supervisory control. Heating and cooling
// never run at once, so a Chill can never cool while the loop is heating.
enum class SystemMode : uint8_t { OFF = 0, HEATING, COOLING };

// Abstract command carried over the link to a Chill controller.
enum class CommandMode : uint8_t { OFF = 0, COOL, HEAT };

// Operator override. AUTO lets the unit cool on its own thermostat when the heat
// pump(s) can support it (and heat-assist when enabled); the others force a mode but
// stay subject to the shared-loop interlock and the loop-temperature limits.
enum class ManualMode : uint8_t { AUTO = 0, OFF, COOL, HEAT };

inline const char* command_mode_name(CommandMode mode) {
  switch (mode) {
    case CommandMode::COOL:
      return "cool";
    case CommandMode::HEAT:
      return "heat";
    case CommandMode::OFF:
    default:
      return "off";
  }
}

// What a Chill controller reports back. link_valid is true only while fresh,
// authenticated status keeps arriving (oq_chill_link::master_link_state), so a
// stale or unverified link presents as link_valid == false and the unit fails closed.
struct ChillStatus {
  bool link_valid = false;
  CommandMode active_mode = CommandMode::OFF;
  float water_out_c = NAN;
  // The loop water as it enters the unit; NAN when the controller does not report it.
  float water_in_c = NAN;
  // Water flows through the unit (its flow switch). The Chill's own pump only runs
  // once the unit is active and the Chill itself waits for flow before starting its
  // compressor (and raises a fault when flow fails), so OpenQuatt never gates the
  // start on it. It does tell whether water_out_c sees the loop (see update_flow_settle).
  bool flow_ok = false;
  bool fault = false;
  // The unit's compressor runs: it moves heat into the loop (cooling) or out of it
  // (heating). Its own thermostat and protections decide that, not OpenQuatt.
  bool running = false;
};

// Re-enable margin after a water-temperature limit stopped a unit, so it does not
// cycle on the boundary (the Chill's compressor has minimum on/off times).
constexpr float kWaterLimitResumeMarginC = 2.0f;

// Heating also stops once the water leaving the unit gets this cold, whatever the heating
// limit is set to: the heating limit watches the loop water entering the unit, and the drop
// across the unit grows as its pump slows down. This keeps the outlet where the lowest
// heating limit used to hold it, clear of freezing in the unit's heat exchanger.
constexpr float kHeatingWaterOutFloorC = 5.0f;

// Which reading guards the loop limits. The unit's own water-out sensor only sees the
// loop once water has flowed through it for a while: its pump runs only while the unit
// is active, standing water in an idle unit drifts to the room temperature, and the
// first readings after the pump starts still show that standing water. OpenQuatt's own
// supply temperature only sees the loop while the loop circulates past it.
constexpr uint32_t kWaterSettleMs = 60000;     // continuous flow before the unit's reading counts
constexpr uint32_t kFlowGraceMs = 15000;       // a settled unit rides out flow-switch dropouts this short
constexpr float kLoopCirculatingLph = 150.0f;  // loop flow before OpenQuatt's supply reading counts
// While nothing circulates, the last circulating supply reading still stands for the loop
// this long (a loop left hot by heating stays hot for a while).
constexpr uint32_t kLoopMemoryMs = 7200000;
// A unit stopped by a limit gets a fresh trial after this long, so a loop that nothing
// circulates (no reading improves) cannot keep it off for good.
constexpr uint32_t kLimitRetryMs = 1800000;

// Continuous-flow tracker for one unit (kept by the caller between decisions).
struct FlowSettle {
  bool flowing = false;
  bool settled = false;
  uint32_t since_ms = 0;
  uint32_t last_flow_ms = 0;
};

// True once the unit's flow has been on for kWaterSettleMs without a break; a settled unit
// stays settled through a flow-switch dropout shorter than kFlowGraceMs.
inline bool update_flow_settle(FlowSettle& state, bool flow_ok, uint32_t now_ms) {
  if (!flow_ok) {
    if (state.settled && static_cast<uint32_t>(now_ms - state.last_flow_ms) < kFlowGraceMs) return true;
    state = FlowSettle{};
    return false;
  }
  if (!state.flowing) {
    state.flowing = true;
    state.since_ms = now_ms;
  }
  state.last_flow_ms = now_ms;
  if (!state.settled && static_cast<uint32_t>(now_ms - state.since_ms) >= kWaterSettleMs) state.settled = true;
  return state.settled;
}

// OpenQuatt's loop reading, shared by every unit (kept by the caller between decisions).
struct LoopMemory {
  bool valid = false;
  bool live = false;  // the value comes from this update, not from memory
  float c = NAN;
  uint32_t ms = 0;
};

// The supply reading while the loop circulates past OpenQuatt's sensor; while nothing
// circulates, the last such reading for kLoopMemoryMs; NAN otherwise.
inline float update_loop_memory(LoopMemory& memory, float supply_c, float flow_lph, uint32_t now_ms) {
  if (isfinite(supply_c) && isfinite(flow_lph) && flow_lph >= kLoopCirculatingLph) {
    memory = LoopMemory{true, true, supply_c, now_ms};
  } else if (memory.valid && static_cast<uint32_t>(now_ms - memory.ms) >= kLoopMemoryMs) {
    memory = LoopMemory{};
  } else {
    memory.live = false;
  }
  return memory.valid ? memory.c : NAN;
}

// Loop reading for heating support. OpenQuatt's supply sensor only sees the loop while its own
// pump circulates; while that stands still (CM0) a heating Chill keeps drawing heat from the
// loop unseen. So: OpenQuatt's supply while its flow is live, else the coldest water entering a
// usable heating unit whose flow has settled (live loop water), else the supply as it reads.
// Without a supply reading at all there is no reading: the unit's water-in only stands in for a
// supply that is known but standing still, never for a missing sensor.
struct SupportLoopReading {
  float c = NAN;
  bool from_unit = false;  // a unit's water-in in a still loop (no heat pump lift in it)
};

inline SupportLoopReading support_loop_reading(bool loop_live, float supply_c, float coldest_unit_water_in_c) {
  if (!isfinite(supply_c)) return {};
  if (loop_live) return {supply_c, false};
  if (isfinite(coldest_unit_water_in_c)) return {coldest_unit_water_in_c, true};
  return {supply_c, false};
}

// What a water limit remembers between decisions (kept by the caller).
struct LimitMemory {
  bool latched = false;
  CommandMode mode = CommandMode::OFF;  // the mode the limit stopped; a latch only holds that mode
  bool unknown = false;                 // stopped for a missing reading: only the retry clears it
  float reference_c = NAN;              // loop reading when the unit's own reading stopped it (NAN: on the loop)
  uint32_t since_ms = 0;                // when the limit first stopped the unit
};

// Per-unit configuration and loop-protection limits. Users may run several
// Chills, so every unit carries its own configuration slot.
struct ChillConfig {
  bool enabled = false;
  bool heat_assist = false;  // reversible Chill may assist heating when allowed
  float cooling_setpoint_c = NAN;
  float heating_setpoint_c = NAN;
  // The Chill is a room unit that uses the shared loop as its heat sink/source:
  // cooling rejects room heat into the loop, heating extracts heat from it. So
  // cooling stops when the loop gets too warm, heating when it gets too cold.
  float water_min_c = 15.0f;  // heating stops once the water entering the unit is this cold
  float water_max_c = 35.0f;  // cooling stops once the water leaving the unit is this warm
};

struct ChillInputs {
  bool support_enabled = true;  // master switch: off keeps every Chill off, manual or not
  SystemMode system_mode = SystemMode::OFF;
  ManualMode manual_mode = ManualMode::AUTO;
  // The heat pump(s) can cool the loop for a Chill: cooling is switched on and its
  // safety floor (dew point) is known. AUTO only lets a Chill cool when this holds.
  bool cooling_support_available = false;
  // OpenQuatt wants to heat the house. Heating has priority over Chill cooling: a
  // cooling Chill would fight the heating and its support request would hold it off.
  // Only visible while the loop does not cool (cooling replaces the heat request).
  bool heating_request = false;
  // OpenQuatt's room is below its setpoint (see update_house_cold). Stands in for the
  // heat request while the loop cools: AUTO does not cool for this unit then.
  bool house_cold = false;
  // This unit cooled with its compressor on a short while ago. Only then is a loop that
  // is too warm its own doing and a reason to ask the heat pump(s) for support.
  bool cooled_recently = false;
  // This unit heated with its compressor on a short while ago. Its draw on the loop then
  // still counts for heating support, so the heat pump does not follow every start and
  // stop of the unit's own compressor.
  bool heated_recently = false;
  bool heating_demand = false;  // heat-assist: the house strategy asks for heat
  uint32_t now_ms = 0;
  LimitMemory limit;  // the previous decisions' water-limit state (hysteresis)
  // The unit's flow has been on for kWaterSettleMs without a break (update_flow_settle):
  // only then does its own water-out reading show the loop.
  bool water_settled = false;
  // OpenQuatt's loop reading (update_loop_memory): NAN when it does not know the loop;
  // loop_live when it is a current reading rather than a remembered one.
  float loop_c = NAN;
  bool loop_live = false;
  ChillStatus status;
  ChillConfig config;
};

enum class WaterSource : uint8_t { NONE = 0, UNIT, LOOP };

struct WaterReading {
  WaterSource source = WaterSource::NONE;
  float c = NAN;
};

inline WaterReading loop_water(const ChillInputs& in) {
  if (isfinite(in.loop_c)) return {WaterSource::LOOP, in.loop_c};
  return {};
}

// The reading that guards a unit's loop limit for a mode. Once its flow has settled, the unit's
// own reading: heating watches the loop water entering the unit (water-in, independent of the
// unit's pump speed; water-out, its coldest point, from a controller that does not report
// water-in), cooling the water leaving it (its warmest point). Water-out must be known either
// way (heating also guards it against freezing): a missing one stays missing and fails closed.
// Before that, OpenQuatt's loop reading, else none.
inline WaterReading limit_water(const ChillInputs& in, CommandMode mode) {
  if (in.water_settled) {
    if (mode == CommandMode::HEAT && isfinite(in.status.water_in_c) && isfinite(in.status.water_out_c))
      return {WaterSource::UNIT, in.status.water_in_c};
    return {WaterSource::UNIT, in.status.water_out_c};
  }
  return loop_water(in);
}

struct ChillCommand {
  CommandMode mode = CommandMode::OFF;
  float setpoint_c = NAN;
  bool enable = false;
};

struct ChillDecision {
  ChillCommand command;
  bool usable = false;
  bool blocked_by_fault = false;
  bool blocked_by_limit = false;           // either limit (see limit_next)
  bool blocked_by_water_too_warm = false;  // cooling: the loop cannot take more heat
  bool blocked_by_water_too_cold = false;  // heating: the loop cannot give more heat
  bool blocked_by_unknown_water = false;   // no valid water reading: limits cannot be checked
  // The heat pump(s) should cool the loop for this unit: it is cooling with its
  // compressor on (rejecting room heat into the loop), or it wants to cool but the
  // loop is too warm. Mirrors how the unit loads the shared loop.
  bool wants_cooling_support = false;
  // The unit is set to heat (running or not, also while the loop is too cold). Heating
  // support keeps the loop warm enough while any unit is.
  bool heating_mode = false;
  // The unit draws heat from the loop: it heats with its compressor on (or did so
  // recently), or it wants to heat but the loop is too cold. Feed-forward for support.
  bool wants_heating_support = false;
  // Water-limit state for the next decision: set by a water limit, cleared once the unit
  // may run again, kept through ticks that are off for other reasons.
  LimitMemory limit_next;
};

// A Chill is usable only when it is configured, its link is fresh and it reports
// no fault. Anything short of that keeps the command OFF.
inline bool usable(const ChillConfig& config, const ChillStatus& status) {
  return config.enabled && status.link_valid && !status.fault;
}

// Decide one Chill's command. Fail closed: any doubt leaves the unit OFF.
inline ChillDecision coordinate_one(const ChillInputs& in) {
  ChillDecision decision;
  decision.limit_next = in.limit;  // an unusable tick (link blip, fault) keeps it
  decision.usable = in.support_enabled && usable(in.config, in.status);
  const bool reporting = in.config.enabled && in.status.link_valid;
  decision.blocked_by_fault = reporting && in.status.fault;
  if (!decision.usable) return decision;

  // Resolve the wanted action from the manual override, else from the system mode.
  CommandMode wanted = CommandMode::OFF;
  float setpoint = NAN;
  switch (in.manual_mode) {
    case ManualMode::OFF:
      break;
    case ManualMode::COOL:
      // Manual cooling is blocked while the loop heats or the house asks for heat
      // (interlock). It does not need heat-pump support: the water limit and the
      // unit's own protections stop it when the loop gets too warm.
      if (in.system_mode != SystemMode::HEATING && !in.heating_request) {
        wanted = CommandMode::COOL;
        setpoint = in.config.cooling_setpoint_c;
      }
      break;
    case ManualMode::HEAT:
      if (in.system_mode != SystemMode::COOLING) {
        wanted = CommandMode::HEAT;
        setpoint = in.config.heating_setpoint_c;
      }
      break;
    case ManualMode::AUTO:
    default:
      // The unit cools on its own room thermostat whenever the heat pump(s) can
      // carry its heat away and the house does not need heating.
      if (in.cooling_support_available && in.system_mode != SystemMode::HEATING && !in.heating_request &&
          !in.house_cold) {
        wanted = CommandMode::COOL;
        setpoint = in.config.cooling_setpoint_c;
      } else if (in.system_mode == SystemMode::HEATING && in.config.heat_assist && in.heating_demand) {
        wanted = CommandMode::HEAT;
        setpoint = in.config.heating_setpoint_c;
      }
      break;
  }
  if (!isfinite(setpoint)) wanted = CommandMode::OFF;
  const bool wants_heat = wanted == CommandMode::HEAT;

  // Loop-temperature limits (limit_water picks the reading). Fail closed on the boundary
  // and on a missing reading from a unit whose flow settled. With no reading at all (the
  // unit idle and OpenQuatt not knowing the loop) a unit that no limit stopped may start:
  // its own reading takes over once its flow settles. A stopped unit resumes only on a
  // current loop reading, back inside by a margin; after a stop on its own reading, the loop
  // reading must also have moved that margin since. Only the retry clears a missing-reading stop.
  if (wanted != CommandMode::OFF) {
    const LimitMemory& memory = in.limit;
    const bool retry_due = memory.latched && static_cast<uint32_t>(in.now_ms - memory.since_ms) >= kLimitRetryMs;
    const bool latched = memory.latched && memory.mode == wanted && !retry_due;
    WaterReading water = limit_water(in, wanted);
    // A stopped unit's own reading (pump overrun, compressor no longer working the water)
    // says nothing about whether it may run again, and a remembered loop reading may predate
    // the stop: it waits for support to circulate the loop past OpenQuatt, or for the retry.
    if (latched) water = in.loop_live ? loop_water(in) : WaterReading{};
    const bool cooling = wanted == CommandMode::COOL;
    bool blocked = false;
    bool unknown = false;
    if (latched && memory.unknown) {
      unknown = true;
    } else if (water.source == WaterSource::NONE) {
      blocked = latched;  // wait for a reading: support or the retry brings one
    } else if (!isfinite(water.c)) {
      unknown = true;
    } else {
      const float margin = latched ? kWaterLimitResumeMarginC : 0.0f;
      blocked = cooling ? water.c >= in.config.water_max_c - margin : water.c <= in.config.water_min_c + margin;
      // A running heating unit: its outlet must stay clear of freezing as well.
      if (!blocked && !cooling && water.source == WaterSource::UNIT && isfinite(in.status.water_out_c))
        blocked = in.status.water_out_c <= kHeatingWaterOutFloorC;
      if (!blocked && latched && isfinite(memory.reference_c)) {
        blocked = cooling ? water.c > memory.reference_c - kWaterLimitResumeMarginC
                          : water.c < memory.reference_c + kWaterLimitResumeMarginC;
      }
    }
    decision.blocked_by_unknown_water = unknown;
    if (blocked) {
      decision.blocked_by_water_too_warm = cooling;
      decision.blocked_by_water_too_cold = !cooling;
    }
    if (blocked || unknown) {
      LimitMemory next = memory;
      if (!latched) {
        next.latched = true;
        next.mode = wanted;
        next.unknown = unknown;
        next.since_ms = in.now_ms;
        // A stop on the unit's own reading is judged later against the current loop reading
        // (a remembered one may be hours old and out of reach for heating support).
        next.reference_c = water.source == WaterSource::UNIT && in.loop_live ? in.loop_c : NAN;
      }
      decision.limit_next = next;
      wanted = CommandMode::OFF;
    } else {
      decision.limit_next = LimitMemory{};  // may run: the limit is cleared
    }
  }
  decision.blocked_by_limit = decision.blocked_by_water_too_warm || decision.blocked_by_water_too_cold;

  if (wanted != CommandMode::OFF) {
    decision.command = {wanted, setpoint, true};
  }
  const bool cooling_now =
      decision.command.mode == CommandMode::COOL && in.status.running && in.status.active_mode == CommandMode::COOL;
  decision.wants_cooling_support = cooling_now || (decision.blocked_by_water_too_warm && in.cooled_recently);
  decision.heating_mode = wants_heat && !decision.blocked_by_unknown_water;
  const bool heating_now =
      decision.command.mode == CommandMode::HEAT && in.status.running && in.status.active_mode == CommandMode::HEAT;
  decision.wants_heating_support = heating_now || (decision.command.mode == CommandMode::HEAT && in.heated_recently) ||
                                   decision.blocked_by_water_too_cold;
  return decision;
}

// A unit that cooled within this window may still ask for support when the loop is too warm.
constexpr uint32_t kCooledRecentlyMs = 600000;

// A unit that heated within this window still counts as drawing heat from the loop.
constexpr uint32_t kHeatedRecentlyMs = 180000;

// OpenQuatt's room counts as cold below its setpoint by this margin, and stays cold until it
// is back at the setpoint. While the loop cools the heat request is not computed, so this is
// what lets heating win back from a Chill's support request (and the hysteresis keeps the
// heat pump from flipping between heating and cooling).
constexpr float kHouseColdMarginC = 0.5f;

inline bool update_house_cold(bool& latched, bool room_valid, float room_c, float setpoint_c) {
  if (!room_valid || !isfinite(room_c) || !isfinite(setpoint_c)) {
    latched = false;  // unknown: the caller withholds support without a valid room reading
    return false;
  }
  if (room_c < setpoint_c - kHouseColdMarginC)
    latched = true;
  else if (room_c >= setpoint_c)
    latched = false;
  return latched;
}

// Cooling support for the heat pump(s), shared by every Chill. Raised as soon as a
// unit wants it; released only after no unit has wanted it for a while, so a Chill
// compressor cycling on its own thermostat does not start and stop the heat pump
// each time. A veto (Chill support off, house heating requested or house cold, heat-pump
// cooling unavailable) drops it at once: heating keeps priority.
constexpr uint32_t kCoolingSupportReleaseMs = 180000;

struct SupportRequest {
  bool active = false;
  uint32_t last_wanted_ms = 0;
};

inline bool update_cooling_support(SupportRequest& state, bool wanted, bool veto, uint32_t now_ms) {
  if (veto) {
    state.active = false;
    return false;
  }
  if (wanted) {
    state.active = true;
    state.last_wanted_ms = now_ms;
  } else if (state.active && static_cast<uint32_t>(now_ms - state.last_wanted_ms) >= kCoolingSupportReleaseMs) {
    state.active = false;
  }
  return state.active;
}

// The on/off button on the controller (oq_chill_link::kFeatureButton). Each new press switches
// the unit's manual mode between OFF and the mode "aan" picks (button_on_mode), so the button and
// OpenQuatt drive the same setting and the last action wins. The controller counts presses from 0 when it
// starts: the first report, a new controller session or a gap in the reports only sets the
// baseline, so a press is never applied late or twice.
struct ButtonTracker {
  bool known = false;
  uint32_t session = 0;
  uint8_t presses = 0;
};

// New presses since the last report (wrapping counter); 0 while it only sets the baseline.
inline uint8_t button_new_presses(ButtonTracker& tracker, uint32_t session, uint8_t presses) {
  if (!tracker.known || session != tracker.session) {
    tracker = ButtonTracker{true, session, presses};
    return 0;
  }
  const uint8_t fresh = static_cast<uint8_t>(presses - tracker.presses);
  tracker.presses = presses;
  return fresh;
}

// The season for the button's "aan": what the house itself last asked for, or the only side that is
// on. It holds while the house asks nothing (a summer evening stays summer) and is kept across
// restarts.
enum class Season : uint8_t { UNKNOWN = 0, HEATING, COOLING };

// How long only heating or only cooling must stay on before that side becomes the season, so a
// thermostat that drops its heating enable for a while does not end winter.
constexpr uint32_t kSeasonSideHoldMs = 12UL * 60UL * 60UL * 1000UL;

// The side that alone is on: only while OpenQuatt runs and both enable sources are valid (an
// invalid source says nothing about the season), with exactly one of heating and cooling selected.
inline Season season_alone(bool sources_valid, bool heating_on, bool cooling_on) {
  if (!sources_valid || heating_on == cooling_on) return Season::UNKNOWN;
  return heating_on ? Season::HEATING : Season::COOLING;
}

// Which side alone is on (season_alone), and since when (update_season).
struct SeasonSide {
  Season side = Season::UNKNOWN;
  uint32_t since_ms = 0;
};

// The season after this coordination round, from the house's own requests only: a Chill's heating
// or cooling support also runs the loop (CM2-4, CM5), but must not turn July into winter for the
// other Chill. Heat first, as in coordinate_one. A side that has been on alone (season_alone) for
// kSeasonSideHoldMs is the season even while the house asks nothing (heating switched off in May
// ends winter).
inline Season update_season(Season season, SeasonSide& side, bool house_heat_request, bool house_cool_request,
                            Season alone, uint32_t now_ms) {
  if (alone != side.side) side = SeasonSide{alone, now_ms};
  if (house_heat_request) return Season::HEATING;
  if (house_cool_request) return Season::COOLING;
  if (alone != Season::UNKNOWN && static_cast<uint32_t>(now_ms - side.since_ms) >= kSeasonSideHoldMs) return alone;
  return season;
}

// What the house allows now, for the mode "aan" picks. The blocks are coordinate_one's interlocks
// for manual cooling and heating, plus the side that is off while the other alone is on
// (season_alone), so the mode "aan" picks can run and never uses a side that is switched off.
struct ButtonSeason {
  bool prefer_cool = false;   // the season is COOLING
  bool cool_blocked = false;  // the loop heats, the house asks for heat, or only heating is on
  bool heat_blocked = false;  // the loop cools, or only cooling is on
};

// The mode "aan" switches the unit to: this season's cooling or heating choice (`last_on`; a new
// season clears it) while the house allows it; otherwise the mode it does allow, and without a
// choice cooling when `prefer_cool`, heating otherwise. Never AUTO: auto can leave the unit idle for
// months, and "aan" must start it.
inline ManualMode button_on_mode(ManualMode last_on, const ButtonSeason& season) {
  if (last_on == ManualMode::COOL && !season.cool_blocked) return last_on;
  if (last_on == ManualMode::HEAT && !season.heat_blocked) return last_on;
  if (season.heat_blocked) return ManualMode::COOL;
  if (season.cool_blocked) return ManualMode::HEAT;
  return season.prefer_cool ? ManualMode::COOL : ManualMode::HEAT;
}

// How long the app may still send the mode "aan" published before (its state can lag a moment).
constexpr uint32_t kButtonOfferGraceMs = 10000;

// Whether the select going from `before` to `chosen` is a cooling or heating choice to remember for
// "aan" (`last_on`). `offered` is the mode "aan" offers (button_on_mode, as published for the button
// and the app's Aan), `offered_before` the one it offered until less than kButtonOfferGraceMs ago
// (AUTO when none). "Aan" itself goes from OFF to an offer; when that differs from `last_on`, it was
// only picked for the house or the season, and the earlier choice stays.
inline bool button_remember(ManualMode before, ManualMode chosen, ManualMode last_on, ManualMode offered,
                            ManualMode offered_before = ManualMode::AUTO) {
  if (chosen != ManualMode::COOL && chosen != ManualMode::HEAT) return false;
  if (before != ManualMode::OFF) return true;
  const bool aan = chosen == offered || chosen == offered_before;
  return !aan || chosen == last_on;
}

// button_remember on the stored values (select index, restore global; ManualMode order, anything
// else counts as AUTO): the "aan" mode to keep after the select went from `before` to `chosen`.
inline int button_last_on_after(int before, int chosen, int last_on, int offered, int offered_before = 0) {
  const auto mode = [](int value) {
    return value >= 0 && value <= 3 ? static_cast<ManualMode>(value) : ManualMode::AUTO;
  };
  return button_remember(mode(before), mode(chosen), mode(last_on), mode(offered), mode(offered_before)) ? chosen
                                                                                                         : last_on;
}

// The manual mode after `presses` new presses: an odd count switches it. Any mode but OFF counts
// as on and goes to OFF; OFF goes to `on_mode` (button_on_mode).
inline ManualMode button_toggle(ManualMode current, ManualMode on_mode, uint8_t presses) {
  if (presses % 2 == 0) return current;
  if (current != ManualMode::OFF) return ManualMode::OFF;
  return on_mode;
}

// Fleet roll-up across every configured Chill, for status and dispatch overview.
struct FleetStatus {
  uint8_t configured = 0;
  uint8_t usable = 0;
  uint8_t cooling = 0;
  uint8_t heating = 0;
  uint8_t faulted = 0;
  bool any_usable = false;
};

// Fold one unit into the fleet roll-up. Call once per configured slot.
inline void fleet_observe(FleetStatus& fleet, const ChillInputs& in) {
  if (in.config.enabled) fleet.configured++;
  if (in.config.enabled && in.status.link_valid && in.status.fault) fleet.faulted++;
  if (usable(in.config, in.status)) {
    fleet.usable++;
    fleet.any_usable = true;
  }
  if (in.status.active_mode == CommandMode::COOL) fleet.cooling++;
  if (in.status.active_mode == CommandMode::HEAT) fleet.heating++;
}

// Why the heat pump(s) run while Chills are active, for the overview. Status only: it
// steers nothing. CHILL_ONLY: the heat pumps run for the Chills alone (heating support
// without house demand, or cooling support without the house's own cooling request).
// WITH_HOUSE: they run for the house while a Chill heats or cools along. A heat pump that
// runs for neither (a minimum-runtime tail, a manual service request) shows NONE.
enum class HeatPumpHelp : uint8_t { NONE = 0, CHILL_ONLY, WITH_HOUSE };

struct HeatPumpHelpInput {
  bool support_enabled = false;      // Chill support switched on
  bool heat_pump_running = false;    // a heat pump has a request after every gate
  bool loop_cooling = false;         // the loop cools (else it heats or idles)
  bool heating_for_support = false;  // the heating request runs for heating support alone
  bool house_heating = false;        // the house's own heat request
  bool cooling_support = false;      // the Chills' cooling-support request is on
  bool house_cooling = false;        // the house's own cooling request (without support)
  uint8_t heating_units = 0;         // Chills that report heating
  uint8_t cooling_units = 0;         // Chills that report cooling
};

inline HeatPumpHelp heat_pump_help(const HeatPumpHelpInput& in) {
  if (!in.support_enabled || !in.heat_pump_running) return HeatPumpHelp::NONE;
  if (in.loop_cooling) {
    if (in.cooling_support && !in.house_cooling) return HeatPumpHelp::CHILL_ONLY;
    return in.house_cooling && in.cooling_units > 0 ? HeatPumpHelp::WITH_HOUSE : HeatPumpHelp::NONE;
  }
  if (in.heating_for_support) return HeatPumpHelp::CHILL_ONLY;
  return in.house_heating && in.heating_units > 0 ? HeatPumpHelp::WITH_HOUSE : HeatPumpHelp::NONE;
}

// Hookup check (status only, it steers nothing). A unit's inlet belongs on the supply and its
// outlet on the return. Hooked up the other way round it still runs: its own pump draws return
// water and pushes it into the supply, against OpenQuatt's pump(s). The water entering the unit
// gives it away while OpenQuatt circulates with a clear spread between supply and return: it
// sits near the supply when hooked up right and near the return when reversed.
constexpr float kHookupMinSpreadK = 2.0f;      // |supply - return| needed to judge
constexpr float kHookupReversedBelow = 0.35f;  // water-in position: 0 = return, 1 = supply
constexpr float kHookupRightAbove = 0.65f;     // in between proves nothing either way
constexpr uint32_t kHookupConfirmMs = 600000;  // evidence one way this long flips the verdict
constexpr uint32_t kHookupMaxStepMs = 30000;   // longest gap between updates that still counts

struct HookupInput {
  // The unit's flow has settled (live loop water at its inlet) and OpenQuatt's own pump
  // circulates (its supply and return readings see the loop).
  bool judge = false;
  float supply_c = NAN;
  float return_c = NAN;
  float water_in_c = NAN;
};

// Kept by the caller between updates.
struct HookupMemory {
  bool reversed = false;
  bool updated = false;
  uint32_t last_ms = 0;
  uint32_t pending_ms = 0;  // evidence against the current verdict, summed
};

// True while the unit looks hooked up the other way round. Inconclusive readings keep the
// verdict and the evidence gathered so far; evidence for the current verdict clears it.
inline bool update_hookup(HookupMemory& memory, const HookupInput& in, uint32_t now_ms) {
  uint32_t step = 0;
  if (memory.updated) {
    step = static_cast<uint32_t>(now_ms - memory.last_ms);
    if (step > kHookupMaxStepMs) step = kHookupMaxStepMs;
  }
  memory.updated = true;
  memory.last_ms = now_ms;
  if (!in.judge || !isfinite(in.supply_c) || !isfinite(in.return_c) || !isfinite(in.water_in_c)) return memory.reversed;
  const float spread = in.supply_c - in.return_c;
  if (fabsf(spread) < kHookupMinSpreadK) return memory.reversed;
  const float position = (in.water_in_c - in.return_c) / spread;
  if (position >= kHookupReversedBelow && position <= kHookupRightAbove) return memory.reversed;
  const bool looks_reversed = position < kHookupReversedBelow;
  if (looks_reversed == memory.reversed) {
    memory.pending_ms = 0;
    return memory.reversed;
  }
  memory.pending_ms += step;
  if (memory.pending_ms >= kHookupConfirmMs) {
    memory.reversed = looks_reversed;
    memory.pending_ms = 0;
  }
  return memory.reversed;
}

// Published values (wire strings the web app compares against; never translated).
inline const char* heat_pump_help_name(HeatPumpHelp help) {
  switch (help) {
    case HeatPumpHelp::CHILL_ONLY:
      return "alleen chill";
    case HeatPumpHelp::WITH_HOUSE:
      return "met huis";
    default:
      return "geen";
  }
}

}  // namespace oq_chill
