"""Tests for the independent conductor-partition oracle.

Run with:
    python3 -B -m unittest discover -s tests/harness -p 'test_netlist_oracle.py' -v

The oracle-side tests are pure and use only the synthetic fixtures under
``tests/fixtures/acceptance/netlist``. ``test_real_binary_crosscheck`` is opt-in
(``PV_TEST_BINARY=/path/to/designElectronics``) because it drives the product's
stdio MCP server; it is the independent cross-check, never a build step.
"""

import ast
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

import netlist_oracle as oracle

HERE = Path(__file__).resolve().parent
FIXTURES = HERE.parent / "fixtures" / "acceptance" / "netlist"


def fixture(name):
    return json.loads((FIXTURES / name).read_text(encoding="utf-8"))


def partition_of(name):
    return oracle.oracle_partition(FIXTURES / name)


def conductor_sets(partition):
    return {frozenset(conductor.pins or [f"wire:{wire}" for wire in conductor.wires])
            for conductor in partition.conductors}


def product_nets(pairs, names=None):
    """Build a get_design-shaped payload: one net per pin-token list."""
    nets = []
    for index, pins in enumerate(pairs):
        nets.append({"net": (names or [f"N{index + 1}"] * len(pairs))[index],
                     "pins": list(pins)})
    return {"parts": [], "wires": [], "nets": nets}


def netlist_xml(pairs):
    body = "".join(
        f'  <net name="{name}">\n' + "".join(
            f'    <connector id="{token.rpartition(".")[2]}" name="{token}">\n'
            f'      <part id="1" label="{token.rpartition(".")[0]}" title="Part"/>\n'
            f'    </connector>\n' for token in pins) + "  </net>\n"
        for name, pins in pairs)
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<!-- designElectronics netlist: one <net> per electrical connection -->\n'
            f'<netlist sketch="test" date="2026-12-06 00:00:00">\n{body}</netlist>\n')


