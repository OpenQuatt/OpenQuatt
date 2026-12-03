#include <assert.h>

#include "../../openquatt/includes/learning/oq_ph_passive_runtime_logic.h"

namespace {
using namespace oq_power_house;
using namespace oq_power_house::learning;

constexpr uint8_t kContext[] = {1, 7, 4, 9, 2, 6};

PassiveContextView context(uint32_t revision = 1) { return {kContext, sizeof(kContext), revision}; }

PassiveRuntimeConfig config() {
  PassiveRuntimeConfig value;
  value.thermal_model.initial_heat_loss_w_per_k = 150.0;
  return value;
}

LearningSnapshot snapshot(uint64_t monotonic_ms, uint32_t epoch_s) {
  LearningSnapshot value;
  value.monotonic_ms = monotonic_ms;
  value.epoch_s = epoch_s;
  value.context_revision = 1;
  value.room_c = 20.0f;
  value.setpoint_c = 20.0f;
  value.outside_c = 5.0f;
  value.heat_to_water_w = 2200.0f;
  value.mean_water_c = 30.0f;
  return value;
}

PassiveTickInput tick(uint64_t monotonic_ms, uint32_t epoch_s) {
  PassiveTickInput input;
  input.context = context();
  input.now_monotonic_ms = monotonic_ms;
  input.now_epoch_s = epoch_s;
  input.opted_in = true;
  input.context_valid = true;
  input.active_line_valid = true;
  input.active_line = {150.0f, 15.0f};
  input.batch_snapshot_available = true;
  input.batch_snapshot = snapshot(monotonic_ms, epoch_s);
  input.dynamic_snapshot_available = true;
  input.dynamic_snapshot = input.batch_snapshot;
  return input;
}

void test_validation_waits_for_live_observation() {
  PassiveRuntimeStorage state;
  auto summary = passive_runtime_summary(state, 1000);
  assert(summary.validation.status == ModelValidationStatus::INVALID_CONFIGURATION);
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  summary = passive_runtime_summary(state, 1000);
  assert(summary.validation.status == ModelValidationStatus::WAITING_FOR_VALID_OBSERVATION);
  assert(!summary.cross_validated_advice_ready);
  assert(!summary.auto_apply_allowed);
  const auto input = tick(1000, 20000U * 86400U);
  tick_passive_runtime(state, input);
  summary = passive_runtime_summary(state, 1000);
  assert(summary.validation.status == ModelValidationStatus::BATCH_UNAVAILABLE);
  assert(!summary.cross_validated_advice_ready);
  state.opted_in = false;
  summary = passive_runtime_summary(state, 2000);
  assert(summary.validation.status == ModelValidationStatus::WAITING_FOR_VALID_OBSERVATION);
  assert(!summary.cross_validated_advice_ready);
}

void test_collects_fixed_records_and_fit_is_resumable() {
  PassiveRuntimeStorage state;
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  constexpr uint32_t start_epoch = 20000U * 86400U + 3600U;
  constexpr uint64_t start_ms = 1000;
  for (uint32_t minute = 0; minute <= 1440; ++minute) {
    const auto input = tick(start_ms + minute * 60000ULL, start_epoch + minute * 60U);
    tick_passive_runtime(state, input);
  }
  assert(state.record_count == 1);
  assert(state.diagnostics.accepted_batch_records == 1);
  assert(!state.fit_running);
  assert(state.batch_result.status == LearningStatus::INSUFFICIENT_DATA);
  assert(!passive_runtime_summary(state, state.last_monotonic_ms).auto_apply_allowed);
  static_assert(sizeof(PassiveRuntimeStorage) < 32U * 1024U);
}

void test_last_batch_rejection_survives_collection_and_clears_on_success_or_reset() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  const uint32_t epoch = 20000U * 86400U;
  auto input = tick(1000, epoch);
  input.batch_snapshot_available = false;
  tick_passive_runtime(state, input);
  // Waiting before the first window is not a rejected period.
  assert(state.diagnostics.last_batch_rejection == LearningStatus::OK);
  tick_passive_runtime(state, tick(11000, epoch + 10U));
  input = tick(21000, epoch + 20U);
  input.batch_snapshot.invalid_reasons = INVALID_SOURCE_STALE;
  input.batch_source_status = SnapshotSourceStatus::SOURCE_STALE;
  tick_passive_runtime(state, input);
  assert(!state.batch_accumulator.active);
  assert(state.diagnostics.last_batch_rejection == LearningStatus::INVALID_MEASUREMENT);
  assert(state.diagnostics.last_batch_source_status == SnapshotSourceStatus::SOURCE_STALE);
  for (uint32_t second = 30; second <= 86430U; second += 10U) {
    tick_passive_runtime(state, tick(1000ULL + second * 1000ULL, epoch + second));
    if (second < 86430U) {
      assert(state.record_count == 0);
      assert(state.diagnostics.last_batch_status == LearningStatus::COLLECTING);
      assert(state.diagnostics.last_batch_rejection == LearningStatus::INVALID_MEASUREMENT);
      assert(state.diagnostics.last_batch_source_status == SnapshotSourceStatus::SOURCE_STALE);
    }
  }
  assert(state.record_count == 1 && state.records[0].start_epoch_s == epoch + 30U);
  assert(state.thermal_state.accepted_samples > 0);
  assert(state.diagnostics.last_batch_rejection == LearningStatus::OK);
  assert(state.diagnostics.last_batch_source_status == SnapshotSourceStatus::OK);
  assert(!passive_runtime_summary(state, state.last_monotonic_ms).auto_apply_allowed);

