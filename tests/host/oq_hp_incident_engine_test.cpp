#include "openquatt/includes/incidents/oq_hp_incident_engine.h"

#include <cassert>
#include <cstdint>
#include <iostream>

using namespace oq_incidents;

namespace {

FaultWordsObservation words(uint32_t now_ms, uint16_t r2119 = 0U, uint16_t r2120 = 0U, uint16_t r2121 = 0U,
                            bool fresh = true) {
  FaultWordsObservation observation;
  observation.now_ms = now_ms;
  observation.words = {{r2119, r2120, r2121}};
  observation.fresh = {{fresh, fresh, fresh}};
  return observation;
}

RunObservation frequency(uint32_t now_ms, float frequency_hz, bool mode_matches = true, bool fresh = true,
                         bool stop_mode_confirmed = true) {
  RunObservation observation;
  observation.now_ms = now_ms;
  observation.fresh = fresh;
  observation.mode_matches_request = mode_matches;
  observation.stop_mode_confirmed = stop_mode_confirmed;
  observation.compressor_frequency_valid = true;
  observation.compressor_frequency_hz = frequency_hz;
  return observation;
}

void establish_healthy_link(HpIncidentEngine& engine, uint32_t start_ms) {
  engine.observe_link_round(start_ms, true);
  engine.observe_link_round(start_ms + 30000U, true);
  engine.observe_link_round(start_ms + 60000U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
}

void confirm_stopped(HpIncidentEngine& engine, uint32_t start_ms) {
  engine.observe_run(frequency(start_ms, 0.0F));
  engine.observe_run(frequency(start_ms + 10000U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPED);
}

void test_catalog_classification() {
  const IncidentDefinition oil_return = definition_for(2119U, 3U);
  assert(oil_return.category == IncidentCategory::STATUS);
  assert(!has_effect(oil_return.effects, IncidentEffect::BLOCK_START));

  const IncidentDefinition speed_limit = definition_for(2119U, 5U);
  assert(speed_limit.category == IncidentCategory::PROTECTION);
  assert(has_effect(speed_limit.effects, IncidentEffect::LIMIT_CAPACITY));
  assert(!has_effect(speed_limit.effects, IncidentEffect::STOP_COMPRESSOR));
  assert(speed_limit.recovery_condition == RecoveryCondition::AFTER_STABLE_READS);

  const IncidentDefinition preheat = definition_for(2119U, 6U);
  assert(has_effect(preheat.effects, IncidentEffect::BLOCK_START));
  assert(preheat.fallback_policy == FallbackPolicy::NEVER);
  assert(preheat.user_action == UserAction::WAIT_FOR_AUTOMATIC_RECOVERY);
  assert(preheat.recovery_condition == RecoveryCondition::PREHEAT_COMPLETE);
  assert(preheat.presentation_key[0] != '\0');

  const IncidentDefinition lock = definition_for(2120U, 4U);
  assert(lock.clear_policy == ClearPolicy::AFTER_CONFIRMED_ODU_POWER_CYCLE);

  const IncidentDefinition pump = definition_for(2121U, 13U);
  assert(pump.effects == effect_mask(IncidentEffect::NONE));
  assert(pump.fallback_policy == FallbackPolicy::NEVER);
  assert(pump.user_action == UserAction::NONE);

  const IncidentDefinition unknown = definition_for(2121U, 12U);
  assert(unknown.documentation_confidence == DocumentationConfidence::REVIEW_REQUIRED);
  assert(has_effect(unknown.effects, IncidentEffect::BLOCK_START));
  assert(!has_effect(unknown.effects, IncidentEffect::STOP_COMPRESSOR));
  assert(unknown.fallback_policy == FallbackPolicy::NEVER);
}

void test_pump_diagnostic_never_alarms_or_controls() {
  for (const bool running : {false, true}) {
    HpIncidentEngine engine;
    // A bit already present at boot must not leave a fault or recovery latch.
    engine.observe_fault_words(words(1U, 0U, 0U, 0x2000U));
    engine.observe_fault_words(words(2U, 0U, 0U, 0x2000U));
    establish_healthy_link(engine, 100U);
    confirm_stopped(engine, 60101U);
    if (running) {
      assert(engine.request_start(80100U));
      engine.observe_run(frequency(80101U, 20.0F));
    }

    uint32_t now_ms = 90000U;
    for (const uint16_t raw : {0x2000U, 0x2000U, 0U, 0x2000U, 0U, 0U, 0U, 0x2000U}) {
      engine.observe_fault_words(words(now_ms, 0U, 0U, raw));
      // Missing/stale polls must neither promote nor clear diagnostic state.
      engine.observe_fault_words(words(now_ms + 1U, 0U, 0U, 0U, false));
      engine.tick(now_ms + 2U);
      const IncidentRuntime& diagnostic = engine.incident(2121U, 13U);
      assert(diagnostic.raw_active == (raw != 0U));
      assert(!diagnostic.confirmed_active);
      assert(!diagnostic.latched);
      assert(diagnostic.occurrence_count == 0U);
      const DerivedOutputs& output = engine.outputs();
      assert(output.active_incident_count == 0U);
      assert(output.primary_incident_id == kNoIncident);
      assert(output.active_effects == effect_mask(IncidentEffect::NONE));
      assert(!output.fault_active && !output.protection_active);
      assert(output.protection_state == ProtectionState::CLEAR);
      assert(!output.must_stop && !output.stop_confirmation_pending);
      assert(output.available_for_start);
      assert(!output.fallback_cause_present && !output.fallback_eligible);
      assert(output.run_state == (running ? RunState::RUNNING : RunState::STOPPED));
      now_ms += 10000U;
    }
    // No acknowledgement, clean-read streak, or recovery wait is needed.
    assert(engine.request_start(now_ms));
  }
}

void test_pump_diagnostic_cannot_trip_during_startup() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  auto assert_diagnostic_only = [&](uint32_t now_ms, uint16_t raw) {
    // R2121 can arrive before mode, relay, flow, or the other fault banks.
    auto observation = words(now_ms, 0U, 0U, raw);
    observation.fresh = {{false, false, true}};
    engine.observe_fault_words(observation);
    assert(engine.outputs().protection_state == ProtectionState::CLEAR);
    assert(engine.outputs().active_incident_count == 0U);
    assert(engine.outputs().active_effects == effect_mask(IncidentEffect::NONE));
    assert(!engine.outputs().must_stop);
    assert(!engine.outputs().stop_confirmation_pending);
    assert(!engine.outputs().fallback_cause_present);
    assert(engine.outputs().available_for_start);
    assert(!engine.incident(2121U, 13U).confirmed_active);
    assert(!engine.incident(2121U, 13U).latched);
    assert(engine.incident(2121U, 13U).occurrence_count == 0U);
  };
  assert_diagnostic_only(80100U, 0x2000U);
  assert_diagnostic_only(80101U, 0x2000U);
  assert(engine.request_start(80102U));
  assert(engine.outputs().run_state == RunState::START_REQUESTED);
  assert_diagnostic_only(80103U, 0x2000U);
  engine.observe_run(frequency(80104U, 0.0F, false));
  assert(engine.outputs().run_state == RunState::WAIT_MODE);
  assert_diagnostic_only(80105U, 0x2000U);
  engine.observe_run(frequency(80106U, 0.0F));
  assert(engine.outputs().run_state == RunState::WAIT_COMPRESSOR);
  assert_diagnostic_only(80107U, 0U);
  assert_diagnostic_only(80108U, 0x2000U);
  engine.observe_run(frequency(80109U, 20.0F));
  assert(engine.outputs().run_state == RunState::RUNNING);
  assert_diagnostic_only(80110U, 0x2000U);
  assert_diagnostic_only(80111U, 0U);
  assert(engine.outputs().run_state == RunState::RUNNING);
}

void test_pump_diagnostic_does_not_mask_other_faults_or_extend_their_recovery() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  // The other bit is deliberately in the same register as b13.
  engine.observe_fault_words(words(80100U, 0U, 0U, 0x2001U));
  engine.observe_fault_words(words(90100U, 0U, 0U, 0x2001U));
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().available_for_start);
  assert(engine.outputs().active_incident_count == 1U);
  assert(engine.outputs().primary_incident_id == incident_id(2121U, 0U));
  assert(engine.outputs().fallback_cause_present);
  engine.request_stop(90101U);
  confirm_stopped(engine, 90102U);
  for (const uint32_t now_ms : {110100U, 120100U, 130100U}) {
    engine.observe_fault_words(words(now_ms, 0U, 0U, 0x2000U));
  }
  assert(engine.outputs().protection_state == ProtectionState::FAULT_RECOVERY);
  assert(!engine.outputs().available_for_start);
  engine.observe_fault_words(words(160100U, 0U, 0U, 0x2000U));
  engine.observe_fault_words(words(190100U, 0U, 0U, 0x2000U));
  assert(engine.outputs().protection_state == ProtectionState::CLEAR);
  assert(engine.outputs().available_for_start);
  assert(!engine.outputs().fallback_cause_present);
  assert(!engine.incident(2121U, 13U).latched);
  assert(engine.incident(2121U, 0U).latched);

