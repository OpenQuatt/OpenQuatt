"""Run Power House defrost recovery from the openquatt-emulator checkout.

Set PYTHONPATH to the emulator checkout and pass the matching Q factory image.
"""
import argparse
from functools import partial
from pathlib import Path

from scripts.native_spi import run as runner
from scripts.native_spi.dynamics import at_least, near, value
from scripts.native_spi.lowflow import Lowflow
from scripts.native_spi.power_house import PowerHouse

SWITCH = "Power House - Defrost recovery"
DAY_MAX = "Day max frequency"


class DefrostRecovery(PowerHouse):
    settings = tuple(
        row for row in PowerHouse.settings
        if row[1] not in ("Quatt Hybrid version", "Power House response profile",
                          "api_input_room_temperature", "Outdoor Unit Flow Mode")
    ) + (
        ("select", "Quatt Hybrid version", "V1.5"),
        ("select", "Power House response profile", "Responsive"),
        ("number", "Power House temperature reaction", 0),
        ("number", "api_input_room_temperature", 21),
        ("switch", SWITCH, True),
    )

    def __init__(self, thermostat, fleet, units):
        super().__init__(thermostat, fleet)
        self.units = units
        self.demand = 3200 if units == 1 else 5700
        self.room = 21
        self.first = units - 1
        self.peer_clear_since_ms = None
        self.since_ms = None
        for index in range(units):
            fleet.set_odu({"index": index, "profile": "V1.5"})
        if units == 1:
            self.settings_pending = [row for row in self.settings_pending if not row[1].startswith("HP2 - ")]
            self.settings_pending.extend((
                ("select", "Silent Mode Override", "Off"),
                ("number", DAY_MAX, 90),
            ))
        else:
            self.settings_pending.append(("select", "Outdoor Unit Flow Mode", "Local aggregate HP1/HP2"))
        self.result["contract"] = {"units": units, "normal_w": self.demand, "room_c": self.room,
                                   "setpoint_c": 21, "odu_profile": "V1.5",
                                   "first_defrost_unit": self.first + 1}

    def refresh(self, get):
        for name, expected in (
            ("api_input_external_heat_demand", self.power),
            ("api_input_outside_temperature", self.climate["outdoor_c"]),
            ("api_input_room_temperature", self.room),
            ("api_input_room_setpoint", 21),
        ):
            self.write_input(get, name, expected)

    def sample(self, get):
        sample = super().sample(get)
        fw = sample["firmware"]
        fw["balance_wh"] = value(get, "sensor", SWITCH + " balance")
        fw["extra_w"] = value(get, "sensor", SWITCH + " extra power")
        fw["enabled"] = value(get, "switch", SWITCH)
        if self.units == 1:
            day_max = value(get, "number", DAY_MAX)
            fw["day_max_hz"] = float(day_max) if day_max is not None else None
        fw["defrost"] = [value(get, "binary_sensor", f"HP{i} - Defrost") for i in range(1, self.units + 1)]
        fw["valve"] = [value(get, "binary_sensor", f"HP{i} - 4-Way valve") for i in range(1, self.units + 1)]
        sample["running"] = [self.heating(sample, i) for i in range(self.units)]
        inlet, outlet = sample["odus"][0], sample["odus"][self.units - 1]
        sample["water_w"] = 4186.0 / 3600 * inlet["flow_lph"] * (outlet["outlet_c"] - inlet["inlet_c"])
        with self.fleet.lock:
            sample["guest_ms"] = self.fleet.now_ms
        return sample

    def enter(self, stage, sample):
        self.result["checkpoints"][stage] = sample
        self.result["stage"] = stage
        self.since_ms = sample["guest_ms"]

    @staticmethod
    def empty(fw):
        return near(fw["balance_wh"], 0) and near(fw["extra_w"], 0)

    def observe(self, get):
        stage, checks = self.result["stage"], self.result["checks"]
        if stage == "complete":
            return
        if stage == "configure":
            if "default_off" not in checks:
                enabled = value(get, "switch", SWITCH)
                if enabled is None:
                    return
                checks["default_off"] = enabled is False
            if self.configure(get):
                self.power = self.demand
                self.refresh(get)
                self.set_heat(True)
                self.result["stage"] = "stabilize"
            return
        if self.fleet.now_ms - self.last_sample < 4000:
            return
        self.last_sample = self.fleet.now_ms
        self.refresh(get)
        sample = self.sample(get)
        self.result["samples"].append(sample)
        self.result["current"] = sample
        fw = sample["firmware"]
        age = sample["guest_ms"] - self.since_ms if self.since_ms is not None else 0
        normal = (str(fw["mode"]).startswith("CM2") and fw["heat"] is True and fw["enabled"] is True
                  and near(fw["room_selected_c"], self.room) and near(fw["setpoint_selected_c"], 21)
                  and near(fw["external_w"], self.demand, 5) and all(sample["running"])
                  and at_least(fw["flow_lph"], 600) and fw["lowflow_fault"] is False)
        defrosting = [defrost is True and valve is True for defrost, valve in zip(fw["defrost"], fw["valve"])]
        cleared = [defrost is False and valve is False for defrost, valve in zip(fw["defrost"], fw["valve"])]
        if any(flag is True for flag in (*fw["defrost"], *fw["valve"])):
            checks["no_extra_during_defrost"] = checks.get("no_extra_during_defrost", True) and near(fw["extra_w"], 0)
        if stage == "stabilize":
            if not (normal and self.empty(fw)):
                self.since_ms = None
            elif self.since_ms is None:
                self.since_ms = sample["guest_ms"]
            elif age >= 65000:
                self.fleet.set_odu({"index": self.first, "defrost": True})
                self.enter("defrost", sample)
        elif stage == "defrost":
            if (defrosting[self.first] and near(fw["room_selected_c"], 21)
                    and at_least(fw["balance_wh"], 20)):
                checks["measured_defrost_at_setpoint"] = True
                self.result["checkpoints"].setdefault("measured_at_setpoint", sample)
            if age >= 105000 and checks.get("measured_defrost_at_setpoint"):
                if self.units == 1:
                    self.fleet.set_odu({"index": self.first, "defrost": False})
                    self.enter("wait_at_setpoint", sample)
                else:
                    self.fleet.set_odu({"index": 0, "defrost": True})
                    self.enter("overlap", sample)
            elif age >= 180000:
                raise RuntimeError("No measurable deficit during defrost at setpoint")
        elif stage == "overlap":
            if all(defrosting) and near(fw["room_selected_c"], 21):
                self.room = 20.5
                self.refresh(get)
            if all(defrosting) and near(fw["room_selected_c"], 20.5) and at_least(fw["balance_wh"], 20):
                checks["measured_while_crossing_setpoint_in_overlap"] = True
                self.fleet.set_odu({"index": self.first, "defrost": False})
                self.enter("peer_defrost", sample)
            elif age >= 100000:
                raise RuntimeError("No confirmed overlap while the room dropped below setpoint")
        elif stage == "peer_defrost":
            if defrosting[0] and cleared[self.first] and near(fw["room_selected_c"], 20.5):
                if self.peer_clear_since_ms is None:
                    self.peer_clear_since_ms = sample["guest_ms"]
                if sample["guest_ms"] - self.peer_clear_since_ms >= 40000 and at_least(fw["balance_wh"], 20):
                    checks["waits_for_last_unit"] = near(fw["extra_w"], 0)
                    self.fleet.set_odu({"index": 0, "defrost": False})
                    self.enter("wait_recovery", sample)
            else:
                self.peer_clear_since_ms = None
            if age >= 140000 and self.result["stage"] == stage:
                raise RuntimeError("No stable defrost on the remaining unit")
        elif stage == "wait_at_setpoint":
            if not near(fw["extra_w"], 0):
                raise RuntimeError("Extra modulation while the room was at setpoint")
            if age >= 65000 and normal and all(cleared) and at_least(fw["balance_wh"], 25):
                checks["waits_at_setpoint_with_balance"] = True
                # The V1.5 Single fixture heats at 49 Hz for the ordinary 3.2 kW request.
                self.write_input(get, DAY_MAX, 49)
                self.enter("limit_recovery", sample)
            elif age >= 150000:
                raise RuntimeError("No retained balance after defrost at setpoint")
        elif stage == "limit_recovery":
            if (age >= 25000 and normal and all(cleared) and near(fw["day_max_hz"], 49)
                    and near(fw["frequency_hz"][0], 49, 1) and near(fw["extra_w"], 0)):
                self.room = 20.5
                self.refresh(get)
                self.enter("blocked_recovery", sample)
            elif age >= 75000:
                raise RuntimeError("The Single frequency ceiling did not settle at its ordinary heating frequency")
        elif stage == "blocked_recovery":
            if not near(fw["extra_w"], 0):
                raise RuntimeError("The frequency ceiling did not block extra modulation")
            if (age >= 30000 and normal and all(cleared) and near(fw["day_max_hz"], 49)
                    and at_least(fw["balance_wh"], 25)):
                self.room = 21
                self.refresh(get)
                self.enter("back_at_setpoint", sample)
            elif age >= 85000:
                raise RuntimeError("No confirmed recovery hold below setpoint")
        elif stage == "back_at_setpoint":
            if age >= 25000 and normal and all(cleared) and near(fw["extra_w"], 0):
                if not at_least(fw["balance_wh"], 25):
                    raise RuntimeError("A blocked recovery request cleared the balance at setpoint")
                checks["keeps_balance_after_blocked_recovery"] = True
                self.write_input(get, DAY_MAX, 90)
                self.room = 20.5
                self.refresh(get)
                self.enter("wait_recovery", sample)
            elif age >= 75000:
                raise RuntimeError("The room did not settle back at setpoint")
        elif stage == "wait_recovery":
            ceiling_released = self.units == 2 or near(fw["day_max_hz"], 90)
            if (normal and all(cleared) and ceiling_released and near(fw["room_selected_c"], 20.5)
                    and at_least(fw["balance_wh"], 25) and at_least(fw["extra_w"], 1)):
                checks["bounded_extra_after_defrost"] = fw["extra_w"] <= 1000
                self.enter("repay", sample)
            elif age >= 180000:
                raise RuntimeError("No eligible extra modulation after defrost")
        elif stage == "repay":
            start_wh = self.result["checkpoints"]["repay"]["firmware"]["balance_wh"]
            remaining_wh = fw["balance_wh"]
            if remaining_wh == 0:
                raise RuntimeError("Recovery balance cleared before repayment was observed")
            if (normal and at_least(sample["water_w"], self.demand + 100) and remaining_wh is not None
                    and 3 <= start_wh - remaining_wh <= age / 3600 + 3):
                checks["measured_surplus_pays_balance"] = True
                if self.units == 1:
                    self.room = 21
                    self.refresh(get)
                else:
                    self.fleet.set_odu({"index": 0, "no_flow": True})
                self.enter("cancel", sample)
            elif age >= 180000:
                raise RuntimeError("No measured repayment above the ordinary request")
        elif stage == "cancel":
            if self.units == 1:
                canceled = normal and near(fw["room_selected_c"], 21) and self.empty(fw)
            else:
                canceled = (near(fw["flow_lph"], 0, 1) and fw["heat"] is True and fw["enabled"] is True
                            and fw["lowflow_fault"] is False and self.empty(fw))
            if canceled:
                checks["recovery_canceled"] = True
                if self.units == 1:
                    self.enter("complete", sample)
                else:
                    self.enter("lowflow", sample)
            elif age >= 35000:
                raise RuntimeError("Recovery did not cancel with the existing stop condition")
        elif stage == "lowflow":
            if not self.empty(fw):
                raise RuntimeError("Recovery reactivated with no circuit flow")
            if (str(fw["mode"]).startswith("CM1") and near(fw["flow_lph"], 0, 1)
                    and fw["heat"] is True and Lowflow.stopped(sample)):
                checks["normal_lowflow_stop"] = True
                self.fleet.set_odu({"index": 0, "no_flow": False})
                self.enter("complete", sample)
            elif age >= 105000:
                raise RuntimeError("Compressors did not stop after sustained low flow")

    def finalize(self, report):
        checks = self.result["checks"]
        expected = ["default_off", "measured_defrost_at_setpoint", "no_extra_during_defrost",
                    "bounded_extra_after_defrost", "measured_surplus_pays_balance", "recovery_canceled"]
        if self.units == 1:
            expected.extend(("waits_at_setpoint_with_balance", "keeps_balance_after_blocked_recovery"))
        else:
            expected.extend(("measured_while_crossing_setpoint_in_overlap", "waits_for_last_unit", "normal_lowflow_stop"))
        for key in expected:
            checks.setdefault(key, False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--topology", choices=("single", "duo"), required=True)
    parser.add_argument("--port-base", type=int, required=True)
    parser.add_argument("--seconds", type=int, default=950)
    parser.add_argument("--name")
    parser.add_argument("--firmware-revision")
    parser.add_argument("--firmware-config")
    args = parser.parse_args()
    units = 1 if args.topology == "single" else 2
    runner.DYNAMIC_SCENARIOS["dynamics"] = partial(DefrostRecovery, units=units)
    runner.FUNCTIONAL_COMPLETION.add("dynamics")
    if units == 1:
        qualify_duo = runner.qualify

        def qualify_single(report):
            gates, reasons = qualify_duo(report)
            peer = report.get("peer", {})
            respondents = {row["unit"] for row in peer.get("recent", [])
                           if row["fc"] == 3 and not row["exception"] and not row["dropped"]}
            if respondents == {1}:
                gates["outside_units"] = True
                reasons.remove("Niet beide buitenunits hebben registeruitlezingen beantwoord.")
            return gates, reasons

        runner.qualify = qualify_single
    return runner.run(args.firmware.resolve(), seconds=args.seconds, base=args.port_base,
                      name=args.name or "defrost-recovery-" + args.topology, backend="native", network="wifi",
                      scenario="dynamics", firmware_revision=args.firmware_revision, firmware_config=args.firmware_config)


if __name__ == "__main__":
    raise SystemExit(main())