  // An unsuitable room trend remains evidence, separate from advice eligibility.
  for (uint32_t minute = 0; minute <= 1441; ++minute) {
    const uint32_t second = 86440U + minute * 60U;
    auto unstable = tick(1000ULL + second * 1000ULL, epoch + second);
    unstable.batch_snapshot.room_c = 20.0f + minute * 0.004f;
    tick_passive_runtime(state, unstable);
  }
  assert(state.record_count == 2 && state.diagnostics.accepted_batch_records == 2);
  const auto& retained_unstable = state.records[1];
  assert(retained_unstable.start_epoch_s == epoch + 86430U && retained_unstable.end_epoch_s == epoch + 172830U);
  assert(validate_segment_record_structure(retained_unstable, config().quality) == LearningStatus::OK);
  assert(evaluate_segment_quality(retained_unstable, config().quality) == LearningStatus::ROOM_UNSTABLE);
  assert(!daily_record_fit_eligible(retained_unstable, config().quality));
  assert(retained_unstable.daily_quality.heat_coverage_bp == 10000);
  assert(retained_unstable.daily_quality.temperature_coverage_bp == 10000);
  assert(retained_unstable.daily_quality.heat_uncertainty_mean_w == 0);
  assert(state.daily_diagnostics.completed_quality_rejections == 0);
  assert(state.batch_accumulator.active);
  assert(state.diagnostics.last_batch_status == LearningStatus::COLLECTING);
  assert(state.diagnostics.last_batch_rejection == LearningStatus::OK);
  assert(state.diagnostics.last_batch_source_status == SnapshotSourceStatus::OK);
  reset_passive_runtime(state);
  assert(state.diagnostics.last_batch_rejection == LearningStatus::OK);
}

void test_early_collection_exits_replace_the_previous_rejection() {
  for (int scenario = 0; scenario < 5; ++scenario) {
    PassiveRuntimeStorage state;
    initialize_passive_runtime(state, context(), config(), true);
    constexpr uint32_t epoch = 20000U * 86400U;
    tick_passive_runtime(state, tick(1000, epoch));
    state.diagnostics.last_batch_rejection = LearningStatus::ROOM_UNSTABLE;
    state.diagnostics.last_batch_source_status = SnapshotSourceStatus::BOILER_ACTIVE;
    auto input = tick(11000, epoch + 10U);
    auto expected = LearningStatus::INVALID_MEASUREMENT;
    switch (scenario) {
      case 0:
        input.context_valid = false;
        break;
      case 1:
        input.context = context(2);
        expected = LearningStatus::MIXED_CONTEXT;
        break;
      case 2:
        input.now_epoch_s = 0;
        expected = LearningStatus::TIME_DISCONTINUITY;
        break;
      case 3:
        input.opted_in = false;
        expected = LearningStatus::SEGMENT_INELIGIBLE;
        break;
      case 4:
        pause_passive_runtime(state, 11000, LearningStatus::MIXED_CONTEXT);
        expected = LearningStatus::MIXED_CONTEXT;
        break;
    }
    if (scenario < 4) tick_passive_runtime(state, input);
    assert(!state.batch_accumulator.active);
    assert(state.diagnostics.last_batch_rejection == expected);
    assert(state.diagnostics.last_batch_source_status == SnapshotSourceStatus::OK);
  }
}