  // Unclassified bits must still fail closed, even alongside b13.
  engine.observe_fault_words(words(200100U, 0U, 0U, 0x3000U));
  engine.observe_fault_words(words(210100U, 0U, 0U, 0x3000U));
  assert(engine.outputs().protection_state == ProtectionState::START_BLOCKED);
  assert(!engine.outputs().available_for_start);
  assert(engine.outputs().active_incident_count == 1U);
  assert(engine.outputs().primary_incident_id == incident_id(2121U, 12U));
}

void test_short_link_dip_and_confirmed_loss() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.outputs().run_state == RunState::RUNNING);

  engine.observe_link_round(90100U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  assert(!engine.outputs().must_stop);
  assert(engine.outputs().run_state == RunState::RUNNING);
  engine.observe_link_round(100100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
  assert(engine.outputs().run_state == RunState::RUNNING);

  engine.observe_link_round(110100U, false);
  engine.observe_link_round(141100U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  engine.observe_link_round(142100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().must_stop);
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);

  engine.observe_link_round(152100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  engine.observe_link_round(182100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  engine.observe_link_round(212100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
  assert(!engine.request_start(212101U));
}

void test_link_loss_invalidates_old_stop_confirmation() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.outputs().stop_confirmed);

  engine.observe_link_round(90100U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().must_stop);
  assert(!engine.outputs().fallback_cause_present);

  engine.observe_link_round(121100U, false);
  engine.observe_link_round(122100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  assert(engine.outputs().fallback_cause_present);
  assert(!engine.outputs().fallback_eligible);

  assert(engine.request_stop(122101U));
  engine.observe_run(frequency(123100U, 0.0F));
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().fallback_eligible);
  engine.observe_run(frequency(124100U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(engine.outputs().fallback_eligible);
}

void test_link_loss_rearms_an_inflight_stop() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.request_stop(90101U));
  engine.observe_run(frequency(90102U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPING);

  engine.observe_link_round(100100U, false);
  engine.observe_link_round(131100U, false);
  engine.observe_link_round(132100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);

  // The next actuator pass must register a new stop and generation baseline.
  assert(engine.request_stop(132101U));
  engine.observe_run(frequency(132102U, 0.0F));
  assert(!engine.outputs().stop_confirmed);
  engine.observe_run(frequency(132103U, 0.0F));
  assert(engine.outputs().stop_confirmed);
}

void test_new_hard_fault_invalidates_old_stop_confirmation() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.outputs().stop_confirmed);

  constexpr uint16_t kHardFault = 1U << 0U;
  engine.observe_fault_words(words(80101U, kHardFault));
  assert(engine.outputs().stop_confirmed);
  engine.observe_fault_words(words(90101U, kHardFault));
  assert(engine.outputs().fallback_cause_present);
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().fallback_eligible);

  engine.observe_run(frequency(90102U, 0.0F));
  engine.observe_run(frequency(90103U, 0.0F));
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_confirmed);

  assert(engine.request_stop(90104U));
  engine.observe_run(frequency(100102U, 0.0F));
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.request_stop(100103U));
  engine.observe_run(frequency(110102U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(engine.outputs().fallback_eligible);
}

void test_new_hard_fault_discards_partial_stop_confirmation() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.request_stop(90101U));
  engine.observe_run(frequency(90102U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPING);

  constexpr uint16_t kHardFault = 1U << 0U;
  engine.observe_fault_words(words(100101U, kHardFault));
  engine.observe_fault_words(words(110101U, kHardFault));
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().fallback_eligible);

  assert(engine.request_stop(110102U));
  engine.observe_run(frequency(110103U, 0.0F));
  assert(!engine.outputs().stop_confirmed);
  engine.observe_run(frequency(110104U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(engine.outputs().fallback_eligible);
}

void test_status_clears_without_acknowledgeable_history() {
  HpIncidentEngine engine;
  constexpr uint16_t kOilReturnStatus = 1U << 3U;
  const IncidentId id = incident_id(2119U, 3U);

  engine.observe_fault_words(words(100U, kOilReturnStatus));
  assert(engine.incident(id).confirmed_active);
  assert(!engine.incident(id).latched);

  engine.observe_fault_words(words(200U));
  assert(!engine.incident(id).confirmed_active);
  assert(!engine.incident(id).latched);
  assert(!engine.acknowledge(id));
}

void test_bootstrap_dip_does_not_bypass_recovery() {
  HpIncidentEngine engine;
  engine.observe_link_round(100U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  engine.observe_link_round(10100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  engine.observe_link_round(40100U, true);
  engine.observe_link_round(70100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
}

void test_link_timer_handles_millis_wrap() {
  EngineTuning tuning;
  tuning.link_recovery_ms = 0U;
  tuning.link_recovery_rounds = 1U;
  HpIncidentEngine engine(tuning);
  engine.observe_link_round(UINT32_MAX - 100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);

  engine.observe_link_round(UINT32_MAX - 20000U, false);
  engine.observe_link_round(0U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  engine.observe_link_round(15000U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
}

void test_fault_debounce_and_stale_does_not_clear() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  constexpr uint16_t kHardFault = 1U << 0U;
  engine.observe_fault_words(words(80101U, kHardFault));
  assert(!engine.outputs().must_stop);
  engine.observe_fault_words(words(90101U, kHardFault));
  assert(engine.outputs().must_stop);
  assert(engine.outputs().fault_active);
  assert(!engine.outputs().fallback_eligible);
  assert(engine.request_stop(90102U));
  engine.observe_run(frequency(90103U, 0.0F));
  assert(!engine.outputs().fallback_eligible);
  engine.observe_run(frequency(90104U, 0.0F));
  assert(engine.outputs().fallback_eligible);
  assert(engine.incident(2119U, 0U).occurrence_count == 1U);

  const uint32_t first_seen_ms = engine.incident(2119U, 0U).first_seen_ms;
  engine.observe_fault_words(words(95101U));
  engine.observe_fault_words(words(96101U, kHardFault));
  assert(engine.incident(2119U, 0U).confirmed_active);
  assert(engine.incident(2119U, 0U).first_seen_ms == first_seen_ms);

  engine.observe_fault_words(words(100101U, 0U, 0U, 0U, false));
  assert(engine.outputs().must_stop);
  assert(engine.incident(2119U, 0U).confirmed_active);

  engine.observe_fault_words(words(110101U));
  engine.observe_fault_words(words(120101U));
  assert(engine.outputs().must_stop);
  engine.observe_fault_words(words(130101U));
  assert(!engine.incident(2119U, 0U).confirmed_active);
  assert(engine.incident(2119U, 0U).latched);
  assert(engine.outputs().protection_state == ProtectionState::FAULT_RECOVERY);
  assert(!engine.outputs().available_for_start);
  assert(engine.outputs().fallback_cause_present);
  assert(engine.outputs().fallback_eligible);

  engine.observe_fault_words(words(160101U));
  engine.observe_fault_words(words(190101U));
  assert(engine.outputs().protection_state == ProtectionState::CLEAR);
  assert(engine.outputs().available_for_start);
  assert(!engine.outputs().fallback_cause_present);
  assert(engine.acknowledge(incident_id(2119U, 0U)));
  assert(!engine.incident(2119U, 0U).latched);
}

void test_acknowledging_active_fault_only_releases_latch_after_clear() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  constexpr uint16_t kHardFault = 1U << 1U;
  engine.observe_fault_words(words(80101U, kHardFault));
  engine.observe_fault_words(words(90101U, kHardFault));
  const IncidentId id = incident_id(2119U, 1U);
  assert(engine.acknowledge(id));
  assert(engine.incident(id).confirmed_active);
  assert(engine.incident(id).latched);

  engine.observe_fault_words(words(100101U));
  engine.observe_fault_words(words(110101U));
  engine.observe_fault_words(words(120101U));
  assert(!engine.incident(id).confirmed_active);
  assert(!engine.incident(id).latched);
}

void test_non_fallback_protections() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);

  engine.observe_fault_words(words(70100U, 1U << 5U));
  assert(engine.outputs().protection_state == ProtectionState::LIMITED);
  assert(engine.outputs().available_for_start);
  assert(!engine.outputs().fallback_cause_present);

  engine.observe_fault_words(words(80100U, 1U << 6U));
  assert(engine.outputs().protection_state == ProtectionState::START_BLOCKED);
  assert(!engine.outputs().available_for_start);
  assert(!engine.outputs().must_stop);
  assert(!engine.outputs().fallback_cause_present);
}

void test_preheat_does_not_hide_another_start_block() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  constexpr uint16_t kPreheat = 1U << 6U;
  constexpr uint16_t kUnknownStartBlock = 1U << 9U;
  engine.observe_fault_words(words(70100U, kPreheat, kUnknownStartBlock));
  engine.observe_fault_words(words(80100U, kPreheat, kUnknownStartBlock));
  assert(engine.outputs().protection_state == ProtectionState::START_BLOCKED);
  assert(engine.outputs().primary_incident_id == incident_id(2120U, 9U));
}

void test_run_feedback_and_stale_stop_sample() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  assert(engine.request_start(80101U));
  engine.observe_run(frequency(90101U, 0.0F, false));
  assert(engine.outputs().run_state == RunState::WAIT_MODE);
  engine.observe_run(frequency(100101U, 0.0F, true));
  assert(engine.outputs().run_state == RunState::WAIT_COMPRESSOR);
  engine.observe_run(frequency(110101U, 12.0F));
  assert(engine.outputs().run_state == RunState::RUNNING);
  assert(engine.outputs().running_confirmed);

  engine.request_stop(120101U);
  engine.observe_run(frequency(130101U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.observe_run(frequency(140101U, 0.0F, true, false));
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.observe_run(frequency(150101U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPED);
  assert(engine.outputs().stop_confirmed);
}

void test_passive_standby_feedback_keeps_stop_confirmed() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  engine.observe_run(frequency(80101U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPED);
  assert(engine.outputs().stop_confirmed);

  engine.observe_run(frequency(90101U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPED);
  assert(engine.outputs().stop_confirmed);
}

void test_transient_wrong_mode_is_not_accepted_as_start() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  assert(engine.request_start(80101U));
  engine.observe_run(frequency(90101U, 12.0F, false));
  assert(engine.outputs().run_state == RunState::WAIT_MODE);
  assert(!engine.outputs().running_confirmed);
  assert(!engine.outputs().start_timed_out);

  engine.observe_run(frequency(100101U, 12.0F, true));
  assert(engine.outputs().run_state == RunState::RUNNING);
  assert(engine.outputs().running_confirmed);
  assert(!engine.outputs().start_mode_ack_timed_out);
  assert(!engine.outputs().start_timed_out);
}

void test_persistent_wrong_mode_requires_safe_stop_and_retry() {
  EngineTuning tuning;
  tuning.mode_ack_timeout_ms = 30000U;
  tuning.start_timeout_ms = 120000U;
  HpIncidentEngine engine(tuning);
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  assert(engine.request_start(80101U));
  engine.observe_run(frequency(90101U, 12.0F, false));
  engine.tick(110100U);
  assert(!engine.outputs().start_timed_out);
  engine.tick(110101U);
  assert(engine.outputs().start_mode_ack_timed_out);
  assert(engine.outputs().start_timed_out);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().running_confirmed);
  assert(engine.outputs().run_state == RunState::WAIT_MODE);
  assert(!engine.outputs().fallback_eligible);

  assert(engine.request_stop(110102U));
  engine.observe_run(frequency(120102U, 0.0F));
  engine.observe_run(frequency(130102U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(engine.outputs().fallback_eligible);
  assert(engine.start_failure_reset_status() == StartFailureResetResult::READY);
  assert(engine.clear_start_failure(130103U));
  assert(engine.outputs().available_for_start);
}

void test_stop_requires_post_command_mode_confirmation() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.request_stop(90101U));

  engine.observe_run(frequency(100101U, 0.0F, true, true, false));
  engine.observe_run(frequency(110101U, 0.0F, true, true, false));
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(!engine.outputs().stop_confirmed);

  engine.observe_run(frequency(120101U, 0.0F, true, true, true));
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.observe_run(frequency(130101U, 0.0F, true, true, true));
  assert(engine.outputs().run_state == RunState::STOPPED);
  assert(engine.outputs().stop_confirmed);
}

void test_repeated_stop_request_does_not_restart_timeout() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.request_stop(90101U));
  assert(!engine.request_stop(140101U));
  engine.tick(180100U);
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.tick(180101U);
  assert(engine.outputs().run_state == RunState::STOP_UNCONFIRMED);
  assert(!engine.outputs().stop_confirmation_pending);
}

