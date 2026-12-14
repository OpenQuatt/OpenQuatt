#include "tests/fixtures/compressor_command_runtime.h"
#include "openquatt/includes/control/oq_flow_control_logic.h"

namespace {

using compressor_command_fixture::command;
using compressor_command_fixture::prepare_running_boot;
using compressor_command_fixture::queued;
using compressor_command_fixture::reset;

void boot_reads_hold_all_writes_and_abort_on_safety_loss() {
  reset();
  auto& boot = oq_incident_manager.boot[0];
  boot.begin(true, test_now_ms);
  for (const auto address : {1999, 3999, 2006, 2010, 2015}) {
    assert(!queued(true, address, 0));
    assert(!oq_command_runtime::guarded_write(true, address, 0));
  }
#if OQ_TOPOLOGY_DUO
  assert(!queued(false, 2010, 0));
  assert(!queued(false, 2015, 0));
  assert(queued(false, 2006, 0));
#endif
  const std::array<uint8_t, 5> read{3, 7, 207, 0, 1};
  assert(oq_command_runtime::queued_command(true, read.data(), read.size()));
  assert(boot.pending(test_now_ms));
  oq_water_temp_hard_trip_active = true;
  assert(queued(true, 3999, 0));
  assert(boot.stop_required(test_now_ms));
  assert(!queued(true, 3999, 2));
  reset();
  oq_incident_manager.boot[0].begin(true, test_now_ms);
  oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
    return oq_boot_resume_runtime::Sources{true, false, true, 1000};
  };
  oq_boot_resume_runtime::update(true);
  assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
  reset();
  oq_incident_manager.boot[0].begin(true, test_now_ms);
  oq_boot_resume_runtime::read_sources = nullptr;
  assert(oq_boot_resume_runtime::update(true, true, true) == 0);
  assert(oq_incident_manager.boot[0].pending(test_now_ms));
  test_now_ms += oq_boot_resume::SAFETY_ACQUISITION_MS;
  assert(oq_boot_resume_runtime::update(true, true, true) == 0);
  assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
}

void stale_maximum_pump_write_is_rechecked_without_blocking_a_stop() {
  reset();
  static bool provisional = false;
  oq_command_runtime::pump_command_allowed = [](uint8_t, uint16_t address, int pwm) {
    if (address != 2015) return true;
    return oq_flow_control::allow_maximum_pump_write(pwm, oq_control_mode_code, false, false, provisional);
  };
  oq_control_mode_code = 2;
  for (const bool hp1 : {true, false}) {
#if !OQ_TOPOLOGY_DUO
    if (!hp1) continue;
#endif
    assert(oq_command_runtime::guarded_write(hp1, 2015, 50));  // queued before postflow
    oq_control_mode_code = 1;
    assert(queued(hp1, 2015, 50));  // Ordinary postflow keeps the stock recovery policy.
    assert(oq_command_runtime::guarded_write(hp1, 2015, 50));
    assert(queued(hp1, 2015, 440));
    assert(queued(hp1, 2010, 0));
    assert(queued(hp1, 1999, 0) && queued(hp1, 3999, 0));
    oq_control_mode_code = 2;
    assert(queued(hp1, 2015, 50));  // Ordinary manual control retains range.
    provisional = true;
    assert(!queued(hp1, 2015, 50));
    assert(queued(hp1, 2015, 440) && queued(hp1, 3999, 0));
    provisional = false;
    assert(queued(hp1, 2015, 50));  // Ordinary manual control restored after adoption.
  }
  reset();
}

void stale_nonmaximum_pump_frame_cannot_cross_circulation_ownership() {
  using namespace oq_flow_control;
  reset();
  static bool hold = false;
  static bool postflow = false;
  pump_intent = {};
  oq_command_runtime::pump_command_allowed = [](uint8_t hp, uint16_t address, int value) {
    const auto owner = pump_owner(oq_control_mode_code, postflow, hold ? BootPump::HOLD : BootPump::NORMAL);
    pump_intent.enter(owner);
    return pump_intent.allows(owner, hp, address, value);
  };
  oq_control_mode_code = 2;
  pump_intent.enter(PumpOwner::FLOW);
  pump_intent.relay = 4096;
  pump_intent.pwm[0] = 650;
  assert(oq_command_runtime::guarded_write(true, 2015, 650));
  hold = true;
  assert(!queued(true, 2015, 650) && !queued(true, 2010, 4096));
  hold = false;
  assert(!queued(true, 2015, 650));  // Even returning to the same owner cannot revive old intent.
  pump_intent.pwm[0] = 375;
  assert(oq_command_runtime::guarded_write(true, 2015, 375));
  assert(queued(true, 2015, 375) && !queued(true, 2015, 650));
  oq_control_mode_code = 1;
  postflow = true;
  assert(!queued(true, 2015, 375));
  pump_intent.pwm[0] = 440;
  assert(queued(true, 2015, 440));
  assert(queued(true, 3999, 0) && queued(true, 1999, 0));
  postflow = false;
  reset();
}

