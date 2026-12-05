#include <cassert>

#include "includes/control/oq_heat_source_cost_tariff_adapter.h"

using namespace oq_heat_source_cost;
namespace tariffs = oq_electricity_tariffs;

struct Replay {
  AutomaticSelection selector;
  Timing timing{60000, 60000, 90000, 60000, 20000};
  Sample sample{0, true, {{2, 0.15f}, {1, 1.30f}}, Preference::BOILER, true, false, BoilerFeedback::NONE};

  bool tick(uint64_t seconds = 5) {
    sample.now_ms += seconds * 1000;
    return selector.update(sample, timing);
  }

  void request_boiler() {
    for (int i = 0; i < 12; ++i) assert(!tick());
    assert(tick());
    assert(selector.phase() == Phase::WAITING_FOR_STOP);
  }

  void accept_stop() {
    sample.heat_pump_heating = false;
    sample.boiler_only_active = true;
    assert(tick());
    assert(selector.phase() == Phase::WAITING_FOR_HEAT);
  }

  void establish_boiler(BoilerFeedback feedback = BoilerFeedback::CV_FLAME) {
    sample.boiler_feedback = feedback;
    assert(tick());
    assert(selector.phase() == Phase::BOILER);
  }
};

static void test_price_and_residence() {
  Replay run;
  run.request_boiler();
  // A stale boiler indication cannot establish heat without the guarded stop.
  run.sample.boiler_feedback = BoilerFeedback::CV_FLAME;
  assert(run.tick());
  assert(run.selector.phase() == Phase::WAITING_FOR_STOP);
  run.sample.boiler_feedback = BoilerFeedback::NONE;
  run.accept_stop();
  for (int i = 0; i < 7; ++i) assert(run.tick());
  assert(run.selector.phase() == Phase::WAITING_FOR_HEAT);

  run.establish_boiler();
  run.sample.preference = Preference::HEAT_PUMP;
  for (int i = 0; i < 12; ++i) assert(run.tick());
  assert(!run.tick());
  assert(run.selector.phase() == Phase::NORMAL);

  // No second takeover until normal heating has physically resumed and
  // remained preferred for the configured interval.
  run.sample.preference = Preference::BOILER;
  for (int i = 0; i < 15; ++i) assert(!run.tick());
  run.sample.boiler_only_active = false;
  run.sample.heat_pump_heating = true;
  run.request_boiler();
}

static void test_late_price_reversal_waits_for_confirmed_heat_then_residence() {
  Replay run;
  run.timing.residence_ms = 90000;
  run.request_boiler();
  run.accept_stop();
  for (int i = 0; i < 10; ++i) {
    run.sample.boiler_feedback = opentherm_feedback(true, i % 2 == 0, i % 2 == 0 ? 0x030e : 0x030a);
    assert(run.tick());  // DHW or stale CH with flame.
    assert(run.selector.phase() == Phase::WAITING_FOR_HEAT);
  }
  run.establish_boiler(opentherm_feedback(true, true, 0x030a));
  const auto established_at = run.sample.now_ms;
  run.sample.preference = Preference::HEAT_PUMP;
  while (run.sample.now_ms < established_at + 85000) assert(run.tick());
  assert(!run.tick());
}

