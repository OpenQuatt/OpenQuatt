#include "openquatt/includes/control/oq_hp_boot_resume.h"
#include "openquatt/includes/control/oq_hp_restart_guard.h"
#include "openquatt/includes/control/oq_thermal_actuator_logic.h"
#include "openquatt/includes/control/oq_compressor_command_guard.h"
#include "openquatt/includes/incidents/oq_hp_incident_engine.h"
#include <array>
#include <cassert>
#include <cstdint>
#include <limits>

using oq_boot_resume::Policy;

static void observe_running(Policy& p, uint32_t now, int level = 7) {
  p.observe(3999, 2, now);
  p.observe(1999, level, now);
  p.observe(2099, 2, now);
  p.observe(2103, 40, now);
}

static void bootstrap_safety_precedes_existing_link_release() {
  Policy boot;
  boot.begin(true, 0);
  oq_incidents::HpIncidentEngine engine;
  for (uint32_t now = 10000; now <= 70000; now += 10000) {
    oq_incidents::RunObservation run;
    run.now_ms = now;
    run.fresh = run.mode_matches_request = run.compressor_frequency_valid = true;
    run.compressor_frequency_hz = 40;
    engine.observe_run(run);
    engine.observe_link_round(now, true);
    observe_running(boot, now);
    const auto out = engine.outputs();
    assert(out.running_confirmed && !out.must_stop);
    const int adopted = boot.update(now, {out.must_stop, boot.readback_ready(now)}, out.available_for_start);
    if (now < 70000) {
      assert(!out.available_for_start && adopted == 0 && boot.pending(now));
    } else {
      assert(out.available_for_start && adopted == 7 && boot.pending(now) && boot.initialized());
    }
  }
  // A real communication loss retains the existing must-stop during recovery.
  engine.observe_link_round(80000, false);
  engine.observe_link_round(100000, false);
  engine.observe_link_round(120000, false);
  engine.observe_link_round(130000, true);
  const auto recovering = engine.outputs();
  assert(recovering.must_stop && !recovering.available_for_start);
  Policy interrupted;
  interrupted.begin(true, 130000);
  observe_running(interrupted, 130000);
  assert(interrupted.update(130000, {recovering.must_stop, true}, recovering.available_for_start) == 0);
  assert(interrupted.stop_required(130000));
}