class NativeProjectTests(unittest.TestCase):
    def test_bus_contact_junction_and_free_end_partition(self):
        partition, document = partition_of("native-bus-contact.v4.dez")
        self.assertTrue(partition.coverage.complete)
        self.assertEqual(document.semantics, oracle.NATIVE)
        self.assertEqual([c.key for c in partition.conductors],
                         ["pin:1:h1", "wire:13", "wire:15"])
        bus = partition.conductors[0]
        self.assertEqual(set(bus.pins), {"BB1.h1", "BB1.h2", "BB1.h3", "BB1.h4",
                                         "G1.g1", "L1.p1", "L1.p2", "L2.p1", "L2.p2"})
        self.assertEqual(bus.name, "GND")  # the netProp symbol wins over labels
        self.assertEqual(bus.wires, [10, 11, 12])  # three wire ends at one junction
        free = {c.key: c for c in partition.conductors}
        self.assertEqual(free["wire:13"].wires, [13, 14])  # 1.5 mil free-end contact
        self.assertEqual(free["wire:15"].wires, [15])      # 5 mil: no contact

    def test_pin_contact_distance_thresholds(self):
        data = fixture("native-bus-contact.v4.dez")
        # A free endpoint 10 mil from L1.p1 contacts it (<=15); 20 mil does not.
        data["wires"] = [
            {"id": 30, "view": "schematic", "points": [[10, 0], [200, 0]]},
            {"id": 31, "view": "schematic", "points": [[20, 0], [300, 0]]},
        ]
        partition = oracle.build_partition(oracle.load_document(data, kind="project"))
        wire_of = {wire: c.key for c in partition.conductors for wire in c.wires}
        self.assertEqual(wire_of[30], partition.pin_to_key["L1.p1"])
        self.assertNotEqual(wire_of[31], partition.pin_to_key["L1.p1"])
        self.assertIn(partition.conductors[0].key, partition.by_key())

    def test_free_end_contact_three_mil(self):
        data = fixture("native-bus-contact.v4.dez")
        data["wires"] = [
            {"id": 40, "view": "schematic", "points": [[0, 500], [100, 500]]},
            {"id": 41, "view": "schematic", "points": [[102, 500], [200, 500]]},
            {"id": 42, "view": "schematic", "points": [[0, 800], [100, 800]]},
            {"id": 43, "view": "schematic", "points": [[104, 800], [200, 800]]},
        ]
        partition = oracle.build_partition(oracle.load_document(data, kind="project"))
        wire_groups = {frozenset(c.wires) for c in partition.conductors if c.wires}
        self.assertIn(frozenset({40, 41}), wire_groups)  # 2 mil
        self.assertIn(frozenset({42}), {group for group in wire_groups if 42 in group})  # 4 mil
        self.assertNotIn(frozenset({42, 43}), wire_groups)

    def test_pcb_layers_junction_via_and_bad_binding(self):
        partition, document = partition_of("native-pcb-layers.v4.dez")
        self.assertEqual(document.semantics, oracle.NATIVE)
        groups = {frozenset(c.pins): c for c in partition.conductors if c.pins}
        self.assertEqual(set(groups[frozenset({"T1.s1"})].wires), {20, 21})
        self.assertEqual(set(groups[frozenset({"B1.s1"})].wires), {28})
        self.assertEqual(set(groups[frozenset({"H1.t1"})].wires), {25, 26})
        self.assertEqual(set(groups[frozenset({"T1.s2"})].wires), {23})
        # top/bottom SMD pins at the same coordinate never contact
        self.assertNotEqual(partition.pin_to_key["T1.s1"], partition.pin_to_key["B1.s1"])
        self.assertNotEqual(partition.pin_to_key["T1.s2"], partition.pin_to_key["B1.s2"])
        # a top wire must not bridge to a bottom-only pad (loader rejects it)
        codes = {issue["code"] for issue in partition.issues}
        self.assertIn("WIRE_PIN_LAYER_MISMATCH", codes)
        self.assertNotEqual(partition.pin_to_key["B1.s1"], partition.pin_to_key["T1.s1"])
        # the explicit via junction joins a top wire (25) and a bottom wire (26)
        via = groups[frozenset({"H1.t1"})]
        self.assertEqual(set(via.wires), {25, 26})
        self.assertNotEqual(partition.pin_to_key["H1.t1"], partition.pin_to_key["T1.s2"])

    def test_scoped_named_nets(self):
        partition, _ = partition_of("native-scoped-nets.v4.dez")
        by_key = partition.by_key()
        self.assertEqual(set(by_key["pin:1:p1"].pins), {"A1.p1", "C1.p1"})
        self.assertEqual(by_key["pin:1:p1"].name, "CLK")
        self.assertEqual(set(by_key["pin:2:p1"].pins), {"B1.p1"})       # other local scope
        self.assertEqual(set(by_key["pin:4:p1"].pins), {"D1.p1", "E1.p1"})  # global fold
        self.assertEqual(set(by_key["pin:1:p2"].pins), {"A1.p2", "F1.g1"})  # label joins symbol
        self.assertEqual(by_key["pin:1:p2"].name, "GND")

    def test_duplicate_label_is_rejected(self):
        data = fixture("native-scoped-nets.v4.dez")
        data["parts"][1]["label"] = data["parts"][0]["label"]
        with self.assertRaises(oracle.OracleError) as caught:
            oracle.load_document(data, kind="project")
        self.assertEqual(caught.exception.code, "DUPLICATE_LABEL")

    def test_unresolved_definition_is_rejected(self):
        data = fixture("native-scoped-nets.v4.dez")
        data["parts"][0]["definition"]["id"] = "missing-definition"
        with self.assertRaises(oracle.OracleError) as caught:
            oracle.load_document(data, kind="project")
        self.assertEqual(caught.exception.code, "DEFINITION_UNRESOLVED")


