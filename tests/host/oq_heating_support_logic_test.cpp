#include <cassert>
#include <cmath>
#include <cstdint>

#include "openquatt/includes/control/oq_heating_support_logic.h"

namespace {

using namespace oq_heating_support;

Input base_input(uint32_t now_ms, float supply_c) {
  Input in;
  in.now_ms = now_ms;
  in.allowed = true;
  in.heating_units = 1;
  in.active_units = 1;
  in.supply_c = supply_c;
  in.house_demand = false;
  return in;
}

bool near(float a, float b, float tolerance = 0.01f) { return std::fabs(a - b) <= tolerance; }

}  // namespace

int main() {
  // Starts only once the loop is cool, then holds until the loop is warm again (band).
  {
    State state;
    Output out = update(state, base_input(1000, kStartSupplyC + 0.5f));
    assert(!out.active);
    assert(out.demand_w == 0.0f);
    out = update(state, base_input(2000, kStartSupplyC));
    assert(out.active);
    assert(state.active);
    // Inside the band it keeps running, also above the setpoint.
    out = update(state, base_input(7000, kSetpointC + 2.0f));
    assert(out.active);
    out = update(state, base_input(12000, kStopSupplyC));
    assert(out.active);
    out = update(state, base_input(17000, kStopSupplyC + 0.1f));
    assert(!out.active);
    assert(!state.active);
    // No restart inside the band.
    out = update(state, base_input(22000, kStartSupplyC + 1.0f));
    assert(!out.active);
  }

  // House demand starts it at a warmer loop, but never above the stop temperature.
  {
    State state;
    Input in = base_input(1000, kHouseStartSupplyC);
    in.house_demand = true;
    assert(update(state, in).active);
    State warm;
    in.supply_c = kHouseStartSupplyC + 0.5f;
    assert(!update(warm, in).active);
    in.supply_c = kStopSupplyC + 1.0f;
    in.now_ms = 2000;
    assert(!update(state, in).active);  // stops above the band, house demand or not
  }

  // Fails closed: not allowed, no heating unit, or no supply reading resets everything.
  {
    State state;
    assert(update(state, base_input(1000, 18.0f)).active);
    Input in = base_input(2000, 18.0f);
    in.allowed = false;
    assert(!update(state, in).active);
    assert(!state.active);
    assert(update(state, base_input(3000, 18.0f)).active);
    in = base_input(4000, 18.0f);
    in.heating_units = 0;
    assert(!update(state, in).active);
    assert(update(state, base_input(5000, 18.0f)).active);
    in = base_input(6000, NAN);
    const Output out = update(state, in);
    assert(!out.active);
    assert(out.demand_w == 0.0f);
    assert(!state.active);
  }

  // Demand: feed-forward per active unit plus a PI correction that fades in.
  {
    State state;
    Input in = base_input(0, 20.0f);
    in.active_units = 2;
    Output out = update(state, in);
    assert(out.active);
    assert(near(out.feed_forward_w, 2.0f * kFeedForwardPerUnitW));
    assert(near(out.feedback_w, 0.0f));  // correction starts at zero
    assert(near(out.demand_w, 2.0f * kFeedForwardPerUnitW));
    in.now_ms = kFeedbackRampMs / 2;
    out = update(state, in);
    assert(out.feedback_w > 0.0f);
    const float half_ramp = out.feedback_w;
    in.now_ms = kFeedbackRampMs;
    out = update(state, in);
    assert(out.feedback_w > half_ramp);
    // Proportional part at full ramp: gain * error (+ a small integral).
    const float proportional = kFeedbackGainWPerK * (kSetpointC - 20.0f);
    assert(out.feedback_w >= proportional);
    assert(out.demand_w <= kMaximumDemandW);
  }

  // Alone, support keeps at least the minimum demand (lowest level), also with an idle unit.
  {
    State state;
    Input in = base_input(0, 21.0f);
    in.active_units = 0;
    assert(update(state, in).active);
    in.supply_c = 28.0f;  // above the setpoint: negative correction
    for (uint32_t t = 30000; t <= 900000; t += 30000) {
      in.now_ms = t;
      const Output out = update(state, in);
      assert(out.active);
      assert(out.demand_w >= kMinimumDemandW);
    }
  }

  // With house demand the correction never pulls below the units' own draw, and there
  // is no minimum: an idle unit asks nothing.
  {
    State state;
    Input in = base_input(0, 24.0f);
    in.house_demand = true;
    in.active_units = 1;
    assert(update(state, in).active);
    in.supply_c = 28.0f;
    in.now_ms = kFeedbackRampMs * 2;
    Output out = update(state, in);
    assert(near(out.feedback_w, 0.0f));
    assert(near(out.demand_w, kFeedForwardPerUnitW));
    in.active_units = 0;
    in.now_ms += 5000;
    out = update(state, in);
    assert(out.active);
    assert(out.demand_w == 0.0f);
  }

  // A very cold loop never asks for more than the cap; the integral stays bounded.
  {
    State state;
    Input in = base_input(0, 5.0f);
    in.active_units = 2;
    for (uint32_t t = 0; t <= 7200000; t += 5000) {
      in.now_ms = t;
      const Output out = update(state, in);
      assert(out.demand_w <= kMaximumDemandW);
    }
    assert(state.integral_w <= kIntegralMaxW);
    assert(state.integral_w >= kIntegralMinW);
  }

  // A long gap counts as one bounded step, also across a millis() wrap.
  {
    State state;
    Input in = base_input(0xFFFFF000u, 20.0f);
    assert(update(state, in).active);
    in.now_ms = 0x00010000u;  // wrapped, ~69 s later
    update(state, in);
    const float one_step =
        kFeedbackGainWPerK / kIntegralTimeS * (kSetpointC - 20.0f) * (static_cast<float>(kMaxStepMs) / 1000.0f);
    assert(state.integral_w <= one_step + 0.01f);
  }

  // Only a positive demand requests heat: an active band with an idle unit and house
  // demand must not hold a heating mode with idle heat pumps.
  {
    State state;
    Input in = base_input(0, 25.0f);
    in.house_demand = true;
    in.active_units = 0;
    Output out = update(state, in);
    assert(out.active);
    assert(!out.requesting);
    in.active_units = 1;
    in.now_ms = 5000;
    out = update(state, in);
    assert(out.requesting);
    in.house_demand = false;  // alone: the minimum keeps the request
    in.active_units = 0;
    in.now_ms = 10000;
    out = update(state, in);
    assert(out.requesting);
    assert(out.demand_w >= kMinimumDemandW);
  }

  // With house demand the request has a deadband: it starts at kRequestOnW and ends only
  // at zero, so supply noise around the setpoint does not toggle it.
  {
    State state;
    Input in = base_input(0, 25.0f);
    in.house_demand = true;
    in.active_units = 0;
    assert(update(state, in).active);
    in.now_ms = kFeedbackRampMs;
    in.supply_c = kSetpointC - 0.4f;  // small positive demand
    Output out = update(state, in);
    assert(out.demand_w > 0.0f && out.demand_w < kRequestOnW);
    assert(!out.requesting);
    in.now_ms += 5000;
    in.supply_c = kSetpointC - 1.0f;
    out = update(state, in);
    assert(out.demand_w >= kRequestOnW);
    assert(out.requesting);
    in.now_ms += 5000;
    in.supply_c = kSetpointC - 0.4f;  // back to the small demand: keeps requesting
    out = update(state, in);
    assert(out.demand_w > 0.0f && out.demand_w < kRequestOnW);
    assert(out.requesting);
    in.now_ms += 5000;
    in.supply_c = kSetpointC + 1.0f;  // no demand left: ends
    out = update(state, in);
    assert(out.active);
    assert(out.demand_w == 0.0f);
    assert(!out.requesting);
  }

  // A low configured water limit pulls the band below it.
  {
    State state;
    Input in = base_input(0, 21.0f);
    in.max_supply_c = 25.0f;  // stop at 22, start at 21
    assert(update(state, in).active);
    in.supply_c = 22.0f;
    in.now_ms = 5000;
    assert(update(state, in).active);
    in.supply_c = 22.1f;
    in.now_ms = 10000;
    assert(!update(state, in).active);
    State house;
    in = base_input(0, 21.5f);
    in.max_supply_c = 25.0f;
    in.house_demand = true;
    assert(!update(house, in).active);  // house start capped at 21 too
    in.max_supply_c = 60.0f;            // a high limit leaves the band as is
    assert(update(house, in).active);
    State nan_limit;
    in = base_input(0, kStartSupplyC);
    in.max_supply_c = NAN;
    assert(update(nan_limit, in).active);
  }

  // Published requests count only while fresh.
  {
    assert(request_current(true, 1000, 1000 + kRequestStaleMs));
    assert(!request_current(true, 1000, 1000 + kRequestStaleMs + 1));
    assert(!request_current(false, 1000, 1000));
    assert(!request_current(true, 0, 5000));
    assert(request_current(true, 0xFFFFFF00u, 0x00000100u));  // across a wrap
  }

  // Level selection.
  {
    const float table[5] = {1800.0f, 2600.0f, 3400.0f, NAN, 5000.0f};
    assert(select_level(0.0f, table, 5, 0) == 0);
    assert(select_level(-5.0f, table, 5, 2) == 0);
    assert(select_level(NAN, table, 5, 2) == 0);
    assert(select_level(300.0f, table, 5, 0) == 1);
    assert(select_level(2000.0f, table, 5, 0) == 2);
    assert(select_level(3400.0f, table, 5, 0) == 3);
    assert(select_level(4000.0f, table, 5, 0) == 5);  // unknown level 4 is skipped
    assert(select_level(9000.0f, table, 5, 0) == 5);  // highest known level
    assert(select_level(9000.0f, table, 3, 0) == 3);  // limited by max level
    // Step down only with margin.
    assert(select_level(1700.0f, table, 5, 2) == 2);  // 1800 < 1700 * 1.15
    assert(select_level(1500.0f, table, 5, 2) == 1);  // 1800 >= 1500 * 1.15
    assert(select_level(2400.0f, table, 5, 3) == 3);  // 2600 < 2400 * 1.15
    assert(select_level(2000.0f, table, 5, 5) == 2);  // 2600 covers 2000 with margin
    assert(select_level(2400.0f, table, 5, 5) == 3);  // 2600 is too tight, 3400 is not
    // Step up at once.
    assert(select_level(2700.0f, table, 5, 2) == 3);
    // No model: the lowest level.
    const float unknown[3] = {NAN, -1.0f, 0.0f};
    assert(select_level(2000.0f, unknown, 3, 0) == 1);
    assert(select_level(2000.0f, unknown, 0, 0) == 0);
  }

  // A unit's water-in in a still loop holds no heat pump lift: with house demand only the regular
  // start applies, so support does not restart right after it stopped.
  {
    State state;
    Input in = base_input(1000, kHouseStartSupplyC - 1.0f);
    in.house_demand = true;
    in.reading_from_unit = true;
    assert(!update(state, in).active);
    in.supply_c = kStartSupplyC;
    in.now_ms = 2000;
    assert(update(state, in).active);
    // OpenQuatt's own circulating supply keeps the house start.
    State house;
    Input live = base_input(1000, kHouseStartSupplyC - 1.0f);
    live.house_demand = true;
    assert(update(house, live).active);
  }

  return 0;
}