int main() {
  bootstrap_safety_precedes_existing_link_release();
  Policy cold;
  cold.begin(false, 0);
  observe_running(cold, 10000);
  assert(!cold.pending(10000));
  assert(cold.update(10000, {false, true}, true) == 0);

  Policy boot;
  boot.begin(true, 0);
  // Requests can arrive in any order. A missing readback is never a run permit.
  boot.observe(2103, 40, 1000);
  assert(!boot.readback_ready(1000));
  assert(boot.update(1000, {false, false}, false) == 0);
  observe_running(boot, 20000);
  assert(boot.readback_ready(20000));
  // Ordinary/queued writes cannot commit adoption, even with ready inputs.
  assert(boot.update(20000, {false, true}, false) == 0);
  assert(boot.pending(20000));
  assert(boot.update(20000, {false, true}, true) == 7);
  assert(boot.initialized() && boot.pending(20000));
  auto provisional = boot;
  assert(provisional.update(20001, {false, false}, true) == 0 && provisional.stop_required(20001));
  provisional = boot;
  provisional.observe(1999, 0, 20001);
  assert(provisional.stop_required(20001));
  assert(boot.update(20001, {false, true}, false) == 0 && boot.pending(20001));
  assert(boot.update(20002, {false, true}, false) == 0 && boot.pending(20002));
  assert(boot.update(25000, {false, true}, true) == 0 && boot.pending(25000) && !boot.holding(25000));
  boot.expect(7);
  boot.observe(3999, 2, 25001);
  boot.observe(1999, 7, 25002);
  assert(!boot.update(25003, {false, true}, true) && boot.active());
  boot.poll(1999);
  boot.expect(8);
  boot.observe(1999, 8, 25004);
  boot.poll(3999);
  boot.observe(3999, 2, 25005);
  assert(!boot.update(25006, {false, true}, true) && boot.active());
  boot.poll(1999);
  boot.observe(1999, 7, 25007);
  assert(!boot.update(25008, {false, true}, true) && boot.active());
  boot.expect(8);
  auto expired = boot;
  expired.poll(1999);
  expired.observe(1999, 8, 120000);
  assert(!expired.update(120000, {false, true}, true) && expired.stop_required(120000));
  boot.poll(1999);
  boot.observe(1999, 8, 25009);
  assert(!boot.update(25010, {false, true}, true) && !boot.active());
  assert(!boot.stop_required(25000) && !boot.active());
  assert(boot.update(20001, {false, true}, true) == 0);  // Once only.

  // No new admission after expiry, even if a safe ODU cycle spanned the deadline.
  for (bool live : {false, true}) {
    Policy cycle;
    cycle.begin(true, 0, live);
    for (uint32_t t = 5000; t <= 125000; t += 5000) {
      observe_running(cycle, t);
      if (t >= 110000) {
        cycle.observe(2099, 4, t);
        cycle.observe(2103, 0, t);
      }
      assert(!cycle.update(t, {false, true, t >= 110000}, false));
      assert(cycle.holding(t) && !cycle.stop_required(t));
    }
    auto stale = cycle;
    assert(!stale.update(125001, {false, false, true}, true) && stale.stop_required(125001));
    observe_running(cycle, 125002);
    assert(!cycle.update(125002, {false, true}, true) && cycle.stop_required(125002));
  }

  // Comfort can wait while safety is continuously valid. Deadline is fixed.
  Policy waiting;
  waiting.begin(true, 0);
  observe_running(waiting, 20000);
  assert(waiting.update(20000, {false, true}, false) == 0);
  observe_running(waiting, 119999);
  assert(waiting.update(119999, {false, true}, false) == 0);
  assert(waiting.pending(119999));
  assert(!waiting.pending(120000));
  assert(waiting.stop_required(120000));
  assert(waiting.update(120000, {false, true}, true) == 0);
  observe_running(waiting, 120001);
  assert(waiting.update(120001, {false, true}, true) == 0);

  Policy blind;
  blind.begin(true, 0);
  assert(blind.update(59999, {false, false}, false) == 0);
  assert(blind.pending(59999));
  assert(blind.update(60000, {false, false}, false) == 0);
  assert(blind.stop_required(60000));

  // Permission/fault/flow/defrost/oil-return aborts are irreversible. A partial
  // recovery or repeated keepalive must not extend or reopen acquisition.
  Policy aborted;
  aborted.begin(true, 0);
  observe_running(aborted, 10000);
  assert(aborted.update(10000, {true, true}, true) == 0);
  assert(aborted.stop_required(10000));
  observe_running(aborted, 11000);
  assert(aborted.update(11000, {false, true}, true) == 0);

  Policy stale;
  stale.begin(true, 0);
  observe_running(stale, 10000);
  assert(stale.update(10000, {false, true}, false) == 0);
  assert(!stale.readback_ready(25001));
  assert(stale.update(25001, {false, false}, true) == 0);
  assert(stale.stop_required(25001));

  for (auto address : {3999, 1999, 2099, 2103}) {
    Policy stopping;
    stopping.begin(true, 0);
    observe_running(stopping, 10000);
    stopping.observe(address, 0, 10001);
    assert(stopping.stop_required(10001));
    observe_running(stopping, 10002);
    assert(stopping.update(10002, {false, true}, true) == 0);
    Policy invalid;
    invalid.begin(true, 0);
    invalid.observe(address, NAN, 10000);
    assert(invalid.stop_required(10000));
  }
  for (float mode : {1.0f, 3.0f, 4.0f}) {
    Policy other_mode;
    other_mode.begin(true, 0);
    other_mode.observe(2099, mode, 1000);
    if (mode == 4) {
      assert(other_mode.holding(1000));
      other_mode.update(60000, {false, false}, false);
    }
    assert(other_mode.stop_required(mode == 4 ? 60000 : 1000));
  }
  // All admitted boots may wait for OT, but must establish safety before 60 s.
  for (bool live : {false, true}) {
    Policy just_in_time;
    just_in_time.begin(true, 0, live);
    assert(!just_in_time.update(45000, {false, false}, false));
    assert(just_in_time.holding(45000));
    observe_running(just_in_time, 59999);
    assert(!just_in_time.update(59999, {false, true, false, true}, false));
    assert(just_in_time.update(60000, {false, true}, true) == 7);

    Policy missing_safety;
    missing_safety.begin(true, 0, live);
    observe_running(missing_safety, 59999);
    assert(!missing_safety.update(59999, {false, false, false, true}, false));
    assert(!missing_safety.update(60000, {false, true, false, true}, false));
    assert(missing_safety.stop_required(60000));

    for (uint32_t recovered : {47000U, 152000U}) {
      Policy boot_ot;
      boot_ot.begin(true, 0, live);
      for (uint32_t t = 10000; t < recovered; t += 10000) {
        observe_running(boot_ot, t);
        assert(!boot_ot.update(t, {false, true, false, true}, true));
        assert(boot_ot.holding(t));
      }
      observe_running(boot_ot, recovered);
      assert(!boot_ot.update(recovered, {false, true}, false));
      if (recovered < 120000) {
        assert(boot_ot.pending(119999) && boot_ot.stop_required(120000));
      } else {
        assert(boot_ot.pending(299999) && boot_ot.stop_required(300000));
      }
      assert(boot_ot.update(recovered, {false, true}, true) == 7);
    }
  }
  // An ODU cycle can finish after 120 s but does not freeze OT eligibility.
  for (bool missing : {true, false}) {
    Policy dip;
    dip.begin(true, 0, true);
    for (uint32_t t = 10000; t <= 130000; t += 10000) {
      observe_running(dip, t);
      if (t > 10000) dip.observe(2099, 4, t);
      assert(!dip.update(t, {false, true, t > 10000, t == 10000 ? !missing : missing}, false));
      assert(dip.pending(t));
    }
    observe_running(dip, 130001);
    assert(dip.update(130001, {false, true}, true) == (missing ? 7 : 0));
    assert(dip.stop_required(130001) == !missing);
  }
  Policy late;
  late.begin(true, 0);
  observe_running(late, 60000);
  assert(!late.update(60000, {false, true}, true));
  assert(late.stop_required(60000));
  Policy hp1, hp2;
  hp1.begin(true, 0);
  hp2.begin(true, 0);
  observe_running(hp1, 10000);
  observe_running(hp2, 10000);
  hp1.cancel();
  assert(hp2.update(10000, {false, true}, true) == 7);

  // millis wrap and exact freshness boundaries.
  Policy wrap;
  constexpr uint32_t start = UINT32_MAX - 10000U;
  wrap.begin(true, start);
  observe_running(wrap, start);
  assert(wrap.readback_ready(start + 15000U));
  assert(!wrap.readback_ready(start + 15001U));
  assert(!wrap.update(start, {false, true}, false));
  observe_running(wrap, start + 119999U);
  assert(wrap.update(start + 119999U, {false, true}, true) == 7);

  // Continuation bypasses no new-start rest gate. Once stopped, normal
  // confirmed-off evidence is still required before another start.
  oq_hp_restart_guard::Policy rest;
  rest = {240000, 15000};
  rest.invalidate();
  assert(!rest.can_start(20000));
  assert(oq_thermal_actuator::decide_preflight(7, 7, false, 2, 240000, false, false) ==
         oq_thermal_actuator::PreflightBlock::NONE);
  assert(oq_thermal_actuator::decide_preflight(7, 0, false, 2, 240000, false, false) ==
         oq_thermal_actuator::PreflightBlock::HP_REST);

  // Pump and compressor writes queued before inputs change are revalidated;
  // reads remain unmodified (and can therefore feed the ODU watchdog).
  for (uint16_t address : {1999, 3999, 2006, 2010, 2015}) {
    const std::array<uint8_t, 5> write{6, static_cast<uint8_t>(address >> 8), static_cast<uint8_t>(address), 0, 0};
    assert(!oq_command_guard::allows(write.data(), write.size(), [](uint16_t, uint16_t) { return false; }));
  }
  const std::array<uint8_t, 5> read{3, 7, 207, 0, 1};
  assert(oq_command_guard::allows(read.data(), read.size(), [](uint16_t, uint16_t) { return false; }));
}
