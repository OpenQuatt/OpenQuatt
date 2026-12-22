#include <cassert>
#include <cmath>
#include <string>

#include "openquatt/includes/control/oq_chill_coordination_logic.h"

namespace {

using namespace oq_chill;

ChillStatus good_status() {
  ChillStatus status;
  status.link_valid = true;
  status.flow_ok = true;
  status.fault = false;
  status.water_out_c = 18.0f;
  status.active_mode = CommandMode::OFF;
  return status;
}

// A water limit that stopped the unit in this mode.
LimitMemory latched_for(CommandMode mode) {
  LimitMemory memory;
  memory.latched = true;
  memory.mode = mode;
  return memory;
}

ChillConfig cooling_config() {
  ChillConfig config;
  config.enabled = true;
  config.cooling_setpoint_c = 18.0f;
  config.heating_setpoint_c = 40.0f;
  config.water_min_c = 15.0f;
  config.water_max_c = 35.0f;
  return config;
}

}  // namespace

int main() {
  // The on/off button: new presses switch the manual mode; a baseline never does.
  {
    ButtonTracker tracker;
    assert(button_new_presses(tracker, 7, 3) == 0);  // first report: baseline
    assert(button_new_presses(tracker, 7, 3) == 0);
    assert(button_new_presses(tracker, 7, 4) == 1);
    assert(button_new_presses(tracker, 7, 6) == 2);
    assert(button_new_presses(tracker, 7, 255) == 249);
    assert(button_new_presses(tracker, 7, 1) == 2);  // the counter wraps
    assert(button_new_presses(tracker, 9, 0) == 0);  // the controller restarted: new baseline
    assert(button_new_presses(tracker, 9, 1) == 1);
    tracker.known = false;  // a gap in the reports
    assert(button_new_presses(tracker, 9, 5) == 0);

    assert(button_toggle(ManualMode::HEAT, ManualMode::HEAT, 1) == ManualMode::OFF);
    assert(button_toggle(ManualMode::AUTO, ManualMode::COOL, 1) == ManualMode::OFF);
    assert(button_toggle(ManualMode::OFF, ManualMode::HEAT, 1) == ManualMode::HEAT);
    assert(button_toggle(ManualMode::OFF, ManualMode::COOL, 3) == ManualMode::COOL);
    assert(button_toggle(ManualMode::HEAT, ManualMode::HEAT, 2) == ManualMode::HEAT);  // pressed twice
    assert(button_toggle(ManualMode::OFF, ManualMode::HEAT, 0) == ManualMode::OFF);

    // "Aan" is the last cooling or heating choice while the house allows it, else the mode it does
    // allow, else the season's mode; never auto.
    const ButtonSeason idle{};
    const ButtonSeason cooling_only{true, false, false};
    const ButtonSeason loop_cools{true, false, true};
    const ButtonSeason house_heats{false, true, false};
    assert(button_on_mode(ManualMode::COOL, idle) == ManualMode::COOL);
    assert(button_on_mode(ManualMode::HEAT, cooling_only) == ManualMode::HEAT);
    assert(button_on_mode(ManualMode::AUTO, idle) == ManualMode::HEAT);
    assert(button_on_mode(ManualMode::AUTO, cooling_only) == ManualMode::COOL);
    assert(button_on_mode(ManualMode::OFF, idle) == ManualMode::HEAT);
    assert(button_on_mode(ManualMode::HEAT, loop_cools) == ManualMode::COOL);   // last winter's choice
    assert(button_on_mode(ManualMode::COOL, house_heats) == ManualMode::HEAT);  // last summer's choice
    assert(button_on_mode(ManualMode::COOL, loop_cools) == ManualMode::COOL);
    assert(button_on_mode(ManualMode::HEAT, house_heats) == ManualMode::HEAT);
    assert(button_on_mode(ManualMode::AUTO, house_heats) == ManualMode::HEAT);
    assert(button_toggle(ManualMode::OFF, button_on_mode(ManualMode::AUTO, idle), 1) == ManualMode::HEAT);

    // A choice is remembered; "aan" landing on the mode it offered only for the house or the season is
    // not. `offered` is what "aan" published (button_on_mode at the time).
    const ManualMode C = ManualMode::COOL, H = ManualMode::HEAT, A = ManualMode::AUTO, O = ManualMode::OFF;
    assert(button_remember(A, C, A, button_on_mode(A, cooling_only)));
    assert(button_remember(H, C, H, button_on_mode(H, house_heats)));
    assert(button_remember(O, C, H, button_on_mode(H, house_heats)));   // not what "aan" offered
    assert(!button_remember(O, H, C, button_on_mode(C, house_heats)));  // "aan" gave way
    assert(!button_remember(O, H, A, button_on_mode(A, idle)));         // season, no choice yet
    assert(button_remember(O, H, H, button_on_mode(H, idle)));
    assert(!button_remember(C, A, C, H));
    assert(!button_remember(C, O, C, H));
    // The app's Aan may still send the previous offer for a moment (kButtonOfferGraceMs).
    assert(!button_remember(O, H, C, C, H));  // offer moved from verwarmen to koelen just before the click
    assert(button_remember(O, H, C, C, A));   // no recent previous offer: an explicit choice
    assert(button_last_on_after(1, 3, 2, 2, 3) == 2);
    // The app's Aan sends the published mode; a season that flipped since does not change the outcome.
    assert(!button_remember(O, H, C, button_on_mode(C, house_heats)));  // published while the house heated
    assert(button_on_mode(C, idle) == C);                               // ... and the block has lifted since
    // Summer's cooling survives an autumn "aan" that heats, and comes back in spring.
    int last_on = button_last_on_after(0, 2, 0, 2);  // auto -> koelen
    assert(last_on == 2);
    last_on = button_last_on_after(1, 3, last_on, static_cast<int>(button_on_mode(C, house_heats)));  // "aan"
    assert(last_on == 2);
    assert(button_on_mode(static_cast<ManualMode>(last_on), idle) == ManualMode::COOL);
    assert(button_last_on_after(1, 3, 7, 3) == 7);  // out of range counts as auto: the season pick keeps it

    // The season: what the house itself last asked for, or the side that has been on alone for
    // kSeasonSideHoldMs; held while the house asks nothing. A Chill's own support (CM2-4 or CM5
    // without a house request) never reaches update_season.
    {
      const Season none = Season::UNKNOWN, heat_alone = Season::HEATING, cool_alone = Season::COOLING;
      assert(season_alone(true, true, true) == none);
      assert(season_alone(true, false, false) == none);
      assert(season_alone(true, true, false) == heat_alone);
      assert(season_alone(true, false, true) == cool_alone);
      assert(season_alone(false, false, true) == none);  // an invalid source says nothing

      SeasonSide side;
      const uint32_t t0 = 1000;
      assert(update_season(Season::UNKNOWN, side, false, false, none, t0) == Season::UNKNOWN);
      assert(update_season(Season::COOLING, side, true, false, none, t0) == Season::HEATING);   // heat request
      assert(update_season(Season::HEATING, side, false, true, none, t0) == Season::COOLING);   // house cooling
      assert(update_season(Season::COOLING, side, false, false, none, t0) == Season::COOLING);  // summer evening
      assert(update_season(Season::HEATING, side, false, false, none, t0) == Season::HEATING);
      assert(update_season(Season::COOLING, side, true, true, none, t0) == Season::HEATING);  // heat first
      // Heating switched off in May: winter ends once only cooling has been on for the hold time.
      SeasonSide may;
      assert(update_season(Season::HEATING, may, false, false, cool_alone, t0) == Season::HEATING);
      assert(update_season(Season::HEATING, may, false, false, cool_alone, t0 + kSeasonSideHoldMs - 1) ==
             Season::HEATING);
      assert(update_season(Season::HEATING, may, false, false, cool_alone, t0 + kSeasonSideHoldMs) == Season::COOLING);
      // A heating enable dropped for a while (a satisfied thermostat) does not end winter.
      SeasonSide flicker;
      assert(update_season(Season::HEATING, flicker, false, false, cool_alone, t0) == Season::HEATING);
      assert(update_season(Season::HEATING, flicker, false, false, none, t0 + 3600000) == Season::HEATING);
      assert(update_season(Season::HEATING, flicker, false, false, cool_alone, t0 + kSeasonSideHoldMs) ==
             Season::HEATING);  // the hold restarted
      // Cooling switched off in autumn; OpenQuatt paused or a source invalid (none alone): held.
      SeasonSide autumn;
      assert(update_season(Season::COOLING, autumn, false, false, heat_alone, t0) == Season::COOLING);
      assert(update_season(Season::COOLING, autumn, false, false, heat_alone, t0 + kSeasonSideHoldMs) ==
             Season::HEATING);
      SeasonSide paused;
      assert(update_season(Season::COOLING, paused, false, false, none, t0 + kSeasonSideHoldMs) == Season::COOLING);
      // millis wrap during the hold.
      SeasonSide wrap;
      assert(update_season(Season::HEATING, wrap, false, false, cool_alone, 0xFFFFF000u) == Season::HEATING);
      assert(update_season(Season::HEATING, wrap, false, false, cool_alone, 0xFFFFF000u + kSeasonSideHoldMs) ==
             Season::COOLING);

      // A side that is off while the other alone is on blocks "aan" right away (no hold): last
      // winter's stored "verwarmen" with only cooling on in May gives "koelen".
      const ButtonSeason only_cooling{false, false, true};
      assert(button_on_mode(ManualMode::HEAT, only_cooling) == ManualMode::COOL);
      assert(button_on_mode(ManualMode::AUTO, only_cooling) == ManualMode::COOL);  // fresh install
      const ButtonSeason only_heating{true, true, false};
      assert(button_on_mode(ManualMode::COOL, only_heating) == ManualMode::HEAT);
    }
    // Summer evening, both on, the loop idle: "aan" cools, with no choice (a new season cleared
    // last winter's "verwarmen") and with this summer's "koelen".
    const ButtonSeason summer_evening{true, false, false};  // season COOLING
    assert(button_on_mode(A, summer_evening) == C);
    assert(button_on_mode(C, summer_evening) == C);
    // A "verwarmen" chosen this summer (a cold day) still counts while the loop does not cool.
    assert(button_on_mode(H, summer_evening) == H);
    // Winter night, both on, no heat request: "aan" heats.
    const ButtonSeason winter_night{false, false, false};  // season HEATING
    assert(button_on_mode(A, winter_night) == H);
  }

  // usable() requires enabled + fresh link + no fault.
  assert(usable(cooling_config(), good_status()));
  {
    ChillConfig disabled = cooling_config();
    disabled.enabled = false;
    assert(!usable(disabled, good_status()));
  }
  {
    ChillStatus stale = good_status();
    stale.link_valid = false;
    assert(!usable(cooling_config(), stale));
  }
  {
    ChillStatus faulted = good_status();
    faulted.fault = true;
    assert(!usable(cooling_config(), faulted));
  }
  {
    // Flow is the Chill's own start condition: its pump only runs once it is active.
    ChillStatus no_flow = good_status();
    no_flow.flow_ok = false;
    assert(usable(cooling_config(), no_flow));
  }

  // Cooling: usable unit with demand is commanded to cool at its setpoint.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.usable);
    assert(d.command.mode == CommandMode::COOL);
    assert(d.command.enable);
    assert(d.command.setpoint_c == 18.0f);
    assert(!d.blocked_by_limit);
  }

  // Cooling rejects heat into the loop: it stops once the loop is too warm.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 35.0f;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.blocked_by_limit);
    assert(d.blocked_by_water_too_warm);
    assert(!d.blocked_by_water_too_cold);
    assert(d.command.mode == CommandMode::OFF);
    assert(!d.command.enable);
    assert(std::isnan(d.command.setpoint_c));
    // A cold loop is no reason to stop cooling.
    in.status.water_out_c = 8.0f;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // Hysteresis: a unit stopped by the limit resumes only 2 K inside it.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    in.limit = latched_for(CommandMode::COOL);
    // Stopped: it resumes on a current loop reading only (its own reading may be pump overrun).
    in.status.water_out_c = 30.0f;
    assert(coordinate_one(in).blocked_by_water_too_warm);  // no loop reading yet: waits
    in.loop_c = 32.9f;
    assert(coordinate_one(in).blocked_by_water_too_warm);  // remembered, may predate the stop: waits
    in.loop_live = true;
    in.loop_c = 33.5f;
    assert(coordinate_one(in).blocked_by_water_too_warm);
    in.loop_c = 32.9f;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
    in.limit = LimitMemory{};
    in.status.water_out_c = 34.9f;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // AUTO does not cool when the heat pump(s) cannot carry the heat away.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = false;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF);
  }

  // AUTO cools on the unit's own thermostat while the system is idle: its support
  // request is what starts the heat pump(s).
  {
    ChillInputs in;
    in.system_mode = SystemMode::OFF;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // Heating has priority: a house heat request blocks Chill cooling, auto and manual.
  {
    ChillInputs in;
    in.system_mode = SystemMode::OFF;
    in.cooling_support_available = true;
    in.heating_request = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    in.manual_mode = ManualMode::COOL;
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    assert(!coordinate_one(in).wants_cooling_support);
    in.manual_mode = ManualMode::HEAT;  // heating the room is no conflict
    in.status.water_out_c = 30.0f;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
  }

  // A cold house stands in for the (then invisible) heat request: AUTO stops cooling,
  // a manual override is left to the real heat request.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.house_cold = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    in.manual_mode = ManualMode::COOL;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // House-cold latch: cold below the setpoint by the margin, warm again at the setpoint.
  {
    bool cold = false;
    assert(!update_house_cold(cold, true, 20.6f, 21.0f));
    assert(update_house_cold(cold, true, 20.4f, 21.0f));
    assert(update_house_cold(cold, true, 20.9f, 21.0f));  // still recovering
    assert(!update_house_cold(cold, true, 21.0f, 21.0f));
    assert(update_house_cold(cold, true, 20.0f, 21.0f));
    assert(!update_house_cold(cold, false, 20.0f, 21.0f));  // unknown room clears it (support is withheld then)
    assert(!update_house_cold(cold, true, NAN, 21.0f));
  }

  // The hysteresis latch survives ticks that are off for other reasons and clears once
  // the unit runs again inside the margin.
  {
    ChillInputs in;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    in.status.water_out_c = 35.5f;
    assert(coordinate_one(in).limit_next.latched);
    in.limit = latched_for(CommandMode::COOL);
    in.loop_c = 34.0f;
    in.loop_live = true;
    in.heating_request = true;  // a short heat-request blip: off for another reason
    assert(coordinate_one(in).limit_next.latched);
    in.heating_request = false;
    assert(coordinate_one(in).command.mode == CommandMode::OFF);  // 34.0 is not 2 K inside yet
    in.status.link_valid = false;                                 // a link blip keeps the latch too
    assert(coordinate_one(in).limit_next.latched);
    in.status.link_valid = true;
    in.loop_c = 32.5f;
    in.status.water_out_c = 32.5f;
    const ChillDecision resumed = coordinate_one(in);
    assert(resumed.command.mode == CommandMode::COOL && !resumed.limit_next.latched);
  }

  // AUTO never cools while the loop heats.
  {
    ChillInputs in;
    in.system_mode = SystemMode::HEATING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
  }

  // Support request: a unit that cools with its compressor on loads the loop with heat.
  {
    ChillInputs in;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    in.status.active_mode = CommandMode::COOL;
    in.status.running = false;  // commanded, but its room needs nothing yet
    assert(!coordinate_one(in).wants_cooling_support);
    in.status.running = true;
    assert(coordinate_one(in).wants_cooling_support);
    in.status.active_mode = CommandMode::HEAT;  // still finishing a heating run
    assert(!coordinate_one(in).wants_cooling_support);
    in.status.active_mode = CommandMode::COOL;
    in.status.water_out_c = 36.0f;  // too warm, but not its own doing (e.g. right after heating)
    in.cooled_recently = false;
    assert(!coordinate_one(in).wants_cooling_support);
    in.cooled_recently = true;  // it just cooled the loop up to the limit: support brings it back
    const ChillDecision blocked = coordinate_one(in);
    assert(blocked.command.mode == CommandMode::OFF && blocked.wants_cooling_support);
    in.status.water_out_c = 20.0f;
    in.status.fault = true;  // a faulted unit asks for nothing
    assert(!coordinate_one(in).wants_cooling_support);
    in.status.fault = false;
    in.manual_mode = ManualMode::HEAT;  // heating takes heat out of the loop: no cooling support
    in.status.active_mode = CommandMode::HEAT;
    assert(!coordinate_one(in).wants_cooling_support);
  }

  // Support hold: raised at once, released only after a quiet period, dropped by a veto.
  {
    SupportRequest support;
    assert(!update_cooling_support(support, false, false, 1000));
    assert(update_cooling_support(support, true, false, 2000));
    assert(update_cooling_support(support, false, false, 2000 + kCoolingSupportReleaseMs - 1));
    assert(!update_cooling_support(support, false, false, 2000 + kCoolingSupportReleaseMs));
    assert(update_cooling_support(support, true, false, 500000));
    assert(!update_cooling_support(support, true, true, 500001));  // veto wins over a wanted request
    assert(update_cooling_support(support, true, false, 500002));
    // Survives the millis() wrap.
    SupportRequest wrap;
    assert(update_cooling_support(wrap, true, false, 0xFFFFFF00u));
    assert(update_cooling_support(wrap, false, false, 0x00000010u));
    assert(!update_cooling_support(wrap, false, false, 0xFFFFFF00u + kCoolingSupportReleaseMs));
  }

  // A fault fails closed and is reported.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.status.fault = true;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(!d.usable);
    assert(d.blocked_by_fault);
    assert(d.command.mode == CommandMode::OFF);
  }

  // Which reading guards the limits.
  {
    ChillInputs in;
    in.status = good_status();
    in.loop_c = 22.0f;
    in.status.water_out_c = 18.0f;
    in.status.water_in_c = 24.0f;
    // Flow not settled yet: the unit's reading may still be standing water, the loop counts.
    WaterReading r = limit_water(in, CommandMode::HEAT);
    assert(r.source == WaterSource::LOOP && r.c == 22.0f);
    assert(limit_water(in, CommandMode::COOL).source == WaterSource::LOOP);
    in.water_settled = true;
    // Heating watches the loop water entering the unit, cooling the water leaving it.
    r = limit_water(in, CommandMode::HEAT);
    assert(r.source == WaterSource::UNIT && r.c == 24.0f);
    r = limit_water(in, CommandMode::COOL);
    assert(r.source == WaterSource::UNIT && r.c == 18.0f);
    // Water-in without water-out stays missing: the outlet is guarded too (freeze floor).
    in.status.water_out_c = NAN;
    r = limit_water(in, CommandMode::HEAT);
    assert(r.source == WaterSource::UNIT && std::isnan(r.c));
    in.status.water_out_c = 18.0f;
    // A controller without water-in: heating falls back to the unit's outlet (stricter).
    in.status.water_in_c = NAN;
    r = limit_water(in, CommandMode::HEAT);
    assert(r.source == WaterSource::UNIT && r.c == 18.0f);
    // Settled flow without a reading stays missing (fails closed): no fallback to the loop.
    in.status.water_out_c = NAN;
    r = limit_water(in, CommandMode::HEAT);
    assert(r.source == WaterSource::UNIT && std::isnan(r.c));
    r = limit_water(in, CommandMode::COOL);
    assert(r.source == WaterSource::UNIT && std::isnan(r.c));
    // Not settled and OpenQuatt does not know the loop: no reading.
    in.water_settled = false;
    in.loop_c = NAN;
    assert(limit_water(in, CommandMode::HEAT).source == WaterSource::NONE);
  }

  // Flow settles after a minute without a break and rides out short flow-switch dropouts.
  {
    FlowSettle s;
    assert(!update_flow_settle(s, true, 1000));
    assert(!update_flow_settle(s, true, 1000 + kWaterSettleMs - 1));
    assert(update_flow_settle(s, true, 1000 + kWaterSettleMs));
    assert(update_flow_settle(s, false, 1000 + kWaterSettleMs + kFlowGraceMs - 1));  // short dropout
    assert(update_flow_settle(s, true, 1000 + kWaterSettleMs + kFlowGraceMs));
    assert(!update_flow_settle(s, false, 1000 + kWaterSettleMs + 2 * kFlowGraceMs + 1));  // real stop
    assert(!update_flow_settle(s, true, 200000));
    assert(!update_flow_settle(s, false, 200001));  // not settled yet: a dropout starts over
    assert(!update_flow_settle(s, true, 200002));
    assert(!update_flow_settle(s, true, 200002 + kWaterSettleMs - 1));
    assert(update_flow_settle(s, true, 200002 + kWaterSettleMs));
    assert(update_flow_settle(s, true, 200002u + kWaterSettleMs + 0x80000000u));  // stays settled (millis wrap)
  }

  // OpenQuatt's loop reading: current while the loop circulates, then remembered for a while.
  {
    LoopMemory m;
    assert(std::isnan(update_loop_memory(m, 30.0f, 50.0f, 1000)));  // nothing circulates: unknown
    assert(update_loop_memory(m, 40.0f, 600.0f, 2000) == 40.0f && m.live);
    assert(update_loop_memory(m, 25.0f, 0.0f, 3000) == 40.0f && !m.live);  // pumps stopped: the loop stays hot
    assert(update_loop_memory(m, 25.0f, NAN, 2000 + kLoopMemoryMs - 1) == 40.0f);
    assert(std::isnan(update_loop_memory(m, 25.0f, 0.0f, 2000 + kLoopMemoryMs)));
    assert(std::isnan(update_loop_memory(m, NAN, 600.0f, 2000 + kLoopMemoryMs + 1)));  // no sensor
  }

  // Field case (2026-11-28): an idle Chill in a cold room reports standing water of 10.4 degC
  // while the heat pump already circulates an 18 degC loop. Heating starts on the loop
  // temperature, keeps going while the first (still cold) readings after its pump starts
  // come in, and its own reading takes over once the flow settled.
  {
    ChillInputs in;
    in.now_ms = 1000;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.status.flow_ok = false;
    in.status.water_out_c = 10.4f;
    in.loop_c = 18.0f;
    in.config = cooling_config();
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.blocked_by_limit && !d.limit_next.latched);
    in.status.flow_ok = true;  // pump runs, the reading still shows the standing water
    in.status.water_out_c = 10.6f;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.limit_next.latched);
    in.water_settled = true;  // flushed through
    in.status.water_out_c = 17.5f;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
  }

  // A cold loop still blocks heating and asks the heat pump to warm it.
  {
    ChillInputs in;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.status.flow_ok = false;
    in.loop_c = 14.0f;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF);
    assert(d.blocked_by_water_too_cold && d.wants_heating_support);
    assert(d.limit_next.latched && d.limit_next.mode == CommandMode::HEAT && !d.limit_next.unknown);
    assert(std::isnan(d.limit_next.reference_c));  // stopped on the loop itself
  }

  // Stopped on its own (coldest) reading: resuming needs the loop reading to have moved the
  // margin since the stop, not just a loop that was always warmer than the unit's outlet;
  // the unit's own reading while stopped (pump overrun) never resumes it.
  {
    ChillInputs in;
    in.now_ms = 5000;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.water_settled = true;
    in.status.running = true;
    in.status.active_mode = CommandMode::HEAT;
    in.status.water_out_c = 15.0f;
    in.loop_c = 18.0f;
    in.loop_live = true;
    in.config = cooling_config();
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold);
    assert(d.limit_next.latched && d.limit_next.reference_c == 18.0f && d.limit_next.since_ms == 5000);
    // A remembered (not live) loop value is no reference: it may be hours old.
    in.loop_live = false;
    assert(std::isnan(coordinate_one(in).limit_next.reference_c));
    in.loop_live = true;
    in.limit = d.limit_next;
    in.now_ms = 10000;
    in.status.water_out_c = 17.5f;  // overrun: the compressor stopped working the water
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    // Pump stopped, nothing else changed: it stays off (no cycling on the boundary).
    in.now_ms = 20000;
    in.water_settled = false;
    in.status.flow_ok = false;
    in.status.running = false;
    in.status.active_mode = CommandMode::OFF;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold && d.wants_heating_support);
    assert(d.limit_next.since_ms == 5000);  // the latch keeps its start time
    in.loop_c = 19.9f;
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    // The heat pump warmed the loop by the margin: resume, latch cleared.
    in.loop_c = 20.1f;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.limit_next.latched);
  }

  // Field case (2026-11-29): heating with the loop at ~21 degC entering the unit and ~6 K across
  // it. The heating limit watches the water entering the unit, so a 15 degC outlet no longer
  // stops it right where heating support only starts; the loop itself reaching the limit does.
  {
    ChillInputs in;
    in.now_ms = 1000;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.water_settled = true;
    in.status.running = true;
    in.status.active_mode = CommandMode::HEAT;
    in.status.water_in_c = 20.5f;
    in.status.water_out_c = 15.0f;
    in.loop_c = 21.5f;
    in.loop_live = true;
    in.config = cooling_config();
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.blocked_by_limit && !d.limit_next.latched);
    in.status.water_in_c = 15.0f;
    in.status.water_out_c = 9.5f;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold && d.wants_heating_support);
    assert(d.limit_next.latched && d.limit_next.reference_c == 21.5f);
  }

  // The unit's outlet has a floor of its own: a slow pump widens the drop across the unit, so a
  // fine loop does not keep it clear of freezing. Only a running (settled) unit is judged on it.
  {
    ChillInputs in;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_in_c = 20.0f;
    in.status.water_out_c = kHeatingWaterOutFloorC + 0.1f;
    in.config = cooling_config();
    in.config.water_min_c = 5.0f;  // the lowest heating limit
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
    in.status.water_out_c = kHeatingWaterOutFloorC;
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold && d.limit_next.latched);
    // Water-in alone is not enough: without the outlet the unit fails closed.
    in.status.water_out_c = NAN;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_unknown_water && !d.blocked_by_water_too_cold);
    // An idle unit (flow not settled) is judged on the loop: its outlet shows standing water.
    in.status.water_out_c = 3.0f;
    in.water_settled = false;
    in.loop_c = 20.0f;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
    // A stopped unit resumes on the loop alone, not on its outlet.
    in.limit = latched_for(CommandMode::HEAT);
    in.loop_live = true;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
    in.limit = LimitMemory{};
    in.loop_live = false;
    in.loop_c = NAN;
    in.water_settled = true;
    // A cooling unit's cold outlet is no reason to stop.
    in.manual_mode = ManualMode::COOL;
    in.system_mode = SystemMode::OFF;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // Field case (2026-11-29, 15:16): a stop on the unit's own reading while OpenQuatt's loop
  // reading was only remembered (nothing circulated past its sensor) must not resume on that
  // remembered value at the next tick. It waits for a current loop reading (support circulates
  // the loop) back inside by the margin, or for the retry.
  {
    ChillInputs in;
    in.now_ms = 1000;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.water_settled = true;
    in.status.running = true;
    in.status.active_mode = CommandMode::HEAT;
    in.status.water_in_c = 15.0f;
    in.status.water_out_c = 9.5f;
    in.loop_c = 21.5f;  // remembered
    in.loop_live = false;
    in.config = cooling_config();
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold);
    assert(d.limit_next.latched && std::isnan(d.limit_next.reference_c));
    in.limit = d.limit_next;
    in.now_ms = 6000;
    in.water_settled = false;  // its pump stopped
    in.status.flow_ok = false;
    in.status.running = false;
    in.status.active_mode = CommandMode::OFF;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_cold && d.wants_heating_support);
    in.loop_live = true;  // heating support circulates the loop
    in.loop_c = 16.9f;
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    in.loop_c = 17.1f;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.limit_next.latched);
    // Without circulation only the retry gives it a fresh trial.
    in.loop_live = false;
    in.loop_c = 30.0f;
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    in.now_ms = 1000 + kLimitRetryMs;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
  }

  // A missing reading from a settled unit is reported as such: it is no "too cold", so it
  // asks no heating support and counts as no heating unit, and only the retry clears it.
  {
    ChillInputs in;
    in.now_ms = 1000;
    in.system_mode = SystemMode::HEATING;
    in.manual_mode = ManualMode::HEAT;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = NAN;
    in.loop_c = 20.0f;
    in.config = cooling_config();
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_unknown_water);
    assert(!d.blocked_by_water_too_cold && !d.wants_heating_support && !d.heating_mode);
    assert(d.limit_next.latched && d.limit_next.unknown);
    in.limit = d.limit_next;
    in.water_settled = false;  // pump stopped
    in.status.flow_ok = false;
    const float loops[] = {NAN, 20.0f, 30.0f};  // no loop reading, or a fine (even improved) one
    for (float loop : loops) {
      in.loop_c = loop;
      d = coordinate_one(in);
      assert(d.command.mode == CommandMode::OFF && d.blocked_by_unknown_water);
      assert(!d.blocked_by_water_too_cold && !d.wants_heating_support && !d.heating_mode);
    }
    in.now_ms = 1000 + kLimitRetryMs;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT && !d.limit_next.latched);
  }

  // Without any loop reading a stopped unit waits (support brings circulation), and gets a
  // fresh trial after kLimitRetryMs so nothing can keep it off for good.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.status.flow_ok = false;
    in.config = cooling_config();
    in.limit = latched_for(CommandMode::COOL);
    in.limit.since_ms = 1000;
    in.now_ms = 1000 + kLimitRetryMs - 1;
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_warm);
    in.now_ms = 1000 + kLimitRetryMs;
    d = coordinate_one(in);
    assert(d.command.mode == CommandMode::COOL && !d.limit_next.latched);
    // A latch for the other mode does not hold this one.
    in.now_ms = 2000;
    in.limit = latched_for(CommandMode::HEAT);
    in.limit.since_ms = 1500;
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
  }

  // No loop reading and no latch: the unit may start, and its own reading takes over once
  // its flow settles. A loop OpenQuatt still remembers as hot (heating just ended, pumps
  // stopped) does block an idle unit from cooling into it.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.status.flow_ok = false;
    in.status.water_out_c = 22.0f;  // standing water in a cool room
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::COOL);
    in.loop_c = 40.0f;
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::OFF && d.blocked_by_water_too_warm);
    assert(!d.wants_cooling_support);  // not its own doing
  }

  // Heating does not drive the Chill unless heat-assist is enabled.
  {
    ChillInputs in;
    in.system_mode = SystemMode::HEATING;
    in.heating_demand = true;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 30.0f;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
    in.config.heat_assist = true;
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT);
    assert(d.command.enable);
    assert(d.command.setpoint_c == 40.0f);
  }

  // Heating extracts heat from the loop: it stops once the loop is too cold, and a
  // warm loop is no reason to stop.
  {
    ChillInputs in;
    in.system_mode = SystemMode::HEATING;
    in.heating_demand = true;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 15.0f;
    in.config = cooling_config();
    in.config.heat_assist = true;
    const ChillDecision d = coordinate_one(in);
    assert(d.blocked_by_limit);
    assert(d.blocked_by_water_too_cold);
    assert(d.command.mode == CommandMode::OFF);
    in.limit = latched_for(CommandMode::HEAT);
    in.loop_c = 17.1f;
    assert(coordinate_one(in).blocked_by_water_too_cold);  // remembered, may predate the stop
    in.loop_live = true;
    in.loop_c = 16.5f;
    assert(coordinate_one(in).blocked_by_water_too_cold);  // not yet 2 K back inside
    in.loop_c = 17.1f;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
    in.limit = LimitMemory{};
    in.status.water_out_c = 55.0f;
    assert(coordinate_one(in).command.mode == CommandMode::HEAT);
  }

  // Manual override forces cooling regardless of demand when not heating.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::COOL;
    in.system_mode = SystemMode::OFF;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::COOL);
    assert(d.command.setpoint_c == 18.0f);
  }

  // Manual cooling is blocked while the system is actively heating (interlock).
  {
    ChillInputs in;
    in.manual_mode = ManualMode::COOL;
    in.system_mode = SystemMode::HEATING;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
  }

  // Manual heating forces heat without needing heat-assist, when not cooling.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::HEAT;
    in.system_mode = SystemMode::OFF;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 30.0f;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT);
    assert(d.command.setpoint_c == 40.0f);
  }

  // Manual off keeps the Chill off even with cooling demand.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::OFF;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.status = good_status();
    in.water_settled = true;
    in.config = cooling_config();
    assert(coordinate_one(in).command.mode == CommandMode::OFF);
  }

  // Manual cooling without heat-pump support still stops once the loop is too warm.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::COOL;
    in.system_mode = SystemMode::OFF;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 36.0f;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.blocked_by_water_too_warm);
    assert(d.command.mode == CommandMode::OFF);
  }

  // Manual heating without heat-pump support still stops once the loop is too cold.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::HEAT;
    in.system_mode = SystemMode::OFF;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 12.0f;
    in.config = cooling_config();
    const ChillDecision d = coordinate_one(in);
    assert(d.blocked_by_water_too_cold);
    assert(d.command.mode == CommandMode::OFF);
  }

  // Without a valid water-out reading the loop limits cannot be checked: stay off.
  {
    ChillInputs in;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.config = cooling_config();
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = NAN;
    const ChillDecision d = coordinate_one(in);
    assert(d.usable);
    assert(d.blocked_by_unknown_water);
    assert(!d.blocked_by_limit);
    assert(!d.command.enable);
    assert(d.command.mode == CommandMode::OFF);
    in.manual_mode = ManualMode::HEAT;
    in.system_mode = SystemMode::OFF;
    assert(!coordinate_one(in).command.enable);
  }

  // The master switch keeps every Chill off, even under a manual override.
  {
    ChillInputs in;
    in.support_enabled = false;
    in.manual_mode = ManualMode::COOL;
    in.system_mode = SystemMode::COOLING;
    in.cooling_support_available = true;
    in.config = cooling_config();
    in.status = good_status();
    in.water_settled = true;
    const ChillDecision d = coordinate_one(in);
    assert(!d.usable);
    assert(!d.command.enable);
    assert(d.command.mode == CommandMode::OFF);
  }

  // Heating support: a unit set to heat counts as a heating unit; it draws heat (feed-forward)
  // while its compressor heats, shortly after, or while the loop is too cold for it.
  {
    ChillInputs in;
    in.manual_mode = ManualMode::HEAT;
    in.config = cooling_config();
    in.config.heating_setpoint_c = 21.0f;
    in.status = good_status();
    in.water_settled = true;
    in.status.water_out_c = 25.0f;
    ChillDecision d = coordinate_one(in);
    assert(d.command.mode == CommandMode::HEAT);
    assert(d.heating_mode);
    assert(!d.wants_heating_support);  // set to heat, compressor still off
    in.status.running = true;
    in.status.active_mode = CommandMode::HEAT;
    d = coordinate_one(in);
    assert(d.heating_mode);
    assert(d.wants_heating_support);
    assert(!d.wants_cooling_support);
    in.status.running = false;  // compressor paused on its own thermostat
    in.heated_recently = true;
    assert(coordinate_one(in).wants_heating_support);
    in.heated_recently = false;
    assert(!coordinate_one(in).wants_heating_support);
    // Loop too cold: the unit stops but stays a heating unit and draws on support.
    in.status.water_out_c = 14.5f;
    d = coordinate_one(in);
    assert(d.blocked_by_water_too_cold);
    assert(d.command.mode == CommandMode::OFF);
    assert(d.heating_mode);
    assert(d.wants_heating_support);
    // No water reading: no heating unit (fails closed, never drives the heat pumps).
    in.status.water_out_c = NAN;
    d = coordinate_one(in);
    assert(!d.heating_mode);
    assert(!d.wants_heating_support);
    // The loop cools: manual heating is blocked, so no heating unit either.
    in.status.water_out_c = 25.0f;
    in.system_mode = SystemMode::COOLING;
    d = coordinate_one(in);
    assert(!d.heating_mode);
    assert(!d.wants_heating_support);
    // A fault or a lost link ends it at once.
    in.system_mode = SystemMode::OFF;
    in.status.fault = true;
    d = coordinate_one(in);
    assert(!d.heating_mode);
    assert(!d.wants_heating_support);
    in.status.fault = false;
    in.status.link_valid = false;
    assert(!coordinate_one(in).heating_mode);
    // A cooling unit never counts for heating support.
    ChillInputs cool;
    cool.manual_mode = ManualMode::COOL;
    cool.config = cooling_config();
    cool.status = good_status();
    cool.status.running = true;
    cool.status.active_mode = CommandMode::COOL;
    cool.heated_recently = true;
    d = coordinate_one(cool);
    assert(!d.heating_mode);
    assert(!d.wants_heating_support);
  }

  // Fleet roll-up across several Chills (users may run more than one).
  {
    FleetStatus fleet;
    ChillInputs a;  // usable, actively cooling
    a.config = cooling_config();
    a.status = good_status();
    a.status.active_mode = CommandMode::COOL;
    ChillInputs b;  // configured but faulted
    b.config = cooling_config();
    b.status = good_status();
    b.status.fault = true;
    ChillInputs c;  // usable, idle
    c.config = cooling_config();
    c.status = good_status();
    fleet_observe(fleet, a);
    fleet_observe(fleet, b);
    fleet_observe(fleet, c);
    assert(fleet.configured == 3);
    assert(fleet.usable == 2);
    assert(fleet.faulted == 1);
    assert(fleet.cooling == 1);
    assert(fleet.any_usable);
  }

  // The loop reading heating support goes by.
  {
    // OpenQuatt's own flow is live: its supply, whatever a unit reads.
    SupportLoopReading r = support_loop_reading(true, 30.0f, 25.5f);
    assert(r.c == 30.0f && !r.from_unit);
    // Its pump stands still (CM0): the supply sensor sits in still water, so the water entering a
    // heating unit tells what the loop does.
    r = support_loop_reading(false, 28.0f, 19.5f);
    assert(r.c == 19.5f && r.from_unit);
    // No unit with settled flow: the supply as it reads (unchanged behaviour).
    r = support_loop_reading(false, 28.0f, NAN);
    assert(r.c == 28.0f && !r.from_unit);
    // No supply reading at all: no reading, whatever a unit says (support stops as before).
    r = support_loop_reading(false, NAN, 21.0f);
    assert(std::isnan(r.c) && !r.from_unit);
    r = support_loop_reading(true, NAN, 21.0f);
    assert(std::isnan(r.c));
  }

  // Why the heat pumps run while Chills are active (overview status only).
  {
    HeatPumpHelpInput in;
    in.support_enabled = true;
    in.heating_units = 1;
    // A Chill heats, no heat pump runs: no help.
    assert(heat_pump_help(in) == HeatPumpHelp::NONE);
    // A heat pump runs without house demand and not for support (a minimum-runtime tail after
    // support, a manual service request): neither.
    in.heat_pump_running = true;
    assert(heat_pump_help(in) == HeatPumpHelp::NONE);
    // The heat pump heats the house and the Chill heats along.
    in.house_heating = true;
    assert(heat_pump_help(in) == HeatPumpHelp::WITH_HOUSE);
    // The heating request runs for heating support alone (no house demand).
    in.heating_for_support = true;
    assert(heat_pump_help(in) == HeatPumpHelp::CHILL_ONLY);
    // Support even after the units stopped (it holds the loop until released).
    in.heating_units = 0;
    assert(heat_pump_help(in) == HeatPumpHelp::CHILL_ONLY);
    // The heat pump heats the house, no Chill active: nothing to show.
    in.heating_for_support = false;
    assert(heat_pump_help(in) == HeatPumpHelp::NONE);
    // Chill support switched off: never shown.
    in.heating_units = 1;
    in.support_enabled = false;
    assert(heat_pump_help(in) == HeatPumpHelp::NONE);

    // Cooling: the support request alone, the house with a Chill along, or the house alone.
    HeatPumpHelpInput cool;
    cool.support_enabled = true;
    cool.heat_pump_running = true;
    cool.loop_cooling = true;
    cool.heating_for_support = true;  // a stale heating reason never counts while cooling
    cool.cooling_support = true;
    assert(heat_pump_help(cool) == HeatPumpHelp::CHILL_ONLY);
    cool.house_cooling = true;
    assert(heat_pump_help(cool) == HeatPumpHelp::NONE);  // no Chill reports cooling
    cool.cooling_units = 1;
    assert(heat_pump_help(cool) == HeatPumpHelp::WITH_HOUSE);
    cool.cooling_support = false;
    assert(heat_pump_help(cool) == HeatPumpHelp::WITH_HOUSE);
    cool.house_cooling = false;
    assert(heat_pump_help(cool) == HeatPumpHelp::NONE);
    cool.cooling_support = true;
    cool.heat_pump_running = false;
    assert(heat_pump_help(cool) == HeatPumpHelp::NONE);

    // Wire values the web app compares against.
    assert(std::string(heat_pump_help_name(HeatPumpHelp::NONE)) == "geen");
    assert(std::string(heat_pump_help_name(HeatPumpHelp::CHILL_ONLY)) == "alleen chill");
    assert(std::string(heat_pump_help_name(HeatPumpHelp::WITH_HOUSE)) == "met huis");
  }

  {
    // Hookup check, with readings from a heating Chill measured before and after its inlet
    // and outlet were swapped (loop 29.0 / 25.7 C).
    const auto reading = [](float supply, float ret, float water_in, bool judge = true) {
      HookupInput in;
      in.judge = judge;
      in.supply_c = supply;
      in.return_c = ret;
      in.water_in_c = water_in;
      return in;
    };
    const HookupInput reversed_reading = reading(29.0f, 25.7f, 25.9f);
    const HookupInput right_reading = reading(29.1f, 25.6f, 29.0f);

    // Reversed: water-in sits at the return. The verdict follows after kHookupConfirmMs of
    // evidence, not before.
    HookupMemory memory;
    uint32_t t = 1000;
    for (; t < 1000 + kHookupConfirmMs; t += 5000) assert(!update_hookup(memory, reversed_reading, t));
    assert(update_hookup(memory, reversed_reading, t));

    // A right reading clears it only after the same time; a reading in between proves nothing
    // and keeps the evidence gathered so far.
    HookupMemory flip = memory;
    uint32_t u = t;
    for (int i = 0; i < 60; ++i) assert(update_hookup(flip, right_reading, u += 5000));  // 300 s
    for (int i = 0; i < 60; ++i) assert(update_hookup(flip, reading(29.0f, 25.0f, 27.0f), u += 5000));
    for (int i = 0; i < 59; ++i) assert(update_hookup(flip, right_reading, u += 5000));  // 595 s
    assert(!update_hookup(flip, right_reading, u += 5000));                              // 600 s

    // Evidence for the current verdict clears pending evidence against it.
    HookupMemory reset;
    uint32_t v = 0;
    for (int i = 0; i < 100; ++i) update_hookup(reset, reversed_reading, v += 5000);  // 495 s
    update_hookup(reset, right_reading, v += 5000);
    for (int i = 0; i < 100; ++i) assert(!update_hookup(reset, reversed_reading, v += 5000));

    // No judgement: too small a spread, no live loop or settled flow, missing readings.
    HookupMemory idle;
    uint32_t w = 0;
    for (int i = 0; i < 400; ++i) {
      assert(!update_hookup(idle, reading(26.0f, 25.0f, 25.0f), w += 5000));
      assert(!update_hookup(idle, reading(29.0f, 25.7f, 25.9f, false), w += 5000));
      assert(!update_hookup(idle, reading(NAN, 25.7f, 25.9f), w += 5000));
      assert(!update_hookup(idle, reading(29.0f, 25.7f, NAN), w += 5000));
    }
    assert(idle.pending_ms == 0);

    // Cooling: the supply is the cold side; the same rule applies.
    HookupMemory cooling;
    uint32_t c = 0;
    for (int i = 0; i < 200; ++i) assert(!update_hookup(cooling, reading(16.0f, 19.0f, 16.3f), c += 5000));
    for (int i = 0; i < 120; ++i) update_hookup(cooling, reading(16.0f, 19.0f, 18.8f), c += 5000);
    assert(update_hookup(cooling, reading(16.0f, 19.0f, 18.8f), c += 5000));

    // A long gap between updates counts for at most kHookupMaxStepMs.
    HookupMemory gap;
    update_hookup(gap, reversed_reading, 0);
    assert(!update_hookup(gap, reversed_reading, 3600000));
    assert(gap.pending_ms == kHookupMaxStepMs);
  }

  return 0;
}