void test_pause_revokes_ready_state_without_discarding_records() {
  PassiveRuntimeStorage state;
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  constexpr uint32_t now_epoch = 20000U * 86400U;
  state.records[0].start_epoch_s = now_epoch - 4U * 3600U;
  state.records[0].end_epoch_s = now_epoch;
  state.records[0].duration_s = 4U * 3600U;
  state.records[0].context_revision = 1;
  state.records[0].mean_room_c = 20.0f;
  state.records[0].mean_setpoint_c = 20.0f;
  state.records[0].mean_outside_c = 5.0f;
  state.records[0].mean_heat_w = 2200.0f;
  state.records[0].room_trend_k_per_h = 0.0f;
  state.records[0].room_range_k = 0.0f;
  state.records[0].setpoint_range_c = 0.0f;
  state.records[0].water_start_c = 30.0f;
  state.records[0].water_end_c = 30.0f;
  state.record_count = 1;
  state.batch_result.advice_ready = true;
  auto input = tick(1000, now_epoch);
  input.batch_snapshot_available = false;
  input.dynamic_snapshot_available = false;
  input.context_valid = false;
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::PAUSED);
  const auto summary = passive_runtime_summary(state, input.now_monotonic_ms);
  assert(state.record_count == 1);
  assert(!summary.batch_advice_ready);
  assert(!summary.cross_validated_advice_ready);
  assert(!summary.auto_apply_allowed);
}

void test_source_switch_keeps_real_history_and_starts_a_new_interval() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  constexpr uint32_t epoch = 20000U * 86400U;
  for (uint32_t minute = 0; minute <= 1440; ++minute)
    tick_passive_runtime(state, tick(1000ULL + minute * 60000ULL, epoch + minute * 60));
  assert(state.record_count == 1 && state.thermal_state.accepted_samples > 0);
  const auto samples = state.thermal_state.accepted_samples;
  const auto theta = state.thermal_state.theta_loss_scaled;
  constexpr uint8_t api_to_ot[] = {2, 3};
  for (uint32_t minute = 1441; minute <= 1471; ++minute) {
    auto input = tick(1000ULL + minute * 60000ULL, epoch + minute * 60);
    input.context = {api_to_ot, sizeof(api_to_ot), 2};
    input.batch_snapshot.context_revision = 2;
    input.batch_snapshot.room_c = 20.5f;  // Different sensor: do not learn this jump.
    input.dynamic_snapshot = input.batch_snapshot;
    tick_passive_runtime(state, input);
    assert(state.record_count == 1);
    assert(state.thermal_state.accepted_samples == samples);
    assert(state.thermal_state.theta_loss_scaled == theta);
  }
  auto input = tick(1000ULL + 1472ULL * 60000ULL, epoch + 1472U * 60);
  input.context = {api_to_ot, sizeof(api_to_ot), 2};
  input.batch_snapshot.context_revision = 2;
  input.batch_snapshot.room_c = 20.5f;
  input.dynamic_snapshot = input.batch_snapshot;
  tick_passive_runtime(state, input);
  assert(state.thermal_state.accepted_samples == samples + 1);
  assert(state.thermal_state.reset_count == 0);
  assert(state.record_count == 1 && state.records[0].context_revision == 2);
  const auto retained_samples = state.thermal_state.accepted_samples;
  input.now_monotonic_ms += (static_cast<uint64_t>(kMaxRecordAgeS) + 86400ULL) * 1000ULL;
  input.now_epoch_s += kMaxRecordAgeS + 86400U;
  input.context = {api_to_ot, sizeof(api_to_ot), 3};
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::CONTEXT_CHANGED);
  assert(state.record_count == 0);  // Source transition must prune before checkpointing too.
  input.now_monotonic_ms += 10000;
  input.now_epoch_s += 10;
  input.context_valid = false;
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::PAUSED);
  assert(state.record_count == 0);  // Expiry still runs while selected sources are unavailable.
  assert(state.thermal_state.accepted_samples == retained_samples);
}

