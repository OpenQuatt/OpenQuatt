#include "oq_boiler_cm3_opentherm.h"

namespace oq_boiler_cm3_opentherm {
namespace {

// The startup headroom and timing are provisional until checked against real
// boilers. ID15 describes steady modulation, not the ignition power.
constexpr float kPreferredStartExtraRiseC = 12.0f;
constexpr float kMinimumStartExtraRiseC = 3.0f;
constexpr float kStartAboveOutletC = 4.0f;
constexpr float kWaterLimitReserveC = 2.0f;
constexpr float kDoseStartTsetReserveC = 6.0f;
constexpr float kDoseStartSupplyReserveC = 12.0f;
constexpr float kDoseRetryExtraReserveC = 2.0f;
constexpr float kOutletCutoffReserveC = 1.0f;
constexpr uint32_t kIgnitionTimeoutMs = 150000;
constexpr uint32_t kStableFlameMs = 60000;
constexpr uint32_t kDoseMinimumMs = 180000;
constexpr uint32_t kDoseStartConfirmationMs = 30000;
constexpr uint32_t kDoseEntryConfirmationMs = 60000;
constexpr float kDoseEntryMarginFraction = 0.15f;
constexpr float kDoseEntryMaximumMarginW = 750.0f;
constexpr uint32_t kFailedStartRestMs = 360000;
constexpr uint32_t kFlowConfirmationMs = 15000;
constexpr uint32_t kResidualHeatMs = 90000;
constexpr uint32_t kMaximumTickGapMs = 15000;
constexpr float kTargetRampCPerSecond = 0.1f;
constexpr float kDoseTargetRampCPerSecond = 0.3f;
constexpr float kDoseTargetBelowOutletC = 2.0f;

}  // namespace

void Control::withdraw_output() {
  // A temporary pause or link outage does not change the selected boiler.
  const bool managed = managed_;
  const bool dose_retry_needs_margin = dose_retry_needs_margin_;
  *this = {};
  managed_ = managed;
  dose_retry_needs_margin_ = dose_retry_needs_margin;
}

Decision Control::tick(const Inputs& in) {
  const float minimum_w = nominal_minimum_w(in.capacity_kw, in.minimum_modulation_pct);
  const bool telemetry_valid = in.status_valid && isfinite(minimum_w) && isfinite(in.inlet_c) &&
                               isfinite(in.outlet_c) && isfinite(in.flow_lph) && isfinite(in.maximum_water_c) &&
                               isfinite(in.water_cp_j_per_kgk);
  if (in.heat_requested && isfinite(in.ordinary_target_c)) ordinary_target_c_ = in.ordinary_target_c;
  // Boilers without this telemetry can use the ordinary controller. Once CM3
  // has taken over, require fresh feedback to run under this policy.
  managed_ |= in.heat_requested && telemetry_valid;
  if (!managed_) return {};

  const uint32_t elapsed_ms = have_tick_ ? in.now_ms - previous_tick_ms_ : 0;
  previous_tick_ms_ = in.now_ms;
  have_tick_ = true;
  if (retry_ == Retry::AwaitFlowConfirmation) {
    if (in.now_ms - failed_at_ms_ > kFlowConfirmationMs) {
      retry_ = Retry::Rest;
    } else if (in.flow_loss_confirmed) {
      retry_ = Retry::Ready;
    }
  }
  if (isfinite(in.setpoint_c)) {
    if (isfinite(setpoint_c_) && in.setpoint_c < setpoint_c_ - 0.05f) {
      waiting_for_setpoint_command_ = true;
      // Dispatch may still publish a pre-reduction strategy frame on its
      // next tick. Require a fresh calculation after observing the change.
      setpoint_reduced_at_ms_ = in.now_ms;
    }
    setpoint_c_ = in.setpoint_c;
  }
  if (waiting_for_setpoint_command_ &&
      oq_boiler::timestamp_is_strictly_newer(in.command_updated_at_ms, setpoint_reduced_at_ms_)) {
    waiting_for_setpoint_command_ = false;
  }
  const bool room_below_target = isfinite(in.room_c) && isfinite(in.setpoint_c) && in.room_c < in.setpoint_c;
  const bool below_minimum = in.requested_power_w < minimum_w;

  if (!in.flow_sufficient) {
    energy_ws_ = 0.0f;
    return stop("insufficient flow");
  }
  if (!telemetry_valid && (in.heat_requested || in.minimum_on_active)) {
    discard_credit();
    return stop("telemetry unavailable", false, oq_boiler::BLOCK_CM3_OPENTHERM_TELEMETRY_UNAVAILABLE);
  }
  if (elapsed_ms > kMaximumTickGapMs || in.dhw_active || in.fault_active) {
    discard_credit();
    return stop(in.fault_active ? "boiler fault" : in.dhw_active ? "domestic hot water" : "controller tick gap");
  }

  const float ceiling_c = in.maximum_water_c - kWaterLimitReserveC;
  const float outlet_cutoff_c = in.maximum_water_c - kOutletCutoffReserveC;
  if (running_ && in.outlet_c >= outlet_cutoff_c) return failed(in.now_ms, "outlet temperature limit");

  const float conductance_w_per_k = in.flow_lph * in.water_cp_j_per_kgk / 3600.0f;
  const float stable_minimum_c = in.inlet_c + minimum_w / conductance_w_per_k;
  const float minimum_ignition_c = fmaxf(stable_minimum_c + kMinimumStartExtraRiseC, in.outlet_c + kStartAboveOutletC);
  // Ignition can deliver more heat than ID15's steady minimum or TSet imply.
  // A low-load dose can wait for the supply to cool and use a lower boost.
  const float dose_start_ceiling_c = in.maximum_water_c - kDoseStartTsetReserveC;
  const float dose_supply_ceiling_c = in.maximum_water_c - kDoseStartSupplyReserveC;
  const bool dose_start_ready =
      isfinite(in.supply_c) && in.supply_c <= dose_supply_ceiling_c && minimum_ignition_c <= dose_start_ceiling_c;
  // An aborted start can be followed by the same small margin while CH is off.
  // Require additional room to start again while keeping the usual limits during ignition.
  const bool dose_retry_ready =
      !dose_retry_needs_margin_ || (in.supply_c <= dose_supply_ceiling_c - kDoseRetryExtraReserveC &&
                                    minimum_ignition_c <= dose_start_ceiling_c - kDoseRetryExtraReserveC);
  const bool stop_requested =
      !in.heat_requested || waiting_for_setpoint_command_ || (below_minimum && !room_below_target);
  // Confirm the thermal margin before sending CH, even while heat credit or
  // the minimum off-time is still pending.
  if (running_ || !below_minimum || !dose_start_ready || !dose_retry_ready || stop_requested || in.defrost_active ||
      in.flame_on) {
    dose_start_ready_since_ms_.reset();
  } else if (!dose_start_ready_since_ms_) {
    dose_start_ready_since_ms_ = in.now_ms;
  }
  if (stop_requested) {
    energy_ws_ = 0.0f;
    dose_entry_since_ms_.reset();
  }
  // An ignition can still be pending while CH is held for minimum-on time.
  // Keep a dose's start limits if demand changes before the flame is reported.
  if (running_ && !flame_seen_ && !in.flame_on && (dose_active_ || (below_minimum && in.requested_power_w > 0.0f))) {
    if (!dose_start_ready) {
      // Missing supply data stops ignition but does not show that the water was too warm.
      dose_retry_needs_margin_ |=
          (isfinite(in.supply_c) && in.supply_c > dose_supply_ceiling_c) || minimum_ignition_c > dose_start_ceiling_c;
      return stop("ignition headroom lost", false, oq_boiler::BLOCK_CM3_OPENTHERM_START_HEADROOM);
    }
    target_c_ = fminf(target_c_, dose_start_ceiling_c);
    dose_active_ = true;
  }
  if (stop_requested) {
    // Keep CH on for a normal stop within the minimum run time, dropping
    // ignition boost immediately. Do not ignite during defrost or hot water.
    if (in.minimum_on_active && (!in.defrost_active || in.flame_on) && in.outlet_c < outlet_cutoff_c &&
        isfinite(ordinary_target_c_)) {
      const float hold_c = fminf(ordinary_target_c_, ceiling_c);
      target_c_ = running_ ? fminf(target_c_, hold_c) : hold_c;
      return {true, target_c_, oq_boiler::BLOCK_MIN_ON_TIME};
    }
    return stop(!in.heat_requested              ? "heat request ended"
                : waiting_for_setpoint_command_ ? "awaiting command after setpoint reduction"
                                                : "room demand not confirmed");
  }

  const auto target = oq_boiler::target_from_power(fmaxf(in.requested_power_w, minimum_w), in.capacity_kw * 1000.0f,
                                                   in.inlet_c, in.flow_lph, in.water_cp_j_per_kgk, ceiling_c);
  if (!isfinite(in.requested_power_w) || in.requested_power_w <= 0.0f || !target.valid ||
      target.requested_power_w < minimum_w) {
    discard_credit();
    return stop("no feasible water target for requested heat");
  }

  const float seconds = elapsed_ms / 1000.0f;
  const float reserve_ws = minimum_w * (kDoseMinimumMs / 1000.0f);
  const float measured_w = conductance_w_per_k * (in.outlet_c - in.inlet_c);
  residual_heat_active_ &= in.now_ms - residual_heat_started_ms_ < kResidualHeatMs;
  const bool firing = running_ && in.ch_applied && in.flame_on;
  const float delivered_w = firing                                  ? fmaxf(minimum_w, measured_w)
                            : residual_heat_active_ && !in.flame_on ? fmaxf(0.0f, measured_w)
                                                                    : 0.0f;
  // Count heat carried out after an intentional dose stops, as well as heat
  // during ignition and continuous runs that later return to a small request.
  if (!in.defrost_active || delivered_w > 0.0f) {
    energy_ws_ =
        fmaxf(-5.0f * reserve_ws, fminf(reserve_ws, energy_ws_ + (in.requested_power_w - delivered_w) * seconds));
  }

  if (running_) {
    if (!in.ch_applied) return stop("CH command withdrawn");
    if (flame_seen_ && !in.flame_on) {
      // A stable burn ended. The normal CH minimum-off time and the
      // boiler's own anti-cycle timer still guard the next start.
      if (in.now_ms - flame_ms_ >= kStableFlameMs) return stop("flame went out");
      return failed(in.now_ms, "early flame loss", true);
    }
    if (!flame_seen_ && !in.flame_on && in.now_ms - started_ms_ >= kIgnitionTimeoutMs)
      return failed(in.now_ms, "ignition timeout");
    if (!flame_seen_ && in.flame_on) {
      flame_seen_ = true;
      dose_retry_needs_margin_ = false;
      flame_ms_ = in.now_ms;
    }
    if (!flame_seen_ && in.defrost_active) return stop("defrost before ignition");

    const uint32_t flame_age_ms = in.now_ms - flame_ms_;
    if (flame_seen_ && flame_age_ms >= kStableFlameMs) {
      // A dip near the ID15 minimum must not turn an established burn into a
      // completed dose. An active dose still returns to continuous heat at the nominal minimum.
      if (!below_minimum) dose_active_ = false;
      const float entry_margin_w = fminf(minimum_w * kDoseEntryMarginFraction, kDoseEntryMaximumMarginW);
      if (!dose_active_ && in.requested_power_w < minimum_w - entry_margin_w) {
        if (!dose_entry_since_ms_) dose_entry_since_ms_ = in.now_ms;
        dose_active_ = in.now_ms - *dose_entry_since_ms_ >= kDoseEntryConfirmationMs;
      } else {
        dose_entry_since_ms_.reset();
      }
      if (dose_active_ && flame_age_ms >= kDoseMinimumMs && energy_ws_ <= 0.0f) {
        residual_heat_started_ms_ = in.now_ms;
        return stop("heat dose complete", true);
      }
      const float ramp_rate = dose_active_ ? kDoseTargetRampCPerSecond : kTargetRampCPerSecond;
      const float ramp_target_c = target_c_ - ramp_rate * seconds;
      const float outlet_floor_c =
          dose_active_ ? fminf(target_c_, in.outlet_c - kDoseTargetBelowOutletC) : ramp_target_c;
      target_c_ = fmaxf(target.target_temperature_c, fmaxf(ramp_target_c, outlet_floor_c));
    } else if (target_c_ > ceiling_c) {
      return stop("ignition target exceeds water ceiling");
    }
    target_c_ = fminf(target_c_, ceiling_c);
    return {true, target_c_};
  }

  if (retry_ == Retry::Rest && in.now_ms - failed_at_ms_ >= kFailedStartRestMs) retry_ = Retry::Ready;
  if (retry_ != Retry::Ready || !in.start_allowed || in.defrost_active || (below_minimum && energy_ws_ < reserve_ws))
    return {true};
  if (in.flame_on) {
    // A flame inherited at the CM3 handover cannot receive another boost.
    if (!in.ch_applied) return {true};
    flame_seen_ = true;
    dose_retry_needs_margin_ = false;
    flame_ms_ = in.now_ms - kStableFlameMs;
    target_c_ = target.target_temperature_c;
  } else {
    if (below_minimum &&
        (!dose_start_ready_since_ms_ || in.now_ms - *dose_start_ready_since_ms_ < kDoseStartConfirmationMs))
      return {true, NAN, oq_boiler::BLOCK_CM3_OPENTHERM_START_HEADROOM};
    if (minimum_ignition_c > ceiling_c) return {true};
    const float start_ceiling_c = below_minimum ? dose_start_ceiling_c : ceiling_c;
    target_c_ = fminf(start_ceiling_c, fmaxf(fmaxf(minimum_ignition_c, stable_minimum_c + kPreferredStartExtraRiseC),
                                             target.target_temperature_c));
  }
  started_ms_ = in.now_ms;
  running_ = true;
  dose_active_ = below_minimum;
  residual_heat_active_ = false;
  return {true, target_c_};
}

const char* apply(Control& control, bool cm3_context, const Inputs& in, oq_boiler::ControllerDecision& decision,
                  float& output_target_c) {
  if (!cm3_context) {
    // During an authorized CM3 -> CM4 handover, dispatch can still hold the
    // previous PH command. Preserve the ordinary target and the CH-on edge,
    // but never retain a boosted target through a minimum-on hold.
    if (control.running() && !decision.desired_active && decision.output_active) {
      decision.output_active = false;
      decision.block_reason = oq_boiler::BLOCK_NO_HEAT_REQUEST;
      output_target_c = NAN;
    }
    control = {};
    return nullptr;
  }

  const auto cm3 = control.tick(in);
  if (!cm3.managed || decision.force_off) return nullptr;
  output_target_c = cm3.target_c;
  decision.output_active = isfinite(output_target_c);
  if (cm3.block_reason != oq_boiler::BLOCK_NONE) {
    decision.block_reason = cm3.block_reason;
    decision.blocked = cm3.block_reason == oq_boiler::BLOCK_CM3_OPENTHERM_TELEMETRY_UNAVAILABLE;
  } else if (!decision.output_active && decision.block_reason == oq_boiler::BLOCK_MIN_ON_TIME) {
    decision.block_reason = oq_boiler::BLOCK_NO_HEAT_REQUEST;
  } else if (!decision.output_active && decision.desired_active && decision.block_reason == oq_boiler::BLOCK_NONE) {
    decision.block_reason = oq_boiler::BLOCK_CM3_OPENTHERM_WAITING;
    decision.blocked = false;
  }
  return cm3.stop_reason;
}

}  // namespace oq_boiler_cm3_opentherm
