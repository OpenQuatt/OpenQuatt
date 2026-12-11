#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "oq_heat_intent_logic.h"

namespace oq_power_house_run_extension {

enum class Phase : uint8_t {
  INACTIVE = 0,
  RUNNING = 1,
  EXTENDING = 2,
  COMFORT_STOP = 3,
  WAIT_WARM_RESTART = 4,
  WARM_RESTART = 5,
};

constexpr float kRestartHysteresisC = 0.2f;
constexpr float kWaterLimitFloorGate = 0.999f;

struct Input {
  bool cycle_active = false;
  bool actual_heating_active = false;
  bool inputs_valid = false;
  bool heating_allowed = false;
  float room_c = NAN;
  float setpoint_c = NAN;
  float base_requested_w = 0.0f;
  float minimum_viable_w = NAN;
  int minimum_viable_level = 0;
  float water_limit_factor = NAN;
  // Optional user switch, last so existing aggregate initialisers stay valid.
  // true keeps the v0.59 always-on behaviour.
  bool enabled = true;
};

struct Tuning {
  float stop_margin_c = 0.5f;
  float restart_cooldown_c = kRestartHysteresisC;
  float room_resume_delta_c = 0.1f;
};

struct State {
  Phase phase = Phase::INACTIVE;
  float last_setpoint_c = NAN;
  bool cycle_armed = false;
  bool stop_at_setpoint = false;
};

struct Decision {
  State next;
  bool force_comfort_stop = false;
  bool warm_restart_intent = false;
  bool floor_active = false;
  float floor_w = 0.0f;
  float comfort_stop_c = NAN;
  float warm_restart_c = NAN;
};

inline float apply_to_request(const Decision& decision, float base_requested_w) {
  if (decision.force_comfort_stop) return 0.0f;
  return decision.floor_active ? std::max(base_requested_w, decision.floor_w) : base_requested_w;
}

inline float apply_to_boiler_request(const Decision& decision, float base_requested_w, bool room_inputs_valid,
                                     float room_c, float setpoint_c) {
  if (!room_inputs_valid) return 0.0f;
  if (!decision.force_comfort_stop) return base_requested_w;
  // Allow a restart delay caused by the compressor stop itself to pass the
  // house demand through. The room must already be cold enough to restart.
  return std::isfinite(decision.warm_restart_c) && room_c <= decision.warm_restart_c && room_c <= setpoint_c
             ? base_requested_w
             : 0.0f;
}

inline const char* phase_name(Phase phase) {
  switch (phase) {
    case Phase::INACTIVE:
      return "inactive";
    case Phase::RUNNING:
      return "normal";
    case Phase::EXTENDING:
      return "extending";
    case Phase::COMFORT_STOP:
      return "comfort_stop";
    case Phase::WAIT_WARM_RESTART:
      return "wait_warm_restart";
    case Phase::WARM_RESTART:
      return "warm_restart";
  }
  return "inactive";
}

inline bool pmin_valid(float minimum_viable_w) { return std::isfinite(minimum_viable_w) && minimum_viable_w > 0.0f; }

inline bool water_floor_allowed(float water_limit_factor) {
  return std::isfinite(water_limit_factor) && water_limit_factor >= kWaterLimitFloorGate;
}

inline State reset_state() { return {}; }

inline bool setpoint_dropped(float setpoint_c, float previous_setpoint_c) {
  return std::isfinite(setpoint_c) && std::isfinite(previous_setpoint_c) && setpoint_c < previous_setpoint_c - 0.01f;
}

inline bool pending_setpoint_restart_blocked(const State& state, bool room_inputs_valid, float room_c, float setpoint_c,
                                             const Tuning& tuning) {
  if (state.phase != Phase::WARM_RESTART || !state.stop_at_setpoint) return false;
  if (!room_inputs_valid || !std::isfinite(room_c) || !std::isfinite(setpoint_c) || room_c >= setpoint_c) return true;
  if (!setpoint_dropped(setpoint_c, state.last_setpoint_c)) return false;
  const float cooldown_c = std::isfinite(tuning.restart_cooldown_c) ? tuning.restart_cooldown_c : kRestartHysteresisC;
  return room_c >
         std::max(setpoint_c - cooldown_c, oq_heat_intent::room_cold_edge_c(setpoint_c, tuning.room_resume_delta_c));
}

inline float compute_house_deficit_w(float base_capped_w, float capacity_w, bool output_valid,
                                     float fallback_deficit_w) {
  if (std::isfinite(base_capped_w) && std::isfinite(capacity_w) && output_valid) {
    return std::max(0.0f, base_capped_w - capacity_w);
  }
  return fallback_deficit_w;
}

inline bool compute_house_saturated(float base_capped_w, float house_deficit_w) {
  return std::isfinite(base_capped_w) && base_capped_w > 0.0f && std::isfinite(house_deficit_w) &&
         house_deficit_w > 0.0f;
}

inline Decision evaluate(const Input& in, const Tuning& tuning, State state) {
  Decision out;
  const float stop_margin_c = std::isfinite(tuning.stop_margin_c) ? tuning.stop_margin_c : 0.5f;
  const float hysteresis_c = std::isfinite(tuning.restart_cooldown_c) ? tuning.restart_cooldown_c : kRestartHysteresisC;
  // Extra heat above the room target is only useful at the lowest physical
  // level. A higher minimum (e.g. after a frequency exclusion) may still serve real
  // demand, but must not fill the optional extension margin at that power.
  // Retain the earlier stop through spin-down and restart waiting, including
  // loss of Pmin or a return to F1, so neither can bypass its hysteresis.
  const bool comfort_hold = state.phase == Phase::COMFORT_STOP || state.phase == Phase::WAIT_WARM_RESTART ||
                            state.phase == Phase::WARM_RESTART;
  const bool elevated_minimum = in.minimum_viable_level > 1 && pmin_valid(in.minimum_viable_w) &&
                                std::isfinite(in.base_requested_w) && in.base_requested_w < in.minimum_viable_w;
  const bool stop_at_setpoint = elevated_minimum || (state.stop_at_setpoint && comfort_hold);
  const float comfort_stop_c =
      std::isfinite(in.setpoint_c) ? in.setpoint_c + (stop_at_setpoint ? 0.0f : stop_margin_c) : NAN;
  const float cold_edge_c = oq_heat_intent::room_cold_edge_c(in.setpoint_c, tuning.room_resume_delta_c);
  // Extension may delay a restart inside the comfort zone, never below its cold edge.
  const float warm_restart_c = std::isfinite(comfort_stop_c) && std::isfinite(cold_edge_c)
                                   ? std::max(comfort_stop_c - hysteresis_c, cold_edge_c)
                                   : NAN;
  out.comfort_stop_c = comfort_stop_c;
  out.warm_restart_c = warm_restart_c;

  const bool room_finite = std::isfinite(in.room_c) && std::isfinite(in.setpoint_c);
  const bool thresholds_finite = std::isfinite(comfort_stop_c) && std::isfinite(warm_restart_c);
  const bool usable = in.inputs_valid && in.heating_allowed && room_finite && thresholds_finite;

  // Setpoint tracking: a relevant drop cancels a pending warm restart intent.
  const bool setpoint_drop = setpoint_dropped(in.setpoint_c, state.last_setpoint_c);
  State next = state;
  next.stop_at_setpoint = stop_at_setpoint;

  // Disabled: no minimum-power floor, no comfort stop and no restart latch.
  // Normal Power House demand alone decides when to start and stop.
  if (!in.enabled) {
    next.phase = Phase::INACTIVE;
    next.cycle_armed = false;
    next.stop_at_setpoint = false;
    if (std::isfinite(in.setpoint_c)) next.last_setpoint_c = in.setpoint_c;
    // Publish no thresholds that the control does not use.
    out.comfort_stop_c = NAN;
    out.warm_restart_c = NAN;
    out.next = next;
    return out;
  }

  // Arming: only a confirmed normal heating run arms a #608 cycle.
  // An idle heat pump must not be started by run extension.
  const bool phase_can_arm =
      state.phase == Phase::INACTIVE || state.phase == Phase::RUNNING || state.phase == Phase::EXTENDING;
  if (phase_can_arm && in.cycle_active && in.actual_heating_active && in.inputs_valid && in.heating_allowed) {
    next.cycle_armed = true;
  }

  // Fail closed on stale/invalid inputs or when heating is no longer permitted.
  // Cancel extra heat, but retain an existing comfort stop across input loss.
  if (!in.inputs_valid || !in.heating_allowed) {
    const bool preserve_stop = state.phase == Phase::COMFORT_STOP || state.phase == Phase::WAIT_WARM_RESTART ||
                               (state.stop_at_setpoint && state.phase == Phase::WARM_RESTART) ||
                               (setpoint_drop && !in.actual_heating_active);
    next.phase = preserve_stop ? Phase::WAIT_WARM_RESTART : Phase::INACTIVE;
    if (state.phase == Phase::COMFORT_STOP && in.actual_heating_active) next.phase = Phase::COMFORT_STOP;
    next.cycle_armed = false;
    out.force_comfort_stop = preserve_stop;
    out.next = next;
    return out;
  }

  const bool floor_candidate =
      usable && next.cycle_armed && pmin_valid(in.minimum_viable_w) && water_floor_allowed(in.water_limit_factor);
  const bool room_below_stop = room_finite && thresholds_finite && (in.room_c < comfort_stop_c);
  const bool room_at_stop = room_finite && thresholds_finite && (in.room_c >= comfort_stop_c);
  const bool room_ready_restart = room_finite && thresholds_finite && (in.room_c <= warm_restart_c);
  if (std::isfinite(in.setpoint_c)) next.last_setpoint_c = in.setpoint_c;

  // A fresh cycle has no comfort stop to resume. Still process a real setback
  // after input loss, even if the old run's arming was already cancelled.
  if (!in.actual_heating_active && ((next.cycle_armed && room_at_stop) || (setpoint_drop && !room_ready_restart))) {
    next.phase = Phase::WAIT_WARM_RESTART;
    if (setpoint_drop) next.cycle_armed = false;
    out.force_comfort_stop = true;
    out.next = next;
    return out;
  }

  switch (state.phase) {
    case Phase::INACTIVE: {
      if (next.cycle_armed && room_at_stop) {
        next.phase = Phase::COMFORT_STOP;
        if (setpoint_drop) next.cycle_armed = false;
        out.force_comfort_stop = true;
        break;
      }
      if (!next.cycle_armed || !in.cycle_active) {
        next.phase = Phase::INACTIVE;
        if (!in.cycle_active) next.cycle_armed = false;
        break;
      }
      if (floor_candidate && in.base_requested_w < in.minimum_viable_w && room_below_stop) {
        next.phase = Phase::EXTENDING;
        out.floor_active = true;
        out.floor_w = in.minimum_viable_w;
      } else {
        next.phase = Phase::RUNNING;
      }
      break;
    }
    case Phase::RUNNING: {
      if (!in.cycle_active) {
        // A stopped run must cool to the same restart temperature before normal
        // demand may start again, regardless of whether it stopped at the
        // comfort threshold or for an ordinary drop in house demand.
        next.phase = Phase::WAIT_WARM_RESTART;
        next.cycle_armed = false;
        out.force_comfort_stop = true;
        break;
      }
      if (room_at_stop) {
        next.phase = Phase::COMFORT_STOP;
        if (setpoint_drop) next.cycle_armed = false;
        out.force_comfort_stop = true;
        break;
      }
      if (floor_candidate && in.base_requested_w < in.minimum_viable_w && room_below_stop) {
        next.phase = Phase::EXTENDING;
        out.floor_active = true;
        out.floor_w = in.minimum_viable_w;
      } else {
        next.phase = Phase::RUNNING;
      }
      break;
    }
    case Phase::EXTENDING: {
      if (!in.cycle_active) {
        next.phase = Phase::WAIT_WARM_RESTART;
        next.cycle_armed = false;
        out.force_comfort_stop = true;
        break;
      }
      if (room_at_stop) {
        next.phase = Phase::COMFORT_STOP;
        if (setpoint_drop) next.cycle_armed = false;
        out.force_comfort_stop = true;
        break;
      }
      // Water limiter or missing Pmin must never be overruled: fall back to normal.
      if (!floor_candidate) {
        next.phase = Phase::RUNNING;
        break;
      }
      if (in.base_requested_w >= in.minimum_viable_w) {
        next.phase = Phase::RUNNING;
        break;
      }
      if (!room_below_stop) {
        next.phase = Phase::COMFORT_STOP;
        out.force_comfort_stop = true;
        break;
      }
      next.phase = Phase::EXTENDING;
      out.floor_active = true;
      out.floor_w = in.minimum_viable_w;
      break;
    }
    case Phase::COMFORT_STOP: {
      // Latched: the runtime zeroes the normal space-heating request and the
      // central stop/postflow logic handles the compressor stop. Stay here
      // while the compressor is still active so a 0.1 K quantised dip just
      // below the stop (e.g. 21.0 -> 20.9 C) cannot abort the stop and bypass
      // the 0.2 K restart hysteresis. Only once the run has actually stopped
      // do we wait for a warm restart.
      out.force_comfort_stop = true;
      if (setpoint_drop) next.cycle_armed = false;
      if (in.actual_heating_active) {
        next.phase = Phase::COMFORT_STOP;
      } else {
        // A setback cancels the old cycle's extra heat, not the temperature
        // gate for ordinary house demand. Keep waiting without re-arming it.
        next.phase = Phase::WAIT_WARM_RESTART;
      }
      break;
    }
    case Phase::WAIT_WARM_RESTART: {
      if (setpoint_drop) {
        next.cycle_armed = false;
      }
      // Room pushed back above the stop while the compressor runs: re-latch
      // the comfort stop instead of waiting.
      if (room_at_stop && in.actual_heating_active) {
        next.phase = Phase::COMFORT_STOP;
        out.force_comfort_stop = true;
        break;
      }
      // An unexpectedly running compressor above the restart threshold must
      // not lift the hysteresis: keep suppressing until it stops or the room
      // reaches the restart threshold. Only a run at/below the restart
      // threshold (e.g. after a setpoint raise shifted the thresholds) may be
      // accepted as a normal takeover.
      if (in.cycle_active && in.actual_heating_active) {
        if (room_ready_restart) {
          next.phase = Phase::RUNNING;
        } else {
          next.phase = Phase::WAIT_WARM_RESTART;
          out.force_comfort_stop = true;
        }
        break;
      }
      if (room_ready_restart && !next.cycle_armed) {
        // Release normal demand only; a cancelled cycle grants no Pmin floor
        // or warm-restart intent after the room has cooled down.
        next.phase = Phase::INACTIVE;
        break;
      }
      if (room_ready_restart && in.base_requested_w > 0.0f) {
        next.phase = Phase::WARM_RESTART;
        out.warm_restart_intent = true;
        // Temporarily request at least Pmin so the existing low-load logic can
        // actually start the compressor when base demand is below Pmin.
        if (floor_candidate && in.base_requested_w < in.minimum_viable_w) {
          out.floor_active = true;
          out.floor_w = in.minimum_viable_w;
        }
      } else {
        // Suppress the normal space-heating request until the room cooled down
        // to the restart threshold. Passing base_requested_w through here would
        // let the normal start logic restart above the hysteresis, e.g. at
        // 20.9 C with 2000 W of modelled demand while the restart is at 20.8 C.
        next.phase = Phase::WAIT_WARM_RESTART;
        out.force_comfort_stop = true;
      }
      break;
    }
    case Phase::WARM_RESTART: {
      if (setpoint_drop) {
        next.phase = room_ready_restart ? Phase::INACTIVE : Phase::WAIT_WARM_RESTART;
        next.cycle_armed = false;
        out.force_comfort_stop = !room_ready_restart;
        break;
      }
      // Run confirmed: hand back to normal demand plus optional floor. Once the
      // new run is actually going, base == 0 may extend again via EXTENDING.
      if (in.cycle_active && in.actual_heating_active) {
        out.warm_restart_intent = true;
        if (room_at_stop) {
          next.phase = Phase::COMFORT_STOP;
          out.force_comfort_stop = true;
          out.floor_active = false;
          out.floor_w = 0.0f;
        } else if (floor_candidate && in.base_requested_w < in.minimum_viable_w && room_below_stop) {
          next.phase = Phase::EXTENDING;
          out.floor_active = true;
          out.floor_w = in.minimum_viable_w;
        } else {
          next.phase = Phase::RUNNING;
        }
        break;
      }
      // Not yet restarted (e.g. minimum off-time / re-entry block): the warm
      // restart only exists while the house actually needs heat. If base demand
      // falls back to zero before the compressor runs again, drop the intent
      // and the floor instead of forcing Pmin into a start.
      if (in.base_requested_w <= 0.0f) {
        next.phase = Phase::WAIT_WARM_RESTART;
        out.warm_restart_intent = false;
        out.floor_active = false;
        out.floor_w = 0.0f;
        break;
      }
      out.warm_restart_intent = true;
      // Keep intent across sensor jitter: do not flap on room noise once warm
      // restart is active. Only a comfort stop, lost house demand, a setpoint
      // drop or reset clears it.
      if (room_at_stop) {
        next.phase = Phase::COMFORT_STOP;
        out.force_comfort_stop = true;
        out.floor_active = false;
        out.floor_w = 0.0f;
        break;
      }
      next.phase = Phase::WARM_RESTART;
      if (floor_candidate && in.base_requested_w < in.minimum_viable_w) {
        out.floor_active = true;
        out.floor_w = in.minimum_viable_w;
      }
      break;
    }
  }

  out.next = next;
  return out;
}

inline const char* status_value(const Decision& decision, bool blocked) {
  if (blocked) return "blocked";
  return phase_name(decision.next.phase);
}

}  // namespace oq_power_house_run_extension