void initiate_running_stop(HpIncidentEngine& engine, uint32_t stop_ms) {
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(stop_ms - 10001U));
  engine.observe_run(frequency(stop_ms - 10000U, 72.0F));
  assert(engine.request_stop(stop_ms));
}

void test_normal_stop_allows_field_recording_ramp() {
  constexpr uint32_t stop_ms = 90000U;
  HpIncidentEngine engine;
  initiate_running_stop(engine, stop_ms);
  engine.observe_run(frequency(stop_ms + 61000U, 27.0F));
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(!engine.outputs().fallback_eligible);

  engine.observe_run(frequency(stop_ms + 71000U, 0.0F));
  assert(!engine.request_start(stop_ms + 72000U));
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_unconfirmed);
  engine.observe_run(frequency(stop_ms + 81000U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_unconfirmed);
}

void test_slow_stop_waits_for_second_fresh_zero_read() {
  constexpr uint32_t stop_ms = 90000U;
  HpIncidentEngine engine;
  initiate_running_stop(engine, stop_ms);

  engine.observe_run(frequency(stop_ms + 75000U, 30.0F));
  engine.observe_run(frequency(stop_ms + 85000U, 0.0F));
  engine.tick(stop_ms + 90000U);
  assert(engine.outputs().run_state == RunState::STOPPING);
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().fallback_eligible);
  assert(!engine.request_start(stop_ms + 91000U));
  assert(!engine.request_stop(stop_ms + 92000U));
  engine.observe_run(frequency(stop_ms + 94000U, 0.0F, true, false));
  assert(!engine.outputs().stop_confirmed);

  engine.observe_run(frequency(stop_ms + 95000U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_unconfirmed);
}

