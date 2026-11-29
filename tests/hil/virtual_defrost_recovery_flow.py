"""Run opt-in flow faults during recovery from the openquatt-emulator checkout.

Set PYTHONPATH to the emulator checkout when invoking this script from there.
Use the ordinary Q Duo factory image with the standard compressor timers.
"""
import argparse
from functools import partial
from pathlib import Path

from scripts.native_spi import run as runner
from scripts.native_spi.dynamics import at_least, near, value
from scripts.native_spi.lowflow import Lowflow
from scripts.native_spi.model import OduFleet
from scripts.native_spi.power_house import PowerHouse

SWITCH = "Power House - Defrost recovery"
BALANCE = SWITCH + " balance"
EXTRA = SWITCH + " extra power"
MIN_FLOW_LPH = 400
MISMATCH_DEBOUNCE_MS = 30000


class FlowFaultFleet(OduFleet):
    def __init__(self, library):
        self.mismatched_meter = False
        super().__init__(library)

    def set_mismatched_meter(self, enabled):
        with self.lock:
            self.mismatched_meter = enabled

    def read(self, index, address):
        with self.lock:
            # Change only HP1's reported meter, keeping series hydraulics and
            # HP2 at their normal flow. Both reported meters stay above 400 L/h.
            if self.mismatched_meter and index == 0 and address == 2138:
                return round(520 / 0.618)
            return super().read(index, address)