class LegacyProjectTests(unittest.TestCase):
    def test_v4_label_cleanup_case_fold_and_last_wins(self):
        partition, document = partition_of("legacy-v4-named-net.dez")
        self.assertEqual(document.semantics, oracle.LEGACY090)
        by_key = partition.by_key()
        self.assertEqual(set(by_key["pin:1:pin1"].pins), {"R1.pin1", "R2.pin1"})
        self.assertEqual(by_key["pin:1:pin1"].name, "SIGNAL")
        self.assertEqual(by_key["pin:1:pin2"].wires, [3])
        self.assertIn("LEGACY_LABEL_EMPTY_NAME", {issue["code"] for issue in partition.issues})

    def test_087_matches_symbol_names_verbatim_090_folds(self):
        data = fixture("legacy-v1-symbol-case.dez")
        legacy = oracle.build_partition(oracle.load_document(data, kind="project"))
        self.assertEqual(len([c for c in legacy.conductors if c.pins]), 2)
        data["version"] = 4
        data["app"] = "designElectronics 0.9.0"
        modern = oracle.build_partition(oracle.load_document(data, kind="project"))
        joined = [c for c in modern.conductors if c.pins]
        self.assertEqual(len(joined), 1)
        self.assertEqual(set(joined[0].pins), {"G1.g1", "G2.g1"})

    def test_087_ignores_pin_labels(self):
        data = fixture("legacy-v1-symbol-case.dez")
        data["netLabels"] = [{"part": 1, "pin": 0, "name": "GND"},
                             {"part": 2, "pin": 0, "name": "GND"}]
        partition = oracle.build_partition(oracle.load_document(data, kind="project"))
        self.assertIn("LEGACY_LABEL_VERSION", {issue["code"] for issue in partition.issues})
        self.assertEqual(len([c for c in partition.conductors if c.pins]), 2)  # still separate

    def test_legacy_label_cleanup_removes_control_bytes_and_clips_bytes(self):
        data = fixture("legacy-v4-named-net.dez")
        data["netLabels"] = [{"part": 1, "pin": 0, "name": "\tG\x01ND \n"}]
        partition = oracle.build_partition(oracle.load_document(data, kind="project"))
        self.assertEqual(partition.by_key()["pin:1:pin1"].name, "GND")
        self.assertEqual(len(oracle.clean_legacy_name("A" * 50)), 48)
        # 1 ASCII byte + 24 two-byte characters = 49 bytes; clipping at 48 splits
        # a UTF-8 sequence, which the product rejects instead of repairing.
        with self.assertRaises(oracle.OracleError) as caught:
            oracle.clean_legacy_name("A" + "\u00e9" * 24)
        self.assertEqual(caught.exception.code, "NET_LABEL_UNREPRESENTABLE")

    def test_legacy_wire_binding_snaps_to_pin_position(self):
        data = fixture("legacy-v4-named-net.dez")
        # The stored endpoint is stale; the legacy reader snaps it onto the pin.
        data["wires"][0]["points"] = [[100, 0], [500, 500]]
        partition = oracle.build_partition(oracle.load_document(data, kind="project"))
        self.assertEqual(partition.pin_to_key["R1.pin2"], partition.pin_to_key["R2.pin2"])