void force_stop_cancels_boot_and_blocks_positive_queue_retries() {
  for (const bool hp1 : {true, false}) {
#if !OQ_TOPOLOGY_DUO
    if (!hp1) continue;
#endif
    for (size_t mode = 1U; mode <= 12U; ++mode) {
      prepare_running_boot(hp1);
      oq_cm_override.selected = mode;
      assert(oq_boot_resume_runtime::capture(hp1).abort);
      assert(!queued(hp1, 3999, 2));
      assert(oq_incident_manager.boot[hp1 ? 0 : 1].stop_required(test_now_ms));
      assert(!queued(hp1, 1999, 17));
      assert(queued(hp1, 1999, 0) && queued(hp1, 3999, 0));
    }
  }
}

void cancelled_boot_blocks_positive_writes_before_incident_refresh() {
  for (const bool first : {true, false}) {
    if (!OQ_TOPOLOGY_DUO && !first) continue;
    const unsigned slot = first ? 0U : 1U, hp = slot + 1U;
    for (const bool live : {false, true}) {
      for (const bool check_queue : {false, true}) {
        prepare_running_boot(first, live ? oq_boot_resume::Trigger::CONTROLLER_DIP : oq_boot_resume::Trigger::PLANNED);
        if (live) {
          oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
            return oq_boot_resume_runtime::Sources{true, true, true, 1000, true, oq_boot_resume::Input::READY,
                                                   true, false};
          };
        }
        assert(oq_boot_resume_runtime::update(first, true, true, oq_boot_resume::Demand::HEAT) == 17);
        oq_incident_manager.set_boot_regular_level(hp, 17);
        assert(queued(first, 3999, 2));
        assert(queued(first, 1999, 17));
        oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
          return oq_boot_resume_runtime::Sources{true, false, true, 1000, true, oq_boot_resume::Input::READY,
                                                 true, false};
        };
        const auto dispatch = [&](uint16_t a, int v) {
          return check_queue ? queued(first, a, v) : oq_command_runtime::guarded_write(first, a, v);
        };
        const bool mode_allowed = dispatch(3999, 2);
        const bool level_allowed = dispatch(1999, 17);
        assert(oq_incident_manager.startup_inhibited(hp));
        assert(oq_incident_manager.boot_resume_stop_required(hp, test_now_ms));
        // The published incident snapshot is still the previously valid RUNNING state.
        assert(!oq_incident_manager.get_outputs(hp).must_stop);
        assert(dispatch(3999, 0) && dispatch(1999, 0));
        if (OQ_TOPOLOGY_DUO) assert(queued(!first, 3999, 2) && queued(!first, 1999, 17));
        assert(!mode_allowed && !level_allowed);
        // Normal restart release must still work even after a terminal boot phase.
        oq_incident_manager.inhibited[slot] = false;
        assert(dispatch(3999, 2) && dispatch(1999, 17));
        // A terminal boot phase must not turn a later CM override into a defrost safety stop.
        (first ? hp1_odu_defrost : hp2_odu_defrost).cycle.observe_mode(4, test_now_ms);
        oq_cm_override.selected = 1;
        assert(!dispatch(3999, 0) && !dispatch(1999, 0));
      }
    }
  }
}

