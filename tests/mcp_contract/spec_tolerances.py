#!/usr/bin/env python3
"""Run the tolerance model against the real stdio server, in isolated sessions.

    python3 tests/mcp_contract/spec_tolerances.py build/ProtoVirtuo
"""
import json
import os
from pathlib import Path
import sys
import tempfile

from contract import Harness, PROTOCOL, schema_errors


def run(executable, root, commands):
    h = Harness(executable, root)
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    listing = h.rpc("tools/list")
    ids = [h.tool(name, args) for name, args in commands]
    replies, _ = h.run()
    desc = next(t for t in replies[listing]["result"]["tools"] if t["name"] == "check_specs")
    assert desc["inputSchema"]["properties"]["tolerances"]["type"] == "boolean"
    assert desc["annotations"]["readOnlyHint"]
    results = []
    for (name, _), mid in zip(commands, ids):
        response = replies[mid]["result"]
        assert not response["isError"], (name, response)
        data = response["structuredContent"]
        assert data == json.loads(response["content"][0]["text"])
        if name == "check_specs":
            assert not schema_errors(desc["outputSchema"], data), data
        results.append(data)
    return results


scan = ("check_specs", {"tolerances": True})
design = ("get_design", {})


def blinker(exe, root):
    results = run(exe, root, [
        ("load_example", {"name": "555 LED blinker"}),
        ("add_spec", {"signal": "LED1", "check": "frequency", "min": 6, "max": 8}),
        ("add_spec", {"signal": "LED1", "check": "frequency", "min": 4, "max": 12}),
        ("add_spec", {"check": "no_damage"}),
        design, ("check_specs", {}), scan, ("check_specs", {"tolerances": False}), design,
    ])
    before, nominal, swept, after, final = results[-5:]
    assert before == final and nominal == after
    assert nominal["summary"] == swept["summary"] == "3/3 specs pass", swept
    assert all("tolerance" not in row for row in nominal["specs"])
    tight, wide, damage = [row["tolerance"] for row in swept["specs"]]
    assert tight["samples"] == tight["cases"] == 13, tight
    assert tight["axes"] == "R ±5%, C ±20%, V ±10%", tight
    assert not tight["holds"] and tight["fails_at"] and tight["measured_there"], tight
    assert tight["min"] < 6 and tight["max"] > 8 and tight["unit"].strip() == "Hz", tight
    assert wide["holds"] and "fails_at" not in wide and "error" not in wide, wide
    assert damage["holds"] and "min" not in damage, damage
    print("PASS 555 grouped scan, first failure, passing margin, nominal and document preserved", tight)


def supply(exe, root):
    results = run(exe, root, [
        ("new_design", {}), scan,
        ("add_part", {"type": "utp1306", "properties": {"voltage": "5V", "output": "On"}}),
        ("add_part", {"type": "resistor", "properties": {"resistance": "1k", "tolerance": "±0.5%"}}),
        ("connect", {"from_part": "PS1", "from_pin": "plus", "to_part": "R1", "to_pin": "pin0"}),
        ("connect", {"from_part": "PS1", "from_pin": "minus", "to_part": "R1", "to_pin": "pin1"}),
        ("add_spec", {"signal": "PS1.plus", "check": "range", "min": 4, "max": 6}),
        scan,
        ("set_part_properties", {"part": "PS1", "properties": {"voltage": "32V"}}),
        ("remove_spec", {"index": 0}),
        ("add_spec", {"signal": "PS1.plus", "check": "range", "min": 0, "max": 33}),
        scan,
        ("remove_part", {"part": "PS1"}), scan,
    ])
    assert results[1]["specs"] == []
    normal, limited, missing = [results[i]["specs"][0]["tolerance"] for i in (7, 11, 13)]
    assert normal["holds"] and normal["cases"] == 7 and normal["axes"] == "R ±0.5%, V ±10%", normal
    assert abs(normal["min"] - 4.5) < .01 and abs(normal["max"] - 5.5) < .01, normal
    assert not limited["holds"] and limited["samples"] < limited["cases"] and limited["error_at"], limited
    assert "outside model limits" in limited["error"] and "fails_at" not in limited, limited
    assert not missing["holds"] and missing["samples"] == 0 and missing["error"], missing
    assert "min" not in missing and "max" not in missing, missing
    print("PASS UTP1306, fractional tolerance, out-of-bounds corner and missing signal", normal, limited, missing)


def floating(exe, root):
    results = run(exe, root, [
        ("new_design", {}),
        ("add_part", {"type": "resistor"}),
        ("add_spec", {"signal": "R1.pin0", "check": "range", "min": 0, "max": 1}),
        scan,
    ])
    spec = results[-1]["specs"][0]
    assert spec["error"] and not spec["pass"]
    assert not spec["tolerance"]["holds"] and spec["tolerance"]["samples"] == 0
    print("PASS floating pin is not a measured zero")


def fixed(exe, root):
    results = run(exe, root, [
        ("new_design", {}),
        ("add_part", {"type": "utp1306", "properties": {"output": "Off"}}),
        ("add_part", {"type": "inductor"}),
        ("add_part", {"type": "resistor", "properties": {"tolerance": "0%"}}),
        ("add_spec", {"check": "no_damage"}),
        scan,
        ("set_part_properties", {"part": "R1", "properties": {"tolerance": "invalid"}}),
        scan,
    ])
    row = results[-3]["specs"][0]["tolerance"]
    assert row["holds"] and row["cases"] == 1 and row["axes"] == "", row
    assert "L excluded" in results[-3]["note"]
    bad = results[-1]["specs"][0]["tolerance"]
    assert not bad["holds"] and bad["samples"] == bad["cases"] == 0, bad
    assert bad["error_at"] == "R1" and "invalid tolerance" in bad["error"]
    print("PASS zero and malformed tolerances, disabled supply and real-time inductor limitation")


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix="pv-tolerances-") as tmp:
        for scenario in (supply, floating, fixed, blinker):
            directory = Path(tmp) / scenario.__name__
            os.environ["PV_DATA_DIR"] = str(directory / "data")
            scenario(binary, directory)