void test_stop_read_grace_has_a_fixed_deadline() {
  constexpr uint32_t stop_ms = 90000U;
  HpIncidentEngine engine;
  initiate_running_stop(engine, stop_ms);
  engine.observe_run(frequency(stop_ms + 85000U, 0.0F));
  assert(!engine.request_stop(stop_ms + 99000U));
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.tick(stop_ms + 100000U);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  assert(!engine.outputs().fallback_eligible);
}

void test_stop_read_grace_requires_timely_standby_and_zero_speed() {
  constexpr uint32_t stop_ms = 90000U;
  for (const RunObservation first_read :
       {frequency(stop_ms + 85000U, 30.0F), frequency(stop_ms + 85000U, 0.0F, true, false),
        frequency(stop_ms + 85000U, 0.0F, true, true, false), frequency(stop_ms + 90000U, 0.0F)}) {
    HpIncidentEngine engine;
    initiate_running_stop(engine, stop_ms);
    engine.observe_run(first_read);
    engine.tick(stop_ms + 90000U);
    assert(engine.outputs().stop_unconfirmed);
    assert(!engine.outputs().stop_confirmed);
  }
}

void test_run_or_link_feedback_revokes_stop_read_grace() {
  constexpr uint32_t stop_ms = 90000U;
  for (const bool link_suspect : {false, true}) {
    HpIncidentEngine engine;
    initiate_running_stop(engine, stop_ms);
    engine.observe_run(frequency(stop_ms + 85000U, 0.0F));
    engine.tick(stop_ms + 90000U);
    assert(!engine.outputs().stop_unconfirmed);
    if (link_suspect) {
      engine.observe_link_round(stop_ms + 92000U, false);
    } else {
      engine.observe_run(frequency(stop_ms + 92000U, 30.0F));
    }
    assert(engine.outputs().stop_unconfirmed);
    assert(!engine.outputs().fallback_eligible);
    assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
  }
}