void provisional_transition_stops_when_safety_evidence_is_lost() {
  using namespace oq_boot_resume;
  using oq_boot_resume_runtime::Sources;
  static bool flow_lost = false;
  for (const bool first : {true, false}) {
    if (!OQ_TOPOLOGY_DUO && !first) continue;
    for (const bool lose_flow : {true, false}) {
      for (const bool dispatch : {true, false}) {
        for (const bool defrost : {false, true}) {
          prepare_running_boot(first, Trigger::CONTROLLER_DIP);
          oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
            return Sources{true, true, true, 1000, true, Input::READY, true, false};
          };
          assert(oq_boot_resume_runtime::update(first, true, true, Demand::HEAT) == 17);
          const unsigned hp = first ? 1U : 2U;
          auto& boot = oq_incident_manager.boot[hp - 1U];
          boot.set_regular_level(17);
          if (defrost) {
            auto& service = first ? hp1_odu_defrost : hp2_odu_defrost;
            service.cycle.observe_mode(4, test_now_ms);
            boot.observe(2099, 4, test_now_ms);
#if OQ_TOPOLOGY_DUO
            (first ? oq_sources::hp1 : oq_sources::hp2).working_mode.observe(4, test_now_ms, true);
#else
            oq_sources::hp1.working_mode.observe(4, test_now_ms, true);
#endif
          } else {
            boot.observe(1999, 0, test_now_ms);
          }
          assert(oq_boot_resume_runtime::capture(first, true).cycle ==
                 (defrost ? Cycle::PROTECTION : Cycle::TRANSITION));
          const auto allows = [&](uint16_t address, int value) {
            return dispatch ? queued(first, address, value) : oq_command_runtime::guarded_write(first, address, value);
          };
          // A transitional readback alone preserves ownership but blocks old heating words.
          assert(!allows(3999, 2) && !allows(1999, 17) && boot.provisional());

          flow_lost = lose_flow;
          oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
            return Sources{true, true, !flow_lost, 1000, true, Input::READY, flow_lost, false};
          };
          // STOP must work as the first command through either guard.
          assert(allows(3999, 0) && allows(1999, 0));
          assert(!allows(3999, 2) && !allows(1999, 17));
          assert(boot.stop_required(test_now_ms) && oq_incident_manager.startup_inhibited(hp));
#if OQ_TOPOLOGY_DUO
          assert(queued(!first, 3999, 2) && queued(!first, 1999, 17));
#endif
        }
      }
    }
  }
}

void provisional_handoff_cannot_reissue_heat_after_standby_readback() {
  for (const bool first : {true, false}) {
    if (!OQ_TOPOLOGY_DUO && !first) continue;
    const unsigned slot = first ? 0U : 1U;
    prepare_running_boot(first);
    auto& boot = oq_incident_manager.boot[slot];
    assert(oq_boot_resume_runtime::update(first, true, true, oq_boot_resume::Demand::HEAT) == 17);
    boot.set_regular_level(17);
    assert(queued(first, 3999, 2) && queued(first, 1999, 17));

    boot.observe(3999, 0, test_now_ms);
    // The compressor can still report heating during run-on.
    assert(oq_boot_resume_runtime::capture(first).cycle == oq_boot_resume::Cycle::HEATING);
    boot.set_regular_level(17);
    assert(!queued(first, 3999, 2) && !queued(first, 1999, 17));
    assert(!oq_command_runtime::guarded_write(first, 3999, 2));
    oq_incident_manager.stop_boot_handoff(slot + 1U);
    assert(queued(first, 3999, 0) && queued(first, 1999, 0));
  }
}

void protection_during_provisional_handoff_keeps_odu_ownership_at_dispatch() {
  using oq_boot_resume::Demand;
  using oq_boot_resume::Trigger;
  for (const bool first : {true, false}) {
    if (!OQ_TOPOLOGY_DUO && !first) continue;
    const unsigned slot = first ? 0U : 1U;
    for (const bool oil : {false, true}) {
      prepare_running_boot(first, Trigger::CONTROLLER_DIP);
      oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
        return oq_boot_resume_runtime::Sources{true, true, true, 1000, true, oq_boot_resume::Input::READY, true, false};
      };
#if OQ_TOPOLOGY_DUO
      auto& raw = first ? oq_sources::hp1 : oq_sources::hp2;
#else
      auto& raw = oq_sources::hp1;
#endif
      auto& boot = oq_incident_manager.boot[slot];
      assert(oq_boot_resume_runtime::update(first, true, true, Demand::HEAT) == 17);
      oq_incident_manager.set_boot_regular_level(slot + 1U, 17);
      assert(queued(first, 1999, 17));
      assert(oq_command_runtime::guarded_write(first, 2006, 0) && queued(first, 2006, 0));
      if (oil) {
        raw.status_2119.observe(8, test_now_ms, true);
      } else {
        assert(!boot.observe(2099, 4, test_now_ms));
        raw.working_mode.observe(4, test_now_ms, true);
      }
      assert(!queued(first, 1999, 17) && !queued(first, 3999, 0));
      assert(!oq_command_runtime::guarded_write(first, 3999, 2));
      // The independent silent toggle remains allowed after boot reads;
      // neither changing it nor dispatching it releases compressor ownership.
      assert(oq_command_runtime::guarded_write(first, 2006, 1) && queued(first, 2006, 1));
      assert(boot.provisional() && !boot.stop_required(test_now_ms));
      assert(!boot.confirm_regular(test_now_ms));
      if (OQ_TOPOLOGY_DUO) assert(queued(!first, 1999, 17));
      oq_water_temp_hard_trip_active = true;
      assert(queued(first, 3999, 0) && queued(first, 1999, 0));
      assert(!queued(first, 1999, 17) && boot.stop_required(test_now_ms));
    }
  }
}