static void test_flame_and_new_quarter_in_same_cycle() {
  constexpr auto boundary = tariffs::kStart2027;
  constexpr float extras = 0.12f;
  const PurchasePrices previous{electricity_price(tariffs::resolve_dynamic(0.66f, boundary - 1, extras), extras),
                                fixed_gas_price(1.30f)};
  const PurchasePrices next{electricity_price(tariffs::resolve_dynamic(0.10f, boundary, extras), extras), previous.gas};
  constexpr float cop = 4.85f;
  assert(previous.usable_for_control(boundary - 1) && next.usable_for_control(boundary));
  assert(previous.contract() == next.contract());
  assert(preference(previous.electricity.range, previous.gas.range, cop) == Preference::BOILER);
  const auto reversal = preference(next.electricity.range, next.gas.range, cop);
  assert(reversal == Preference::HEAT_PUMP);
  const auto flame = opentherm_feedback(true, true, 0x030a);

  for (const bool stop_already_observed : {true, false}) {
    Replay run;
    run.timing.residence_ms = 120000;
    run.sample.contract = previous.contract();
    run.request_boiler();
    if (stop_already_observed) run.accept_stop();
    run.sample.heat_pump_heating = false;
    run.sample.boiler_only_active = true;
    run.sample.contract = next.contract();
    run.sample.preference = reversal;
    run.establish_boiler(flame);

    const auto accepted_at = run.sample.now_ms;
    while (run.sample.now_ms < accepted_at + 115000) assert(run.tick());
    assert(!run.tick() && run.sample.now_ms == accepted_at + run.timing.residence_ms);
  }

  for (const auto preference_without_advantage : {reversal, Preference::EQUAL}) {
    Replay run;
    run.sample.contract = previous.contract();
    run.request_boiler();
    run.accept_stop();
    run.sample.preference = preference_without_advantage;
    run.sample.boiler_feedback = opentherm_feedback(true, false, 0x030a);
    assert(!run.tick() && run.selector.phase() == Phase::NORMAL);
  }

  Replay stop_not_confirmed;
  stop_not_confirmed.request_boiler();
  stop_not_confirmed.sample.preference = reversal;
  stop_not_confirmed.sample.boiler_feedback = flame;
  assert(!stop_not_confirmed.tick());

  Replay missing_quarter;
  missing_quarter.sample.contract = previous.contract();
  missing_quarter.request_boiler();
  missing_quarter.accept_stop();
  missing_quarter.sample.eligible = previous.usable_for_control(boundary);
  missing_quarter.sample.boiler_feedback = flame;
  assert(!missing_quarter.tick());
}

static void test_flame_does_not_take_priority_over_handover_guards() {
  const auto pending_ignition = []() {
    Replay run;
    run.request_boiler();
    run.accept_stop();
    run.sample.preference = Preference::HEAT_PUMP;
    run.sample.boiler_feedback = BoilerFeedback::CV_FLAME;
    return run;
  };

  auto lost_eligibility = pending_ignition();
  lost_eligibility.sample.eligible = false;
  assert(!lost_eligibility.tick());

  auto changed_policy = pending_ignition();
  changed_policy.sample.contract.electricity.setting = 0.20f;
  assert(!changed_policy.tick());

  auto no_longer_owns_boiler = pending_ignition();
  no_longer_owns_boiler.sample.boiler_only_active = false;
  assert(!no_longer_owns_boiler.tick());

  auto ignition_timed_out = pending_ignition();
  ignition_timed_out.timing.start_timeout_ms = 5000;
  assert(!ignition_timed_out.tick());

  auto late_sample = pending_ignition();
  assert(!late_sample.tick(kMaximumSampleGapMs / 1000 + 1));

  Replay stop_timed_out;
  stop_timed_out.request_boiler();
  stop_timed_out.timing.stop_timeout_ms = 5000;
  stop_timed_out.sample.boiler_only_active = true;
  stop_timed_out.sample.boiler_feedback = BoilerFeedback::CV_FLAME;
  assert(!stop_timed_out.tick());
}

static void test_fresh_comparison_during_boiler_preflow() {
  constexpr bool auto_request = true;
  assert(comparison_mode_allowed(2, false, false, false));
  assert(comparison_mode_allowed(3, false, false, false));
  assert(!comparison_mode_allowed(1, false, false, false));
  assert(!comparison_mode_allowed(1, true, false, true));
  assert(!comparison_mode_allowed(4, true, false, false));
  assert(!comparison_mode_allowed(4, true, true, true));
  assert(!comparison_mode_allowed(98, true, false, false));

  for (const bool fresh_model_inputs : {true, false}) {
    Replay run;
    run.timing = {60000, 120000, 660000, 120000, 360000};
    run.request_boiler();
    const auto handover_start = run.sample.now_ms;
    const auto update_model = [&](int mode, bool inputs_valid) {
      const auto elapsed = run.sample.now_ms - handover_start;
      if (elapsed % 60000 != 0) return;
      const bool can_compare = comparison_mode_allowed(mode, auto_request, run.sample.boiler_only_active, false);
      const float cop = can_compare && inputs_valid ? feasible_cop(2300, 2300, 500) : NAN;
      run.sample.preference = preference({1.15f, 1.15f}, {1.30f, 1.30f}, cop);
    };

    while (run.sample.now_ms - handover_start < 350000) {
      // The compressor can run out its minimum time before it reports a stop.
      // Once stopped, its minimum-off time can temporarily prevent a new estimate.
      update_model(1, fresh_model_inputs && run.sample.now_ms - handover_start <= 300000);
      assert(run.tick());
    }
    run.accept_stop();
    assert(run.tick() == fresh_model_inputs);
    if (fresh_model_inputs)
      run.establish_boiler();
    else
      assert(run.selector.phase() == Phase::NORMAL);
  }
}