void test_hard_fault_revokes_stop_read_grace() {
  constexpr uint32_t stop_ms = 90000U;
  constexpr uint16_t kHardFault = 1U << 0U;
  HpIncidentEngine engine;
  initiate_running_stop(engine, stop_ms);
  engine.observe_fault_words(words(stop_ms + 50000U, kHardFault));
  engine.observe_run(frequency(stop_ms + 55000U, 0.0F));
  engine.tick(stop_ms + 60000U);
  assert(!engine.outputs().stop_unconfirmed);
  engine.observe_fault_words(words(stop_ms + 62000U, kHardFault));
  assert(engine.outputs().stop_unconfirmed);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().fallback_eligible);
}

void test_active_hard_fault_keeps_original_stop_timeout() {
  constexpr uint32_t stop_ms = 90000U;
  constexpr uint16_t kHardFault = 1U << 0U;
  HpIncidentEngine engine;
  initiate_running_stop(engine, stop_ms);
  engine.observe_fault_words(words(stop_ms + 10000U, kHardFault));
  engine.observe_fault_words(words(stop_ms + 20000U, kHardFault));
  assert(engine.outputs().stop_confirmation_pending);
  assert(engine.request_stop(stop_ms + 20001U));
  confirm_stopped(engine, stop_ms + 30000U);

  engine.observe_run(frequency(stop_ms + 50000U, 12.0F));
  assert(engine.outputs().run_state == RunState::RUNNING);
  assert(engine.outputs().must_stop);
  assert(engine.request_stop(stop_ms + 50001U));
  engine.tick(stop_ms + 110000U);
  assert(engine.outputs().run_state == RunState::STOPPING);
  engine.tick(stop_ms + 110001U);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().fallback_eligible);
}

