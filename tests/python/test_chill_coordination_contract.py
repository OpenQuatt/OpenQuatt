from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[2]
LOGIC = (ROOT / "openquatt/includes/control/oq_chill_coordination_logic.h").read_text()
YAML = (ROOT / "openquatt/oq_chill_coordination.yaml").read_text()


class ChillCoordinationContractTest(unittest.TestCase):
    def test_decision_logic_lives_in_the_header(self) -> None:
        for marker in ("coordinate_one(", "fleet_observe(", "bool usable(", "command_mode_name("):
            self.assertIn(marker, LOGIC)
        # Fail-closed: a unit that is not usable keeps the command off.
        self.assertIn("if (!decision.usable) return decision;", LOGIC)
        # Loop-protection thresholds are decided in the header.
        # The Chill is a room unit on the shared loop: cooling heats the loop, heating
        # cools it. So cooling stops on a warm loop and heating on a cold one.
        self.assertIn(
            "blocked = cooling ? water.c >= in.config.water_max_c - margin : water.c <= in.config.water_min_c + margin;",
            LOGIC,
        )
        # Flow is not a start condition: the Chill's own pump only runs once it is active.
        self.assertNotIn("status.flow_ok", LOGIC.split("inline bool usable(")[1].split("}")[0])
        # A missing reading from a unit whose flow settled fails closed instead of skipping the limits.
        self.assertIn("} else if (!isfinite(water.c)) {\n      unknown = true;", LOGIC)
        self.assertIn("decision.blocked_by_unknown_water = unknown;", LOGIC)

    def test_limits_use_a_reading_that_sees_the_loop(self) -> None:
        # Field case 2026-11-28: standing water in an idle Chill takes the room temperature and
        # kept heating blocked forever. The unit's own reading only counts once its flow settled;
        # OpenQuatt's supply only while the loop circulates past it (or recently did).
        self.assertIn("WaterReading water = limit_water(in, wanted);", LOGIC)
        body = LOGIC.split("inline WaterReading limit_water(")[1].split("\n}\n")[0]
        self.assertIn("if (in.water_settled) {", body)
        # Field case 2026-11-29: heating watches the loop water entering the unit, not its outlet
        # (~6 K colder, more at a lower pump speed); the outlet only from a controller without water-in.
        self.assertIn(
            "if (mode == CommandMode::HEAT && isfinite(in.status.water_in_c) && isfinite(in.status.water_out_c))\n"
            "      return {WaterSource::UNIT, in.status.water_in_c};",
            body,
        )
        self.assertIn("return {WaterSource::UNIT, in.status.water_out_c};", body)
        # The outlet of a running heating unit keeps a fixed floor against freezing.
        self.assertIn("constexpr float kHeatingWaterOutFloorC = 5.0f;", LOGIC)
        self.assertIn("blocked = in.status.water_out_c <= kHeatingWaterOutFloorC;", LOGIC)
        memory = LOGIC.split("inline float update_loop_memory(")[1].split("\n}")[0]
        self.assertIn("flow_lph >= kLoopCirculatingLph", memory)
        # A stopped unit resumes on a current loop reading only (a remembered one may predate the
        # stop), and after a stop on its own reading only once the loop reading moved the margin since.
        self.assertIn("if (latched) water = in.loop_live ? loop_water(in) : WaterReading{};", LOGIC)
        self.assertIn("next.reference_c = water.source == WaterSource::UNIT && in.loop_live ? in.loop_c : NAN;", LOGIC)
        # A missing reading is no limit: it asks no support and only the retry clears it.
        self.assertIn("if (latched && memory.unknown) {", LOGIC)
        self.assertIn("constexpr uint32_t kLimitRetryMs", LOGIC)
        for marker in (
            "static oq_chill::LoopMemory loop_memory;",
            "oq_chill::update_loop_memory(loop_memory, id(oq_system_supply_temp).state,",
            "id(flow_rate_selected).state, now_ms);",
            "in.loop_c = loop_c;",
            "in.loop_live = loop_memory.live;",
            "in.status.water_in_c = water_in;",
            "id(oq_chill_water_in_1).state",
            "id(oq_chill_water_in_2).state",
            "in.water_settled = oq_chill::update_flow_settle(flow_settle[slot], link && flow, now_ms);",
            "limit_memory[slot] = d.limit_next;",
        ):
            self.assertIn(marker, YAML)

    def test_package_delegates_to_the_header(self) -> None:
        self.assertIn("oq_chill::coordinate_one(", YAML)
        self.assertIn("oq_chill::fleet_observe(", YAML)
        # The package consumes OpenQuatt's published state.
        for marker in (
            "id(oq_control_mode_code)",
            "id(heating_enable_selected)",
            "id(cooling_enable_selected)",
            "id(cooling_permitted_core)",
            "id(oq_strategy_heat_request_active)",
        ):
            self.assertIn(marker, YAML)
        # Thresholds and command construction never get inlined in the package.
        for marker in ("water_out_c <=", "water_out_c >=", "CommandMode::COOL"):
            self.assertNotIn(marker, YAML)

    def test_one_target_temperature_drives_both_modes(self) -> None:
        # Like the Quatt app: one target per unit (16-31 degC, the Chill's own range) used for
        # cooling and heating alike; out-of-range values restored from flash are pulled in on boot.
        for slot in ("1", "2"):
            block = YAML[YAML.index(f"id: oq_chill_setpoint_{slot}"):]
            block = block[:block.index("optimistic: true")]
            self.assertIn("min_value: 16", block)
            self.assertIn("max_value: 31", block)
            self.assertNotIn(f"oq_chill_cooling_setpoint_{slot}", YAML)
            self.assertNotIn(f"oq_chill_heating_setpoint_{slot}", YAML)
        self.assertIn("in.config.cooling_setpoint_c = setpoint;", YAML)
        self.assertIn("in.config.heating_setpoint_c = setpoint;", YAML)
        self.assertIn("setpoint->make_call().set_value(value < min_value ? min_value : max_value).perform();", YAML)

    def test_master_switch_reaches_every_decision(self) -> None:
        self.assertIn("bool support_enabled = true;", LOGIC)
        self.assertIn("decision.usable = in.support_enabled && usable(in.config, in.status);", LOGIC)
        self.assertIn("in.support_enabled = support;", YAML)

    def test_package_reads_but_never_writes_openquatt_state(self) -> None:
        for marker in (
            "id(oq_control_mode_code) =",
            "id(oq_cooling_demand_raw) =",
            "id(oq_heating_demand_filtered) =",
            "id(cooling_request_active).publish_state",
        ):
            self.assertNotIn(marker, YAML)
        # The cooling support request is the one value it feeds back, as an input only.
        self.assertEqual(YAML.count("id(oq_cooling_external_support_request) ="), 1)

    def test_heat_pump_help_is_a_read_only_status(self) -> None:
        safety = (ROOT / "openquatt/includes/control/oq_cooling_safety_logic.h").read_text()
        # Published for the overview from the final heat-pump requests, the heating reason and the
        # house's own cooling request; the logic lives in the header.
        self.assertIn('name: "Chill warmtepomphulp"', YAML)
        self.assertIn("inline HeatPumpHelp heat_pump_help(const HeatPumpHelpInput& in) {", LOGIC)
        self.assertIn("help_in.heat_pump_running = id(oq_actuator_hp1_req) > 0 || id(oq_actuator_hp2_req) > 0;", YAML)
        self.assertIn("help_in.heating_for_support = id(oq_request_reason).state == oq_heating_support::kRequestReason;",
                      YAML)
        self.assertIn("help_in.house_heating = heating_request;", YAML)
        self.assertIn("help_in.house_cooling = oq_cooling_safety::runtime().room_request();", YAML)
        self.assertIn("id(oq_chill_heat_pump_help).publish_state(", YAML)
        # Reads only: no request, reason or cooling state is written back.
        for marker in ("id(oq_actuator_hp1_req) =", "id(oq_actuator_hp2_req) =", "id(oq_request_reason).publish_state"):
            self.assertNotIn(marker, YAML)
        # The cooling side only remembers the room part it already computed.
        self.assertIn("room_request_ = room_request;", safety)
        self.assertIn("bool room_request() const { return room_request_; }", safety)

    def test_heating_keeps_priority_over_chill_cooling(self) -> None:
        # Cooling wins in base_control_mode, so a Chill must never request cooling while the
        # house asks for heat: the interlock blocks its cooling and the request is vetoed.
        self.assertIn("!in.heating_request", LOGIC)
        self.assertIn(
            "const bool support_veto = !support || heating_request || house_cold || !cooling_support_available ||\n"
            "                                    loop_support_heated;", YAML)
        self.assertIn("if (heating_support_state.active) {\n            loop_support_heated = true;", YAML)
        # In CM5 the heat request is replaced by the cooling demand, so a room check stands in.
        # While the loop cools (CM5) the strategy code is the cooling strategy's, so the room check
        # goes by heating enabled alone: it is what lets heating win back from Chill cooling.
        self.assertIn("oq_chill::update_house_cold(house_cold_latched, room_known && heating_enabled,", YAML)
        self.assertIn("(room_known || !id(cooling_room_request_required).state)", YAML)
        # Only a request the house may serve counts: with heating off, Power House can still
        # compute a heat request that nothing acts on, and it must not keep a Chill from cooling.
        self.assertIn(
            "const bool heating_enabled = id(oq_enabled).state && id(heating_enable_valid).has_state() &&\n"
            "                                       id(heating_enable_valid).state && id(heating_enable_selected).has_state() &&\n"
            "                                       id(heating_enable_selected).state;", YAML)
        self.assertIn("const bool heating_allowed = heating_enabled && (strategy == 2 || strategy == 3);", YAML)
        self.assertIn("const bool heating_request = heating_allowed && id(oq_strategy_heat_request_active);", YAML)

    def test_heat_assist_follows_the_strategy_heat_request(self) -> None:
        # Power House zeroes oq_heating_demand_filtered every tick, so heat-assist in Auto follows
        # the heat request both strategies publish.
        self.assertIn("in.heating_demand = heating_request;", YAML)
        self.assertNotIn("oq_heating_demand_filtered", YAML)

    def test_cooling_support_enters_the_regular_cooling_request(self) -> None:
        safety = (ROOT / "openquatt/includes/control/oq_cooling_safety_logic.h").read_text()
        globals_yaml = (ROOT / "openquatt/oq_cooling_safety.yaml").read_text()
        self.assertIn("id: oq_cooling_external_support_request, type: bool, restore_value: false", globals_yaml)
        # Only an extra request, and only while cooling is enabled; permissions stay downstream.
        self.assertIn("return room_request || external_support;", safety)
        self.assertIn("const bool external_support = id(oq_cooling_external_support_request) && "
                      "id(cooling_enable_selected).has_state() &&", safety)

    def test_heating_support_drives_heat_pumps_never_the_boiler(self) -> None:
        control = ROOT / "openquatt/includes/control"
        support = (control / "oq_heating_support_logic.h").read_text()
        strategy_yaml = (ROOT / "openquatt/oq_strategy_manager.yaml").read_text()
        supervisory = (control / "oq_supervisory_state_runtime.h").read_text()
        request = (control / "oq_thermal_request_runtime.h").read_text()
        # The Chill package publishes the request with a freshness stamp.
        for marker in ("id(oq_heating_external_support_request) = heating_support.requesting;",
                       "id(oq_heating_external_support_w) = heating_support.demand_w;",
                       "id(oq_heating_external_support_updated_ms) = now_ms != 0 ? now_ms : 1;",
                       "oq_heating_support::update(heating_support_state, heating_support_in)"):
            self.assertIn(marker, YAML)
        for name in ("oq_heating_external_support_request", "oq_heating_external_support_w",
                     "oq_heating_external_support_updated_ms"):
            self.assertIn(f"- id: {name}", strategy_yaml)
        # Cooling and heating support exclude each other.
        self.assertIn("support && heating_support_available && !support_request && !heating_after_cooling_wait;", YAML)
        # Never heats a loop the house cools, wants to cool or just cooled.
        self.assertIn("const bool heating_after_cooling_wait = loop_cooled || house_cooling;", YAML)
        self.assertIn("heating_support_in.max_supply_c =", YAML)
        # Support goes by a live loop reading: OpenQuatt's supply while its flow is live, else the
        # coldest water entering a unit with settled flow (its pump stands still in CM0).
        self.assertIn("oq_chill::support_loop_reading(loop_memory.live, id(oq_system_supply_temp).state, coldest_water_in);",
                      YAML)
        self.assertIn("heating_support_in.reading_from_unit = support_loop.from_unit;", YAML)
        # Only a usable unit set to heat counts, decided after its coordination.
        collect = "if (d.usable && d.heating_mode && in.water_settled && std::isfinite(water_in) &&"
        self.assertIn(collect, YAML)
        self.assertLess(YAML.index("const oq_chill::ChillDecision d = oq_chill::coordinate_one(in);"), YAML.index(collect))
        self.assertLess(YAML.index(collect), YAML.index("heating_support_in.supply_c = support_loop.c;"))
        # No supply reading at all is no reading; the house start needs OpenQuatt's own supply.
        self.assertIn("if (!isfinite(supply_c)) return {};", LOGIC)
        support_logic = (ROOT / "openquatt/includes/control/oq_heating_support_logic.h").read_text()
        self.assertIn("in.house_demand && !in.reading_from_unit && in.supply_c <= house_start_c", support_logic)
        # It needs a heating strategy and heating allowed.
        self.assertIn("const bool heating_support_available = heating_allowed;", YAML)
        # Only the heat pumps follow it: it never feeds the strategy heat request or power the
        # boiler acts on, and no boiler code reads it.
        request_names = ("oq_heating_external_support_request", "oq_heating_external_support_w",
                         "oq_heating_external_support_updated_ms")
        readers = [path for path in control.rglob("*.h") if any(n in path.read_text() for n in request_names)]
        self.assertEqual(sorted(p.name for p in readers),
                         ["oq_supervisory_state_runtime.h", "oq_thermal_request_runtime.h"])
        for path in (ROOT / "openquatt/includes").rglob("*.h"):
            text = path.read_text()
            if any(n in text for n in request_names):
                self.assertNotIn("oq_strategy_heat_request_active) =", text, path.name)
                self.assertNotIn("oq_strategy_requested_power_w) =", text, path.name)
        for path in (ROOT / "openquatt/includes/boiler").rglob("*.h"):
            self.assertNotIn("oq_heating_external_support", path.read_text(), path.name)
        boiler_dispatch = (control / "oq_boiler_dispatch_runtime.h").read_text()
        self.assertIn("in.heat_request = id(oq_strategy_heat_request_active);", boiler_dispatch)
        self.assertNotIn("external_support", boiler_dispatch)
        # Supervisory: joins past the low-load gate, before the heating enable gate and the
        # rest of the heating protections.
        joined = "bool heating_req = house_heating_request || external_heating_support;"
        self.assertIn(joined, supervisory)
        self.assertLess(supervisory.index(joined), supervisory.index("oq_hp_supervisory::apply_heating_enable_gate("))
        self.assertIn("oq_heating_support::request_current(id(oq_heating_external_support_request),", supervisory)
        self.assertIn("heating_strategy_active && openquatt_enabled && !boiler_only_selected && support_hp_present &&", supervisory)
        # A missed poll (SUSPECT) does not end support; a confirmed link loss or fault does.
        self.assertIn("!incident.confirmed_link_loss_active &&", supervisory)
        self.assertIn("if (external_support_only && desired_local == 3) desired_local = 2;", supervisory)
        # Support alone never enters a boiler mode: fallback, cold-start assist and CM3 see only
        # the house request.
        self.assertIn("const bool external_support_only = external_heating_support && !house_heating_request;",
                      supervisory)
        self.assertIn("fallback_inputs.heating_demand = heating_req && !external_support_only;", supervisory)
        self.assertIn("cold_start.auxiliary_assist_recommended && !external_support_only &&", supervisory)
        self.assertIn("power_house_low_load_hold_hp == 0 && !external_support_only) {", supervisory)
        # Thermal request: only in heating, only while the strategy asks nothing, and before
        # hard stops, start blocks and minimum runtime.
        override = "this->apply_external_heating_support_(config.now_ms, lead_is_hp1, frequency, request);"
        self.assertIn("if (!mode.cooling && hold_hp == 0)\n      " + override, request)
        self.assertLess(request.index(override), request.index("const bool hard_stop = id(oq_water_temp_hard_trip_active)"))
        self.assertIn("if (request.hp1_level != 0 || request.hp2_level != 0) return;", request)
        self.assertIn("request.reason = oq_heating_support::kRequestReason;", request)
        self.assertIn('constexpr const char* kRequestReason = "external_heating_support";', support)
        # The support logic itself stays bounded and fails closed.
        self.assertIn("if (!in.allowed || in.heating_units == 0 || !isfinite(in.supply_c)) {", support)
        self.assertIn("if (demand_w > kMaximumDemandW) demand_w = kMaximumDemandW;", support)

    def test_power_house_ignores_support_only_runs(self) -> None:
        control = ROOT / "openquatt/includes/control"
        request = (control / "oq_thermal_request_runtime.h").read_text()
        power_house = (control / "oq_power_house_runtime.h").read_text()
        strategy_yaml = (ROOT / "openquatt/oq_strategy_manager.yaml").read_text()
        self.assertIn("- id: oq_heating_external_support_run", strategy_yaml)
        # The thermal request marks a run as support's while the heat pump(s) heat for it alone,
        # and hands it to the house only once the house's own request passed the low-load gate
        # (a request below it, the low-load hold or a minimum runtime keep the owner).
        strategy_levels = "const bool strategy_levels = request.hp1_level != 0 || request.hp2_level != 0;"
        self.assertIn(strategy_levels, request)
        self.assertLess(request.index(strategy_levels), request.index("if (hold_hp != 0) {"))
        self.assertIn(
            "if (mode.cooling || (hp1_level == 0 && hp2_level == 0))\n"
            "      id(oq_heating_external_support_run) = false;\n"
            "    else if (supervisory.house_heating_request() && strategy_levels)\n"
            "      id(oq_heating_external_support_run) = false;\n"
            "    else if (support_levels || supervisory.external_support_only())\n"
            "      id(oq_heating_external_support_run) = true;", request)
        self.assertIn("if (hp1_level == 0 && hp2_level == 0) id(oq_heating_external_support_run) = false;", request)
        supervisory = (control / "oq_supervisory_state_runtime.h").read_text()
        self.assertIn(
            "const bool house_heating_request = boiler_only_selected ? heating_req_raw : low_load.heating_request;",
            supervisory,
        )
        self.assertIn("this->house_heating_request_ = house_heating_request;", supervisory)
        # Kept across a restart, so a run that boot-resume adopts stays support's.
        block = strategy_yaml.split("- id: oq_heating_external_support_run")[1].split("- id:")[0]
        self.assertIn("restore_value: true", block)
        # Power House reads only that mark: such a run is no house run, so it cannot arm the run
        # extension, a comfort stop or a fast-start floor.
        self.assertIn("const bool support_run = id(oq_heating_external_support_run);", power_house)
        self.assertIn("support_run ? 0", power_house)
        self.assertIn("const bool run_cycle_active = !support_run && (applied_total > 0 ||", power_house)
        for name in ("oq_heating_external_support_request", "oq_heating_external_support_w"):
            self.assertNotIn(name, power_house)

    def test_every_chill_entity_starts_disabled_in_home_assistant(self) -> None:
        # Most installations have no Chill (issue #1047): Home Assistant registers every Chill
        # entity disabled, and an owner enables the ones they use. The web app ignores the flag.
        transport = (ROOT / "openquatt/oq_chill_transport.yaml").read_text()
        for path, text in (("oq_chill_coordination.yaml", YAML), ("oq_chill_transport.yaml", transport)):
            lines = text.splitlines()
            names = [i for i, line in enumerate(lines) if line.lstrip().startswith('name: "Chill')]
            self.assertTrue(names, path)
            for i in names:
                indent = lines[i][: len(lines[i]) - len(lines[i].lstrip())]
                block = []
                for line in lines[i + 1 :]:
                    if not line.strip() or line[len(indent) :].startswith(" "):
                        continue
                    if not line.startswith(indent) or line[len(indent) :].startswith("-"):
                        break
                    block.append(line.strip())
                self.assertIn("disabled_by_default: true", block, f"{path}: {lines[i].strip()}")

    def test_startup_sound_options_are_the_protocol_keys(self) -> None:
        # The select options travel as kStartupSounds ids: a key the header does not know would
        # silently keep the controller's own sound.
        import re

        header = (ROOT / "openquatt/includes/control/oq_chill_link_logic.h").read_text()
        table = header[header.index("constexpr StartupSound kStartupSounds[] = {") :]
        table = table[: table.index("};")]
        keys = re.findall(r'\{(?:\w+), "([^"]+)"\}', table)
        self.assertIn("dansje", keys)
        for slot in (1, 2):
            block = YAML[YAML.index(f"id: oq_chill_startup_sound_{slot}") :]
            block = block[: block.index("initial_option:")]
            options = re.findall(r'^      - "([^"]+)"$', block, re.M)
            # The first option keeps the controller's own choice: it is not a protocol key.
            self.assertEqual(options, ["zoals op de controller", *keys], f"slot {slot}")
            self.assertIn('initial_option: "zoals op de controller"', YAML[YAML.index(f"id: oq_chill_startup_sound_{slot}") :])


if __name__ == "__main__":
    unittest.main()
