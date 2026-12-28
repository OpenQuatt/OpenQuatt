from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
CONTROL_YAML = (ROOT / "openquatt/oq_boiler_control.yaml").read_text()
DISPATCH_YAML = (ROOT / "openquatt/oq_boiler_dispatch.yaml").read_text()
OTB_YAML = (ROOT / "openquatt/oq_boiler_opentherm.yaml").read_text()
CONTROL_RUNTIME = (ROOT / "openquatt/includes/control/oq_boiler_runtime.h").read_text()
BOILER_ONLY_RUNTIME = (ROOT / "openquatt/includes/control/oq_boiler_only_runtime.h").read_text()
SUPERVISORY_RUNTIME = (ROOT / "openquatt/includes/control/oq_supervisory_state_runtime.h").read_text()
DISPATCH_RUNTIME = (ROOT / "openquatt/includes/control/oq_boiler_dispatch_runtime.h").read_text()
OTB_RUNTIME = (ROOT / "openquatt/includes/boiler/oq_boiler_otb_runtime.h").read_text()
BOILER_LOGIC = (ROOT / "openquatt/includes/boiler/oq_boiler_logic.h").read_text()
RELAY_TARGET_LOGIC = (ROOT / "openquatt/includes/boiler/oq_boiler_relay_target_logic.h").read_text()
DISPATCH_LOGIC = (ROOT / "openquatt/includes/control/oq_boiler_dispatch_logic.h").read_text()
DEFROST_ASSIST_LOGIC = (ROOT / "openquatt/includes/control/oq_boiler_defrost_assist_logic.h").read_text()
SUPERVISORY_YAML = (ROOT / "openquatt/oq_supervisory_controlmode.yaml").read_text()
SUPERVISORY_RUNTIME = (ROOT / "openquatt/includes/control/oq_supervisory_state_runtime.h").read_text()
SUBSTITUTIONS = (ROOT / "openquatt/oq_substitutions_common.yaml").read_text()