void ota_hold_blocks_writes_but_keeps_reads_and_releases_for_safety() {
  reset();
  oq_boot_resume_runtime::ota_hold_reader = [](uint8_t hp, uint32_t) { return hp == 1; };
  for (const auto address : {1999, 3999, 2006, 2010, 2015}) {
    assert(!queued(true, address, 0));
    assert(!oq_command_runtime::guarded_write(true, address, 0));
  }
  const std::array<uint8_t, 5> read{3, 7, 207, 0, 1};
  assert(oq_command_runtime::queued_command(true, read.data(), read.size()));
#if OQ_TOPOLOGY_DUO
  assert(!queued(false, 2010, 0));
  assert(!queued(false, 2015, 0));
  assert(queued(false, 2006, 0));
#endif
  oq_boot_resume_runtime::ota_hold_reader = [](uint8_t, uint32_t) { return false; };
  oq_water_temp_hard_trip_active = true;
  assert(queued(true, 3999, 0));
  assert(!queued(true, 3999, 2));
  reset();
}

void shared_pump_hold_expires_and_releases_on_permission_loss() {
#if OQ_TOPOLOGY_DUO
  for (bool running_hp1 : {true, false}) {
    for (bool lose_permission : {true, false}) {
      reset();
      auto& boot = oq_incident_manager.boot[running_hp1 ? 0 : 1];
      boot.begin(true, test_now_ms);
      for (uint16_t address : {2010, 2015}) {
        assert(!queued(!running_hp1, address, 0));
        assert(!oq_command_runtime::guarded_write(!running_hp1, address, 0));
      }
      assert(queued(!running_hp1, 3999, 0));  // The stopped peer may still receive a compressor stop.
      if (lose_permission) {
        oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
          return oq_boot_resume_runtime::Sources{true, false, true, 1000};
        };
      } else {
        test_now_ms += oq_boot_resume::SAFETY_ACQUISITION_MS;
      }
      assert(queued(!running_hp1, 2010, 0));
      assert(queued(!running_hp1, 2015, 0));
      assert(boot.stop_required(test_now_ms));
    }
  }
#endif
}

void boot_adoption_requires_live_safety_and_comfort() {
  prepare_running_boot();
  assert(oq_boot_resume_runtime::update(true, true, false) == 0);  // Comfort still missing.
  assert(oq_incident_manager.boot[0].pending(test_now_ms));
  assert(oq_boot_resume_runtime::update(true, true, true) == 17);
  assert(!oq_incident_manager.boot[0].pending(test_now_ms));

  for (int fault = 0; fault < 9; ++fault) {
    prepare_running_boot();
    assert(oq_boot_resume_runtime::update(true, true, false) == 0);
    switch (fault) {
      case 0:
        oq_sources::hp1.defrost.observe(1, test_now_ms, true);
        break;
      case 1:
        oq_sources::hp1.status_2119.observe(8, test_now_ms, true);
        break;
      case 2:
        oq_sources::hp1.water_out.observe(NAN, test_now_ms, false);
        break;
      case 3:
        oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
          return oq_boot_resume_runtime::Sources{true, true, true, 699};
        };
        break;
      case 4:
        oq_boot_resume_runtime::read_sources = [](uint64_t, bool) {
          return oq_boot_resume_runtime::Sources{false, false, true, 1000};
        };
        break;
      case 5:
        test_now_ms += oq_boot_resume::TELEMETRY_FRESH_MS + 1;
        break;
      case 6:
        hp1_odu_generation_revalidation_required = true;
        break;
      case 7:
        oq_incident_manager.outputs[0].must_stop = true;
        break;
      case 8:
        oq_enabled.state = false;
        break;
    }
    assert(oq_boot_resume_runtime::update(true, true, true) == 0);
    assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
  }
}