static void test_input_and_safety_loss() {
  for (const bool input_is_cop : {false, true}) {
    Replay run;
    run.request_boiler();
    run.accept_stop();
    run.establish_boiler();
    if (input_is_cop) {
      run.sample.preference = Preference::NO_DATA;
      for (int i = 0; i < 3; ++i) assert(run.tick());
    } else {
      run.sample.eligible = false;
    }
    assert(!run.tick());
  }

  Replay run;
  // A manual override, disabled switch or unverified tariff immediately
  // cancels the autonomous preference and breaks price confirmation.
  for (int i = 0; i < 12; ++i) assert(!run.tick());
  run.sample.eligible = false;
  assert(!run.tick());
  run.sample.eligible = true;
  run.request_boiler();
  assert(!run.tick(16));
  assert(run.selector.phase() == Phase::NORMAL);
}

static void test_handover_timeout_and_price_revision() {
  Replay missing_stop;
  missing_stop.request_boiler();
  for (int i = 0; i < 17; ++i) assert(missing_stop.tick());
  assert(!missing_stop.tick());

  Replay missing_ignition;
  missing_ignition.request_boiler();
  missing_ignition.accept_stop();
  for (int i = 0; i < 11; ++i) assert(missing_ignition.tick());
  assert(!missing_ignition.tick());

  Replay changing_price;
  changing_price.request_boiler();
  changing_price.sample.preference = Preference::NO_DATA;
  assert(changing_price.tick());  // Bounded COP gap during the compressor stop.
  changing_price.sample.preference = Preference::EQUAL;
  assert(!changing_price.tick());

  Replay missing_model;
  missing_model.request_boiler();
  missing_model.sample.preference = Preference::NO_DATA;
  missing_model.accept_stop();
  assert(missing_model.tick());
  assert(missing_model.tick());
  missing_model.sample.boiler_feedback = BoilerFeedback::CV_FLAME;
  assert(!missing_model.tick());  // Late flame cannot restart the COP deadline.

  Replay new_contract;
  for (int i = 0; i < 12; ++i) assert(!new_contract.tick());
  new_contract.sample.contract.electricity.setting = 0.19f;
  new_contract.request_boiler();
  new_contract.accept_stop();
  new_contract.establish_boiler();
  new_contract.sample.preference = Preference::HEAT_PUMP;
  for (int i = 0; i < 10; ++i) assert(new_contract.tick());
  new_contract.sample.contract.gas.setting = 1.40f;
  for (int i = 0; i < 12; ++i) assert(new_contract.tick());
  assert(!new_contract.tick());
}

static void test_estimated_tariff_price_replay() {
  constexpr auto replay_epoch = tariffs::kStart2027;
  Replay run;
  const auto set_price = [&](float market_price) {
    const PurchasePrices quotes{electricity_price(tariffs::resolve_dynamic(market_price, replay_epoch, 0), 0.0f),
                                fixed_gas_price(1.30f)};
    run.sample.eligible = quotes.usable_for_control(replay_epoch);
    run.sample.contract = quotes.contract();
    run.sample.preference = preference(quotes.electricity.range, quotes.gas.range, 3.0f);
  };
  set_price(0.305f);
  for (int i = 0; i < 15; ++i) assert(!run.tick());

  set_price(0.46f);
  run.request_boiler();
  run.accept_stop();
  run.establish_boiler();

  set_price(0.214f);
  for (int i = 0; i < 18; ++i) assert(run.tick());
  set_price(-0.15f);
  for (int i = 0; i < 12; ++i) assert(run.tick());
  assert(!run.tick());
}

