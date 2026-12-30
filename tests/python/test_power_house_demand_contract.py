import pathlib, unittest
ROOT = pathlib.Path(__file__).resolve().parents[2]
YAML = (ROOT / "openquatt/oq_power_house_strategy.yaml").read_text()
RUNTIME = (ROOT / "openquatt/includes/control/oq_power_house_runtime.h").read_text()
DISPATCH_RUNTIME = (ROOT / "openquatt/includes/control/oq_power_house_dispatch_runtime.h").read_text()
DISPATCH_LOGIC = (ROOT / "openquatt/includes/control/oq_power_house_dispatch_logic.h").read_text()
RUN_EXTENSION_LOGIC = (ROOT / "openquatt/includes/control/oq_power_house_run_extension_logic.h").read_text()
class PowerHouseDemandContractTest(unittest.TestCase):
    def test_response_profile_ramp_entities_allow_240_minutes(self):
        rise = YAML.split("id: ph_demand_rise_time_min", 1)[1].split("  - platform:", 1)[0]
        fall = YAML.split("id: ph_demand_fall_time_min", 1)[1].split("  - platform:", 1)[0]
        self.assertIn("max_value: 240", rise)
        self.assertIn("max_value: 240", fall)

    def test_missing_compressor_feedback_does_not_disable_dispatch_model(self):
        gate = DISPATCH_RUNTIME.split("result.dispatch_input.performance_valid =", 2)[2].split(";", 1)[0]
        self.assertNotIn("feedback[", gate)
        self.assertIn("!active_model_missing", gate)
        self.assertIn("any_servable_candidate", gate)

    def test_infeasible_current_pair_leaves_valid_alternatives_available(self):
        missing = DISPATCH_RUNTIME.split("const bool active_model_missing =", 1)[1].split(";", 1)[0]
        self.assertNotIn("current_power", missing)
        settling = RUNTIME.split("const bool may_settle =", 1)[1].split(";", 1)[0]
        self.assertIn("current_power.valid()", settling)

    def test_watt_request_reaches_dispatch_without_normalized_control(self) -> None:
        core = (ROOT / "openquatt/includes/control/oq_power_house_demand_logic.h").read_text()
        for source in (core, RUNTIME, DISPATCH_LOGIC):
            for marker in ("raw_demand", "capped_demand", "demand_level", "power_capped_request_w"):
                self.assertNotIn(marker, source)
        self.assertNotIn("config.demand_max_f", RUNTIME)
        self.assertNotIn("id(oq_power_cap_f)", RUNTIME)
        self.assertIn("request_limit_w(demand_input.rated_w)", RUNTIME)
        self.assertIn("limit_request_w(requested_w, request_limit_w)", RUNTIME)
        self.assertIn("dispatch_input.requested_w = requested_w;", RUNTIME)
        self.assertIn("std::isfinite(requested_w) && requested_w > 0.0f", RUNTIME)
        learning = (ROOT / "openquatt/includes/control/oq_ph_learning_runtime.h").read_text()
        self.assertIn("oq_supervisory_power::request_limit_active(", learning)

    def test_defrost_floor_threshold_keeps_the_legacy_strict_boundary(self) -> None:
        self.assertIn("if (recovery_floor_active || run_ext_decision.floor_active)", RUNTIME)
        self.assertIn("demand_input.rated_w * config.defrost_comp_floor_min_house_fraction", RUNTIME)
        self.assertIn("dispatch_tuning.defrost_boost_min_exclusive = true;", RUNTIME)
        self.assertIn("roundf(${oq_defrost_comp_min_f}) - 1.0f", YAML)
        self.assertIn("roundf(${oq_defrost_comp_min_f}) - 0.5f", YAML)

    def test_compressor_response_learning_releases_after_cold_start(self) -> None:
        # session_active remains true throughout a normal heating request.
        # Only the transient sampling/assist/blocked state may suppress learning.
        capture = RUNTIME.split("const bool may_learn =", 1)[1].split("const auto snapshot =", 1)[0]
        self.assertNotIn("oq_cold_start_session_active", capture)
        for state in ("oq_cold_start_pending", "oq_cold_start_hp_blocked", "oq_cold_start_assist_active"):
            self.assertIn(f"!id({state})", capture)

    def test_compressor_response_receipt_age_uses_source_clock(self) -> None:
        capture = RUNTIME.split("const auto snapshot = this->compressor_feedback_", 1)[1].split("if (snapshot.response_changed)", 1)[0]
        self.assertIn("receipt_now - raw.compressor_frequency.received_ms", capture)
        self.assertNotIn("now_ms - raw.compressor_frequency.received_ms", capture)

    def test_demand_delegates_to_runtime(self) -> None:
        yaml = YAML
        text = RUNTIME
        positions = [text.index(marker) for marker in ("observe_protection(", "decide_cadence(", "decide_startup_demand(", "decide_dispatch(")]
        self.assertEqual(positions, sorted(positions))
        self.assertIn("id(oq_ph_request_last_loop_ms) = now_ms == 0 ? UINT32_MAX : now_ms;", text)
        self.assertIn("oq_power_house_runtime::runtime().tick", yaml)
        self.assertIn("oq_ph_demand_loop_s", yaml)
        self.assertIn("oq_hp_water_temp_stale_s", yaml)
        self.assertIn("select_performance_supply(", text)
        self.assertIn("hp1_water_out_temp_last_update_ms", text)
        self.assertIn("hp2_water_out_temp_last_update_ms", text)
        self.assertIn("config.hp_water_temp_stale_ms", text)
        self.assertIn("select_performance_supply(", DISPATCH_LOGIC)
        for marker, source in (
            ("hp.stop_inhibited =", DISPATCH_RUNTIME),
            ("candidate.previous_applied_level > 0 && !candidate.must_stop", DISPATCH_RUNTIME),
            ("min_runtime_window_active(", DISPATCH_RUNTIME),
        ):
            self.assertIn(marker, source)
        # #608 run extension: base house need stays apart from effective HP target.
        self.assertIn("oq_power_house_run_extension::evaluate(", text)
        self.assertIn("run_ext_input.inputs_valid = demand.valid && room_inputs_valid;", text)
        self.assertIn("id(oq_ph_run_ext_state_code) = 0;", text)
        self.assertIn("house_deficit_w", text)
        self.assertIn("base_requested_w", text)
        # Optional switch, on by default so the always-on behaviour stays the default.
        switch = yaml.split("id: ph_run_extension_enabled", 1)[1].split("select:", 1)[0]
        self.assertIn("restore_mode: RESTORE_DEFAULT_ON", switch)
        # A different name than the pre-v0.59 switch keeps a stored OFF from being restored.
        self.assertIn('name: "Power House run extension enabled"', switch)
        self.assertIn("run_ext_input.enabled = id(ph_run_extension_enabled).state;", text)
        self.assertIn("ph_run_extension_stop_margin_c", yaml)
        self.assertIn("ph_run_extension_restart_cooldown_c", yaml)
        self.assertIn("id(ph_run_extension_restart_cooldown_c).state, room_resume_delta_c", text)
        cooldown = yaml.split("id: ph_run_extension_restart_cooldown_c", 1)[1].split("text_sensor:", 1)[0]
        for marker in ("restore_value: true", "disabled_by_default: true", "initial_value: ${oq_ph_run_extension_restart_hysteresis_c}", "min_value: 0.1", "max_value: 3.0"):
            self.assertIn(marker, cooldown)
        self.assertIn("oq_ph_run_extension_status", yaml)
        self.assertIn("enum class Phase", RUN_EXTENSION_LOGIC)
        self.assertIn("WAIT_WARM_RESTART", RUN_EXTENSION_LOGIC)
        self.assertIn("compute_house_deficit_w(", text)
        # Review #726: topology-optimizer hold is not a #608 run right.
        self.assertNotIn("topology_hold_active", text)
        for marker in ("filter_demand(", "oq_demand_filter_ramp_up", "now_ms > id(oq_ph_request_last_loop_ms)", "fminf(requested_w", "struct DuoCandidate"):
            self.assertNotIn(marker, text)
            self.assertNotIn(marker, yaml)

    def test_boot_restore_cannot_reintroduce_warmup_comfort_memory(self) -> None:
        # Restoring after the warmup reset would feed saved comfort memory into
        # the current demand calculation, even if demand.next is cleared later.
        text = RUNTIME
        restore = text.index("take_power_house_resume(&saved)")
        clear = text.index("if (warming || this->was_warming_) this->demand_state_.comfort_memory_c = 0.0f;")
        calculate = text.index("oq_power_house::decide_startup_demand(")
        self.assertLess(restore, clear)
        self.assertLess(clear, calculate)
        self.assertIn("if (warming) demand.next.comfort_memory_c = 0.0f;", text)

    def test_warmup_hp_slew_cannot_feed_house_history_or_boiler_deficit(self) -> None:
        text = RUNTIME
        capture = text.index("const auto previous_demand_state = this->demand_state_;")
        calculate = text.index("const auto hp_demand = oq_power_house::decide_demand(")
        commit = text.index("this->demand_state_ = demand.next;")
        self.assertLess(capture, calculate)
        self.assertLess(calculate, commit)
        self.assertNotIn("this->demand_state_ = hp_demand.next", text)
        warmup_policy = (ROOT / "openquatt/includes/control/oq_power_house_warmup_policy.h").read_text()
        self.assertIn("output.fast_floor_w = output.house_requested_w;", warmup_policy)
        self.assertIn("this->fast_floor_w_ = recovery_floor.fast_floor_w;", text)
        self.assertIn("limit_request_w(house_requested_w, request_limit_w)", text)
        self.assertNotIn("house_raw_demand", text)
        self.assertIn("std::isfinite(this->warmup_request_w_) ? NAN : dispatch.deficit_w", text)
        self.assertIn("warming && !demand.external && dispatch_input.performance_valid", text)
        self.assertIn("this->warmup_request_w_ = NAN;", text)

    def test_warmup_snapshot_uses_hp_demand_contributions(self) -> None:
        text = RUNTIME
        snapshot_start = text.index("esphome::openquatt_entities::PowerHouseRequestSnapshot snapshot;")
        snapshot = text[snapshot_start:text.index("id(oq_entities).publish_power_house_snapshot(snapshot);", snapshot_start)]
        self.assertIn("auto request_contributions = demand.contributions;", text)
        self.assertIn("request_contributions = hp_demand.contributions;", text)
        for field in ("modelled_base_w", "selected_feedforward_w", "room_feedback_w", "room_proportional_w",
                      "room_integrating_w", "adaptive_w"):
            self.assertIn(f"snapshot.{field} = request_contributions.{field};", snapshot)
        self.assertIn("snapshot.composed_w = snapshot.selected_feedforward_w + snapshot.room_feedback_w + snapshot.adaptive_w;",
                      snapshot)

    def test_startup_wait_clears_shared_outputs_before_adopting_demand(self) -> None:
        text = RUNTIME
        self.assertLess(text.index("decide_startup_demand("), text.index("this->demand_state_ = demand.next;"))
        self.assertLess(text.index("this->publish_startup_wait_("), text.index("this->demand_state_ = demand.next;"))
        wait_start = text.index("void publish_startup_wait_(")
        wait_end = text.index("template <typename T>", wait_start)
        wait = text[wait_start:wait_end]
        for marker in ("oq_ph_request_hp1_level", "oq_ph_request_hp2_level", "oq_demand_raw",
                       "oq_strategy_requested_power_w", "oq_strategy_heat_request_active) = false",
                       "oq_strategy_output_valid) = false", "waiting_inputs", "input_timeout"):
            self.assertIn(marker, wait)
        reset = text[text.index("void reset()"):text.index("std::string run_extension_status()")]
        self.assertNotIn("startup_phase_", reset)