void test_context_change_preserves_both_models_and_rejects_old_input() {
  PassiveRuntimeStorage state;
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  auto input = tick(1000, 20000U * 86400U);
  tick_passive_runtime(state, input);
  state.record_count = 1;
  state.records[0].end_epoch_s = input.now_epoch_s;
  state.thermal_state.accepted_samples = 10;
  input.now_monotonic_ms += 1000;
  ++input.now_epoch_s;
  input.context = context(2);
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::CONTEXT_CHANGED);
  assert(state.context_revision == 2 && state.record_count == 1 && state.thermal_state.accepted_samples == 10);
  assert(!state.batch_accumulator.active && !state.thermal_accumulator.active);
  assert(state.records[0].context_revision == 2 && state.thermal_state.context_revision == 2);
  input.context = context();
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::STALE_CONTEXT);
  assert(state.blocked);

  reset_passive_runtime(state);
  assert(!state.blocked && !state.opted_in && state.record_count == 0);
  initialize_passive_runtime(state, context(2), config(), true);
  input = tick(6000, 20000U * 86400U + 6U);
  input.context = context(2);
  input.batch_snapshot.context_revision = 2;
  input.dynamic_snapshot = input.batch_snapshot;
  tick_passive_runtime(state, input);
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::TIME_DISCONTINUITY);
}

void test_direct_pause_breaks_continuity_and_revokes_advice() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  tick_passive_runtime(state, tick(1000, 20000U * 86400U));
  assert(state.batch_accumulator.active && state.thermal_accumulator.active);
  state.batch_result.advice_ready = true;
  pause_passive_runtime(state, 2000);
  assert(!state.batch_accumulator.active && !state.thermal_accumulator.active);
  const auto paused = passive_runtime_summary(state, 2000);
  assert(!paused.batch_advice_ready && !paused.thermal_model_ready && !paused.auto_apply_allowed);
  tick_passive_runtime(state, tick(3000, 20000U * 86400U + 2U));
  assert(state.batch_accumulator.integrated_duration_s == 0);
}

void test_backward_utc_stays_blocked_after_pause_without_erasing_models() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  constexpr uint32_t start_epoch = 20000U * 86400U;
  for (uint32_t minute = 0; minute <= 1440; ++minute)
    tick_passive_runtime(state, tick(1000ULL + minute * 60000ULL, start_epoch + minute * 60U));
  assert(state.record_count == 1 && state.thermal_state.accepted_samples > 0);
  const auto record = state.records[0];
  const auto thermal = state.thermal_state;
  constexpr uint64_t later_ms = 1000ULL + kSegmentDurationMs + 10000ULL;
  constexpr uint32_t later_epoch = start_epoch + 24U * 3600U + 10U;
  tick_passive_runtime(state, tick(later_ms, later_epoch));
  assert(tick_passive_runtime(state, tick(later_ms + 10000ULL, later_epoch - 1U)) ==
         PassiveRuntimeStatus::TIME_DISCONTINUITY);
  assert(passive_runtime_summary(state, later_ms + 10000ULL).blocked);
  pause_passive_runtime(state, later_ms + 11000ULL);
  assert(passive_runtime_summary(state, later_ms + 11000ULL).blocked);
  assert(tick_passive_runtime(state, tick(later_ms + 20000ULL, later_epoch + 20U)) == PassiveRuntimeStatus::BLOCKED);
  const auto summary = passive_runtime_summary(state, later_ms + 20000ULL);
  assert(summary.blocked && !summary.batch_advice_ready && !summary.thermal_model_ready && !summary.auto_apply_allowed);
  assert(state.record_count == 1 && memcmp(&state.records[0], &record, sizeof(record)) == 0);
  assert(state.thermal_state.accepted_samples == thermal.accepted_samples);
  assert(state.thermal_state.theta_loss_scaled == thermal.theta_loss_scaled);
  assert(state.thermal_state.theta_heat_scaled == thermal.theta_heat_scaled);
}

