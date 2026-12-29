#include "tests/fixtures/compressor_command_runtime.h"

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
  oq_boot_resume_runtime::read_sources = [](uint64_t) { return oq_boot_resume_runtime::Sources{true, false, 1000}; };
  oq_boot_resume_runtime::update(true);
  assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
  reset();
  oq_incident_manager.boot[0].begin(true, test_now_ms);
  oq_boot_resume_runtime::read_sources = nullptr;
  assert(oq_boot_resume_runtime::update(true, true) == 0);
  assert(oq_incident_manager.boot[0].pending(test_now_ms));
  test_now_ms += oq_boot_resume::SAFETY_ACQUISITION_MS;
  assert(oq_boot_resume_runtime::update(true, true) == 0);
  assert(oq_incident_manager.boot[0].stop_required(test_now_ms));
}

void low_flow_aborts_during_extended_safety_acquisition() {
  reset();
  auto& boot = oq_incident_manager.boot[0];
  boot.begin(true, test_now_ms);
  oq_incident_manager.inhibited[0] = true;  // Startup stays inhibited until adoption.
  oq_boot_resume_runtime::minimum_flow_lph = 400;
  oq_boot_resume_runtime::read_sources = nullptr;
  test_now_ms += 50000;
  assert(!oq_boot_resume_runtime::update(true));
  assert(boot.holding(test_now_ms));
  oq_boot_resume_runtime::read_sources = [](uint64_t) {
    return oq_boot_resume_runtime::Sources{true, true, 399, NAN, 55};
  };
  assert(!oq_boot_resume_runtime::update(true));
  assert(boot.stop_required(test_now_ms));
  assert(queued(true, 3999, 0) && queued(true, 1999, 0));
  assert(!queued(true, 3999, 2) && !queued(true, 1999, 17));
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
        oq_boot_resume_runtime::read_sources = [](uint64_t) {
          return oq_boot_resume_runtime::Sources{true, false, 1000};
        };
      } else {
        test_now_ms += oq_boot_resume::SAFETY_ACQUISITION_MS;
      }
      assert(queued(!running_hp1, 2010, 0) == !lose_permission);
      assert(queued(!running_hp1, 2010, 4096));
      assert(queued(!running_hp1, 2015, 0));
      assert(boot.stop_required(test_now_ms));
    }
  }
#endif
}

void rejected_boot_keeps_circulation_until_standby(bool live) {
  for (int slot = 0; slot < (OQ_TOPOLOGY_DUO ? 2 : 1); ++slot) {
    reset();
    auto& boot = oq_incident_manager.boot[slot];
    boot.begin(false, 0, live);
#if OQ_TOPOLOGY_DUO
    auto& raw = slot == 0 ? oq_sources::hp1 : oq_sources::hp2;
    auto& peer = slot == 0 ? oq_sources::hp2 : oq_sources::hp1;
    peer.working_mode.observe(0, test_now_ms, true);
    peer.compressor_frequency.observe(0, test_now_ms, true);
    const bool target = slot != 0;  // A stop through the other unit also affects circulation.
#else
    auto& raw = oq_sources::hp1;
    const bool target = true;
#endif
    for (bool queued_write : {false, true}) {
      assert(!oq_command_runtime::guarded_write(target, 2010, 0, queued_write));
      assert(!oq_command_runtime::guarded_write(target, 2015, 1000, queued_write));
    }
    raw.working_mode.observe(2, test_now_ms, true);
    boot.observe(2099, 2, test_now_ms);
    assert(!queued(target, 2010, 0) && !queued(target, 2015, 1000));
    raw.compressor_frequency.observe(26, test_now_ms, true);
    boot.observe(2103, 26, test_now_ms);
    assert(!queued(target, 2010, 0) && !queued(target, 2015, 1000));
    assert(queued(slot == 0, 3999, 0) && queued(slot == 0, 1999, 0));
    assert(queued(target, 2010, 4096) && queued(target, 2015, 513));
    oq_lowflow_fault_active = true;
    assert(queued(target, 2015, 50));
    oq_lowflow_fault_active = false;
    raw.compressor_frequency.observe(0, test_now_ms, true);
    boot.observe(2103, 0, test_now_ms);
    assert(!queued(target, 2010, 0));
    raw.working_mode.observe(0, test_now_ms, true);
    boot.observe(2099, 0, test_now_ms);
    assert(queued(target, 2010, 0) && queued(target, 2015, 1000));
    assert(oq_command_runtime::guarded_write(target, 2010, 0));
    raw.compressor_frequency.observe(65535, test_now_ms, false);
    assert(!queued(target, 2010, 0) && !queued(target, 2015, 1000));
    raw.compressor_frequency.observe(0, test_now_ms, true);
    raw.working_mode.invalidate();
    assert(!queued(target, 2010, 0));
    raw.working_mode.observe(0, test_now_ms, true);
    test_now_ms += oq_boot_resume::TELEMETRY_FRESH_MS + 1;
    assert(!queued(target, 2015, 1000));
    boot.begin(false, 0, live);
    test_now_ms = oq_boot_resume::SAFETY_ACQUISITION_MS;
    assert(queued(target, 2010, 0) && queued(target, 2015, 1000));
  }
}