static void test_tariff_validity_boundaries() {
  constexpr auto new_year = tariffs::kStart2027;
  const auto last_quote = electricity_price(tariffs::resolve_dynamic(0.46f, new_year - 1, 0), 0);
  const auto new_quote = electricity_price(tariffs::resolve_dynamic(0.46f, new_year, 0), 0);
  const auto gas = fixed_gas_price(1.30f);
  PurchasePrices quotes{last_quote, gas};
  assert(!quotes.usable_for_control(0));  // Clock unavailable.
  assert(!quotes.usable_for_control(last_quote.from - 1));
  assert(quotes.usable_for_control(last_quote.from));
  assert(!quotes.usable_for_control(new_year));
  assert(!electricity_price(tariffs::resolve_dynamic(NAN, new_year, 0), 0).available_at(new_year));
  assert(!electricity_price(tariffs::resolve_dynamic(0.46f, tariffs::kStart2028, 0), 0)
              .available_at(tariffs::kStart2028));  // Missing tax input for the estimate.
  const auto own_quote = electricity_price(tariffs::resolve_dynamic(0.46f, tariffs::kStart2028, 0.15f), 0.15f);
  assert(own_quote.available_at(tariffs::kStart2028) && !own_quote.estimated);
  assert(own_quote.range.low_eur_kwh == own_quote.range.high_eur_kwh);
  assert(electricity_price(tariffs::resolve_fixed(0.28f), 0.28f).available_at(0));

  Replay run;
  run.sample.contract = quotes.contract();
  run.sample.preference = preference(quotes.electricity.range, quotes.gas.range, 3.0f);
  run.request_boiler();
  run.accept_stop();
  run.establish_boiler();

  quotes.electricity = new_quote;
  run.sample.eligible = quotes.usable_for_control(new_year);
  run.sample.contract = quotes.contract();
  assert(preference(quotes.electricity.range, quotes.gas.range, 3.0f) == Preference::BOILER);
  assert(run.tick());  // A fresh quarter preserves an otherwise valid decision over New Year.
  run.sample.eligible = quotes.usable_for_control(new_quote.until);
  assert(!run.tick());

  quotes.electricity.range = {};
  assert(quotes.electricity.available_at(new_year) && !quotes.usable_for_control(new_year));
  Replay no_band;
  no_band.sample.eligible = quotes.usable_for_control(new_year);
  for (int i = 0; i < 15; ++i) assert(!no_band.tick());
}

static void test_independent_price_sources_and_latched_request() {
  constexpr uint32_t first = tariffs::kStart2028;
  PurchasePrices prices{{{42, 0}, 0.61f, {0.59f, 0.63f}, PriceValidity::SOURCE_INTERVAL, first, first + 900, true},
                        {{17, 0}, 1.30f, {1.30f, 1.30f}, PriceValidity::SOURCE_INTERVAL, first, first + 300}};
  assert(!prices.usable_for_control(first - 1));
  assert(prices.usable_for_control(first));
  assert(preference(prices.electricity.range, prices.gas.range, 3.0f) == Preference::BOILER);
  assert(prices.usable_for_control(first + 299));
  assert(!prices.usable_for_control(first + 300));
  // Validated all-in quotes are passed through as supplied, regardless of the tax table.
  assert(prices.electricity.point == 0.61f && prices.gas.point == 1.30f);
  auto invalid = prices;
  invalid.electricity.from = 0;
  assert(!invalid.usable_for_control(first));
  invalid = prices;
  invalid.electricity.until = first;
  assert(!invalid.usable_for_control(first));
  invalid = prices;
  invalid.gas.point = 1.35f;
  assert(!invalid.usable_for_control(first));

  for (const bool gas_expires_first : {false, true}) {
    auto offer = prices;
    if (!gas_expires_first) offer.electricity.until = first + 275;
    Replay run;
    run.sample.contract = offer.contract();
    run.request_boiler();
    const auto eligible = [&](uint32_t epoch) { return offer.usable_for_control(epoch); };
    const auto expires = std::min(offer.electricity.until, offer.gas.until);
    assert(run.selector.requested(run.sample.now_ms + 1000, eligible(expires - 1), run.sample.contract,
                                  run.timing.residence_ms));
    assert(!run.selector.requested(run.sample.now_ms + 2000, eligible(expires), run.sample.contract,
                                   run.timing.residence_ms));
    assert(run.selector.phase() == Phase::NORMAL);
    for (int i = 0; i < 12; ++i) assert(!run.tick());  // A previously latched request cannot retry.
  }

  Replay run;
  run.sample.contract = prices.contract();
  run.request_boiler();
  auto replacement = run.sample.contract;
  ++replacement.gas.source;
  assert(!run.selector.requested(run.sample.now_ms + 1000, true, replacement, run.timing.residence_ms));

  Replay stalled;
  stalled.request_boiler();
  assert(!stalled.selector.requested(stalled.sample.now_ms + kMaximumSampleGapMs + 1, true, stalled.sample.contract,
                                     stalled.timing.residence_ms));
}