void test_evaluation_refresh_keeps_physical_evidence() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  tick_passive_runtime(state, tick(1000, 20000U * 86400U));
  state.records[0] = {};
  state.records[0].context_revision = 1;
  state.record_count = 1;
  state.thermal_state.accepted_samples = 12;
  state.fit_running = true;
  state.fit_pending = false;
  state.fit_inputs_bound = true;
  state.batch_result.advice_ready = true;

  auto refreshed_config = config();
  refreshed_config.thermal_model.max_residual_rms_k_per_h = 0.75f;
  refresh_passive_evaluation(state, refreshed_config);

  assert(state.record_count == 1);
  assert(state.thermal_state.accepted_samples == 12);
  assert(state.config.thermal_model.max_residual_rms_k_per_h == 0.75f);
  assert(state.batch_accumulator.active && state.thermal_accumulator.active);
  assert(!state.fit_running && state.fit_pending && !state.fit_inputs_bound);
  assert(!state.batch_result.advice_ready);
}

void test_invalid_evaluation_refresh_stays_paused_until_corrected() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  auto invalid_config = config();
  invalid_config.thermal_model.initial_heat_loss_w_per_k = NAN;
  refresh_passive_evaluation(state, invalid_config);
  assert(state.status == PassiveRuntimeStatus::INVALID_CONFIGURATION);
  assert(tick_passive_runtime(state, tick(1000, 20000U * 86400U)) == PassiveRuntimeStatus::INVALID_CONFIGURATION);

  refresh_passive_evaluation(state, config());
  assert(tick_passive_runtime(state, tick(2000, 20000U * 86400U + 1U)) == PassiveRuntimeStatus::COLLECTING);
}

void test_active_line_change_revokes_bound_fit_result() {
  PassiveRuntimeStorage state;
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  state.fit_inputs_bound = true;
  state.fit_active_line = {150.0f, 15.0f};
  state.batch_result.status = LearningStatus::ADVICE_READY;
  state.batch_result.candidate_available = true;
  state.batch_result.advice_ready = true;
  auto input = tick(1000, 20000U * 86400U);
  input.active_line.heat_loss_w_per_k = 160.0f;
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::COLLECTING);
  assert(!state.fit_inputs_bound);
  assert(!state.batch_result.advice_ready);
}

void test_missing_utc_pauses_without_blocking_owner() {
  PassiveRuntimeStorage state;
  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  auto input = tick(1000, 0);
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::PAUSED);
  input = tick(2000, 20000U * 86400U);
  assert(tick_passive_runtime(state, input) == PassiveRuntimeStatus::COLLECTING);
}

void test_summary_never_exposes_readiness_without_live_valid_context() {
  PassiveRuntimeStorage state;
  state.batch_result.advice_ready = true;
  state.thermal_state.recent_data_valid = true;
  auto summary = passive_runtime_summary(state, 1000);
  assert(summary.status == PassiveRuntimeStatus::INVALID_CONFIGURATION);
  assert(!summary.batch_advice_ready && !summary.thermal_model_ready && !summary.cross_validated_advice_ready);

  assert(initialize_passive_runtime(state, context(), config(), true) == PassiveRuntimeStatus::COLLECTING);
  state.batch_result.advice_ready = true;
  state.current_observation_valid = false;
  summary = passive_runtime_summary(state, 1000);
  assert(!summary.batch_advice_ready && !summary.thermal_model_ready && !summary.cross_validated_advice_ready);
}