void zero_hz_requires_fresh_cycle_evidence() {
  for (int slot = 0; slot < (OQ_TOPOLOGY_DUO ? 2 : 1); ++slot) {
    for (bool initialized : {false, true}) {
      for (int flag : {2118, 2119, 2108}) {
        const bool first = slot == 0;
        prepare_running_boot(first);
        auto& boot = oq_incident_manager.boot[slot];
        if (initialized) {
          assert(oq_boot_resume_runtime::update(first, true) == 17);
          oq_boot_resume_runtime::update(first, true);
          boot.expect(17);
          boot.poll(3999);
          boot.observe(3999, 2, test_now_ms);
        }
#if OQ_TOPOLOGY_DUO
        auto& raw = first ? oq_sources::hp1 : oq_sources::hp2;
#else
        auto& raw = oq_sources::hp1;
#endif
        auto& bit = flag == 2118 ? raw.defrost : flag == 2119 ? raw.status_2119 : raw.status_2108;
        raw.compressor_frequency.observe(0, test_now_ms, true);
        auto unprotected = boot;
        bit.invalidate();
        unprotected.observe(2103, 0, test_now_ms, oq_boot_resume_runtime::protected_cycle(raw, test_now_ms));
        bit.observe(flag == 2118 ? 1 : flag == 2119 ? 8 : 64, test_now_ms, true);
        const auto safety = oq_boot_resume_runtime::capture(first);
        assert(safety.cycle && safety.ready);
        assert(!unprotected.update(test_now_ms, safety, true) && unprotected.stop_required(test_now_ms));
        boot.observe(2103, 0, test_now_ms, oq_boot_resume_runtime::protected_cycle(raw, test_now_ms));
        assert(!oq_boot_resume_runtime::update(first, true) && boot.holding(test_now_ms));
        assert(!queued(first, 1999, 17) && !queued(first, 3999, 0));
        if (initialized) {
          // A level read after the pause cannot combine with the old mode read.
          auto resumed = boot;
          resumed.observe(2103, 40, test_now_ms);
          resumed.update(test_now_ms, {false, true}, true);
          resumed.expect(17);
          resumed.poll(1999);
          resumed.observe(1999, 17, test_now_ms);
          resumed.update(test_now_ms, {false, true}, true);
          assert(resumed.initialized());
          resumed.poll(3999);
          resumed.observe(3999, 2, test_now_ms);
          resumed.update(test_now_ms, {false, true}, true);
          assert(!resumed.active() && !resumed.stop_required(test_now_ms));
        }
        oq_lowflow_fault_active = true;
        assert(queued(first, 3999, 0) && boot.stop_required(test_now_ms));
      }
    }
  }
}

void stop_during_defrost_precedes_snapshot() {
  for (int slot = 0; slot < (OQ_TOPOLOGY_DUO ? 2 : 1); ++slot) {
    for (bool external : {false, true}) {
      const bool first = slot == 0;
      prepare_running_boot(first);
      auto& manager = oq_incident_manager;
      auto& boot = manager.boot[slot];
      assert(oq_boot_resume_runtime::update(first, true) == 17);
      auto& cycle = (first ? hp1_odu_defrost : hp2_odu_defrost).cycle;
      cycle.observe_mode(4, test_now_ms);
      cycle.observe_bit(1, test_now_ms);
#if OQ_TOPOLOGY_DUO
      auto& raw = first ? oq_sources::hp1 : oq_sources::hp2;
#else
      auto& raw = oq_sources::hp1;
#endif
      raw.working_mode.observe(4, test_now_ms, true);
      raw.defrost.observe(1, test_now_ms, true);
      boot.observe(2099, 4, test_now_ms);
      oq_boot_resume_runtime::read_sources = [](uint64_t) {
        oq_boot_resume_runtime::Sources sources{true, false, 1000, 38, 55, false, false, true};
        sources.require_permission(true);
        return sources;
      };
      assert(!queued(first, 3999, 0) && boot.holding(test_now_ms));
      if (external) {
        oq_boot_resume_runtime::read_sources = [](uint64_t) {
          oq_boot_resume_runtime::Sources sources{true, false, 1000, 38, 55, false, false, true};
          sources.require_permission(false);
          return sources;
        };
      } else {
        oq_boot_resume_runtime::read_sources = [](uint64_t) {
          return oq_boot_resume_runtime::Sources{true, true, 1000, NAN, 55, false, false, true};
        };
      }
      oq_boot_resume_runtime::update(first);
      assert(boot.stop_required(test_now_ms) && !manager.outputs[slot].must_stop);
      manager.inhibited[slot] = true;
      for (int reg : {3999, 1999}) assert(queued(first, reg, 0) && !queued(first, reg, reg == 3999 ? 2 : 17));
      for (int reg : {3999, 1999}) {
        assert(oq_command_runtime::guarded_write(first, reg, 0));
        assert(!oq_command_runtime::guarded_write(first, reg, reg == 3999 ? 2 : 17));
      }
#if OQ_TOPOLOGY_DUO
      assert(!oq_boot_resume_runtime::stop_required(2 - slot, manager.get_outputs(2 - slot)));
#endif
    }
  }
}