void test_immediate_link_loss_preserves_expired_stop_timeout() {
  constexpr uint32_t stop_ms = 90000U;
  EngineTuning tuning;
  tuning.link_lost_rounds = 1U;
  tuning.link_lost_ms = 0U;
  HpIncidentEngine engine(tuning);
  initiate_running_stop(engine, stop_ms);
  engine.observe_run(frequency(stop_ms + 55000U, 0.0F));
  engine.tick(stop_ms + 60000U);
  assert(!engine.outputs().stop_unconfirmed);

  engine.observe_link_round(stop_ms + 62000U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().stop_unconfirmed);
  assert(engine.request_stop(stop_ms + 62001U));
  engine.tick(stop_ms + 122001U);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
}

void test_revalidation_only_becomes_unconfirmed_after_timeout() {
  EngineTuning tuning;
  tuning.stop_confirm_timeout_ms = 60000U;
  HpIncidentEngine engine(tuning);
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  constexpr uint16_t kHardFault = 1U << 0U;
  engine.observe_fault_words(words(80101U, kHardFault));
  engine.observe_fault_words(words(90101U, kHardFault));
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().available_for_start);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().fallback_eligible);

  assert(engine.request_stop(90102U));
  engine.observe_run(frequency(145102U, 0.0F));
  engine.tick(150101U);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  engine.tick(150102U);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(engine.outputs().stop_unconfirmed);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().fallback_eligible);
}

void test_preheat_pauses_start_watchdog() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  assert(engine.request_start(80101U));
  engine.observe_fault_words(words(90101U, 1U << 6U));
  engine.tick(300101U);
  assert(!engine.outputs().start_mode_ack_timed_out);
  assert(!engine.outputs().start_timed_out);

  engine.observe_fault_words(words(310101U));
  engine.observe_fault_words(words(320101U));
  engine.tick(339101U);
  assert(!engine.outputs().start_mode_ack_timed_out);
  engine.tick(341101U);
  assert(engine.outputs().start_mode_ack_timed_out);
  assert(!engine.outputs().start_timed_out);
}

void test_start_timeout_requires_safe_stop_and_explicit_recovery() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  assert(engine.request_start(80101U));
  engine.tick(200102U);
  assert(engine.outputs().start_timed_out);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().available_for_start);
  assert(engine.outputs().fallback_cause_present);
  assert(!engine.outputs().fallback_eligible);
  assert(engine.start_failure_reset_status() == StartFailureResetResult::STOP_NOT_CONFIRMED);
  assert(engine.outputs().primary_incident_id == kStartFailedIncidentId);
  assert(!engine.clear_start_failure(200103U));
  assert(!engine.acknowledge(kStartFailedIncidentId));
  assert(engine.outputs().start_timed_out);

  engine.request_stop(200104U);
  engine.observe_run(frequency(210104U, 0.0F));
  engine.observe_run(frequency(220104U, 0.0F));
  assert(engine.outputs().stop_confirmed);
  assert(engine.outputs().fallback_eligible);
  assert(engine.start_failure_reset_status() == StartFailureResetResult::READY);
  assert(engine.clear_start_failure(220105U));
  assert(!engine.outputs().start_timed_out);
  assert(!engine.outputs().fallback_cause_present);
  assert(engine.outputs().available_for_start);
  assert(engine.start_failure_reset_status() == StartFailureResetResult::NO_START_FAILURE);
  assert(!engine.clear_start_failure(220106U));
}

void test_start_failure_retry_waits_for_fault_recovery() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.tick(200102U);
  assert(engine.outputs().start_timed_out);

  constexpr uint16_t kHardFault = 1U << 0U;
  engine.observe_fault_words(words(200103U, kHardFault));
  engine.observe_fault_words(words(210103U, kHardFault));
  assert(engine.request_stop(210104U));
  engine.observe_run(frequency(220104U, 0.0F));
  engine.observe_run(frequency(230104U, 0.0F));
  assert(engine.start_failure_reset_status() == StartFailureResetResult::HARD_FAULT_ACTIVE);
  assert(!engine.clear_start_failure(230105U));

  engine.observe_fault_words(words(240104U));
  engine.observe_fault_words(words(250104U));
  engine.observe_fault_words(words(260104U));
  assert(engine.start_failure_reset_status() == StartFailureResetResult::FAULT_RECOVERY_PENDING);
  assert(!engine.clear_start_failure(260105U));

  engine.observe_fault_words(words(290104U));
  engine.observe_fault_words(words(320104U));
  assert(engine.start_failure_reset_status() == StartFailureResetResult::READY);
  assert(engine.clear_start_failure(320105U));
}

void test_stop_unconfirmed_blocks_fallback() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  engine.request_stop(90101U);
  engine.tick(180102U);
  assert(engine.outputs().stop_unconfirmed);
  assert(engine.outputs().must_stop);
  assert(!engine.outputs().fallback_eligible);
  assert(engine.outputs().primary_incident_id == kStopUnconfirmedIncidentId);

  engine.observe_run(frequency(180103U, 12.0F));
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  engine.observe_run(frequency(180104U, 0.0F));
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmed);
  engine.observe_run(frequency(180105U, 0.0F));
  assert(!engine.outputs().stop_unconfirmed);
  assert(engine.outputs().stop_confirmed);
}