void forced_defrost_requires_live_ownership_and_gates() {
  reset();
  assert(queued(true, 3999, 4));
  hp1_odu_defrost.forced_owned = false;
  assert(!queued(true, 3999, 4));
  assert(hp1_compressor_command_revalidation_required);
  assert(!hp2_compressor_command_revalidation_required);
  reset();
  hp1_odu_defrost.forced_deadline = test_now_ms - 1;
  assert(!queued(true, 3999, 4));
  reset();
  hp1_is_online = false;
  assert(!queued(true, 3999, 4));
  reset();
  hp1_odu_generation_detection_complete = false;
  assert(!queued(true, 3999, 4));
  reset();
  hp1_odu_generation_revalidation_required = true;
  assert(!queued(true, 3999, 4));
  reset();
  oq_water_temp_hard_trip_active = true;
  assert(!queued(true, 3999, 4));
  reset();
  oq_lowflow_fault_active = true;
  assert(!queued(true, 3999, 4));
  reset();
  oq_incident_manager.outputs[0].must_stop = true;
  assert(!queued(true, 3999, 4));
  reset();
  hp1_odu_defrost.cycle.mode_ms = test_now_ms - 90001;
  assert(!queued(true, 3999, 4));

  reset();
  flow_rate_selected.state = 699;
  assert(!queued(true, 3999, 4));
  flow_rate_selected.state = 700;
  assert(queued(true, 3999, 4));
  flow_rate_selected.present = false;
  assert(!queued(true, 3999, 4));
  reset();
  flow_rate_selected.state = NAN;
  assert(!queued(true, 3999, 4));
  reset();
  oq_command_runtime::minimum_defrost_flow_lph = NAN;
  assert(!queued(true, 3999, 4));
#if OQ_TOPOLOGY_DUO
  reset();
  hp2_odu_defrost.busy_value = true;
  assert(!queued(true, 3999, 4));
  reset();
  hp2_odu_defrost.cycle.mode = 4;
  assert(!queued(true, 3999, 4));
  reset();
  hp2_odu_defrost.cycle.mode_seen = false;
  assert(!queued(true, 3999, 4));
#endif
  reset();
  hp1_odu_defrost.automatic_enabled = false;
  assert(!queued(true, 3999, 4));
  reset();
  oq_commissioning_active = true;
  assert(!queued(true, 3999, 4));
  reset();
  oq_incident_manager.outputs[0].running_confirmed = false;
  assert(!queued(true, 3999, 4));
  reset();
  oq_incident_manager.inhibited[0] = true;
  assert(!queued(true, 3999, 4));
  for (float hz : {0.0f, -1.0f, NAN, std::numeric_limits<float>::infinity()}) {
    reset();
    hp1_compressor_frequency.state = hz;
    assert(!queued(true, 3999, 4));
  }
  for (int mode : {0, 1, 4}) {
    reset();
    hp1_odu_defrost.cycle.mode = mode;
    assert(!queued(true, 3999, 4));
  }
  reset();
  hp1_odu_defrost.cycle.mode = 3;
  assert(queued(true, 3999, 4));
  reset();
  // The accepted request is still owned and mode telemetry fresh, but the
  // separate compressor sample has expired before the queued frame dispatch.
  test_now_ms = 32001;
  hp1_odu_defrost.forced_deadline = test_now_ms + 100;
  hp1_odu_defrost.cycle.observe_mode(2, test_now_ms);
  hp1_odu_defrost.cycle.observe_bit(0, test_now_ms);
  hp2_odu_defrost.cycle.observe_mode(2, test_now_ms);
  hp2_odu_defrost.cycle.observe_bit(0, test_now_ms);
  assert(!queued(true, 3999, 4));
}

void queued_safety_zero_is_readonly_and_temperature_independent() {
  reset();
  hp1_odu_defrost.hold = true;
  hp1_odu_defrost.cycle.mode = 4;
  hp1_odu_defrost.cycle.mode_seen = false;
  hp1_runtime_frequency_snapshot_storage.fill(0);
  oq_water_temp_hard_trip_active = true;
  assert(queued(true, 1999, 0));
  assert(queued(true, 3999, 0));
  assert(hp1_odu_defrost.normal_write_calls == 0);
  assert(hp1_odu_defrost.queue_clear_calls == 0);
  assert(!queued(true, 1999, 17));
  // An unresolved stop remains authoritative after the global fault clears.
  for (const auto state : {oq_incidents::RunState::STOPPING, oq_incidents::RunState::STOP_UNCONFIRMED}) {
    for (const bool is_hp1 : {true, false}) {
#if !OQ_TOPOLOGY_DUO
      if (!is_hp1) continue;
#endif
      reset();
      oq_incident_manager.outputs[is_hp1 ? 0 : 1].run_state = state;
      auto& service = is_hp1 ? hp1_odu_defrost : hp2_odu_defrost;
      service.hold = true;
      service.cycle.mode_seen = false;
      assert(queued(is_hp1, 3999, 0));
      assert(queued(is_hp1, 1999, 0));
      assert(!queued(is_hp1, 3999, 2));
      assert(!queued(is_hp1, 1999, 17));
      assert(!queued(is_hp1, 3999, 4));
    }
  }
  reset();
  hp1_odu_defrost.hold = true;
  assert(!queued(true, 1999, 0));  // Ordinary stop cannot override the ODU hold.
}

