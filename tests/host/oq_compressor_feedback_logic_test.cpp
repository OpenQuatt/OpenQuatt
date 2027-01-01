#include <cassert>
#include <cmath>
#include <cstdint>

#include "includes/control/oq_compressor_feedback_logic.h"

using namespace oq_compressor_feedback;
namespace {
std::array<uint8_t, kLevels> table() { return {0, 20, 26, 30, 48, 55, 61, 72, 80, 85, 90}; }
std::array<uint8_t, kLevels> extended_table() {
  std::array<uint8_t, kLevels> result{};
  result[1] = 20, result[2] = 26, result[3] = 30, result[4] = 36, result[5] = 40;
  result[6] = 45, result[7] = 48, result[8] = 52, result[9] = 55, result[10] = 60;
  result[11] = 65, result[12] = 68, result[13] = 72, result[14] = 76, result[15] = 82;
  result[16] = 85, result[17] = 90, result[18] = 95, result[19] = 102, result[20] = 110;
  return result;
}
Observation reading(uint32_t now, int level = 2, float actual = 48) {
  return {now, level, 2, actual, 2, 35, true, false, true, now, 0};
}
Snapshot confirm(Observer& observer, uint32_t start = 1000, int level = 2, float actual = 48, uint8_t variant = 3) {
  Snapshot result;
  for (uint32_t elapsed = 0; elapsed <= kStartupMs + kSettlingMs + 10000; elapsed += 10000)
    result = observer.observe(table(), variant, reading(start + elapsed, level, actual));
  return result;
}
void test_live_feedback_and_nonmonotonic_response() {
  Observer observer;
  auto out = observer.observe(table(), 3, reading(1000));
  assert(out.missing && out.settling && out.frequency(2, 26) == 26);
  // An unconfirmed transition must not become a learned low-frequency floor.
  assert(out.frequency(1, 20) == 20 && out.frequency(3, 30) == 30);
  out = confirm(observer);
  assert(out.frequency(1, 20) == 48 && out.frequency(2, 26) == 48);
  assert(out.frequency(3, 30) == 30 && out.frequency(4, 48) == 48);
  // Raising the command to a working 30 Hz point must remain possible.
  out = observer.observe(table(), 3, reading(171000, 3, 30));
  assert(out.frequency(2, 26) == 48 && out.frequency(3, 30) == 30);
  // A stop does not immediately erase the evidence and invite the same Duo start.
  auto stopped = reading(181000, 0, 0);
  stopped.working_mode = 0;
  out = observer.observe(table(), 3, stopped);
  assert(!out.missing && out.frequency(2, 26) == 48);
  Observer independent;
  assert(independent.observe(table(), 3, stopped).frequency(2, 26) == 26);
}
void test_transients_and_missing_receipts() {
  for (int transient = 0; transient < 2; ++transient) {
    Observer observer;
    Snapshot out;
    for (uint32_t now = 1000; now <= 241000; now += 10000) {
      auto in = reading(now);
      in.may_learn = transient != 1;
      in.defrost = transient == 0;
      out = observer.observe(table(), 3, in);
    }
    auto stopped = reading(251000, 0, 0);
    stopped.working_mode = 0;
    out = observer.observe(table(), 3, stopped);
    assert(out.frequency(2, 26) == 26);
  }
  Observer observer;
  confirm(observer);
  for (int fault = 0; fault < 5; ++fault) {
    auto in = reading(171000);
    if (fault == 0) in.fresh = false;
    if (fault == 1) in.actual_hz = NAN;
    if (fault == 2) in.actual_hz = 0;
    if (fault == 3) in.actual_hz = 91;
    if (fault == 4) in.working_mode = 0;
    assert(observer.observe(table(), 3, in).missing);
  }
  auto defrost = reading(171000);
  defrost.defrost = true;
  const auto out = observer.observe(table(), 3, defrost);
  assert(!out.missing && out.frequency(2, 26) == 26);
}
void test_extended_table_feedback_accepts_f20() {
  const auto extended = extended_table();
  Observer observer;
  Snapshot out;
  for (uint32_t elapsed = 0; elapsed <= kStartupMs + kSettlingMs + 10000; elapsed += 10000)
    out = observer.observe(extended, 4, reading(1000 + elapsed, 20, 110));
  assert(!out.missing && !out.settling && out.qualified_run && out.current_level_stable);
  assert(out.frequency(20, 110) == 110 && out.confirmed_frequency(20, 110) == 110);
  assert(out.frequency(18, extended[18]) == extended[18]);
  Observer legacy;
  assert(legacy.observe(table(), 3, reading(1000, 10, 110)).missing);
}
void test_physical_run_age_resets_without_an_applied_level_or_mode_change() {
  constexpr uint32_t required_run_ms = 400000;
  for (int interruption = 0; interruption < 3; ++interruption) {
    Observer observer;
    for (uint32_t now = 1000; now <= 401000; now += 10000) observer.observe(table(), 3, reading(now));
    assert(!observer.running_for(400999, required_run_ms));
    assert(observer.running_for(401000, required_run_ms));

    uint32_t fresh_at = 441000;
    if (interruption < 2) {
      auto interrupted = reading(411000);
      if (interruption == 0)
        interrupted.actual_hz = 0;
      else
        interrupted.fresh = false;
      observer.observe(table(), 3, interrupted);
      assert(!observer.running_for(411000, required_run_ms));
      fresh_at = 421000;
    }
    auto restored = observer.observe(table(), 3, reading(fresh_at));
    assert(!restored.qualified_run && !observer.running_for(fresh_at, required_run_ms));
    for (uint32_t elapsed = 10000; elapsed <= required_run_ms; elapsed += 10000)
      restored = observer.observe(table(), 3, reading(fresh_at + elapsed));
    assert(restored.qualified_run && observer.running_for(fresh_at + required_run_ms, required_run_ms));
  }
}
void test_expiry_context_identity_and_recovery() {
  Observer original;
  confirm(original);
  auto stopped = reading(171000, 0, 0);
  stopped.working_mode = 0;
  for (int change = 0; change < 5; ++change) {
    auto observer = original;
    auto in = stopped;
    auto nominal = table();
    uint8_t variant = 3;
    if (change == 0) in.now_ms += kResponseLifetimeMs;
    if (change == 1) in.outside_c += 3;
    if (change == 2) in.outlet_c += 6;
    if (change == 3) nominal[2] = 25;
    if (change == 4) variant = 2;
    const auto out = observer.observe(nominal, variant, in);
    assert(out.frequency(2, nominal[2]) == nominal[2]);
  }
  auto observer = original;
  for (uint32_t now = 171000; now <= 211000; now += 10000) observer.observe(table(), 3, reading(now, 2, 26));
  stopped.now_ms = 221000;
  const auto recovered = observer.observe(table(), 3, stopped);
  assert(recovered.frequency(2, 26) == 26 && recovered.frequency(1, 20) == 20);
  // Millis rollover must neither erase a recent response nor skip confirmation.
  Observer rollover;
  Snapshot out;
  const uint32_t changed = UINT32_MAX - 50000;
  for (uint32_t elapsed = 1000; elapsed <= 211000; elapsed += 10000) {
    auto in = reading(changed + elapsed);
    in.applied_ms = changed;
    out = rollover.observe(table(), 3, in);
  }
  assert(out.frequency(1, 20) == 48 && out.frequency(2, 26) == 48);
}
void test_receipt_after_response_window() {
  Observer observer;
  confirm(observer);
  auto in = reading(171000, 3, 48);
  in.applied_ms = 171000;
  in.received_ms = 170999;
  auto out = observer.observe(table(), 3, in);
  assert(out.missing && out.settling);
  assert(out.frequency(3, 30) == 30 && out.confirmed_frequency(3, 30) == 30);
  in.now_ms = in.received_ms = 181000;
  out = observer.observe(table(), 3, in);
  assert(!out.missing && out.settling);
  assert(out.hold_level(3, true, true, true) == 3);
  assert(out.hold_level(3, false, true, true) == 0);  // Caps and excluded ranges take precedence.
  assert(out.hold_level(3, true, false, true) == 0);  // Peak power takes precedence.
  assert(out.hold_level(0, true, true, true) == 0);
  auto stopped = reading(191000, 0, 0);
  stopped.working_mode = 0;
  auto inspect = observer;
  assert(inspect.observe(table(), 3, stopped).frequency(3, 30) == 30);
  in.now_ms = in.received_ms = 202000;
  in.actual_hz = 30;
  out = observer.observe(table(), 3, in);
  assert(out.settling);
  for (uint32_t now = 212000; now <= 232000; now += 10000) {
    in.now_ms = in.received_ms = now;
    out = observer.observe(table(), 3, in);
  }
  assert(!out.settling && out.frequency(2, 26) == 48 && out.frequency(3, 30) == 30);
  in = reading(0x90000000U);
  out = observer.observe(table(), 3, in);
  assert(!out.missing && !out.settling);  // A command can be older than half the millis period.
}
void test_unsettled_response_is_not_learned_or_held_forever() {
  Observer observer;
  Snapshot out;
  for (uint32_t now = 1000; now <= 241000; now += 10000) {
    auto in = reading(now, 2, (now / 10000) % 2 == 0 ? 30 : 40);
    out = observer.observe(table(), 3, in);
    assert(!out.response_changed);
  }
  assert(!out.missing && !out.settling);
  auto stopped = reading(251000, 0, 0);
  stopped.working_mode = 0;
  assert(observer.observe(table(), 3, stopped).frequency(2, 26) == 26);
}
void test_previous_level_confirmation_cannot_prove_a_new_command() {
  Observer observer;
  auto out = confirm(observer, 1000, 4, 48);
  assert(out.current_level_stable && (out.confirmed_mask & (1U << 4)));
  auto other = reading(171000, 5, 52);
  other.applied_ms = 170000;
  observer.observe(table(), 3, other);
  for (uint32_t now = 181000; now <= 371000; now += 10000) {
    auto in = reading(now, 4, (now / 10000) % 2 == 0 ? 48 : 52);
    in.applied_ms = 180000;
    out = observer.observe(table(), 3, in);
    assert(!out.current_level_stable);
  }
  assert(!out.settling && out.qualified_run && (out.confirmed_mask & (1U << 4)));
  for (uint32_t now = 381000; now <= 411000; now += 10000) {
    auto in = reading(now, 4, 48);
    in.applied_ms = 180000;
    out = observer.observe(table(), 3, in);
  }
  assert(out.current_level_stable);
}
void test_receipt_and_control_clock_origins_are_independent() {
  Observer observer;
  Snapshot out;
  for (uint32_t elapsed = 0; elapsed <= 160000; elapsed += 10000) {
    auto in = reading(1000 + elapsed);
    in.applied_ms = 500;
    in.received_ms = 90000 + elapsed;
    in.receipt_age_ms = 5;
    out = observer.observe(table(), 3, in);
    assert(out.missing == (elapsed == 0));
  }
  assert(!out.settling && out.frequency(1, 20) == 48);
  auto stopped = reading(171000, 0, 0);
  stopped.working_mode = 0;
  // Cache lifetime uses the control clock, not the source clock's origin.
  assert(observer.observe(table(), 3, stopped).frequency(2, 26) == 48);
  stopped.now_ms = 801000;
  assert(observer.observe(table(), 3, stopped).frequency(2, 26) == 26);
  auto stale = reading(811000);
  stale.applied_ms = 810000;
  stale.received_ms = 500;
  stale.receipt_age_ms = 2000;
  assert(observer.observe(table(), 3, stale).missing);
  stale.received_ms = 10000;
  stale.receipt_age_ms = 10;
  assert(!observer.observe(table(), 3, stale).missing);
}
void test_startup_plateaus_never_qualify_an_override() {
  for (uint8_t variant : {3, 4}) {
    for (int plateau : {44, 45, 46, 54, 55, 56}) {
      for (uint32_t duration : {60000U, 300000U, 900000U}) {
        Observer observer;
        Snapshot out;
        for (uint32_t now = 1000; now <= duration + 1000; now += 10000) {
          auto in = reading(now, 2, plateau);
          in.may_learn = now >= kStartupMs;
          out = observer.observe(table(), variant, in);
          assert(!out.qualified_run && !out.response_changed);
          assert(out.frequency(2, 26) == (now == 1000 ? 26 : plateau));
          assert(out.confirmed_frequency(2, 26) == 26 && out.confirmed_frequency(1, 20) == 20);
        }
        for (uint32_t now = duration + 11000; now <= duration + kStartupMs + 51000; now += 10000)
          out = observer.observe(table(), variant, reading(now, 2, 26));
        assert(out.qualified_run && out.confirmed_frequency(2, 26) == 26);
        auto stopped = reading(duration + kStartupMs + 61000, 0, 0);
        stopped.working_mode = 0;
        out = observer.observe(table(), variant, stopped);
        assert(!out.qualified_run && out.frequency(1, 20) == 20 && out.frequency(2, 26) == 26);
      }
    }
  }
}
void test_confirmed_power_excludes_live_boost_and_old_run() {
  Observer observer;
  auto out = confirm(observer);
  assert(out.qualified_run && out.confirmed_frequency(2, 26) == 48);
  auto oil = reading(171000, 2, 50);
  oil.may_learn = false;
  out = observer.observe(table(), 3, oil);
  assert(out.frequency(2, 26) == 50 && out.confirmed_frequency(2, 26) == 48);
  // Contradictory live feedback withdraws old capacity immediately, before a
  // new 30s learning window can finish (including inferred lower commands).
  out = observer.observe(table(), 3, reading(181000, 2, 26));
  assert(out.confirmed_frequency(2, 26) == 26 && out.confirmed_frequency(1, 20) == 20);
  auto stopped = reading(191000, 0, 0);
  stopped.working_mode = 0;
  out = observer.observe(table(), 3, stopped);
  assert(out.frequency(2, 26) == 48 && out.confirmed_frequency(2, 26) == 26);
  // Keep the prior evidence for planning, but a fresh startup must qualify its
  // own sustainable output before the other running HP may be shed.
  for (uint32_t now = 201000; now <= 601000; now += 10000) {
    out = observer.observe(table(), 3, reading(now, 2, 45));
    assert(!out.qualified_run && out.confirmed_frequency(2, 26) == 26);
  }
  // A stable 48Hz floor still qualifies; it is not a startup plateau ban on
  // all overrides, nor a permanent Single/Duo restriction.
  for (uint32_t now = 611000; now <= 771000; now += 10000) out = observer.observe(table(), 3, reading(now, 2, 48));
  assert(out.qualified_run && out.confirmed_frequency(2, 26) == 48);
}
void test_run_continuity_and_per_command_capacity() {
  for (int fault = 0; fault < 8; ++fault) {
    Observer observer;
    auto out = confirm(observer);
    assert(out.confirmed_frequency(2, 26) == 48);
    // An inferred lower command is useful for planning, never proof for shedding.
    assert(out.frequency(1, 20) == 48 && out.confirmed_frequency(1, 20) == 20);
    auto in = reading(171000);
    if (fault == 0) in.actual_hz = 0;
    if (fault == 1) in.fresh = false;
    if (fault == 2) in.actual_hz = NAN;
    if (fault == 3) in.actual_hz = 91;
    if (fault == 4) in.working_mode = 0;
    if (fault == 5) in.defrost = true;
    if (fault == 6) in.applied_level = 0;
    if (fault < 7) {
      out = observer.observe(table(), 3, in);
      assert(!out.qualified_run && out.confirmed_frequency(2, 26) == 26);
    }
    // fault 7 hides the stop inside a receipt gap, even if fresh stays true.
    for (uint32_t now = 201000; now <= 531000; now += 10000) {
      out = observer.observe(table(), 3, reading(now, 2, 45));
      assert(!out.qualified_run && out.confirmed_frequency(2, 26) == 26);
    }
    // A stable but different command cannot reconfirm the old 26->48 entry.
    for (uint32_t now = 541000; now <= 701000; now += 10000) out = observer.observe(table(), 3, reading(now, 5, 55));
    assert(out.qualified_run && out.frequency(2, 26) == 48 && out.confirmed_frequency(2, 26) == 26);
    for (uint32_t now = 711000; now <= 751000; now += 10000) out = observer.observe(table(), 3, reading(now, 2, 48));
    assert(out.confirmed_frequency(2, 26) == 48 && out.confirmed_frequency(1, 20) == 20);
    // Unflagged 45/55 plateaus cannot become confirmed overrides later either.
    for (uint32_t now = 761000; now <= 801000; now += 10000) {
      out = observer.observe(table(), 3, reading(now, 2, 45));
      assert(out.confirmed_frequency(2, 26) == 26);
    }
  }
}
void test_startup_shape_withdraws_previous_capacity_between_receipts() {
  for (uint8_t variant : {3, 4}) {
    for (int plateau : {44, 45, 46, 54, 55, 56}) {
      Observer observer;
      auto out = confirm(observer, 1000, 2, 48, variant);
      assert(out.confirmed_frequency(2, 26) == 48);
      // No zero sample, stale flag or >30s receipt gap exposes the restart.
      out = observer.observe(table(), variant, reading(171000, 2, plateau));
      assert(!out.qualified_run && out.confirmed_mask == 0 && out.confirmed_frequency(2, 26) == 26);
      for (uint32_t now = 181000; now <= 341000; now += 10000) {
        out = observer.observe(table(), variant, reading(now, 2, 48));
        if (now < 331000) assert(out.confirmed_frequency(2, 26) == 26);
      }
      assert(out.confirmed_frequency(2, 26) == 48);
    }
  }
}
void test_recovery_restarts_local_startup_timer() {
  Observer observer;
  confirm(observer);
  observer.observe(table(), 3, reading(171000, 2, 0));
  Snapshot out;
  for (uint32_t now = 181000; now <= 341000; now += 10000) {
    out = observer.observe(table(), 3, reading(now, 2, 48));
    if (now < 331000) assert(!out.qualified_run && out.confirmed_frequency(2, 26) == 26);
  }
  assert(out.qualified_run && out.confirmed_frequency(2, 26) == 48);
}
void test_response_to_higher_command_has_a_bounded_wait() {
  Observer observer;
  observer.observe(table(), 3, reading(1000, 2, 26));
  auto update = [&](uint32_t now, float actual) {
    auto in = reading(now, 4, actual);
    in.applied_ms = 11000;
    return observer.observe(table(), 3, in);
  };
  auto out = update(11000, 26);
  assert(out.missing && !out.awaiting_requested_hz);
  out = update(16000, 26);
  assert(out.awaiting_requested_hz && out.frequency(4, 48) == 26 && !out.qualified_run);
  assert(!update(20000, 47).awaiting_requested_hz);
  assert(update(40999, 26).awaiting_requested_hz);
  assert(!update(41000, 26).awaiting_requested_hz);
  out = update(42000, 0);
  assert(out.missing && !out.awaiting_requested_hz);
}
void test_startup_ramp_plans_with_the_command() {
  // V1.5-aanloop op een 30 Hz-commando: 3 en 10 Hz, dan doorschieten naar 39 Hz.
  Observer observer;
  observer.observe(table(), 3, reading(0, 0, 0));
  observer.observe(table(), 3, reading(1000, 3, 3));
  auto out = observer.observe(table(), 3, reading(11000, 3, 3));
  assert(!out.missing && out.spinning_up);
  // Planning gebruikt het commando, bewezen vermogen blijft de gemeten aanloop.
  assert(out.frequency(3, 30) == 30 && out.confirmed_frequency(3, 30) == 3);
  out = observer.observe(table(), 3, reading(21000, 3, 10));
  assert(out.spinning_up && out.frequency(3, 30) == 30 && out.confirmed_frequency(3, 30) == 10);
  // 29 Hz is nog aanloop: bij het laagste commando ligt dat onder de kaart.
  out = observer.observe(table(), 3, reading(26000, 3, 29));
  assert(out.spinning_up && out.frequency(3, 30) == 30);
  out = observer.observe(table(), 3, reading(31000, 3, 39));
  assert(!out.spinning_up && out.frequency(3, 30) == 39);
  // Eenmaal op commando telt een latere dip of begrenzing gewoon als gemeten Hz.
  out = observer.observe(table(), 3, reading(41000, 3, 22));
  assert(!out.spinning_up && out.frequency(3, 30) == 22);
  // Een ODU die het commando nooit haalt, wordt na kStartupMs weer op de gemeten Hz gepland.
  Observer capped;
  capped.observe(table(), 3, reading(0, 0, 0));
  for (uint32_t now = 1000; now <= kStartupMs + 11000; now += 10000) {
    out = capped.observe(table(), 3, reading(now, 3, 20));
    if (now > 1000) assert(out.spinning_up == (now - 1000 < kStartupMs));
  }
  assert(!out.spinning_up && out.frequency(3, 30) == 20);
  // Een nieuwe run na een stop begint een nieuwe aanloop.
  auto stopped = reading(kStartupMs + 21000, 0, 0);
  stopped.working_mode = 0;
  capped.observe(table(), 3, stopped);
  capped.observe(table(), 3, reading(kStartupMs + 31000, 3, 5));
  out = capped.observe(table(), 3, reading(kStartupMs + 41000, 3, 5));
  assert(out.spinning_up && out.frequency(3, 30) == 30);
  // Een telemetriegat midden in een begrensde run is geen start: na herstel blijft de gemeten Hz gelden.
  Observer gap;
  confirm(gap, 1000, 3, 39);
  out = gap.observe(table(), 3, reading(kStartupMs + 51000, 3, 39));
  assert(!out.spinning_up);
  out = gap.observe(table(), 3, reading(kStartupMs + 101000, 3, 22));
  assert(!out.spinning_up && out.frequency(3, 30) == 22);
  auto blip = reading(kStartupMs + 111000, 3, 22);
  blip.fresh = false;
  gap.observe(table(), 3, blip);
  out = gap.observe(table(), 3, reading(kStartupMs + 121000, 3, 22));
  assert(!out.spinning_up && out.frequency(3, 30) == 22);
  // Een gemelde stilstand (0 Hz bij een commando) opent wel een nieuwe aanloop.
  gap.observe(table(), 3, reading(kStartupMs + 131000, 3, 0));
  out = gap.observe(table(), 3, reading(kStartupMs + 141000, 3, 10));
  assert(out.spinning_up && out.frequency(3, 30) == 30);
  // Ook een stilstand die de ODU in een andere modus of tijdens ontdooien meldt, terwijl de stand blijft staan.
  for (bool defrost : {false, true}) {
    Observer restarted;
    confirm(restarted, 1000, 3, 39);
    auto halted = reading(171000, 3, 0);
    halted.working_mode = defrost ? 2 : 0;
    halted.defrost = defrost;
    restarted.observe(table(), 3, halted);
    out = restarted.observe(table(), 3, reading(181000, 3, 10));
    assert(out.spinning_up && out.frequency(3, 30) == 30);
  }
  // Een onderbreking tijdens de aanloop beëindigt hem niet, en verlengt de grens van kStartupMs ook niet.
  for (bool mode_blip : {false, true}) {
    Observer interrupted;
    interrupted.observe(table(), 3, reading(0, 0, 0));
    assert(interrupted.observe(table(), 3, reading(10000, 3, 3)).spinning_up);
    auto broken = reading(20000, 3, 5);
    if (mode_blip)
      broken.working_mode = 0;
    else
      broken.fresh = false;
    interrupted.observe(table(), 3, broken);
    out = interrupted.observe(table(), 3, reading(30000, 3, 10));
    assert(out.spinning_up && out.frequency(3, 30) == 30);
    assert(interrupted.observe(table(), 3, reading(10000 + kStartupMs - 1, 3, 20)).spinning_up);
    out = interrupted.observe(table(), 3, reading(10000 + kStartupMs, 3, 20));
    assert(!out.spinning_up && out.frequency(3, 30) == 20);
  }
  // Na een herstart van de regelaar draait de compressor al: een begrensde run is dan geen aanloop, ook niet
  // als de regelaar zelf nog stand 0 heeft.
  for (int first_level : {0, 3}) {
    Observer adopted;
    adopted.observe(table(), 3, reading(1000, first_level, 20));
    out = adopted.observe(table(), 3, reading(11000, 3, 20));
    assert(!out.missing && !out.spinning_up && out.frequency(3, 30) == 20);
  }
  // Een andere frequentietabel tijdens stilstand vergeet de stilstand niet.
  Observer retabled;
  retabled.observe(table(), 3, reading(1000, 0, 0));
  retabled.observe(table(), 4, reading(11000, 3, 3));
  assert(retabled.observe(table(), 4, reading(21000, 3, 3)).spinning_up);
}
}  // namespace
int main() {
  test_startup_ramp_plans_with_the_command();
  test_live_feedback_and_nonmonotonic_response();
  test_transients_and_missing_receipts();
  test_extended_table_feedback_accepts_f20();
  test_physical_run_age_resets_without_an_applied_level_or_mode_change();
  test_expiry_context_identity_and_recovery();
  test_receipt_after_response_window();
  test_unsettled_response_is_not_learned_or_held_forever();
  test_previous_level_confirmation_cannot_prove_a_new_command();
  test_receipt_and_control_clock_origins_are_independent();
  test_startup_plateaus_never_qualify_an_override();
  test_confirmed_power_excludes_live_boost_and_old_run();
  test_run_continuity_and_per_command_capacity();
  test_recovery_restarts_local_startup_timer();
  test_response_to_higher_command_has_a_bounded_wait();
  test_startup_shape_withdraws_previous_capacity_between_receipts();
}
