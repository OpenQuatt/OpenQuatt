#include <assert.h>
#include <math.h>

#include <string>

#include "../../openquatt/includes/performance/oq_energy_logic.h"

namespace {

bool near(float actual, float expected, float tolerance = 0.01f) { return fabsf(actual - expected) < tolerance; }

}  // namespace

int main() {
  assert(isnan(oq_energy::ratio_or_nan(NAN, 1.0f, 0.01f)));
  assert(isnan(oq_energy::ratio_or_nan(1.0f, NAN, 0.01f)));
  assert(isnan(oq_energy::ratio_or_nan(1.0f, 0.009f, 0.01f)));
  assert(oq_energy::ratio_or_nan(1.0f, 0.01f, 0.01f) == 100.0f);
  assert(oq_energy::ratio_or_nan(4.0f, 2.0f, 0.01f) == 2.0f);

  const auto legacy_power = [](const oq_energy::HpElectricalInputs& input) {
    return oq_energy::hp_input_power_for_variant(oq_odu::Variant::V1_5, input, false).watts;
  };
  const oq_energy::HpElectricalInputs idle{NAN, NAN, NAN, false, false, NAN, false, false};
  const oq_energy::HpElectricalInputs nominal{230.0f, 2.0f, 50.0f, true, true, 60.0f, true, true};
  assert(near(legacy_power(idle), 5.150232f));
  assert(near(legacy_power(nominal), 769.8295f));
  assert(legacy_power({0.0f, 0.0f, 0.0f, false, true, 100.0f, false, false}) ==
         legacy_power({0.0f, 0.0f, 0.0f, false, false, NAN, false, false}));
  assert(legacy_power({0.0f, 0.0f, 0.0f, true, false, 100.0f, false, false}) ==
         legacy_power({0.0f, 0.0f, 0.0f, true, false, NAN, false, false}));
  assert(legacy_power({0.0f, 0.0f, 1000.0f, false, false, 0.0f, false, false}) == 0.0f);

  // Standing by with only the pump running: the estimator's base plus the reported pump power.
  assert(near(oq_energy::standby_input_power(oq_odu::Variant::V1_5, 230.0f, 30.0f), 35.150232f));
  assert(oq_energy::standby_input_power(oq_odu::Variant::V1, NAN, 30.0f) ==
         oq_energy::standby_input_power(oq_odu::Variant::V1_5, 230.0f, 30.0f));
  assert(near(oq_energy::standby_input_power(oq_odu::Variant::V2_NEW_MODEL, 230.0f, 30.0f), 35.93f));
  assert(isnan(oq_energy::standby_input_power(oq_odu::Variant::V2_OLD_MODEL, NAN, 30.0f)));
  for (const float pump_w : {NAN, -1.0f})
    assert(isnan(oq_energy::standby_input_power(oq_odu::Variant::V1_5, 230.0f, pump_w)));
  assert(isnan(oq_energy::standby_input_power(oq_odu::Variant::UNKNOWN, 230.0f, 30.0f)));

  const oq_energy::HpElectricalInputs v2_nominal{230.0f, 2.0f, 500.0f, true, true, 30.0f, false, false};
  const auto v2_old = oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_OLD_MODEL, v2_nominal, true);
  const auto v2_new = oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_NEW_MODEL, v2_nominal, true);
  assert(v2_old.status == oq_energy::HpInputPowerStatus::V2_ESTIMATED);
  assert(std::string(oq_energy::hp_input_power_status_name(v2_old.status)) == "v2_estimated");
  assert(near(v2_old.validated_watts(), 501.13745f, 0.002f));
  assert(v2_old.watts == v2_new.watts);
  const struct {
    oq_odu::Variant variant;
    float bottom_plate_w;
    float crankcase_w;
  } heater_cases[] = {
      {oq_odu::Variant::V1, 150.0643f, 40.0f},
      {oq_odu::Variant::V1_5, 150.0643f, 40.0f},
      {oq_odu::Variant::V2_OLD_MODEL, 280.0f, 33.62f},
      {oq_odu::Variant::V2_NEW_MODEL, 280.0f, 33.62f},
  };
  for (const auto& test : heater_cases) {
    const float baseline = oq_energy::hp_input_power_for_variant(test.variant, v2_nominal, true).watts;
    auto heaters = v2_nominal;
    heaters.bottom_plate_heater = true;
    assert(near(oq_energy::hp_input_power_for_variant(test.variant, heaters, true).watts - baseline,
                test.bottom_plate_w, 0.002f));
    heaters.crankcase_heater = true;
    assert(near(oq_energy::hp_input_power_for_variant(test.variant, heaters, true).watts - baseline,
                test.bottom_plate_w + test.crankcase_w, 0.002f));
    heaters.bottom_plate_heater = false;
    assert(near(oq_energy::hp_input_power_for_variant(test.variant, heaters, true).watts - baseline, test.crankcase_w,
                0.002f));
  }
  assert(oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_OLD_MODEL, v2_nominal, false).status ==
         oq_energy::HpInputPowerStatus::INVALID_OR_STALE);
  const auto unknown = oq_energy::hp_input_power_for_variant(oq_odu::Variant::UNKNOWN, v2_nominal, true);
  assert(unknown.status == oq_energy::HpInputPowerStatus::UNKNOWN_VARIANT);
  assert(unknown.watts == 0.0f && isnan(unknown.validated_watts()));
  auto invalid_v2 = v2_nominal;
  invalid_v2.voltage_v = 0.0f;
  assert(
      isnan(oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_NEW_MODEL, invalid_v2, true).validated_watts()));
  invalid_v2 = v2_nominal;
  invalid_v2.pump_power_w = NAN;
  assert(
      isnan(oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_NEW_MODEL, invalid_v2, true).validated_watts()));
  invalid_v2.pump_relay_running = false;
  assert(isfinite(
      oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_NEW_MODEL, invalid_v2, true).validated_watts()));

  oq_energy::HpElectricalFreshness freshness{true, 1000U, 100U, 950U, 950U, 950U, 950U, 950U};
  assert(oq_energy::v2_input_telemetry_fresh(freshness, true));
  freshness.fan_updated_ms = 899U;
  assert(!oq_energy::v2_input_telemetry_fresh(freshness, true));
  freshness.fan_updated_ms = 950U;
  freshness.pump_updated_ms = 0U;
  assert(oq_energy::v2_input_telemetry_fresh(freshness, false));
  assert(!oq_energy::v2_input_telemetry_fresh(freshness, true));
  freshness.online = false;
  assert(!oq_energy::v2_input_telemetry_fresh(freshness, false));
  assert(oq_energy::measurement_fresh(5U, UINT32_MAX - 4U, 10U));

  // A zero-current standby reading is valid, including 4 W of pump feedback.
  oq_energy::HpElectricalInputs v2_standby{230.0f, 0.0f, 0.0f, true, true, 4.0f, false, false};
  const oq_energy::HpElectricalFreshness standby_fresh{true, 1000U, 100U, 950U, 950U, 950U, 950U, 950U};
  const auto estimate_standby = [&](const oq_energy::HpElectricalFreshness& receipts) {
    const bool fresh = oq_energy::v2_input_telemetry_fresh(receipts, v2_standby.pump_relay_running);
    return oq_energy::hp_input_power_for_variant(oq_odu::Variant::V2_NEW_MODEL, v2_standby, fresh);
  };
  assert(near(estimate_standby(standby_fresh).validated_watts(), 9.93f));

  auto stale = standby_fresh;
  stale.voltage_updated_ms = 899U;
  v2_standby.fan_speed = 600.0f;
  const auto unavailable = estimate_standby(stale);
  assert(unavailable.status == oq_energy::HpInputPowerStatus::INVALID_OR_STALE);
  assert(isnan(unavailable.validated_watts()));
  assert(near(unavailable.watts, 9.93f - 600.0f * 0.0133119f));

  // The live sensor uses the same formula even if input samples are missing.
  v2_standby.fan_speed = 0.0f;
  v2_standby.current_a = NAN;
  const auto missing_current = estimate_standby(standby_fresh);
  assert(near(missing_current.watts, 9.93f) && isnan(missing_current.validated_watts()));
  v2_standby.current_a = 0.0f;
  assert(near(estimate_standby(standby_fresh).validated_watts(), 9.93f));

  stale = standby_fresh;
  stale.pump_updated_ms = 0U;
  assert(near(estimate_standby(stale).watts, 9.93f) && isnan(estimate_standby(stale).validated_watts()));
  v2_standby.pump_power_w = NAN;
  assert(near(estimate_standby(stale).watts, 5.93f));
  v2_standby.pump_relay_running = false;
  assert(near(estimate_standby(stale).validated_watts(), 5.93f));

  assert(near(oq_energy::hydronic_heat_power(20.0f, 25.0f, 360.0f, 4186.0f), 2093.0f));
  assert(near(oq_energy::hydronic_heat_power(25.0f, 20.0f, 360.0f, 4186.0f), -2093.0f));
  assert(isnan(oq_energy::hydronic_heat_power(NAN, 25.0f, 360.0f, 4186.0f)));
  assert(near(oq_energy::hp_heating_power(2.0f, 20.0f, 25.0f, 360.0f, 4186.0f), 2093.0f));
  assert(near(oq_energy::hp_heating_power(2.0f, 25.0f, 20.0f, 360.0f, 4186.0f), -2093.0f));
  assert(oq_energy::hp_heating_power(1.0f, 20.0f, 25.0f, 360.0f, 4186.0f) == 0.0f);
  assert(oq_energy::hp_heating_power(2.0f, NAN, 25.0f, 360.0f, 4186.0f) == 0.0f);
  assert(near(oq_energy::hp_cooling_power(1.0f, 25.0f, 20.0f, 360.0f, 4186.0f), 2093.0f));
  assert(oq_energy::hp_cooling_power(1.0f, 20.0f, 25.0f, 360.0f, 4186.0f) == 0.0f);
  assert(oq_energy::hp_cooling_power(2.0f, 25.0f, 20.0f, 360.0f, 4186.0f) == 0.0f);
  assert(oq_energy::hp_cooling_power(1.0f, 25.0f, NAN, 360.0f, 4186.0f) == 0.0f);

  assert(oq_energy::nonnegative_sum(-5.0f, NAN) == 0.0f);
  assert(oq_energy::nonnegative_sum(100.0f, NAN) == 100.0f);
  assert(isnan(oq_energy::nonnegative_sum_required(NAN)));
  assert(oq_energy::nonnegative_sum_required(100.0f, NAN, false) == 100.0f);
  assert(isnan(oq_energy::nonnegative_sum_required(100.0f, NAN, true)));
  assert(oq_energy::nonnegative_sum_required(100.0f, 200.0f, true) == 300.0f);
  assert(isnan(oq_energy::sum_available(NAN, NAN)));
  assert(oq_energy::sum_available(NAN, 200.0f) == 200.0f);
  assert(oq_energy::sum_available(100.0f, 200.0f) == 300.0f);
  for (const bool cooling : {false, true}) {
    for (const float input : {0.0f, 5.93f, 35.0f, 500.0f}) {
      const float heating_w = oq_energy::attributed_input_power(input, cooling, false);
      const float cooling_w = oq_energy::attributed_input_power(input, cooling, true);
      assert(heating_w + cooling_w == input);
      assert(cooling ? heating_w == 0.0f : cooling_w == 0.0f);
    }
    assert(oq_energy::cooling_energy_purpose(cooling, 0, 0, false, false) == cooling);
    assert(oq_energy::cooling_energy_purpose(cooling, 1, 0, false, false) == cooling);
    assert(oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false) == cooling);
    assert(!oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false, 2, 0));
    assert(!oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false, 0, 2));
    assert(oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false, 1, 0));
    assert(oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false, 0, 1));
    assert(oq_energy::cooling_energy_purpose(cooling, 100, 0, false, false, 1, 2) == cooling);
    assert(oq_energy::cooling_energy_purpose(cooling, 5, 0, false, true));
    assert(oq_energy::cooling_energy_purpose(cooling, 1, 5, false, false));
    assert(oq_energy::cooling_energy_purpose(cooling, 1, 0, false, true));
    assert(!oq_energy::cooling_energy_purpose(cooling, 1, 0, true, false));
    for (const int heating_mode : {2, 3, 4, 98}) {
      assert(!oq_energy::cooling_energy_purpose(cooling, heating_mode, 0, false, false));
      assert(!oq_energy::cooling_energy_purpose(cooling, 1, heating_mode, true, true));
    }
    assert(oq_energy::cooling_energy_purpose(cooling, 1, 0, true, true) == cooling);
    for (const float input : {NAN, INFINITY, -1.0f}) {
      assert(isnan(oq_energy::attributed_input_power(input, cooling, cooling)));
      assert(oq_energy::attributed_input_power(input, cooling, !cooling) == 0.0f);
    }
  }
  assert(isnan(oq_energy::instant_ratio_or_nan(NAN, 5.0f, 5.0f)));
  assert(isnan(oq_energy::instant_ratio_or_nan(10.0f, 4.999f, 5.0f)));
  assert(oq_energy::instant_ratio_or_nan(10.0f, 5.0f, 5.0f) == 2.0f);
  assert(oq_energy::instant_ratio_or_nan(10.0f, -5.0f, 5.0f) == -2.0f);
  const oq_energy::HeatingCopState running{2.0f, 30.0f, 0.0f, true};
  const oq_energy::HeatingCopState pumping{2.0f, 0.0f, 0.0f, true};
  const oq_energy::HeatingCopState standby{0.0f, 0.0f, 0.0f, true};
  assert(isnan(oq_energy::heating_cop_or_nan(-233.0f, 36.0f, 10.0f, pumping)));
  assert(isnan(oq_energy::heating_cop_or_nan(233.0f, 36.0f, 10.0f, pumping)));
  assert(isnan(oq_energy::heating_cop_or_nan(-233.0f, 36.0f, 10.0f, running)));
  assert(isnan(oq_energy::heating_cop_or_nan(0.0f, 36.0f, 10.0f, running)));
  assert(isnan(oq_energy::heating_cop_or_nan(233.0f, 36.0f, 10.0f, standby)));
  assert(near(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, running), 5.0f));
  assert(oq_energy::heating_cop_or_nan(100.0f, 10.0f, 10.0f, running) == 10.0f);
  for (const float output : {NAN, INFINITY, -INFINITY})
    assert(isnan(oq_energy::heating_cop_or_nan(output, 36.0f, 10.0f, running)));
  for (const float input : {NAN, INFINITY, -INFINITY, -36.0f, 0.0f, 9.999f})
    assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, input, 10.0f, running)));
  auto invalid = running;
  invalid.fresh = false;
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid)));
  invalid = running;
  invalid.defrost = 1.0f;
  assert(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid) == 5.0f);
  invalid.valve_reversed = true;
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid)));
  invalid.defrost = NAN;
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid)));
  invalid = running;
  invalid.working_mode = 4.0f;
  assert(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid) == 5.0f);
  invalid.valve_reversed = true;
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid)));
  for (const float hz : {NAN, INFINITY, -1.0f, 121.0f}) {
    invalid = running;
    invalid.compressor_hz = hz;
    assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, invalid)));
  }
  assert(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, running, standby, true) == 5.0f);
  assert(oq_energy::heating_cop_or_nan(2767.0f, 636.0f, 10.0f, running, pumping, true) > 4.0f);
  assert(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, standby, running, true) == 5.0f);
  assert(isnan(oq_energy::heating_cop_or_nan(233.0f, 36.0f, 10.0f, pumping, standby, true)));
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, running, {}, true)));
  invalid = running;
  invalid.valve_reversed = true;
  assert(isnan(oq_energy::heating_cop_or_nan(3000.0f, 600.0f, 10.0f, running, invalid, true)));
  // The signed thermal measurement and energy-ratio helpers retain real losses.
  assert(oq_energy::hp_heating_power(2.0f, 25.0f, 20.0f, 360.0f, 4186.0f) < 0.0f);
  assert(oq_energy::ratio_or_nan(-1.0f, 0.5f, 0.01f) == -2.0f);
  return 0;
}