void queued_heating_rechecks_selected_level_and_frequency_policy() {
  reset();
  assert(queued(true, 1999, 17));
  assert(queued(true, 3999, 2));
  hp1_compressor_level.selected = 13;
  assert(!queued(true, 1999, 17));
  assert(hp1_compressor_command_revalidation_required);
  assert(queued(true, 1999, 13));
  reset();
  hp1_compressor_level.selected.reset();
  assert(!queued(true, 1999, 17));
  assert(!queued(true, 3999, 2));
  reset();
  hp1_set_working_mode.option = "Cooling";
  assert(!queued(true, 3999, 2));
  reset();
  assert(queued(true, 1999, 17));
  oq_silent_active.state = 1;
  oq_silent_max_frequency_hz.state = 72;  // An independently configured user cap changes before dispatch.
  assert(!queued(true, 1999, 17));
  assert(!queued(true, 3999, 2));
  hp1_compressor_level.selected = 13;
  assert(queued(true, 1999, 13));
  assert(queued(true, 3999, 2));
#if OQ_TOPOLOGY_DUO
  assert(!queued(false, 1999, 17));  // The silent cap is shared; both HPs obey it.
#endif
  reset();
  oq_manual_hp_active = true;
  oq_control_mode_code = 100;
  oq_commissioning_task_code = oq_commissioning::TASK_MANUAL_HP;
  oq_day_max_frequency_hz.state = 30;
  assert(queued(true, 1999, 17));  // Genuine manual ownership bypasses the user cap only.
  hp1_compressor_level.selected = 20;
  assert(queued(true, 1999, 20));  // Manual service retains its validated physical range above 90 Hz.
  reset();
  hp1_runtime_frequency_revalidation_required = true;
  assert(!queued(true, 1999, 17));
  reset();
  hp1_is_online = false;
  assert(!queued(true, 1999, 17));
  reset();
  hp1_odu_generation_detection_complete = false;
  assert(!queued(true, 1999, 17));
  reset();
  hp1_generation_variant_code = static_cast<int>(oq_odu::Variant::V1);
  assert(!queued(true, 1999, 17));
  reset();
  hp1_runtime_frequency_snapshot_storage.fill(0);
  assert(!queued(true, 1999, 17));
  reset();
  const auto pdu = command(1999, 17);
  assert(oq_command_runtime::queued_address(1, pdu.data(), pdu.size()));
  hp1_compressor_level.selected = 13;
  assert(!oq_command_runtime::queued_address(1, pdu.data(), pdu.size()));
#if OQ_TOPOLOGY_DUO
  assert(oq_command_runtime::queued_address(2, pdu.data(), pdu.size()));
#endif
  assert(oq_command_runtime::queued_address(42, pdu.data(), pdu.size()));
}

void queued_positive_commands_lose_permission_after_a_technical_stop() {
  for (const bool hp1 : {true, false}) {
#if !OQ_TOPOLOGY_DUO
    if (!hp1) continue;
#endif
    for (int fault = 0; fault < 5; ++fault) {
      reset();
      const auto level = command(1999, 17), mode = command(3999, 2);
      assert(oq_command_runtime::queued_command(hp1, level.data(), level.size()));
      assert(oq_command_runtime::queued_command(hp1, mode.data(), mode.size()));
      if (fault == 0) oq_lowflow_fault_active = true;
      if (fault == 1) oq_water_temp_hard_trip_active = true;
      auto& incident = oq_incident_manager.outputs[hp1 ? 0 : 1];
      if (fault == 2) incident.must_stop = true;
      if (fault == 3) incident.run_state = oq_incidents::RunState::STOPPING;
      if (fault == 4) incident.run_state = oq_incidents::RunState::STOP_UNCONFIRMED;
      assert(!oq_command_runtime::queued_command(hp1, level.data(), level.size()));
      assert(!oq_command_runtime::queued_command(hp1, mode.data(), mode.size()));
      assert(queued(hp1, 1999, 0));
      assert(queued(hp1, 3999, 0));
    }
  }
}

