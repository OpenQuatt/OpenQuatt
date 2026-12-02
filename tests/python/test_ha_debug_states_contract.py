import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
STATES = ROOT / "openquatt/oq_ha_debug_states.yaml"
HP = ROOT / "openquatt/oq_ha_debug_hp.yaml"
FORMATTER = ROOT / "openquatt/includes/diagnostics/oq_ha_debug_state.h"


def active_lines(source, *, duo, q):
    flags = {"OQ_TOPOLOGY_DUO": duo, "OQ_HARDWARE_HEATPUMP_CONTROLLER_Q": q}
    included = True
    scopes = []
    for line in source.splitlines():
        directive = line.strip().split(maxsplit=1)
        if directive[:1] == ["#if"]:
            condition = flags[directive[1]]
            scopes.append((included, condition))
            included = included and condition
        elif directive == ["#else"]:
            parent, condition = scopes[-1]
            included = parent and not condition
        elif directive == ["#endif"]:
            included, _ = scopes.pop()
        elif included:
            yield line
    assert not scopes


def record_widths(source):
    widths = {}
    fields = {}
    composite_fields = {"hp_frequencies": ("Hz", 11), "hp_registers": ("regs", 14)}
    for line in source:
        setter = re.match(r'^\s*value\.(\w+)(?:<(\d+)>)?\((?:"([^"]+)")?', line)
        if setter and setter[1] not in {"reset", "view"}:
            method, digits, key = setter.groups()
            if method in composite_fields:
                key, width = composite_fields[method]
            else:
                assert method in {"field", "decimal", "hp_status"} and digits, line
                key = "status" if method == "hp_status" else key
                width = int(digits)
            assert key and key not in fields and width > 0, line
            fields[key] = width
        output = re.search(r'publish_if_changed\(id\(oq_ha_debug_(.*?)\), value\.view\(\)\);', line)
        if output:
            widths[output[1]] = (sum(len(key) + 2 + size for key, size in fields.items()) - 1, set(fields))
            fields.clear()
    assert not fields
    return widths


class HaDebugStatesContractTest(unittest.TestCase):
    def test_each_record_fits_at_maximum_field_width(self):
        expected = {
            "strategy": "enabled demand reason",
            "heating": "raw filt cap curve",
            "cooling": "guard start waitS block reqCode limitCode stopCode",
            "sensor": "out room set water heat heatValid hold",
            "flow": "flow local ctrl cmd1 cfgLph dtLph target fb1",
            "boiler": "src block relay guard ot ch flame err",
            "system": "uptimeMin intFreeB intMinB intMaxB psramFreeB fragPct loopMs",
            "${hp_id}": "mode status regs req app cmdF Hz defrost quality",
        }
        limit = int(re.search(r"MAX_STATE_LENGTH = (\d+);", FORMATTER.read_text())[1])
        self.assertEqual(limit, 220)
        source = STATES.read_text() + "\n" + HP.read_text()
        for duo in (False, True):
            for q in (False, True):
                with self.subTest(duo=duo, q=q):
                    records = record_widths(active_lines(source, duo=duo, q=q))
                    self.assertEqual(set(records), set(expected))
                    for name, (width, keys) in records.items():
                        self.assertLessEqual(width, limit, (name, width))
                        self.assertLessEqual(set(expected[name].split()), keys, name)
                    duo_keys = {"cmd2", "fb2", "mismatch"}
                    self.assertEqual(records["flow"][1] & duo_keys, duo_keys if duo else set())
                    heating_duo_keys = {"req2", "app2"}
                    self.assertEqual(records["heating"][1] & heating_duo_keys, heating_duo_keys if duo else set())

    def test_diagnostics_are_ha_opt_in_and_web_hidden(self):
        source = STATES.read_text() + "\n" + HP.read_text()
        configs = re.findall(r'    id: (oq_ha_debug_\S+)\n(.*?)(?=\n\s*- platform:|\ninterval:)', source, re.S)
        sensors = {}
        for identifier, config in configs:
            if identifier != "oq_ha_debug_enabled":
                sensors[identifier] = config
                self.assertIn("entity_category: diagnostic", config)
                self.assertIn("disabled_by_default: true", config)
                self.assertNotIn("internal: true", config)
        self.assertEqual(len(sensors), 8)  # HP1 and HP2 share one template.
        self.assertEqual(set(sensors), set(re.findall(r"^    - (oq_ha_debug_\S+)$", source, re.M)))
        self.assertIn("restore_mode: RESTORE_DEFAULT_OFF", source)
        self.assertIn("http_snapshot_switch: oq_ha_debug_enabled", source)