void test_power_cycle_latch_requires_explicit_confirmation() {
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);

  constexpr uint16_t kPowerCycleFault = 1U << 4U;
  engine.observe_fault_words(words(80101U, 0U, kPowerCycleFault));
  engine.observe_fault_words(words(90101U, 0U, kPowerCycleFault));
  assert(engine.outputs().must_stop);
  assert(!engine.has_cleared_power_cycle_latch());
  assert(!engine.confirm_odu_power_cycle(90102U));
  assert(engine.incident(2120U, 4U).latched);

  engine.observe_fault_words(words(100101U));
  engine.observe_fault_words(words(110101U));
  engine.observe_fault_words(words(120101U));
  assert(!engine.incident(2120U, 4U).confirmed_active);
  assert(engine.incident(2120U, 4U).latched);
  assert(engine.has_cleared_power_cycle_latch());
  assert(engine.outputs().must_stop);
  assert(!engine.acknowledge(incident_id(2120U, 4U)));
  assert(engine.incident(2120U, 4U).latched);
  assert(!engine.incident(2120U, 4U).acknowledged);

  const uint32_t first_confirmation = engine.power_cycle_confirmation_revision();
  engine.observe_fault_words(words(120102U));
  assert(engine.power_cycle_confirmation_revision() == first_confirmation);
  engine.note_pending_power_cycle_fault_edge();
  assert(engine.power_cycle_confirmation_revision() != first_confirmation);
  const uint32_t after_pending_fault = engine.power_cycle_confirmation_revision();
  engine.observe_fault_words(words(120103U, 0U, kPowerCycleFault));
  assert(!engine.has_cleared_power_cycle_latch());
  engine.observe_fault_words(words(120104U));
  assert(engine.has_cleared_power_cycle_latch());
  assert(engine.power_cycle_confirmation_revision() != after_pending_fault);

  const uint32_t renewed_confirmation = engine.power_cycle_confirmation_revision();
  assert(engine.confirm_odu_power_cycle(130101U));
  assert(engine.power_cycle_confirmation_revision() != renewed_confirmation);
  assert(!engine.incident(2120U, 4U).latched);
  assert(engine.incident(2120U, 4U).acknowledged);
  assert(!engine.has_cleared_power_cycle_latch());
  assert(!engine.confirm_odu_power_cycle(130102U));
  assert(engine.outputs().protection_state == ProtectionState::FAULT_RECOVERY);
}

void test_confirmed_link_loss_provenance() {
  HpIncidentEngine engine;
  assert(!engine.outputs().confirmed_link_loss_active);

  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(!engine.outputs().confirmed_link_loss_active);

  // A short dip (SUSPECT) is not a confirmed loss.
  engine.observe_link_round(90100U, false);
  assert(engine.outputs().link_state == LinkState::SUSPECT);
  assert(!engine.outputs().confirmed_link_loss_active);
  engine.observe_link_round(100100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
  assert(!engine.outputs().confirmed_link_loss_active);

  // Confirmed loss raises provenance.
  engine.observe_link_round(110100U, false);
  engine.observe_link_round(141100U, false);
  engine.observe_link_round(142100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().confirmed_link_loss_active);
  // No stop revalidation is involved here, so the causal flag stays clear.
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);

  // Recovery after a real loss keeps provenance until fully HEALTHY, so a
  // degraded CM4 fallback does not flap on the first successful polls.
  engine.observe_link_round(152100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(engine.outputs().confirmed_link_loss_active);
  engine.observe_link_round(182100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(engine.outputs().confirmed_link_loss_active);
  engine.observe_link_round(212100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
  assert(!engine.outputs().confirmed_link_loss_active);
}

void test_bootstrap_recovery_sets_no_link_loss_provenance() {
  HpIncidentEngine engine;
  engine.observe_link_round(100U, false);
  assert(!engine.outputs().confirmed_link_loss_active);
  engine.observe_link_round(10100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(!engine.outputs().confirmed_link_loss_active);
  engine.observe_link_round(40100U, true);
  engine.observe_link_round(70100U, true);
  assert(engine.outputs().link_state == LinkState::HEALTHY);
  assert(!engine.outputs().confirmed_link_loss_active);
}

void test_link_loss_stop_timeout_keeps_provenance_without_fallback_eligibility() {
  EngineTuning tuning;
  tuning.stop_confirm_timeout_ms = 60000U;
  HpIncidentEngine engine(tuning);
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.outputs().run_state == RunState::RUNNING);

  // Confirmed link loss invalidates the old stop confirmation and re-arms it.
  engine.observe_link_round(110100U, false);
  engine.observe_link_round(141100U, false);
  engine.observe_link_round(142100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().confirmed_link_loss_active);
  assert(engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed);
  // The engine itself stays strict: HP-local fallback eligibility must not
  // silently become true just because telemetry is unreachable.
  assert(!engine.outputs().fallback_eligible);

  // The retried safe stop never gets telemetry. After the regular timeout the
  // state is STOP_UNCONFIRMED with link-loss provenance intact.
  assert(engine.request_stop(142101U));
  engine.tick(202102U);
  assert(engine.outputs().run_state == RunState::STOP_UNCONFIRMED);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(engine.outputs().confirmed_link_loss_active);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);
  assert(engine.outputs().fallback_cause_present);
  assert(!engine.outputs().available_for_start);
  assert(!engine.outputs().fallback_eligible);
  // Link loss is the root-cause presentation while the stop stays
  // unconfirmed; incident 1003 remains active as the consequence state.
  assert(engine.outputs().primary_incident_id == kLinkLossIncidentId);
}

void test_reachable_stop_failure_then_link_loss_stays_blocked() {
  // A genuine stop failure while communication is healthy must never be
  // laundered into a degraded fallback permission by a later link loss.
  HpIncidentEngine engine;
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  assert(engine.request_stop(90101U));

  // The reachable HP demonstrably keeps running: genuine stop failure.
  engine.observe_run(frequency(100101U, 12.0F));
  engine.tick(180102U);
  assert(engine.outputs().run_state == RunState::STOP_UNCONFIRMED);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().confirmed_link_loss_active);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);

  // Communication drops only afterwards: still no degraded permission, even
  // though every naive gate input (loss + cause + unconfirmed, not pending)
  // is now set.
  engine.observe_link_round(190100U, false);
  engine.observe_link_round(221100U, false);
  engine.observe_link_round(222100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().confirmed_link_loss_active);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().stop_confirmation_pending);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
  assert(engine.outputs().fallback_cause_present);
  assert(!engine.outputs().fallback_eligible);

  // Flapping the link must not launder the predating failure either.
  engine.observe_link_round(232100U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
  engine.observe_link_round(232101U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
}

void test_interrupted_recovery_keeps_link_loss_permission() {
  // Same outage episode: LOST -> timeout -> brief RECOVERING -> LOST again
  // keeps the causal permission, because the unconfirmed stop stems from
  // the original loss revalidation rather than a predating failure.
  EngineTuning tuning;
  tuning.stop_confirm_timeout_ms = 60000U;
  HpIncidentEngine engine(tuning);
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));
  engine.observe_link_round(110100U, false);
  engine.observe_link_round(141100U, false);
  engine.observe_link_round(142100U, false);
  assert(engine.request_stop(142101U));
  engine.tick(202102U);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);

  engine.observe_link_round(212102U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);
  engine.observe_link_round(212103U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);
}