class DiffTests(unittest.TestCase):
    def test_get_design_match_and_stable_diff(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        payload = product_nets([
            ["G1.g1", "L1.p1", "L1.p2", "L2.p1", "L2.p2"],
        ], names=["GND"])
        parsed = oracle.parse_product_payload(payload)
        diff = oracle.compare_partitions(partition, parsed)
        self.assertTrue(diff["comparable"])
        self.assertTrue(diff["matched"], diff)
        # two runs are byte-identical
        self.assertEqual(json.dumps(diff, sort_keys=True),
                         json.dumps(oracle.compare_partitions(
                             partition, oracle.parse_product_payload(payload)), sort_keys=True))

    def test_merged_split_missing_classification(self):
        partition, _ = partition_of("native-scoped-nets.v4.dez")
        # merged: product joins the two different local CLK scopes
        merged = oracle.compare_partitions(
            partition, oracle.parse_product_payload(product_nets([["A1.p1", "B1.p1"]])))
        self.assertFalse(merged["matched"])
        self.assertEqual(len(merged["merged"]), 1)
        self.assertEqual(sorted(merged["merged"][0]["oracle_conductors"]),
                         ["pin:1:p1", "pin:2:p1"])
        # a merged conductor is not also reported as missing
        self.assertNotIn("pin:1:p1", {row["oracle_conductor"] for row in merged["missing"]})
        # split: product separates same-scope CLK pins
        split = oracle.compare_partitions(
            partition, oracle.parse_product_payload(
                product_nets([["A1.p1"], ["C1.p1"]], names=["N1", "N2"])))
        self.assertEqual(len(split["split"]), 1)
        self.assertEqual(split["split"][0]["oracle_conductor"], "pin:1:p1")
        # missing: an oracle conductor with two pins is absent from the payload
        missing = oracle.compare_partitions(
            partition, oracle.parse_product_payload(product_nets([["B1.p1"]])))
        self.assertEqual({row["oracle_conductor"] for row in missing["missing"]},
                         {"pin:1:p1", "pin:1:p2", "pin:4:p1"})

    def test_singletons_are_expected_omissions_not_failures(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        parsed = oracle.parse_product_payload(product_nets([
            ["L1.p1", "L1.p2", "L2.p1", "L2.p2", "G1.g1"]]))
        diff = oracle.compare_partitions(partition, parsed)
        self.assertTrue(diff["matched"])
        self.assertEqual(diff["missing"], [])

    def test_netlist_xml_excludes_breadboard_and_symbol_pins(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        xml = netlist_xml([("GND", ["G1.g1", "L1.p1", "L1.p2", "L2.p1", "L2.p2", "BB1.h1"])])
        parsed = oracle.parse_product_payload(xml)
        self.assertEqual(parsed.kind, "netlist")
        diff = oracle.compare_partitions(partition, parsed)
        # BB1.h1 and G1.g1 are not netlist-eligible pins; the rest must match.
        self.assertTrue(diff["matched"], diff)
        self.assertEqual(diff["missing"], [])

    def test_unknown_product_pin_is_reported(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        parsed = oracle.parse_product_payload(product_nets([["L1.p1", "GHOST.pin1"]]))
        diff = oracle.compare_partitions(partition, parsed)
        self.assertIn("GHOST.pin1", diff["unknown_pins"])
        self.assertFalse(diff["matched"])  # an unexplained product pin is never a pass

    def test_duplicate_product_pin_is_reported(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        duplicated = {"nets": [{"net": "N1", "pins": ["L1.p1", "L2.p1"]},
                               {"net": "N2", "pins": ["L1.p1", "G1.g1"]}]}
        diff = oracle.compare_partitions(partition, oracle.parse_product_payload(duplicated))
        self.assertEqual(diff["duplicate_product_pins"], ["L1.p1"])
        self.assertFalse(diff["matched"])


class PartialPayloadTests(unittest.TestCase):
    def payload(self):
        return {"title": "payload", "parts": [
            {"id": 1, "label": "L1", "type": "load", "position": {}, "pins": [{"id": "p1"}, {"id": "p2"}]},
            {"id": 2, "label": "L2", "type": "load", "position": {}, "pins": [{"id": "p1"}, {"id": "p2"}]}],
            "wires": [{"id": 4, "view": "schematic", "from": "L1.p2", "to": "L2.p1"}],
            "nets": [{"net": "N1", "pins": ["L1.p2", "L2.p1"]}]}

    def test_partial_partition_and_unverifiable_coverage(self):
        partition, document = oracle.oracle_partition(self.payload(), kind="get_design")
        self.assertFalse(partition.coverage.complete)
        for rule in ("internal_bus", "pin_contact", "free_end_contact",
                     "endpoint_junction", "scoped_named_net"):
            self.assertIn(rule, partition.coverage.unavailable)
        self.assertEqual(partition.pin_to_key["L1.p2"], partition.pin_to_key["L2.p1"])
        diff = oracle.compare_partitions(partition, oracle.parse_product_payload(self.payload()))
        self.assertFalse(diff["comparable"])
        self.assertFalse(diff["matched"])  # comparable is required for a verdict

    def test_explicit_contradiction_is_still_visible(self):
        partition, _ = oracle.oracle_partition(self.payload(), kind="get_design")
        split = oracle.parse_product_payload(product_nets([["L1.p2"], ["L2.p1"]]))
        diff = oracle.compare_partitions(partition, split)
        self.assertFalse(diff["comparable"])
        self.assertEqual(len(diff["split"]), 1)


class StandaloneInvariantTests(unittest.TestCase):
    def test_oracle_imports_only_stdlib(self):
        tree = ast.parse((HERE / "netlist_oracle.py").read_text(encoding="utf-8"))
        imported = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                imported.update(alias.name.split(".")[0] for alias in node.names)
            elif isinstance(node, ast.ImportFrom) and node.module:
                imported.add(node.module.split(".")[0])
        stdlib = set(sys.stdlib_module_names)
        self.assertEqual(imported - stdlib, set(), f"oracle must stay independent, got {imported - stdlib}")

    def test_oracle_never_spawns_processes(self):
        source = (HERE / "netlist_oracle.py").read_text(encoding="utf-8")
        for forbidden in ("subprocess", "os.system", "os.exec", "popen", "ctypes"):
            self.assertNotIn(forbidden, source, f"oracle must not use {forbidden}")

    def test_stable_report_shape(self):
        partition, _ = partition_of("native-bus-contact.v4.dez")
        report = partition.to_json()
        self.assertEqual(report["coverage"]["complete"], True)
        self.assertEqual([c["key"] for c in report["conductors"]],
                         sorted(c["key"] for c in report["conductors"]))


@unittest.skipUnless(os.environ.get("PV_TEST_BINARY"), "set PV_TEST_BINARY for the real-binary cross-check")
class RealBinaryCrosscheckTests(unittest.TestCase):
    """Independent cross-check against a product-built binary (opt-in)."""

    def setUp(self):
        self.binary = os.environ["PV_TEST_BINARY"]
        if not Path(self.binary).is_file():
            self.skipTest(f"PV_TEST_BINARY is not a file: {self.binary}")
        self.cleanup = tempfile.TemporaryDirectory()
        self.addCleanup(self.cleanup.cleanup)
        self.root = Path(self.cleanup.name)
        sys.path.insert(0, str(HERE))
        from mcp_stdio_client import McpStdioClient  # noqa: F401  (reused process plumbing)
        self.client_class = McpStdioClient

    def run_tools(self, calls):
        with self.client_class(self.binary, self.root / "session") as client:
            return [client.call_tool(name, arguments) for name, arguments in calls]

    def test_saved_project_get_design_and_netlist_match(self):
        calls = [
            ("new_design", {"title": "Oracle cross-check"}),
            ("add_part", {"type": "breadboard", "properties": {"size": "half+"}}),
            ("add_part", {"type": "resistor"}),
            ("add_part", {"type": "led"}),
            ("place_on_breadboard", {"part": "R1", "pin": "pin0", "breadboard": "BB1", "hole": "e10"}),
            ("place_on_breadboard", {"part": "LED1", "pin": "anode", "breadboard": "BB1", "hole": "f10"}),
            ("place_on_breadboard", {"part": "LED1", "pin": "cathode", "breadboard": "BB1", "hole": "e12"}),
            ("connect", {"from_part": "R1", "from_pin": "pin1", "to_part": "LED1",
                         "to_pin": "anode", "views": ["schematic"]}),
            ("save_design", {"path": str(self.root / "product.dez")}),
            ("get_design", {}),
            ("export", {"format": "netlist"}),
        ]
        results = self.run_tools(calls)
        saved = results[-3]["json"]
        self.assertEqual(saved["saved"], str(self.root / "product.dez"))
        design = results[-2]["json"]
        netlist = results[-1]["json"]
        project = self.root / "product.dez"
        self.assertTrue(project.is_file())

        partition, _ = oracle.oracle_partition(project)
        diff = oracle.compare_partitions(partition, oracle.parse_product_payload(design))
        self.assertTrue(diff["comparable"])
        self.assertTrue(diff["matched"], json.dumps(diff, indent=2)[:2000])

        diff = oracle.compare_partitions(partition, oracle.parse_product_payload(netlist))
        self.assertTrue(diff["comparable"])
        self.assertTrue(diff["matched"], json.dumps(diff, indent=2)[:2000])

    def test_legacy_named_net_migration_matches_oracle(self):
        root = self.root / "legacy"
        root.mkdir()
        target = root / "legacy.dez"
        target.write_text((FIXTURES / "legacy-v4-named-net.dez").read_text(encoding="utf-8"),
                          encoding="utf-8")
        results = self.run_tools([("open_design", {"path": str(target)}),
                                  ("get_design", {}),
                                  ("export", {"format": "netlist"})])
        design = results[1]["json"]
        netlist = results[2]["json"]
        partition, _ = oracle.oracle_partition(target)
        for payload in (design, netlist):
            diff = oracle.compare_partitions(partition, oracle.parse_product_payload(payload))
            self.assertTrue(diff["comparable"])
            self.assertTrue(diff["matched"], json.dumps(diff, indent=2)[:2000])

    def test_legacy_087_case_partition_is_rejected_by_product(self):
        root = self.root / "legacy087"
        root.mkdir()
        target = root / "v1.dez"
        target.write_text((FIXTURES / "legacy-v1-symbol-case.dez").read_text(encoding="utf-8"),
                          encoding="utf-8")
        results = self.run_tools([("open_design", {"path": str(target)})])
        self.assertTrue(results[0]["isError"])
        self.assertIn("LEGACY_CONNECTIVITY_UNREPRESENTABLE", results[0]["text"])
        partition, document = oracle.oracle_partition(target)
        self.assertEqual(document.semantics, oracle.LEGACY087)
        named = [c for c in partition.conductors if c.pins]
        self.assertEqual(len(named), 2)  # 0.8.7 matched symbol names verbatim

    def test_injected_scoped_named_net_matches_product(self):
        build = [
            ("new_design", {"title": "Scoped nets"}),
            ("add_part", {"type": "resistor"}),
            ("add_part", {"type": "led"}),
            ("move_part", {"part": "R1", "view": "schematic", "x": 0, "y": 0}),
            ("move_part", {"part": "LED1", "view": "schematic", "x": 600, "y": 0}),
            ("save_design", {"path": str(self.root / "scoped.dez")}),
        ]
        self.run_tools(build)
        path = self.root / "scoped.dez"
        data = json.loads(path.read_text(encoding="utf-8"))
        data["named_nets"] = [
            {"part": 1, "pin": "pin1", "net_scope": {"kind": "local", "id": "scopea"}, "name": "CK"},
            {"part": 2, "pin": "anode", "net_scope": {"kind": "local", "id": "scopea"}, "name": "ck"},
            {"part": 2, "pin": "cathode", "net_scope": {"kind": "local", "id": "scopeb"}, "name": "CK"},
        ]
        path.write_text(json.dumps(data, indent=1), encoding="utf-8")
        results = self.run_tools([("open_design", {"path": str(path)}),
                                  ("export", {"format": "netlist"}),
                                  ("get_design", {})])
        for payload in (results[1]["json"], results[2]["json"]):
            partition, _ = oracle.oracle_partition(path)
            diff = oracle.compare_partitions(partition, oracle.parse_product_payload(payload))
            self.assertTrue(diff["comparable"])
            self.assertTrue(diff["matched"], json.dumps(diff, indent=2)[:2000])


if __name__ == "__main__":
    unittest.main()