class BoilerRuntimeContractTest(unittest.TestCase):
    def test_cm3_uses_the_live_room_guard(self) -> None:
        inputs = CONTROL_RUNTIME.split("Inputs cm3_inputs_(", 1)[1].split("Control cm3_opentherm_", 1)[0]
        self.assertIn("oq_sensor_source::runtime().room_control_temperature()", inputs)
        self.assertNotIn("id(room_temp_selected).state", inputs)

    def test_yaml_delegates_to_runtime(self) -> None:
        self.assertEqual(CONTROL_YAML.count("oq_boiler_runtime::runtime().tick("), 1)
        self.assertEqual(DISPATCH_YAML.count("oq_boiler_dispatch_runtime::tick("), 1)
        self.assertEqual(OTB_YAML.count("oq_boiler_otb_runtime::apply_command("), 1)
        self.assertEqual(OTB_YAML.count("oq_boiler_otb_runtime::link_watch("), 1)

    def test_stateful_decisions_live_in_cpp(self) -> None:
        for removed in (
            "static oq_boiler::BlockReason last_block_reason",
            "static oq_boiler_output::Controller output_controller",
            "static bool last_connected",
        ):
            self.assertNotIn(removed, CONTROL_YAML)
        self.assertNotIn("const bool ph_fresh", DISPATCH_YAML)
        self.assertNotIn("id(otb_ch_enable).turn_on()", OTB_YAML)
        self.assertIn("oq_boiler::evaluate(", CONTROL_RUNTIME)
        self.assertIn("oq_boiler_dispatch::dispatch(", DISPATCH_RUNTIME)
        self.assertIn("oq_boiler_transport::evaluate_command_adapter(", OTB_RUNTIME)


    def test_q_only_otb_binding_is_guarded(self) -> None:
        self.assertIn("#if OQ_HARDWARE_HEATPUMP_CONTROLLER_Q", OTB_RUNTIME)

    def test_cm4_uses_the_system_water_trip_in_both_boiler_gates(self) -> None:
        selection_guard = SUPERVISORY_RUNTIME.split("fallback_inputs.boiler_guards_clear =", 1)[1].split(";", 1)[0]
        output_settings = CONTROL_RUNTIME.split("const oq_boiler::ControllerInput input{", 1)[1].split("};", 1)[0]
        self.assertIn("!id(oq_system_water_temp_hard_trip_active)", selection_guard)
        self.assertIn("id(oq_system_water_temp_hard_trip_active)", output_settings)

    def test_economic_choice_distinguishes_invalid_inputs_from_demand_end(self) -> None:
        source = SUPERVISORY_RUNTIME.split("void update_economic_request_(", 1)[1]
        curve = (ROOT / "openquatt/includes/control/oq_heating_curve_runtime.h").read_text()
        ph = (ROOT / "openquatt/includes/control/oq_power_house_runtime.h").read_text()
        no_demand = source.index("if (!heat_request)")
        self.assertIn("request = Request::NONE;", source[:source.index("economic_choice_.reset()")])
        self.assertNotIn("!heat_request", source[:no_demand])
        for guard in ("!id(heating_enable_valid).state", "(strategy == 2 && !id(oq_strategy_output_valid))",
                      "id(oq_strategy_output_source_code) != strategy", "id(oq_strategy_output_updated_ms)",
                      "boiler_status_allows_takeover", "economic_choice_.block()"):
            self.assertIn(guard, source[:no_demand])
        end_gate = source[no_demand:source.index("if (!rates_available)", no_demand)]
        self.assertIn("strategy == 2 ? oq_heating_curve_runtime::runtime().demand_end_confirmed()", end_gate)
        self.assertIn(": oq_power_house_runtime::runtime().demand_end_confirmed()", end_gate)
        self.assertIn("economic_choice_.no_demand(confirmed);", end_gate)

        # A target-only gap clears both the PID sample and demand confidence.
        # A finite target can return before the next supply publish: the shared
        # output is then valid, but no PID decision may restore confidence yet.
        reset = curve.split("void reset_control_()", 1)[1].split("void reset_outside_ema_", 1)[0]
        self.assertIn("this->last_pid_output_ = NAN;", reset)
        self.assertIn("this->demand_end_confirmed_ = false;", reset)
        tick = curve.split("void strategy_tick(", 1)[1]
        gap = tick.split("if (!std::isfinite(target_c) || !std::isfinite(supply_c)) {", 1)[1]
        self.assertIn("this->reset_control_();", gap.split("} else {", 1)[0])
        refresh = tick.index("if (std::isfinite(this->last_pid_output_))")
        self.assertLess(refresh, tick.index("id(oq_strategy_heat_request_active) = id(oq_curve_heat_request_active);"))
        self.assertLess(refresh, tick.index("id(oq_strategy_output_valid) = std::isfinite(target_c) && std::isfinite(supply_c);"))
        writer = curve.split("void write_pid_output(", 1)[1].split("float filtered_outside_temperature()", 1)[0]
        set_confidence = "this->demand_end_confirmed_ = demand.valid && !demand.next.heat_request_active;"
        self.assertIn(set_confidence, writer)
        self.assertEqual(curve.count(set_confidence), 1)
        end = ph.split("this->demand_end_confirmed_ =", 1)[1].split(";", 1)[0]
        for condition in ("!request_active", "demand.valid", "room_inputs_valid",
                          "effective_requested_w <= 0.0f", "id(oq_water_temp_limit_factor) > 0.0f"):
            self.assertIn(condition, end)
        for lifecycle in ("void reset()", "void publish_startup_wait_("):
            self.assertIn("demand_end_confirmed_ = false", ph.split(lifecycle, 1)[1].split(";", 1)[0])

    def test_economic_hold_keeps_only_selection_and_defrost_defers_handover(self) -> None:
        source = SUPERVISORY_RUNTIME.split("void update_economic_request_(", 1)[1]
        soft_gate = source.index("if (id(oq_outside_temp_selected_hold_active)")
        hold = source.index("if (heat_request && rates_available && !defrosting)")
        for hard_gate in ("!id(oq_otb_link_available_state)", "id(oq_lowflow_fault_active)",
                          "id(oq_system_water_temp_hard_trip_active)", "boiler_fault_free(opentherm)",
                          "id(oq_strategy_output_source_code) != strategy", "id(oq_strategy_output_updated_ms)"):
            self.assertIn(hard_gate, source[:soft_gate])
        self.assertLess(soft_gate, hold)
        self.assertIn("if (economic_choice_.wait_for_measurement(now_ms, gas_active)) request = Request::HOLD;", source)
        self.assertIn("economic_request != EconomicRequest::NONE", BOILER_ONLY_RUNTIME)
        self.assertIn("!economic_selected() || economic_request == EconomicRequest::HEAT", BOILER_ONLY_RUNTIME)
        self.assertIn("oq_boiler_only_runtime::output_requested()", CONTROL_RUNTIME)
        self.assertIn("boiler_only_command && oq_boiler_only_runtime::domestic_hot_water_active(opentherm_selected)",
                      CONTROL_RUNTIME)
        self.assertIn("defrosting || (!gas_active && oq_boiler_only_runtime::domestic_hot_water_active(opentherm))",
                      source)
        self.assertIn("rates.gas, reference_cop, defer_gas)", source)

    def test_selected_power_house_uses_fresh_raw_boiler_inlet(self) -> None:
        self.assertIn("id(oq_boiler_only_active) && id(oq_strategy_active_code) == 3", DISPATCH_YAML)
        self.assertIn(
            "inlet_c = oq_boiler_only_runtime::power_house_inlet_c(${oq_hp_water_temp_stale_s} * 1000ULL);",
            DISPATCH_YAML,
        )
        self.assertIn("!std::isfinite(oq_boiler_only_runtime::power_house_inlet_c(inlet_timeout_ms))", SUPERVISORY_RUNTIME)
        inlet = BOILER_ONLY_RUNTIME.split("inline float power_house_inlet_c(uint64_t stale_ms) {", 1)[1].split("}", 1)[0]
        duo, remaining = inlet.split("#if OQ_TOPOLOGY_DUO", 1)[1].split("#else", 1)
        single, validation = remaining.split("#endif", 1)
        for variant, hp in ((duo, "hp2"), (single, "hp1")):
            self.assertIn(f"oq_sources::{hp}.water_out", variant)
            self.assertIn(f"id({hp}_is_online)", variant)
            self.assertIn(f"id({hp}_water_out_temp_offset).state", variant)
        self.assertIn("online && inlet.fresh(oq_sources::monotonic_ms(), stale_ms) ? inlet.value + offset : NAN", validation)

    def test_cold_start_release_cannot_reenable_heat_pump_after_manual_source_choice(self) -> None:
        self.assertIn(
            "if (!boiler_only_heating && cold_start_released_now && id(oq_cold_start_assist_active) && cm_now == 3)",
            SUPERVISORY_RUNTIME,
        )

    def test_relay_target_control_is_isolated_policy(self) -> None:
        # De hysterese is boiler-specifiek beleid en staat niet als losse
        # constanten verspreid over de keten.
        self.assertIn("struct RelayTargetConfig", RELAY_TARGET_LOGIC)
        self.assertIn("float start_delta_c = 2.0f;", RELAY_TARGET_LOGIC)
        self.assertIn("float stop_delta_c = 0.5f;", RELAY_TARGET_LOGIC)
        self.assertIn("bool relay_target_config_valid(", RELAY_TARGET_LOGIC)
        self.assertIn("RelayTargetConfig relay_target = {};", CONTROL_RUNTIME)
        # De doelregeling zit in de uitgangsadapter, niet in de ketelketen of
        # in een YAML-lambda.
        self.assertIn("oq_boiler::evaluate_relay_target(", CONTROL_RUNTIME)
        self.assertIn("oq_boiler::relay_target_control_applies(", CONTROL_RUNTIME)
        self.assertIn("bool power_house_on_off = false", BOILER_LOGIC)
        self.assertIn('oq_boiler_relay_power_house_on_off: "false"', SUBSTITUTIONS)
        self.assertIn("${oq_boiler_relay_power_house_on_off}", CONTROL_YAML)
        self.assertNotIn("relay_target", DISPATCH_LOGIC)
        self.assertNotIn("RelayTargetConfig{", DISPATCH_YAML)
        # De OpenTherm-transport blijft onaangeroerd: die ontvangt het doel via
        # de bus en moduleert zelf.
        self.assertNotIn("relay_target", OTB_RUNTIME)
        self.assertNotIn("relay_target", OTB_YAML)

    def test_satisfied_target_is_not_a_safety_failure(self) -> None:
        self.assertIn("BLOCK_TARGET_SATISFIED = 25", BOILER_LOGIC)
        self.assertIn("return \"requested boiler target temperature satisfied\";", BOILER_LOGIC)
        self.assertIn("BLOCK_TARGET_HOLD_OFF = 26", BOILER_LOGIC)
        self.assertIn("return \"boiler target control holding off inside target band\";", BOILER_LOGIC)
        # Een bereikt doel en een relais dat binnen de band uit blijft zijn beide
        # normale gevolgen van de R1-doelregeling en worden daarom niet als
        # blokkade of fout gerapporteerd. Een niet-beoordeelbare doelregeling
        # blijft wél een blokkade.
        self.assertIn(
            "decision.blocked = decision.demand_present && !decision.output_active && !relay_target_normal_stop;",
            BOILER_LOGIC,
        )
        self.assertIn(
            "const bool relay_target_failsafe = relay_target_withholds_output && !relay_target_normal_stop;",
            BOILER_LOGIC,
        )

    def test_phase_one_keeps_existing_hp_defrost_tunables(self) -> None:
        # FASE 1 raakt het bestaande defrostgedrag van de warmtepomp niet: de
        # vermogensderating en de Duo-compensatie blijven op dezelfde waarden.
        for substitution in (
            'oq_defrost_power_factor: "0.764"',
            'oq_defrost_comp_min_f: "6"',
            'oq_defrost_comp_boost_steps: "1"',
        ):
            self.assertIn(substitution, SUBSTITUTIONS)

    def test_defrost_assist_is_opt_in(self) -> None:
        # De ketelhulp tijdens ontdooien staat standaard uit, zodat bestaand
        # gedrag zonder expliciete keuze ongewijzigd blijft.
        start = SUPERVISORY_YAML.index("id: oq_defrost_boiler_support_enabled")
        end = SUPERVISORY_YAML.index("id: oq_boiler_fault_fallback_enabled", start)
        switch = SUPERVISORY_YAML[start:end]
        self.assertIn('name: "Boiler support during defrost"', switch)
        # v0.59.0 bevatte de functie onder een andere naam (#961, teruggedraaid in
        # #983). De oude naam mag niet terugkomen: een opgeslagen ON zou dan
        # worden hersteld.
        self.assertNotIn("oq_boiler_defrost_" + "assist_enabled", SUPERVISORY_YAML)
        self.assertNotIn("Boiler assist " + "during defrost", SUPERVISORY_YAML)
        self.assertIn("restore_mode: RESTORE_DEFAULT_OFF", switch)
        self.assertNotIn("RESTORE_DEFAULT_ON", switch)
        # De hulp is een eigen toestemming: de aanwezige warmtebron is vereist,
        # de algemene ketelhulp niet.
        self.assertIn(
            "{now_ms, id(oq_aux_heat_source_present).state && id(oq_defrost_boiler_support_enabled).state,",
            SUPERVISORY_RUNTIME,
        )
        self.assertIn(
            "oq_boiler::assist_permission_for_source(command.source, id(oq_boiler_assist_enabled).state,",
            CONTROL_RUNTIME,
        )
        # Zonder warmtebron wordt de toestemming ingetrokken, net als de andere.
        self.assertIn("- switch.turn_off: oq_defrost_boiler_support_enabled", SUPERVISORY_YAML)
        # De normale ketelhulp blijft afhankelijk van haar eigen schakelaar.
        self.assertIn(
            "const bool boiler_assist_available = boiler_assist_enabled && boiler_transport_available &&\n"
            "                                               "
            "(cold_start_assist_requested || boiler_strategy_command_available);",
            SUPERVISORY_RUNTIME,
        )
        self.assertIn('oq_boiler_defrost_assist_max_s: "900"', SUBSTITUTIONS)
        self.assertIn("${oq_boiler_defrost_assist_max_s},", SUPERVISORY_YAML)

    def test_defrost_assist_observation_stays_in_supervisory(self) -> None:
        # De defrostwaarneming blijft in de supervisory. De ketelketen krijgt
        # alleen CM3-eigenaarschap en de vast te houden aanvoertemperatuur.
        self.assertIn("oq_boiler_defrost_assist::update(", SUPERVISORY_RUNTIME)
        self.assertIn("oq_supervisory_safety_runtime::heat_pump_defrost_reported()", SUPERVISORY_RUNTIME)
        self.assertIn("oq_supervisory_safety_runtime::heat_pump_defrost_observed()", CONTROL_RUNTIME)
        self.assertIn("bool supply_hold_assist = false;", DISPATCH_LOGIC)
        self.assertIn("float supply_hold_target_c = NAN;", DISPATCH_LOGIC)
        self.assertIn("in.supply_hold_assist = id(oq_defrost_assist_active);", DISPATCH_RUNTIME)
        for chain_source in (DISPATCH_RUNTIME, CONTROL_RUNTIME, OTB_RUNTIME):
            self.assertNotIn("4_way_valve", chain_source)
            self.assertNotIn("_defrost).state", chain_source)
        # De hulp vraagt nooit meer dan de referentie en is in tijd begrensd.
        self.assertIn(
            "state.target_c = state.reference_supply_c + usable_margin(config.target_margin_c);",
            DEFROST_ASSIST_LOGIC,
        )
        self.assertIn("uint32_t maximum_ms = 900000UL;", DEFROST_ASSIST_LOGIC)
        self.assertIn('oq_boiler_defrost_assist_margin_c: "3.0"', SUBSTITUTIONS)
        self.assertIn("${oq_boiler_defrost_assist_margin_c},", SUPERVISORY_YAML)
        # Het doel blijft onder de zachte band van de watertemperatuurgrens.
        self.assertIn("supply_hold_target_ceiling(in.maximum_water_temperature_c)", DISPATCH_LOGIC)
        self.assertIn("- oq_thermal_limits::Config{}.soft_band_c;", DISPATCH_LOGIC)
        # Geen referentie uit de terugval op de warmtepompuitgang, en een
        # defrost-eigen CM3 gaat nooit over in normale ketelhulp.
        self.assertIn(
            "!id(oq_water_supply_temp_fallback_runtime_active), id(water_supply_temp_selected).state, boiler_heat_active,",
            SUPERVISORY_RUNTIME,
        )
        # Ketelwarmte van normale hulp, koude start, fallback of een eerdere
        # sessie wordt nooit de referentie voor het volgende doel.
        self.assertIn(
            "const bool boiler_heat_active = this->defrost_assist_first_tick_ || strcmp(cur_cm, \"CM3\") == 0 ||\n"
            "                                    strcmp(cur_cm, \"CM4\") == 0 || id(oq_boiler_output_request) ||\n"
            "                                    id(boiler_relay).state;",
            SUPERVISORY_RUNTIME,
        )
        # Alleen een actuele melding promoveert vanuit CM2; de vrijgavetijd
        # start de ketel nooit meer na afloop van de defrost.
        self.assertIn("((cm_now == 2 && any_hp_defrost_reported) || defrost_assist_owned ||", SUPERVISORY_RUNTIME)
        self.assertIn("if (!input.heating_owned || !input.supply_reference_valid || state.boiler_heat_recent) {",
                      DEFROST_ASSIST_LOGIC)
        self.assertIn("} else if (defrost_assist_owned) {", SUPERVISORY_RUNTIME)
        self.assertIn("id(oq_defrost_assist_active) && current_cm_code == 3 ? 2 : current_cm_code);",
                      SUPERVISORY_RUNTIME)
        self.assertIn("bool session_closed = false;", DEFROST_ASSIST_LOGIC)
        # De sessie omzeilt de normale CM2/CM3-timers en heeft daarom eigen
        # anti-pendelgrenzen.
        for substitution, default in (
            ('oq_boiler_defrost_assist_confirm_s: "10"', "uint32_t confirm_ms = 10000UL;"),
            ('oq_boiler_defrost_assist_min_run_s: "60"', "uint32_t minimum_ms = 60000UL;"),
            ('oq_boiler_defrost_assist_rearm_s: "120"', "uint32_t rearm_ms = 120000UL;"),
            ('oq_boiler_defrost_assist_release_s: "120"', "uint32_t release_ms = 120000UL;"),
            ('oq_boiler_defrost_assist_reference_settle_s: "300"', "uint32_t reference_settle_ms = 300000UL;"),
        ):
            self.assertIn(substitution, SUBSTITUTIONS)
            self.assertIn(default, DEFROST_ASSIST_LOGIC)
            self.assertIn("${" + substitution.split(":")[0] + "},", SUPERVISORY_YAML)
        # De eigenaarsvlag overleeft CM3 nooit.
        self.assertIn("if (desired != 3) id(oq_defrost_assist_active) = false;", SUPERVISORY_RUNTIME)

    def test_power_house_cm3_yields_to_defrost_before_dispatch_refresh(self) -> None:
        self.assertRegex(
            CONTROL_RUNTIME,
            r"const bool cm3_context = power_house_command && control_mode == 3 && id\(oq_strategy_active_code\) == 3 &&"
            r"\s*!id\(oq_cold_start_assist_active\) && !id\(oq_defrost_assist_active\);",
        )

    def test_defrost_assist_confirms_the_flame_in_supervisory(self) -> None:
        # Een doel alleen laat een warmtebron niet branden. De sessie hoogt het
        # doel op tot de bron brandt; de tijden en stap zijn substituties.
        for substitution, default in (
            ('oq_boiler_defrost_assist_ignition_wait_s: "45"', "uint32_t ignition_wait_ms = 45000UL;"),
            ('oq_boiler_defrost_assist_raise_step_c: "2.0"', "float raise_step_c = 2.0f;"),
            ('oq_boiler_defrost_assist_raise_interval_s: "30"', "uint32_t raise_interval_ms = 30000UL;"),
            ('oq_boiler_defrost_assist_flame_loss_confirm_s: "20"', "uint32_t flame_loss_confirm_ms = 20000UL;"),
            ('oq_boiler_defrost_assist_raise_max_c: "8.0"', "float max_raise_c = 8.0f;"),
        ):
            self.assertIn(substitution, SUBSTITUTIONS)
            self.assertIn(default, DEFROST_ASSIST_LOGIC)
            self.assertIn("${" + substitution.split(":")[0] + "},", SUPERVISORY_YAML)
        self.assertIn("${oq_otb_field_timeout_s},", SUPERVISORY_YAML)
        # De terugkoppeling wordt in de supervisory gelezen. De ketelketen krijgt
        # nog steeds alleen een doeltemperatuur en weet niets van de vlam.
        self.assertIn("id(otb_flame_on).state", SUPERVISORY_RUNTIME)
        self.assertIn("id(otb_dhw_active).state", SUPERVISORY_RUNTIME)
        for chain_source in (DISPATCH_RUNTIME, DISPATCH_LOGIC):
            self.assertNotIn("flame", chain_source)
            self.assertNotIn("raise_c", chain_source)
            self.assertNotIn("flame_confirmed", chain_source)
            self.assertNotIn("otb_flame_on", chain_source)
        # Zonder verse status is er geen terugkoppeling, en alleen een werkelijk
        # doorgezette opdracht telt als wachten op de vlam.
        self.assertIn("oq_otb::telemetry_state.field_is_fresh(oq_otb::FIELD_STATUS, now_ms,", SUPERVISORY_RUNTIME)
        self.assertIn(
            'id(oq_defrost_assist_active) && strcmp(cur_cm, "CM3") == 0 && id(oq_otb_ch_enable).state;',
            SUPERVISORY_RUNTIME,
        )
        # Een storing van de warmtebron is geen reden om het doel te verhogen.
        self.assertIn("!(id(otb_fault_indication).has_state() && id(otb_fault_indication).state)", SUPERVISORY_RUNTIME)
        # Het beleid kent dezelfde grens als de dispatcher, die blijft begrenzen.
        self.assertIn(
            "oq_boiler_dispatch::supply_hold_target_ceiling(id(max_water_temp_limit_c).state)", SUPERVISORY_RUNTIME
        )
        self.assertIn("supply_hold_target_ceiling(in.maximum_water_temperature_c)", DISPATCH_LOGIC)


if __name__ == "__main__":
    unittest.main()