void test_recovering_running_telemetry_ends_link_loss_permission() {
  EngineTuning tuning;
  tuning.stop_confirm_timeout_ms = 60000U;
  HpIncidentEngine engine(tuning);
  establish_healthy_link(engine, 100U);
  confirm_stopped(engine, 60101U);
  assert(engine.request_start(80101U));
  engine.observe_run(frequency(80102U, 12.0F));

  engine.observe_link_round(110100U, false);
  engine.observe_link_round(141100U, false);
  engine.observe_link_round(142100U, false);
  assert(engine.outputs().link_state == LinkState::LOST);
  assert(engine.request_stop(142101U));
  engine.tick(202102U);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);

  // First polls after recovery must not flap the permission by themselves.
  engine.observe_link_round(212102U, true);
  assert(engine.outputs().link_state == LinkState::RECOVERING);
  assert(engine.outputs().stop_unconfirmed_due_to_link_loss);

  // Fresh telemetry proving a running compressor ends the permission
  // immediately, even though the link still recovers and the stop stays
  // formally unconfirmed.
  engine.observe_run(frequency(212103U, 20.0F));
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
  assert(engine.outputs().stop_unconfirmed);
  assert(!engine.outputs().fallback_eligible);

  // A later fresh stop confirmation still uses the normal route.
  engine.observe_run(frequency(212104U, 0.0F));
  engine.observe_run(frequency(212105U, 0.0F));
  assert(engine.outputs().run_state == RunState::STOPPED);
  assert(engine.outputs().stop_confirmed);
  assert(!engine.outputs().stop_unconfirmed_due_to_link_loss);
}

}  // namespace

int main() {
  test_catalog_classification();
  test_pump_diagnostic_never_alarms_or_controls();
  test_pump_diagnostic_cannot_trip_during_startup();
  test_pump_diagnostic_does_not_mask_other_faults_or_extend_their_recovery();
  test_short_link_dip_and_confirmed_loss();
  test_link_loss_invalidates_old_stop_confirmation();
  test_link_loss_rearms_an_inflight_stop();
  test_new_hard_fault_invalidates_old_stop_confirmation();
  test_new_hard_fault_discards_partial_stop_confirmation();
  test_bootstrap_dip_does_not_bypass_recovery();
  test_link_timer_handles_millis_wrap();
  test_fault_debounce_and_stale_does_not_clear();
  test_acknowledging_active_fault_only_releases_latch_after_clear();
  test_status_clears_without_acknowledgeable_history();
  test_non_fallback_protections();
  test_preheat_does_not_hide_another_start_block();
  test_run_feedback_and_stale_stop_sample();
  test_passive_standby_feedback_keeps_stop_confirmed();
  test_transient_wrong_mode_is_not_accepted_as_start();
  test_persistent_wrong_mode_requires_safe_stop_and_retry();
  test_stop_requires_post_command_mode_confirmation();
  test_repeated_stop_request_does_not_restart_timeout();
  test_normal_stop_allows_field_recording_ramp();
  test_slow_stop_waits_for_second_fresh_zero_read();
  test_stop_read_grace_has_a_fixed_deadline();
  test_stop_read_grace_requires_timely_standby_and_zero_speed();
  test_run_or_link_feedback_revokes_stop_read_grace();
  test_hard_fault_revokes_stop_read_grace();
  test_active_hard_fault_keeps_original_stop_timeout();
  test_immediate_link_loss_preserves_expired_stop_timeout();
  test_revalidation_only_becomes_unconfirmed_after_timeout();
  test_preheat_pauses_start_watchdog();
  test_start_timeout_requires_safe_stop_and_explicit_recovery();
  test_start_failure_retry_waits_for_fault_recovery();
  test_stop_unconfirmed_blocks_fallback();
  test_confirmed_link_loss_provenance();
  test_bootstrap_recovery_sets_no_link_loss_provenance();
  test_link_loss_stop_timeout_keeps_provenance_without_fallback_eligibility();
  test_reachable_stop_failure_then_link_loss_stays_blocked();
  test_interrupted_recovery_keeps_link_loss_permission();
  test_recovering_running_telemetry_ends_link_loss_permission();
  test_power_cycle_latch_requires_explicit_confirmation();
  std::cout << "oq_hp_incident_engine_test: ok\n";
  return 0;
}