static void test_selected_external_prices() {
  namespace external = oq_external_tariffs;
  using external::Source;
  constexpr uint32_t first = 1764583200;
  external::Channel power;
  external::Channel gas;
  power.select(Source::API, first);
  gas.select(Source::HA, first);
  assert(power.ingest(Source::API, {0.70, first, first + 120}, first, 0) == external::Ingest::ACCEPTED);
  assert(gas.ingest(Source::HA, {1.20, first, first + 60}, first, 0) == external::Ingest::ACCEPTED);

  const auto electricity = external_price<ElectricityPriceRange>(power.current(first, 0), Source::API);
  const auto gas_quote = gas.current(first, 0);
  const PurchasePrices mixed{electricity, fixed_gas_price(1.30f)};
  assert(mixed.usable_for_control(first));
  assert(preference(mixed.electricity.range, mixed.gas.range, 3.0f) == Preference::BOILER);

  const PurchasePrices both{electricity, external_price<GasPriceRange>(gas_quote, Source::HA)};
  assert(both.usable_for_control(first + 59));
  assert(!both.usable_for_control(first + 60));
  assert(!external_price<GasPriceRange>(gas_quote, Source::API).available_at(first));
  assert(!external_price<GasPriceRange>(gas_quote, Source::NONE).available_at(first));
  assert(!external_price<GasPriceRange>(gas.current(first + 59, 60000), Source::HA).available_at(first + 59));

  assert(gas.ingest(Source::HA, {0.0, first + 60, first + 150}, first + 60, 60000) == external::Ingest::ACCEPTED);
  const auto zero_gas = external_price<GasPriceRange>(gas.current(first + 60, 60000), Source::HA);
  assert(zero_gas.available_at(first + 60));
  const PurchasePrices zero_gas_rates{electricity, zero_gas};
  assert(!zero_gas_rates.usable_for_control(first + 60));

  assert(power.ingest(Source::API, {-0.03, first + 60, first + 150}, first + 60, 60000) == external::Ingest::ACCEPTED);
  const auto renewed = external_price<ElectricityPriceRange>(power.current(first + 60, 60000), Source::API);
  assert(renewed.identity == electricity.identity);
  assert(preference(renewed.range, mixed.gas.range, 3.0f) == Preference::HEAT_PUMP);
  assert(renewed.identity.source != static_cast<uint8_t>(tariffs::PriceSource::DYNAMIC_CONTRACT));
}

static void test_manual_owner_and_transport_boundary() {
  assert(automatic_ownership_allowed(false, true, true, true));
  assert(!automatic_ownership_allowed(false, true, false, true));  // Gas prices cannot control an electric boiler.
  assert(!automatic_ownership_allowed(false, false, true, true));  // R1 has no verified OpenTherm feedback.
  Replay changed_fuel;
  changed_fuel.request_boiler();
  assert(!changed_fuel.selector.requested(changed_fuel.sample.now_ms + 1000,
                                          automatic_ownership_allowed(false, true, false, true),
                                          changed_fuel.sample.contract, changed_fuel.timing.residence_ms));
  assert(changed_fuel.selector.phase() == Phase::NORMAL);
  for (const bool open_therm : {false, true}) {
    Replay normal;
    normal.sample.eligible = automatic_ownership_allowed(false, open_therm, true, true);
    if (open_therm) {
      normal.request_boiler();
      assert(!normal.selector.requested(normal.sample.now_ms + 1000,
                                        automatic_ownership_allowed(true, true, true, true), normal.sample.contract,
                                        normal.timing.residence_ms));
    } else {
      for (int i = 0; i < 15; ++i) assert(!normal.tick());
    }
    assert(!normal.selector.has_request());
  }
}