void queued_heating_mode_rechecks_user_frequency_constraints() {
  reset();
  assert(queued(true, 3999, 2));
  oq_day_max_frequency_hz.state = 55;
  assert(!queued(true, 3999, 2));
  assert(hp1_compressor_command_revalidation_required);
  assert(!queued(true, 1999, 17));
  hp1_compressor_level.selected = 9;  // 55 Hz respects the updated user ceiling.
  assert(queued(true, 3999, 2));
  assert(queued(true, 1999, 9));
  reset();
  assert(queued(true, 3999, 2));
  hp1_excluded_frequency_min_hz.state = 85;
  hp1_excluded_frequency_max_hz.state = 90;
  assert(!queued(true, 3999, 2));
  assert(hp1_compressor_command_revalidation_required);
  assert(!queued(true, 1999, 17));
#if OQ_TOPOLOGY_DUO
  assert(queued(false, 3999, 2));
  assert(!hp2_compressor_command_revalidation_required);
#endif
  reset();
  oq_manual_hp_active = true;
  oq_control_mode_code = 100;
  oq_commissioning_task_code = oq_commissioning::TASK_MANUAL_HP;
  oq_day_max_frequency_hz.state = 30;
  hp1_excluded_frequency_min_hz.state = 85;
  hp1_excluded_frequency_max_hz.state = 90;
  assert(queued(true, 3999, 2));  // The same established manual exception applies to mode and level.
  assert(queued(true, 1999, 17));
  hp1_compressor_level.selected = 20;
  assert(queued(true, 3999, 2));
  assert(queued(true, 1999, 20));
}

void pending_heating_commands_follow_quiet_hours_and_each_units_scope() {
  reset();
  oq_day_max_frequency_hz.state = oq_silent_max_frequency_hz.state = 90;
  hp1_excluded_frequency_min_hz.state = hp1_excluded_frequency_max_hz.state = 90;
  hp1_excluded_frequency_scope.option = "Quiet hours";
#if OQ_TOPOLOGY_DUO
  hp2_excluded_frequency_min_hz.state = hp2_excluded_frequency_max_hz.state = 90;
  hp2_excluded_frequency_scope.option = "Off";
#endif
  assert(oq_frequency_runtime::capture().frequency_allowed(true, 2, 17));
  assert(queued(true, 3999, 2) && queued(true, 1999, 17));

  oq_silent_active.state = true;
  assert(!oq_frequency_runtime::capture().frequency_allowed(true, 2, 17));
  assert(oq_frequency_runtime::capture(false).frequency_allowed(true, 2, 17));
  assert(!queued(true, 3999, 2) && !queued(true, 1999, 17));
  assert(hp1_compressor_command_revalidation_required);
  assert(queued(true, 3999, 0) && queued(true, 1999, 0));
#if OQ_TOPOLOGY_DUO
  assert(oq_frequency_runtime::capture().frequency_allowed(false, 2, 17));
  assert(queued(false, 3999, 2) && queued(false, 1999, 17));
#endif
  oq_silent_active.state = false;
  assert(oq_frequency_runtime::capture().frequency_allowed(true, 2, 17));
  assert(queued(true, 3999, 2) && queued(true, 1999, 17));

  hp1_excluded_frequency_scope.option = "";
  assert(!queued(true, 1999, 17));  // Legacy or uninitialized scope still enforces the configured band.
  hp1_excluded_frequency_scope.option = "Off";
  assert(queued(true, 1999, 17));
  assert(hp1_excluded_frequency_max_hz.state == 90);
}