void test_forecast_can_use_ready_model_during_daily_stop_hold() {
  PassiveRuntimeSummary summary;
  summary.initialized = summary.opted_in = summary.thermal.ready = true;
  auto input = tick(1000, 20000U * 86400U);
  input.may_bridge_daily_gap = true;
  input.batch_source_status = SnapshotSourceStatus::INCONSISTENT_ACTIVITY;
  assert(!summary.batch_advice_ready && forecast_model_ready(summary, input));

  input.batch_source_status = SnapshotSourceStatus::SOURCE_STALE;
  assert(!forecast_model_ready(summary, input));
  input.batch_source_status = SnapshotSourceStatus::INCONSISTENT_ACTIVITY;
  input.may_bridge_daily_gap = false;
  assert(!forecast_model_ready(summary, input));
  input.may_bridge_daily_gap = true;
  input.active_line_valid = false;
  assert(!forecast_model_ready(summary, input));
  input.active_line_valid = true;
  summary.thermal.ready = false;
  assert(!forecast_model_ready(summary, input));
  summary.thermal.ready = true;
  summary.opted_in = false;
  assert(!forecast_model_ready(summary, input));
  summary.opted_in = true;
  summary.blocked = true;
  assert(!forecast_model_ready(summary, input));
}

void test_manual_line_outside_thermal_bounds_does_not_block_initialization() {
  PassiveRuntimeConfig config;
  // All three values are valid user-facing settings; H=3000 is above RLS bounds.
  const auto active = oq_power_house::house_line_from_legacy(5.0f, 10.0f, 15000.0f);
  assert(oq_power_house::valid_house_line(active));
  config.thermal_model.initial_heat_loss_w_per_k =
      thermal_initial_heat_loss_prior(active.heat_loss_w_per_k, config.thermal_model);
  assert(config.thermal_model.initial_heat_loss_w_per_k == config.thermal_model.max_heat_loss_w_per_k);
  PassiveRuntimeStorage state;
  const uint8_t bytes[]{1};
  assert(initialize_passive_runtime(state, {bytes, sizeof(bytes), 1}, config, true) ==
         PassiveRuntimeStatus::COLLECTING);
  assert(state.initialized && active.heat_loss_w_per_k == 3000.0f);
  assert(thermal_initial_heat_loss_prior(1.0, config.thermal_model) == config.thermal_model.min_heat_loss_w_per_k);
  assert(thermal_initial_heat_loss_prior(NAN, config.thermal_model) == config.thermal_model.initial_heat_loss_w_per_k);
  assert(!passive_runtime_summary(state, 1000).auto_apply_allowed);
}

void test_dynamic_pause_does_not_interrupt_daily_energy() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  constexpr uint32_t epoch = 24000U * 86400U;
  for (uint32_t minute = 0; minute <= 1440; ++minute) {
    auto input = tick(1000ULL + minute * 60000ULL, epoch + minute * 60U);
    input.batch_snapshot.setpoint_c = minute < 720U ? 20.0f : 18.0f;
    if (minute >= 600U && minute < 610U) {
      input.batch_snapshot.heat_to_water_w = -500.0f;
      input.dynamic_snapshot_available = false;
    }
    tick_passive_runtime(state, input);
    assert(state.current_observation_valid);
    if (minute < 1440U) assert(state.record_count == 0);
  }
  assert(state.record_count == 1 && is_daily_record(state.records[0]));
  assert(state.records[0].mean_heat_w < 2200.0f);
  assert(state.thermal_state.accepted_samples > 0);
  assert(!passive_runtime_summary(state, state.last_monotonic_ms).auto_apply_allowed);
}

void test_explicit_daily_gap_does_not_bridge_thermal_windows() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  constexpr uint32_t epoch = 24000U * 86400U;
  for (uint32_t minute = 0; minute <= 1440; ++minute) {
    auto input = tick(1000ULL + minute * 60000ULL, epoch + minute * 60U);
    if (minute == 720U) {
      input.batch_snapshot.invalid_reasons = INVALID_SOURCE_STALE;
      input.dynamic_snapshot = input.batch_snapshot;
      input.may_bridge_daily_gap = true;
    }
    tick_passive_runtime(state, input);
    if (minute == 720U) {
      assert(!state.current_observation_valid);
      assert(state.batch_accumulator.active && state.batch_accumulator.source_gap_pending);
      assert(!state.thermal_accumulator.active);
      assert(state.diagnostics.last_batch_rejection == LearningStatus::OK);
    }
  }
  assert(state.record_count == 1 && state.records[0].start_epoch_s == epoch);
  assert(state.records[0].mean_heat_w == 2200.0f);
  assert(state.diagnostics.accepted_batch_records == 1);
  assert(state.thermal_state.accepted_samples > 0);
  assert(!passive_runtime_summary(state, state.last_monotonic_ms).auto_apply_allowed);
  auto gap = tick(1000ULL + 1441U * 60000ULL, epoch + 1441U * 60U);
  gap.batch_snapshot.invalid_reasons = INVALID_ESSENTIAL_SOURCE;
  gap.may_bridge_daily_gap = true;
  tick_passive_runtime(state, gap);
  assert(state.batch_accumulator.source_gap_pending);
  pause_passive_runtime(state, gap.now_monotonic_ms + 1000U, LearningStatus::SEGMENT_INELIGIBLE);
  assert(!state.batch_accumulator.active && !state.batch_accumulator.source_gap_pending);
  assert(state.batch_accumulator.missing_energy_uncertainty_ws == 0.0);
  assert(state.record_count == 1);
}