static void test_lost_heat_pump_blocks_automatic_takeover() {
  constexpr bool one_heat_pump_unreachable = false;
  const bool eligible = automatic_ownership_allowed(false, true, true, one_heat_pump_unreachable);
  Replay run;
  run.sample.eligible = eligible;
  for (int i = 0; i < 16; ++i) assert(!run.tick());
  assert(run.selector.phase() == Phase::NORMAL);

  run.sample.eligible = true;
  run.request_boiler();
  assert(!run.selector.requested(run.sample.now_ms + 1000, eligible, run.sample.contract, run.timing.residence_ms));
  assert(run.selector.phase() == Phase::NORMAL);
}

static void test_absolute_and_relative_savings() {
  assert(std::fabs(0.020f / 3.0f - 0.0066667f) < 0.000001f);
  assert(preference({0.342f, 0.342f}, {0.879f, 0.879f}, 3.0f) == Preference::EQUAL);  // Absolute threshold.
  assert(preference({0.351f, 0.351f}, {0.879f, 0.879f}, 3.0f) == Preference::BOILER);
  assert(preference({0.96f, 0.96f}, {2.637f, 2.637f}, 3.0f) == Preference::EQUAL);  // Relative threshold.
  assert(preference({1.02f, 1.02f}, {2.637f, 2.637f}, 3.0f) == Preference::BOILER);
}

int main() {
  assert(preference({1.40f, 1.40f}, {1.30f, 1.30f}, 3.0f) == Preference::BOILER);
  assert(preference({0.443f, 0.443f}, {1.30f, 1.30f}, 3.0f) == Preference::EQUAL);
  assert(preference({-0.02f, -0.02f}, {1.30f, 1.30f}, 3.0f) == Preference::HEAT_PUMP);
  assert(preference({NAN, 0.25f}, {1.30f, 1.30f}, 3.0f) == Preference::NO_DATA);
  assert(preference({0.25f, 0.20f}, {1.30f, 1.30f}, 3.0f) == Preference::NO_DATA);
  assert(preference({0.25f, 0.25f}, {1.30f, INFINITY}, 3.0f) == Preference::NO_DATA);
  assert(preference({0.25f, 0.25f}, {1.40f, 1.30f}, 3.0f) == Preference::NO_DATA);
  assert(preference({0.25f, 0.25f}, {1.30f, 1.30f}, NAN) == Preference::NO_DATA);
  // If either gas endpoint crosses a savings threshold, retain the current source.
  assert(preference({0.52f, 0.53f}, {1.30f, 1.50f}, 3.0f) == Preference::EQUAL);
  assert(preference({0.37f, 0.38f}, {1.10f, 1.30f}, 3.0f) == Preference::EQUAL);
  assert(feasible_cop(4200, 4200, 1400) == 3.0f);
  assert(std::isnan(feasible_cop(6000, 4200, 1400)));
  assert(std::isnan(feasible_cop(4200, 4200, 0)));
  assert(duration_ms(NAN, 420000) == 420000);
  assert(duration_ms(120, 420000) == 7200000);
  assert(opentherm_feedback(true, true, 0x030a) == BoilerFeedback::CV_FLAME);
  assert(opentherm_feedback(true, true, 0x030e) == BoilerFeedback::NONE);  // DHW with flame.
  assert(opentherm_feedback(true, true, 0x0302) == BoilerFeedback::NONE);  // CH without flame.
  assert(opentherm_feedback(true, false, 0x030a) == BoilerFeedback::NONE);
  assert(opentherm_feedback(false, true, 0x030a) == BoilerFeedback::NONE);
  test_price_and_residence();
  test_late_price_reversal_waits_for_confirmed_heat_then_residence();
  test_flame_and_new_quarter_in_same_cycle();
  test_flame_does_not_take_priority_over_handover_guards();
  test_fresh_comparison_during_boiler_preflow();
  test_input_and_safety_loss();
  test_handover_timeout_and_price_revision();
  test_estimated_tariff_price_replay();
  test_tariff_validity_boundaries();
  test_independent_price_sources_and_latched_request();
  test_selected_external_prices();
  test_manual_owner_and_transport_boundary();
  test_lost_heat_pump_blocks_automatic_takeover();
  test_absolute_and_relative_savings();
}