void confirmed_dew_stop_revalidates_queued_cooling_without_changing_heating_or_manual() {
  for (const bool first : {true, false}) {
    if (!OQ_TOPOLOGY_DUO && !first) continue;
    reset();
    auto& mode = first ? hp1_set_working_mode : hp2_set_working_mode;
    auto& service = first ? hp1_odu_defrost : hp2_odu_defrost;
    mode.option = "Cooling";
    assert(queued(first, 3999, 1) && queued(first, 1999, 17));
    oq_cooling_stop_reason_code = oq_cooling::WATER_STOP_DEW;
    assert(!queued(first, 3999, 1) && !queued(first, 1999, 17));
    assert(!oq_command_runtime::guarded_write(first, 3999, 1));
    assert(!oq_command_runtime::guarded_write(first, 1999, 17));
    // The actuator commits STOPPING before its zero write. Dispatch must not
    // mutate queues while rejecting old positive frames or accepting retries.
    oq_incident_manager.outputs[first ? 0 : 1].run_state = oq_incidents::RunState::STOPPING;
    service.hold = true;
    const auto clears = service.queue_clear_calls;
    assert(queued(first, 3999, 0) && queued(first, 1999, 0));
    assert(service.queue_clear_calls == clears);
    reset();
    oq_cooling_stop_reason_code = oq_cooling::WATER_STOP_DEW;
    assert(queued(first, 3999, 2) && queued(first, 1999, 17));
    mode.option = "Cooling";
    oq_manual_hp_active = true;
    oq_control_mode_code = 100;
    oq_commissioning_task_code = oq_commissioning::TASK_MANUAL_HP;
    (first ? oq_manual_hp1_mode_code : oq_manual_hp2_mode_code) = 1;
    (first ? oq_manual_hp1_level : oq_manual_hp2_level).state = 17;
    assert(queued(first, 3999, 1) && queued(first, 1999, 17));
    oq_manual_hp_stop_requested = true;
    assert(!queued(first, 3999, 1) && !queued(first, 1999, 17));
    oq_manual_hp_stop_requested = false;
    (first ? oq_manual_hp1_mode_code : oq_manual_hp2_mode_code) = 0;
    assert(!queued(first, 3999, 1) && !queued(first, 1999, 17));
    (first ? oq_manual_hp1_mode_code : oq_manual_hp2_mode_code) = 1;
    (first ? oq_manual_hp1_level : oq_manual_hp2_level).state = 0.1f;
    assert(!queued(first, 3999, 1) && !queued(first, 1999, 17));
    (first ? oq_manual_hp1_level : oq_manual_hp2_level).state = NAN;
    assert(!queued(first, 3999, 1) && !queued(first, 1999, 17));
  }
}

void operation_selection_revalidates_queued_commands_in_both_directions() {
#if OQ_TOPOLOGY_DUO
  using oq_hp_operation::Mode;
  for (const bool hp1 : {true, false}) {
    oq_hp_operation::active_mode = Mode::AUTO;
    reset();
    assert(queued(hp1, 1999, 17) && queued(hp1, 3999, 2));
    oq_hp_operation::active_mode = hp1 ? Mode::HP2 : Mode::HP1;
    assert(!queued(hp1, 1999, 17) && !queued(hp1, 3999, 2));
    assert(!oq_command_runtime::guarded_write(hp1, 3999, 4));
    assert(queued(hp1, 1999, 0) && queued(hp1, 3999, 0));
    assert(queued(hp1, 2015, 800));  // Circulation is independently guarded.
    assert(queued(!hp1, 1999, 17) && queued(!hp1, 3999, 2));
  }
  oq_hp_operation::active_mode = Mode::AUTO;
#endif
}

}  // namespace

int main() {
  operation_selection_revalidates_queued_commands_in_both_directions();
  confirmed_dew_stop_revalidates_queued_cooling_without_changing_heating_or_manual();
  boot_reads_hold_all_writes_and_abort_on_safety_loss();
  stale_maximum_pump_write_is_rechecked_without_blocking_a_stop();
  stale_nonmaximum_pump_frame_cannot_cross_circulation_ownership();
  force_stop_cancels_boot_and_blocks_positive_queue_retries();
  cancelled_boot_blocks_positive_writes_before_incident_refresh();
  provisional_transition_stops_when_safety_evidence_is_lost();
  provisional_handoff_cannot_reissue_heat_after_standby_readback();
  protection_during_provisional_handoff_keeps_odu_ownership_at_dispatch();
  boot_adoption_requires_live_safety_and_comfort();
  ota_hold_blocks_writes_but_keeps_reads_and_releases_for_safety();
  shared_pump_hold_expires_and_releases_on_permission_loss();
  forced_defrost_requires_live_ownership_and_gates();
  queued_safety_zero_is_readonly_and_temperature_independent();
  queued_heating_rechecks_selected_level_and_frequency_policy();
  queued_positive_commands_lose_permission_after_a_technical_stop();
  queued_heating_mode_rechecks_user_frequency_constraints();
  pending_heating_commands_follow_quiet_hours_and_each_units_scope();
  return 0;
}