void test_duo_defrost_windows_feed_the_thermal_model() {
  constexpr uint32_t epoch = 20000U * 86400U;
  constexpr uint32_t spacing_s = 55U * 60U / 2U;
  PassiveRuntimeStorage standard;
  PassiveRuntimeStorage adaptive;
  initialize_passive_runtime(standard, context(), config(), true);
  initialize_passive_runtime(adaptive, context(), config(), true);
  uint32_t accepted = 0;
  for (uint32_t second = 0; second <= 6U * 3600U; second += 10) {
    const uint32_t phase = second % spacing_s;
    auto input = tick(1000ULL + second * 1000ULL, epoch + second);
    // Eight minutes of defrost and a minute of settling.
    if (phase < 540U)
      input.dynamic_snapshot.invalid_reasons = phase < 510U ? INVALID_COOLING : INVALID_DEFROST_OR_OIL_RETURN;
    tick_passive_runtime(standard, input);
    input.defrost_active = phase < 480U;
    tick_passive_runtime(adaptive, input);
    assert((adaptive.thermal_defrost_epoch_s != 0) == (phase < 1440U));
    if (phase == 540U) {
      assert(adaptive.thermal_accumulator.active);
      assert(thermal_collection_config(adaptive).target_duration_ms == 900000U);
      assert(adaptive.thermal_accumulator.first.epoch_s == epoch + second);
    }
    if (phase == 1440U) {
      ++accepted;
      assert(adaptive.thermal_state.last_interval_end_monotonic_ms == input.now_monotonic_ms);
      assert(adaptive.thermal_accumulator.first.monotonic_ms == input.now_monotonic_ms);
      assert(adaptive.thermal_accumulator.config.target_duration_ms == 900000U);
      assert(adaptive.defrost_recovery_windows_remaining == 1U);
    }
    assert(standard.thermal_state.accepted_samples == 0);
    assert(adaptive.thermal_state.accepted_samples == accepted);
  }
  assert(accepted == 13);
  assert(adaptive.batch_accumulator.integrated_duration_s == standard.batch_accumulator.integrated_duration_s);
}

