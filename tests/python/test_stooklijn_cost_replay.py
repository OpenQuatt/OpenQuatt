import csv
import io
from pathlib import Path
import subprocess
import tempfile
import unittest

from tests.support.cpp import COMPILE_TIMEOUT_SECONDS, RUN_TIMEOUT_SECONDS, compiler_command


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "scripts/stooklijn_cost_replay.cpp"
FIXTURE = ROOT / "tests/fixtures/stooklijn_cost_replay.tsv"
TARIFF_FIXTURE = ROOT / "tests/fixtures/stooklijn_tariff_contract.tsv"
QUARTER = 1_796_252_400


class StooklijnCostReplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.directory = Path(temp.name)
        cls.replay_bin = cls.directory / "stooklijn_cost_replay"
        subprocess.run(
            [*compiler_command("-I", str(ROOT)), str(SOURCE), "-o", str(cls.replay_bin)],
            cwd=ROOT, timeout=COMPILE_TIMEOUT_SECONDS, check=True,
        )
        cls.fixture = FIXTURE.read_text(encoding="utf-8")
        reader = csv.DictReader(io.StringIO(cls.fixture), delimiter="\t")
        cls.inputs = {row["case"]: row for row in reader}
        cls.fields = reader.fieldnames
        cls.tariff_fixture = TARIFF_FIXTURE.read_text(encoding="utf-8")
        tariff_reader = csv.DictReader(io.StringIO(cls.tariff_fixture), delimiter="\t")
        cls.tariffs = {row["profile"]: row for row in tariff_reader}
        cls.tariff_fields = tariff_reader.fieldnames

    def run_replay(self, text, tariff_path=TARIFF_FIXTURE):
        return subprocess.run(
            [self.replay_bin, tariff_path], input=text, capture_output=True, text=True, cwd=self.directory,
            timeout=RUN_TIMEOUT_SECONDS,
        )

    def report(self, text, tariff_text=None):
        if tariff_text is None:
            result = self.run_replay(text)
        else:
            with tempfile.TemporaryDirectory() as work:
                path = Path(work) / "tariff_fixture.tsv"
                path.write_text(tariff_text, encoding="utf-8")
                result = self.run_replay(text, path)
        self.assertEqual(result.returncode, 0, result.stderr)
        return {row.pop("case"): row for row in csv.DictReader(io.StringIO(result.stdout), delimiter="\t")}

    @staticmethod
    def tsv(fields, rows):
        text = io.StringIO()
        writer = csv.DictWriter(text, fieldnames=fields, delimiter="\t")
        writer.writeheader()
        writer.writerows(rows)
        return text.getvalue()

    def one_case(self, name, *, rates=None, **changes):
        row = {**self.inputs[name], **changes}
        tariff_text = None
        if rates is not None:
            updated = {**self.tariffs[row["tariff_profile"]], **rates}
            tariff_text = self.tsv(self.tariff_fields, [updated])
        return self.report(self.tsv(self.fields, [row]), tariff_text)[row["case"]]

    def test_supply_target_reverses_the_choice_at_equal_heat(self):
        report = self.report(self.fixture)
        self.assertEqual(self.inputs["a7w35"]["outside_c"], self.inputs["a7w55"]["outside_c"])
        self.assertEqual(self.inputs["a7w35"]["load_w"], self.inputs["a7w55"]["load_w"])
        self.assertEqual(self.inputs["a7w35"]["tariff_profile"], self.inputs["a7w55"]["tariff_profile"])
        self.assertEqual(report["a7w35"]["lower_cost_source"], "heat_pump")
        self.assertEqual(report["a7w55"]["lower_cost_source"], "boiler")
        for case, expected_cop in (("a7w35", 4.73203), ("a7w55", 2.68231)):
            row = report[case]
            self.assertEqual(row["status"], "synthetic_comparison")
            self.assertEqual(row["hp_stage"], "solo")
            self.assertAlmostEqual(float(row["cop"]), expected_cop, places=4)
            self.assertAlmostEqual(float(row["hp_eur_per_kwh_heat"]), 0.32 / expected_cop, places=6)
        self.assertLess(float(report["a7w35"]["hp_cost_high"]), float(report["a7w35"]["boiler_cost_low"]))
        self.assertLess(float(report["a7w55"]["boiler_cost_high"]), float(report["a7w55"]["hp_cost_low"]))

    def test_boiler_observations_and_steady_recovery_use_hypothetical_hp(self):
        report = self.report(self.fixture)
        self.assertEqual(report["boiler_w35"], report["a7w35"])
        self.assertEqual(report["boiler_recovery"], report["a7w35"])
        self.assertEqual(report["boiler_external_w55"], report["a7w55"])
        self.assertEqual(report["boiler_startup"]["status"], "unsupported_regime")
        self.assertEqual(set(self.directory.iterdir()), {self.replay_bin})
        self.assertEqual(FIXTURE.read_text(encoding="utf-8"), self.fixture)
        self.assertEqual(TARIFF_FIXTURE.read_text(encoding="utf-8"), self.tariff_fixture)

    def test_model_staging_and_water_flow(self):
        report = self.report(self.fixture)
        self.assertEqual(report["duo_v15"]["hp_stage"], "duo")
        self.assertAlmostEqual(float(report["duo_v15"]["cop"]), 4.7977, places=4)
        self.assertEqual(report["duo_v2"]["hp_stage"], "duo")
        self.assertAlmostEqual(float(report["duo_v2"]["cop"]), 3.99444, places=4)
        self.assertEqual(report["solo_v2"]["hp_stage"], "solo")
        self.assertAlmostEqual(float(report["solo_v2"]["cop"]), 4.80043, places=4)
        self.assertEqual(self.one_case("duo_v2", rates={"gas_eur_m3": "0.9669"})["lower_cost_source"], "heat_pump")
        self.assertEqual(self.one_case("duo_v2", flow_lph="-")["status"], "missing_duo_flow")
        self.assertEqual(self.one_case("duo_v2", flow_lph="299")["status"], "missing_duo_flow")
        self.assertEqual(self.one_case("duo_v15", effective_target_c="25")["status"],
                         "unsupported_load_or_temperature")
        self.assertEqual(self.one_case("solo_v2", odu2="none", odu2_last_ref_level="-"), report["solo_v2"])

    def test_close_costs_and_uncertain_solo_choice_have_no_direction(self):
        close = self.one_case("overlapping_costs")
        self.assertEqual(close["status"], "overlapping_costs")
        self.assertEqual(close["lower_cost_source"], "-")
        self.assertEqual(close["hp_stage"], "solo")
        self.assertEqual(self.one_case("duo_v2")["lower_cost_source"], "-")

        mixed = self.one_case(
            "a7w55", odu2="V2-new", odu2_last_ref_level="7",
            rates={"gas_eur_m3": "0.95811"}, relative_cost_error="0.03",
        )
        self.assertEqual(mixed["status"], "overlapping_costs")
        self.assertEqual(mixed["lower_cost_source"], "-")
        self.assertLess(float(mixed["hp_cost_low"]), float(mixed["boiler_cost_high"]))
        self.assertGreater(float(mixed["hp_cost_high"]), float(mixed["boiler_cost_low"]))

    def test_no_extrapolation_or_capacity_from_masked_points(self):
        for case, changes in (
            ("out_of_domain", {}),
            ("cold_low_supply", {}),
            ("a7w35", {"outside_c": "12.0000001"}),
            ("a7w55", {"effective_target_c": "55.0000001"}),
            ("a7w35", {"load_w": "1500"}),
            ("a7w35", {"load_w": "10000"}),
            ("a7w55", {"load_w": "4600"}),
            ("duo_v2", {"odu1_last_ref_level": "10", "odu2_last_ref_level": "10"}),
            ("solo_v2", {"effective_target_c": "71"}),
            ("solo_v2", {"effective_target_c": "17"}),
        ):
            with self.subTest(case=case, changes=changes):
                result = self.one_case(case, **changes)
                self.assertEqual(result["status"], "unsupported_load_or_temperature")
                self.assertEqual(result["lower_cost_source"], "-")
                self.assertEqual(result["cop"], "-")

    def test_missing_evidence_and_unstable_regimes_fail_closed(self):
        for changes in ({"evidence": "low"}, {"evidence": "insufficient"}, {"evidence": "invalid"},
                        {"evidence": "field"}, {"evidence": ""}, {"target_source": "stale"},
                        {"actual_source": "unknown"}):
            with self.subTest(changes=changes):
                result = self.one_case("boiler_external_w55", **changes)
                self.assertEqual(result["status"], "low_confidence")
                self.assertEqual(result["lower_cost_source"], "-")
        for regime in ("defrost", "cycling", "recovery", "no_heat", "tapwater", "source_transition", "limited"):
            result = self.one_case("boiler_external_w55", regime=regime)
            self.assertEqual(result["status"], "unsupported_regime")
            self.assertEqual(result["lower_cost_source"], "-")

    def test_invalid_inputs_and_negative_marginal_electricity(self):
        for changes in (
            {"load_w": "0"}, {"outside_c": "NaN"}, {"effective_target_c": "7abc"},
            {"evaluated_at_epoch": "0"}, {"evaluated_at_epoch": "4294967296"},
            {"relative_cost_error": "0"}, {"relative_cost_error": "1"},
            {"odu1_last_ref_level": "7.5"}, {"odu2_last_ref_level": "7"},
        ):
            with self.subTest(changes=changes):
                row = self.one_case("a7w35", **changes)
                self.assertEqual(row["status"], "invalid_inputs")
                self.assertEqual(row["lower_cost_source"], "-")
        for changes in ({"odu1": "unknown"}, {"odu2": "unknown", "odu2_last_ref_level": "7"}):
            self.assertEqual(self.one_case("a7w35", **changes)["status"], "unknown_odu")
        negative = self.one_case("a7w55", rates={
            "source": "dynamic", "electricity_eur_kwh": "-0.25",
            "price_epoch": str(QUARTER), "contract_extras_eur_kwh": "0.01",
        })
        self.assertEqual(negative["lower_cost_source"], "heat_pump")
        self.assertLess(float(negative["hp_cost_low"]), float(negative["hp_cost_high"]))
        self.assertLess(float(negative["hp_cost_high"]), 0.0)

    def test_invalid_fixture_returns_nonzero(self):
        header = self.fixture.splitlines()[0]
        for text in ("", "bad header\n", f"{header}\n", f"{header}\nshort\trow\n"):
            with self.subTest(text=text):
                self.assertEqual(self.run_replay(text).returncode, 2)

    def test_missing_and_disabled_tariffs_fail_closed(self):
        for rates in (
            {"source": "disabled"}, {"electricity_eur_kwh": ""}, {"electricity_eur_kwh": "0x1"},
            {"electricity_eur_kwh": "1e308"}, {"electricity_eur_kwh": "1e-50"}, {"electricity_eur_kwh": "0"},
            {"gas_eur_m3": ""}, {"gas_eur_m3": "0"}, {"gas_eur_m3": "25.01"},
        ):
            with self.subTest(rates=rates):
                row = self.one_case("a7w35", rates=rates)
                self.assertEqual(row["status"], "missing_tariff")
                self.assertEqual(row["lower_cost_source"], "-")
                self.assertEqual(row["cop"], "-")
        row = self.one_case("a7w35", tariff_profile="absent")
        self.assertEqual(row["status"], "missing_tariff")
        self.assertEqual(row["lower_cost_source"], "-")

    def test_dynamic_quote_does_not_survive_the_quarter_boundary(self):
        dynamic = {**self.tariffs["baseline"], "source": "dynamic", "electricity_eur_kwh": "0.10",
                   "price_epoch": str(QUARTER + 20), "contract_extras_eur_kwh": "0.199"}
        cases = [
            {**self.inputs["a7w35"], "case": label, "evaluated_at_epoch": str(epoch)}
            for label, epoch in (("current_w35", QUARTER), ("last_second", QUARTER + 899),
                                 ("expired", QUARTER + 900), ("future", QUARTER - 1))
        ]
        cases.insert(1, {**self.inputs["a7w55"], "case": "current_w55", "evaluated_at_epoch": str(QUARTER)})
        report = self.report(self.tsv(self.fields, cases), self.tsv(self.tariff_fields, [dynamic]))
        self.assertEqual(report["current_w35"]["lower_cost_source"], "heat_pump")
        self.assertEqual(report["current_w55"]["lower_cost_source"], "boiler")
        self.assertEqual(report["last_second"], report["current_w35"])
        for case in ("expired", "future"):
            self.assertEqual(report[case]["status"], "tariff_not_current")
            self.assertEqual(report[case]["lower_cost_source"], "-")

    def test_tariff_band_is_preserved_and_unknown_tax_is_withheld(self):
        rates = {"source": "dynamic", "electricity_eur_kwh": "0.156324",
                 "price_epoch": str(QUARTER), "contract_extras_eur_kwh": "0", "gas_eur_m3": "0.64167"}
        bounded = self.one_case("a7w35", rates=rates, relative_cost_error="0.03")
        self.assertEqual(bounded["status"], "overlapping_costs")
        self.assertEqual(bounded["lower_cost_source"], "-")
        self.assertGreater(float(bounded["hp_cost_high"]), float(bounded["boiler_cost_low"]))
        fixed = self.one_case("a7w35", rates={"gas_eur_m3": "0.64167"}, relative_cost_error="0.03")
        self.assertEqual(fixed["lower_cost_source"], "heat_pump")

        # Both known tax years can use the shared supplier fee range.
        for year_start in ("1767222000", "1798758000"):
            row = self.one_case("a7w35", rates={**rates, "price_epoch": year_start}, evaluated_at_epoch=year_start)
            self.assertLess(float(row["hp_cost_low"]), float(row["hp_cost_high"]))
        unknown = self.one_case("a7w35", rates={**rates, "price_epoch": "1830294000"},
                                evaluated_at_epoch="1830294000")
        self.assertEqual(unknown["status"], "missing_tariff")
        self.assertEqual(unknown["lower_cost_source"], "-")

    def test_duplicate_tariff_profile_is_rejected_without_output(self):
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "duplicates.tsv"
            row = self.tariffs["baseline"]
            path.write_text(self.tsv(self.tariff_fields, [row, row]), encoding="utf-8")
            result = self.run_replay(self.fixture, path)
        self.assertEqual(result.returncode, 2)
        self.assertEqual(result.stdout, "")

    def test_controller_entrypoint_only_publishes_advice(self):
        packages = (ROOT / "openquatt/packages/20_strategies.yaml").read_text(encoding="utf-8")
        self.assertIn("oq_stooklijn_cost_advice: !include ../oq_stooklijn_cost_advice.yaml", packages)
        package = (ROOT / "openquatt/oq_stooklijn_cost_advice.yaml").read_text(encoding="utf-8")
        self.assertIn('name: "Heating curve cost advice"', package)
        self.assertIn("oq_stooklijn_cost::runtime().update(", package)
        self.assertNotRegex(package, r"(?m)^(switch|number|select|script|globals|button|output):")

        runtime = (ROOT / "openquatt/includes/performance/oq_stooklijn_cost_runtime.h").read_text(encoding="utf-8")
        self.assertIn("id(oq_strategy_active_code) != 2", runtime)
        self.assertIn("id(oq_strategy_supply_target_temp)", runtime)
        self.assertIn('id(oq_boiler_history_fuel).current_option() != "Gas"', runtime)
        self.assertIn("tariffs::runtime().current_price(", runtime)
        self.assertNotIn("market_preview", runtime)
        self.assertIn("sources.system_supply_receipt()", runtime)
        self.assertIn("compare(load.watts,", runtime)
        self.assertNotRegex(runtime, r"id\([^)]*\)\s*(?:\.[\w.]+\s*)?=(?!=)")
        self.assertNotRegex(runtime, r"\b(make_call|perform|publish_state|turn_on|turn_off)\s*\(")


if __name__ == "__main__":
    unittest.main()