void boot_adoption_requires_live_safety_and_comfort() {
  prepare_running_boot();
  assert(oq_boot_resume_runtime::update(true, false) == 0);  // Comfort still missing.
  assert(oq_incident_manager.boot[0].pending(test_now_ms));
  assert(oq_boot_resume_runtime::update(true, true) == 17);
  assert(oq_incident_manager.boot[0].initialized());
  for (int address : {1999, 3999}) {
    assert(!queued(true, address, 2));
    assert(!oq_command_runtime::guarded_write(true, address, 2));
  }
  assert(oq_incident_manager.boot[0].pending(test_now_ms));
  assert(oq_boot_resume_runtime::update(true, true) == 0);
  auto& adopted = oq_incident_manager.boot[0];
  assert(adopted.active() && !adopted.holding(test_now_ms));
  adopted.expect(17);
  for (unsigned reg : {1999, 3999}) {
    const uint8_t read[] = {3, uint8_t(reg >> 8), uint8_t(reg), 0, 1};
#if OQ_TOPOLOGY_DUO
    assert(oq_command_runtime::queued_command(false, read, 5));
    adopted.observe(reg, reg == 1999 ? 17 : 2, test_now_ms);
    assert(!oq_boot_resume_runtime::update(true, true) && adopted.active());
#endif
    assert(oq_command_runtime::queued_command(true, read, 5));
    adopted.observe(reg, reg == 1999 ? 17 : 2, test_now_ms);
  }
  assert(!oq_boot_resume_runtime::update(true, true));
  assert(!oq_incident_manager.boot[0].pending(test_now_ms));

  for (bool initialized : {false, true})
    for (int fault = 0; fault < 9; ++fault) {
      prepare_running_boot();
      assert(oq_boot_resume_runtime::update(true, false) == 0);
      if (initialized) {
        assert(oq_boot_resume_runtime::update(true, true) == 17);
        assert(!oq_boot_resume_runtime::update(true, true));
        oq_incident_manager.boot[0].expect(17);
      }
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
          oq_boot_resume_runtime::read_sources = [](uint64_t) {
            return oq_boot_resume_runtime::Sources{true, true, 699, 38, 55, false, false, true};
          };
          break;
        case 4:
          oq_boot_resume_runtime::read_sources = [](uint64_t) {
            return oq_boot_resume_runtime::Sources{false, false, 1000, 38, 55, false, false, true};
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
      assert(oq_boot_resume_runtime::update(true, true) == 0);
      if (fault < 2) {
        assert(oq_incident_manager.boot[0].holding(test_now_ms));
        assert(!queued(true, 1999, 17));
        oq_lowflow_fault_active = true;
        oq_boot_resume_runtime::update(true);
      }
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

void invalidate_only_written_proof() {
  for (int fc : {6, 16}) {
    prepare_running_boot();
    auto& boot = oq_incident_manager.boot[0];
    assert(oq_boot_resume_runtime::update(true, true) == 17);
    oq_boot_resume_runtime::update(true, true);
    boot.expect(17);
    auto read = [&](unsigned reg, int value) {
      const uint8_t pdu[] = {3, uint8_t(reg >> 8), uint8_t(reg), 0, 1};
      assert(oq_command_runtime::queued_command(true, pdu, sizeof(pdu)));
      boot.observe(reg, value, test_now_ms);
    };
    read(3999, 2);
    read(1999, 17);
    hp1_compressor_level.selected = 17;
    hp1_set_working_mode.option = "Heating";
    const uint8_t multiple[] = {16, 7, 206, 0, 2, 4, 0, 0, 0, 17};
    if (fc == 6)
      assert(queued(true, 1999, 17));
    else
      assert(oq_command_runtime::queued_command(true, multiple, sizeof(multiple)));
    oq_boot_resume_runtime::update(true, true);
    assert(boot.pending(test_now_ms));
    read(1999, 17);
    oq_boot_resume_runtime::update(true, true);
    assert(!boot.active() && !boot.stop_required(test_now_ms));
  }
}

void source_and_cycle_boundaries() {
  using namespace oq_boot_resume_runtime;
  static Sources s;
  for (int reason = 0; reason < 6; ++reason) {
    prepare_running_boot();
    auto& boot = oq_incident_manager.boot[0];
    s = read_sources(test_now_ms);
    read_sources = [](uint64_t) { return s; };
    assert(update(true, true) == 17);
    if (reason == 0) s.supply_c = NAN;
    if (reason == 1) s.supply_c = s.limit_c;
    if (reason == 2) s.stop = true;
    if (reason == 3) s.permission_on = false;
    if (reason == 4) {
      s.require(false, true);
      assert(!update(true, true) && boot.holding(test_now_ms));
      s.flow_lph = minimum_flow_lph - 1;
    }
    if (reason == 5) s.require(false, false);
    update(true);
    assert(boot.stop_required(test_now_ms));
  }
  for (bool live : {true, false}) {
    prepare_running_boot();
    auto& boot = oq_incident_manager.boot[0];
    boot.begin(true, test_now_ms, live);
    for (auto r : {3999, 1999, 2099, 2103}) boot.observe(r, r == 1999 ? 17 : r == 2103 ? 60 : 2, test_now_ms);
    s = read_sources(test_now_ms);
    s.permission_valid = false;
    s.require_permission(true);
    read_sources = [](uint64_t) { return s; };
    assert(!update(true, true) && boot.holding(test_now_ms));
    assert(boot.pending(test_now_ms + 299999));
    assert(boot.stop_required(test_now_ms + 300000));
    s.require(false, false);
    update(true);
    assert(boot.stop_required(test_now_ms));
  }
  // Only an admitted boot may wait for the OT setpoint. OTA selection still needs fresh inputs.
  prepare_running_boot();
  auto& planned = oq_incident_manager.boot[0];
  const auto admitted = planned;
  s = read_sources(test_now_ms);
  s.require(false, true);
  read_sources = [](uint64_t) { return s; };
  planned.begin(false, test_now_ms);
  assert(!capture(true).ready && !capture(true).wait_ot);
  planned = admitted;
  assert(!update(true, true) && planned.holding(test_now_ms));
  assert(!queued(true, 1999, 17) && !queued(true, 3999, 0));
  s.permission_on = false;
  update(true);
  assert(planned.stop_required(test_now_ms));
#if OQ_TOPOLOGY_DUO
  for (bool owner : {true, false}) {
    prepare_running_boot();
    auto& a = oq_incident_manager.boot[0];
    auto& b = oq_incident_manager.boot[1];
    b = a;
    oq_sources::hp2 = oq_sources::hp1;
    auto& protected_unit = owner ? a : b;
    auto& regular_unit = owner ? b : a;
    auto& raw = owner ? oq_sources::hp1 : oq_sources::hp2;
    raw.working_mode.observe(4, test_now_ms, true);
    protected_unit.observe(2099, 4, test_now_ms);
    protected_unit.observe(2103, 0, test_now_ms);
    raw.compressor_frequency.observe(0, test_now_ms, true);
    assert(!update(owner, true) && protected_unit.holding(test_now_ms));
    assert(update(!owner, true) == 17);
    update(!owner, true);
    regular_unit.expect(17);
    for (int r : {3999, 1999}) {
      regular_unit.poll(r);
      regular_unit.observe(r, r == 1999 ? 17 : 2, test_now_ms);
    }
    update(!owner, true);
    assert(!regular_unit.active() && !regular_unit.stop_required(test_now_ms));
    assert(protected_unit.holding(test_now_ms));
    oq_water_temp_hard_trip_active = true;
    update(owner);
    assert(protected_unit.stop_required(test_now_ms));
  }
#endif
}

int main() {
  source_and_cycle_boundaries();
  invalidate_only_written_proof();
  operation_selection_revalidates_queued_commands_in_both_directions();
  confirmed_dew_stop_revalidates_queued_cooling_without_changing_heating_or_manual();
  boot_reads_hold_all_writes_and_abort_on_safety_loss();
  low_flow_aborts_during_extended_safety_acquisition();
  rejected_boot_keeps_circulation_until_standby(false);  // OTA revoked before reboot.
  rejected_boot_keeps_circulation_until_standby(true);   // Repeated POWERON.
  zero_hz_requires_fresh_cycle_evidence();
  stop_during_defrost_precedes_snapshot();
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