class DefrostRecoveryFlow(PowerHouse):
    settings = tuple(
        row for row in PowerHouse.settings
        if row[1] not in ("Quatt Hybrid version", "Power House response profile",
                          "api_input_room_temperature", "Outdoor Unit Flow Mode")
    ) + (
        ("select", "Quatt Hybrid version", "V1.5"),
        ("select", "Power House response profile", "Responsive"),
        ("select", "Outdoor Unit Flow Mode", "Local aggregate HP1/HP2"),
        ("number", "Power House temperature reaction", 0),
        ("number", "api_input_room_temperature", 20.5),
        ("switch", SWITCH, True),
    )

    def __init__(self, thermostat, fleet, case):
        super().__init__(thermostat, fleet)
        for index in (0, 1):
            fleet.set_odu({"index": index, "profile": "V1.5"})
        self.case = case
        self.since_ms = None
        self.result.update(case=case, contract={
            "odu_profile": "V1.5", "demand_w": 5700, "room_c": 20.5, "setpoint_c": 21,
            "flow_mode": "Local aggregate HP1/HP2", "minimum_off_s": 240, "minimum_run_s": 300,
            "fault_ms": 60000, "mismatch_debounce_ms": MISMATCH_DEBOUNCE_MS,
        })

    def refresh(self, get):
        for name, expected in (
            ("api_input_external_heat_demand", self.power),
            ("api_input_outside_temperature", self.climate["outdoor_c"]),
            ("api_input_room_temperature", 20.5),
            ("api_input_room_setpoint", 21),
        ):
            self.write_input(get, name, expected)

    def enter(self, stage, sample):
        self.result["checkpoints"][stage] = sample
        self.result["stage"] = stage
        self.since_ms = sample["guest_ms"]

    def sample(self, get):
        sample = super().sample(get)
        fw = sample["firmware"]
        fw["balance_wh"] = value(get, "sensor", BALANCE)
        fw["extra_w"] = value(get, "sensor", EXTRA)
        fw["flow_mismatch"] = value(get, "binary_sensor", "Flow mismatch (HP1 vs HP2)")
        fw["enabled"] = value(get, "switch", SWITCH)
        sample["running"] = [self.heating(sample, i) for i in (0, 1)]
        with self.fleet.lock:
            sample["guest_ms"] = self.fleet.now_ms
        return sample

    def set_fault(self, enabled):
        if self.case == "mismatch":
            self.fleet.set_mismatched_meter(enabled)
        else:
            self.fleet.set_odu({"index": 0, "no_flow": enabled})

    @staticmethod
    def canceled(fw):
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
                self.power = 5700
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
        demand_unchanged = (fw["heat"] is True and fw["enabled"] is True
                            and near(fw["room_selected_c"], 20.5) and near(fw["setpoint_selected_c"], 21)
                            and near(fw["external_w"], self.power, 5))
        normal = demand_unchanged and str(fw["mode"]).startswith("CM2")
        if stage == "stabilize":
            if not (normal and all(sample["running"]) and self.has_flow(sample) and self.canceled(fw)):
                self.since_ms = None
            elif self.since_ms is None:
                self.since_ms = sample["guest_ms"]
            elif age >= 65000:
                self.result["unit"] = max(range(2), key=lambda i: sample["odus"][i]["frequency_hz"]) + 1
                self.fleet.set_odu({"index": self.result["unit"] - 1, "defrost": True})
                self.enter("defrost", sample)
        elif stage == "defrost":
            if fw.get("defrost") is True and fw.get("valve") is True:
                checks["measured_defrost"] = checks.get("measured_defrost", False) or at_least(fw["balance_wh"], 20)
                checks["no_extra_during_defrost"] = checks.get("no_extra_during_defrost", True) and near(fw["extra_w"], 0)
            if age >= 105000 and checks.get("measured_defrost"):
                self.fleet.set_odu({"index": self.result["unit"] - 1, "defrost": False})
                self.enter("wait_recovery", sample)
            elif age >= 180000:
                raise RuntimeError("No measurable deficit during the injected defrost")
        elif stage == "wait_recovery":
            if (normal and self.has_flow(sample) and all(sample["running"])
                    and fw.get("defrost") is False and fw.get("valve") is False
                    and fw["flow_mismatch"] is False and fw["lowflow_fault"] is False
                    and at_least(fw["balance_wh"], 25) and at_least(fw["extra_w"], 1)):
                checks["active_compensation_before_fault"] = fw["extra_w"] <= 1000
                with self.fleet.lock:
                    self.set_fault(True)
                    self.result["fault_injected_ms"] = self.fleet.now_ms
                self.enter("fault", sample)
            elif age >= 180000:
                raise RuntimeError("No extra modulation during confirmed recovery")
        elif stage == "fault":
            hp1, hp2 = fw["odu_flow_lph"]
            if self.case == "mismatch":
                observed = (near(hp1, 520, 10) and at_least(hp2, 750) and at_least(fw["flow_lph"], MIN_FLOW_LPH)
                            and self.has_physical_flow(sample))
                other_guard_clear = normal and fw["flow_mismatch"] is False and fw["lowflow_fault"] is False
            else:
                observed = near(hp1, 0, 1) and near(hp2, 0, 1) and near(fw["flow_lph"], 0, 1)
                other_guard_clear = fw["lowflow_fault"] is False and demand_unchanged
            cutoff_before_debounce = sample["guest_ms"] - self.result["fault_injected_ms"] < MISMATCH_DEBOUNCE_MS
            if observed and other_guard_clear and cutoff_before_debounce and self.canceled(fw):
                checks["canceled_on_bad_flow"] = True
                self.enter("hold", sample)
            elif not cutoff_before_debounce:
                raise RuntimeError("Recovery was not proven canceled within 30 s of the flow fault")
        elif stage == "hold":
            if not self.canceled(fw):
                raise RuntimeError("Recovery reactivated while the flow fault persisted")
            if self.case == "mismatch" and age >= 15000:
                self.set_fault(False)
                self.enter("restore", sample)
            elif self.case == "loss" and fw["lowflow_fault"] is True and Lowflow.stopped(sample):
                checks["normal_lowflow_stop"] = True
                self.set_fault(False)
                self.enter("complete", sample)
            elif age >= 105000:
                raise RuntimeError("Compressors did not stop after sustained low flow")
        elif stage == "restore":
            if (age >= 15000 and self.has_flow(sample) and normal and all(sample["running"])
                    and fw["flow_mismatch"] is False and fw["lowflow_fault"] is False):
                checks["no_old_balance_after_flow_restores"] = self.canceled(fw)
                self.enter("complete", sample)
            elif age >= 60000:
                raise RuntimeError("Normal flow readings did not return after removing the mismatch")

    @staticmethod
    def has_physical_flow(sample):
        return all(at_least(odu["flow_lph"], 600) for odu in sample["odus"])

    def finalize(self, report):
        # Keep the flow scenario's own checkpoints and checks.
        checks = self.result["checks"]
        required = ["default_off", "measured_defrost", "no_extra_during_defrost",
                    "active_compensation_before_fault", "canceled_on_bad_flow",
                    "normal_lowflow_stop" if self.case == "loss" else "no_old_balance_after_flow_restores"]
        for name in required:
            checks.setdefault(name, False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("firmware", type=Path)
    parser.add_argument("--case", choices=("loss", "mismatch"), required=True)
    parser.add_argument("--port-base", type=int, required=True)
    parser.add_argument("--seconds", type=int, default=900)
    args = parser.parse_args()
    runner.model.OduFleet = FlowFaultFleet
    runner.DYNAMIC_SCENARIOS["dynamics"] = partial(DefrostRecoveryFlow, case=args.case)
    runner.FUNCTIONAL_COMPLETION.add("dynamics")
    return runner.run(args.firmware.resolve(), seconds=args.seconds, base=args.port_base,
                      name="defrost-recovery-flow-" + args.case, backend="native", network="wifi",
                      scenario="dynamics")


if __name__ == "__main__":
    raise SystemExit(main())