void test_two_recovery_intervals_are_short_and_share_endpoints() {
  constexpr uint32_t epoch = 20000U * 86400U;
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  auto defrost = tick(1000, epoch);
  defrost.defrost_active = true;
  tick_passive_runtime(state, defrost);
  assert(!state.thermal_accumulator.active);
  assert(state.thermal_defrost_epoch_s == epoch);
  uint32_t accepted = 0;
  for (uint32_t second = 10; second <= 3610; second += 10) {
    const auto input = tick(1000ULL + second * 1000ULL, epoch + second);
    tick_passive_runtime(state, input);
    if (second == 910U || second == 1810U || second == 3610U) {
      ++accepted;
      assert(state.thermal_accumulator.first.monotonic_ms == input.now_monotonic_ms);
    }
    assert(state.thermal_state.accepted_samples == accepted);
    assert(thermal_collection_config(state).target_duration_ms == (second < 1810U ? 900000U : 1800000U));
  }
  assert(accepted == 3);
  assert(state.thermal_state.recent_data_valid);
  auto interruption = tick(3621000, epoch + 3620);
  interruption.dynamic_snapshot.invalid_reasons = INVALID_DEFROST_OR_OIL_RETURN;
  tick_passive_runtime(state, interruption);  // Oil return cannot grant a short interval.
  assert(thermal_collection_config(state).target_duration_ms == 1800000U);
  assert(state.thermal_defrost_epoch_s == 0);
  auto second_defrost = tick(3631000, epoch + 3630);
  second_defrost.defrost_active = true;
  tick_passive_runtime(state, second_defrost);
  assert(thermal_collection_config(state).target_duration_ms == 900000U);
  auto resumed = tick(3641000, epoch + 3640);
  tick_passive_runtime(state, resumed);
  assert(state.thermal_accumulator.active && state.thermal_defrost_epoch_s == epoch + 3630);
  auto stale = tick(3651000, epoch + 3650);
  stale.dynamic_snapshot.invalid_reasons = INVALID_SOURCE_STALE;
  tick_passive_runtime(state, stale);
  assert(!state.thermal_accumulator.active && state.thermal_defrost_epoch_s == 0);
  auto fresh = tick(3661000, epoch + 3660);
  tick_passive_runtime(state, fresh);
  assert(state.thermal_accumulator.active && state.thermal_defrost_epoch_s == 0);
  assert(thermal_collection_config(state).target_duration_ms == 900000U);
  auto next_defrost = tick(3671000, epoch + 3670);
  next_defrost.defrost_active = true;
  tick_passive_runtime(state, next_defrost);
  assert(state.thermal_defrost_epoch_s == epoch + 3670);
  pause_passive_runtime(state, 3681000);
  assert(thermal_collection_config(state).target_duration_ms == 1800000U);
  assert(state.thermal_defrost_epoch_s == 0);
}

void test_defrost_cause_expires_if_no_new_window_starts() {
  PassiveRuntimeStorage state;
  initialize_passive_runtime(state, context(), config(), true);
  constexpr uint32_t epoch = 20000U * 86400U;
  auto defrost = tick(1000, epoch);
  defrost.defrost_active = true;
  tick_passive_runtime(state, defrost);
  for (uint32_t second = 10; second <= kThermalDefrostSettlingSeconds; second += 10) {
    auto input = tick(1000ULL + second * 1000ULL, epoch + second);
    input.dynamic_snapshot.invalid_reasons = INVALID_COOLING;
    tick_passive_runtime(state, input);
    assert(!state.thermal_accumulator.active && state.thermal_defrost_epoch_s == epoch);
  }
  constexpr uint32_t next_sample_s = kThermalDefrostSettlingSeconds + 10U;
  tick_passive_runtime(state, tick(1000ULL + next_sample_s * 1000ULL, epoch + next_sample_s));
  assert(state.thermal_accumulator.active && state.thermal_defrost_epoch_s == 0);
}

}  // namespace

int main() {
  test_explicit_daily_gap_does_not_bridge_thermal_windows();
  test_dynamic_pause_does_not_interrupt_daily_energy();
  test_manual_line_outside_thermal_bounds_does_not_block_initialization();
  test_validation_waits_for_live_observation();
  test_collects_fixed_records_and_fit_is_resumable();
  test_last_batch_rejection_survives_collection_and_clears_on_success_or_reset();
  test_early_collection_exits_replace_the_previous_rejection();
  test_pause_revokes_ready_state_without_discarding_records();
  test_source_switch_keeps_real_history_and_starts_a_new_interval();
  test_context_change_preserves_both_models_and_rejects_old_input();
  test_direct_pause_breaks_continuity_and_revokes_advice();
  test_backward_utc_stays_blocked_after_pause_without_erasing_models();
  test_evaluation_refresh_keeps_physical_evidence();
  test_invalid_evaluation_refresh_stays_paused_until_corrected();
  test_active_line_change_revokes_bound_fit_result();
  test_missing_utc_pauses_without_blocking_owner();
  test_summary_never_exposes_readiness_without_live_valid_context();
  test_forecast_can_use_ready_model_during_daily_stop_hold();
  test_duo_defrost_windows_feed_the_thermal_model();
  test_two_recovery_intervals_are_short_and_share_endpoints();
  test_defrost_cause_expires_if_no_new_window_starts();
}
