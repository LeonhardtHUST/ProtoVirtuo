#!/usr/bin/env python3
"""Check electrical boundaries and session isolation on the real standalone MCP server."""
import csv
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from contract import schema_errors

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "harness"))
from mcp_stdio_client import McpStdioClient


H = 1e-6


def near(actual, expected, tol=1e-6):
    assert math.isclose(actual, expected, rel_tol=0, abs_tol=tol), (actual, expected)


def start(call, bindings):
    state = call("vep", action="start", step_s=H, bindings=bindings)
    assert state["tick"] == 0 and state["step_s"] == H, state
    assert isinstance(state["epoch"], str) and state["epoch"], state
    return state["epoch"]


def step(call, epoch, tick, inputs):
    result = call("vep", action="step", epoch=epoch, tick=tick, inputs=inputs)
    assert result["epoch"] == epoch and result["tick"] == tick + 1, result
    near(result["time_s"], (tick + 1) * H, 1e-14)
    samples = {row["part"]: row for row in result["samples"]}
    assert len(samples) == len(result["samples"]), result
    return samples


def manufacturing(call, root):
    """Reopen one project and compare its physical exports with the active circuit."""
    call("new_design")
    for kind, label, pins in [("vep_terminal", "VT", ["plus", "minus"]),
                              ("vep_twoport", "VY", ["plus1", "plus2", "com"])]:
        model = call("get_part_model", type=kind)["part"]
        assert model["category"] == "Tools" and model["sim"] == kind and not model["buses"]
        assert [pin["id"] for pin in model["pins"]] == pins
        assert set(model["views"]) == {view for view, shapes in model["graphics"].items() if shapes} == {
            "breadboard", "schematic"}
        call("add_part", type=kind, label=label)

    # Read actual drill and copper members, independent of ZIP compression.
    call("add_part", type="pcb_board")
    archive = root / "board.zip"
    call("export", format="gerber", path=str(archive))
    with zipfile.ZipFile(archive) as files:
        drill = files.read("board_drill.txt")
        assert b"M48" in drill and b"T1C" not in drill
        for name in ("board_copperTop.gtl", "board_copperBottom.gbl"):
            assert b"D03*" not in files.read(name)

    for label in ("A", "B"):
        call("add_part", type="battery", label=label)
    call("add_part", type="resistor", label="R")
    call("connect", wires=[["A.plus", "R.pin0"], ["VT.plus", "A.plus"], ["B.plus", "VT.minus"],
                           ["VY.plus1", "A.plus"], ["VY.plus2", "B.plus"], ["VY.com", "A.minus"]])
    project = str(root / "board.pvt")
    call("save_design", path=project)
    call("new_design")
    call("open_design", path=project)
    bom = list(csv.reader(call("export", format="bom")["content"].splitlines()))
    assert sorted(row[:3] for row in bom[1:]) == [
        ["1", "", "Jumper wire"], ["1", "R", "Resistor"], ["2", "A B", "Battery"]], bom
    netlist = ET.fromstring(call("export", format="netlist")["content"])
    assert {p.get("label") for p in netlist.iter("part")} == {"A", "R"}

    # Neither port may join the islands until a driver binds it. An observer
    # across them can only read a voltage after the driver establishes a path.
    ports = {p["label"]: p["part"] for p in call("vep", action="list")["ports"]}
    observer = dict(part=ports["VT"], mode="observe")
    epoch = start(call, [observer])
    call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=[])
    assert not call("vep", action="status")["active"]
    epoch = start(call, [observer, dict(part=ports["VY"], mode="twoport")])
    samples = step(call, epoch, 0, [dict(part=ports["VY"], y_S=[.02, -.02, -.02, .02])])
    near(samples[ports["VT"]]["v_V"], 0)
    near(samples[ports["VY"]]["v2_V"], 9)
    call("vep", action="stop", epoch=epoch)
    epoch = start(call, [dict(part=ports["VT"], mode="source", resistance_ohm=50)])
    near(step(call, epoch, 0, [dict(part=ports["VT"], e_V=3)])[ports["VT"]]["v_V"], 3)
    call("vep", action="stop", epoch=epoch)
    print("PASS VEP library, Gerber, BOM, netlist, offline isolation and active coupling after reload")


def line(call, path):
    call("new_design")
    assert call("vep", action="list")["ports"] == []
    terminal = call("add_part", type="vep_terminal", label="T")["id"]
    probe = call("add_part", type="vep_terminal", label="P")["id"]
    load = call("add_part", type="resistor", label="R", properties={"resistance": "50Ω"})["id"]
    call("connect", wires=[["T.plus", "R.pin0"], ["T.minus", "R.pin1"],
                           ["P.minus", "R.pin0"], ["P.plus", "R.pin1"]])
    ports = call("vep", action="list")["ports"]
    assert {(p["part"], p["label"], p["kind"]) for p in ports} == {
        (terminal, "T", "vep_terminal"), (probe, "P", "vep_terminal")}, ports
    binding = dict(part=terminal, mode="line", resistance_ohm=50)
    for bad in [[binding, binding], [dict(binding, part=load)], [dict(binding, resistance_ohm=0)]]:
        call("vep", error=True, action="start", step_s=H, bindings=bad)
    assert not call("vep", action="status")["active"]

    before = call("get_design")
    bindings = [binding, dict(part=probe, mode="observe")]
    epoch = start(call, bindings)
    incident = [dict(part=terminal, a_V=5)]
    assert call("vep", action="pause", epoch=epoch)["paused"]
    call("vep", error=True, action="step", tick=0, epoch=epoch, inputs=incident)
    assert call("vep", action="resume", epoch=epoch)["tick"] == 0
    for bad in [[], incident * 2, [dict(part=terminal, e_V=5)]]:
        call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=bad)
    # A large value must not wrap to the expected integer tick.
    call("vep", error=True, action="step", epoch=epoch, tick=2**32, inputs=incident)
    for tick, wave in enumerate([5, -2, 0]):
        samples = step(call, epoch, tick, [dict(part=terminal, a_V=wave)])
        assert set(samples) == {terminal, probe}
        port, reversed_probe = samples[terminal], samples[probe]
        # Matched line. Current is positive into the terminal, away from the load.
        near(port["v_V"], wave / 2)
        near(port["i_A"], -wave / 100, 1e-9)
        near(port["b_V"], 0)
        near(reversed_probe["v_V"], -wave / 2)
        assert "i_A" not in reversed_probe
        call("vep", error=True, action="step", epoch=epoch, tick=tick, inputs=incident)
    assert call("vep", action="status")["tick"] == 3
    assert call("get_design") == before
    call("save_design", path=str(path))
    assert epoch not in path.read_text(encoding="utf-8")
    call("new_design")
    call("open_design", path=str(path))
    assert not call("vep", action="status")["active"]
    assert call("vep", action="list")["ports"] == ports
    fresh = start(call, bindings)
    assert fresh != epoch
    call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=incident)
    step(call, fresh, 0, incident)
    call("remove_part", part=load)
    call("vep", error=True, action="step", epoch=fresh, tick=1, inputs=incident)
    assert not call("vep", action="status")["active"]
    call("add_part", type="resistor", label="New", properties={"resistance": "150Ω"})
    call("connect", wires=[["New.pin0", "T.plus"], ["New.pin1", "T.minus"]])
    restarted = start(call, bindings)
    assert restarted not in (epoch, fresh)
    reflected = step(call, restarted, 0, incident)[terminal]
    near(reflected["v_V"], 3.75)
    near(reflected["b_V"], 2.5)
    call("vep", action="stop", epoch=restarted)
    print("PASS matched line, reversed observer, input validation, stale steps, offline reload and edit invalidation")


def twoport(call):
    call("new_design")
    source = call("add_part", type="vep_terminal", label="S")["id"]
    network = call("add_part", type="vep_twoport", label="Y")["id"]
    call("add_part", type="resistor", label="R", properties={"resistance": "50Ω"})
    call("connect", wires=[["S.plus", "Y.plus1"], ["S.minus", "Y.com"],
                           ["Y.plus2", "R.pin0"], ["Y.com", "R.pin1"]])
    epoch = start(call, [dict(part=source, mode="source", resistance_ohm=50),
                         dict(part=network, mode="twoport")])
    drive = dict(part=source, e_V=6)
    for invalid in [[1, 1], [.02, .05, .05, .02], [-.02, 0, 0, .02]]:
        call("vep", error=True, action="step", epoch=epoch, tick=0,
             inputs=[drive, dict(part=network, y_S=invalid)])

    # Three 50-ohm resistances in series, then a passive asymmetric matrix
    # that distinguishes row-major from transposed cross-admittance stamps.
    for tick, (y, v1, v2) in enumerate([([.02, -.02, -.02, .02], 4, 2),
                                       ([.02, 0, -.01, .02], 3, .75)]):
        samples = step(call, epoch, tick, [drive, dict(part=network, y_S=y)])
        s, n = samples[source], samples[network]
        near(s["v_V"], v1)
        near(s["i_A"], (v1 - 6) / 50, 1e-9)
        near(n["v_V"], v1)
        near(n["i_A"], (6 - v1) / 50, 1e-9)
        near(n["v2_V"], v2)
        near(n["i2_A"], -v2 / 50, 1e-9)
    call("vep", action="stop", epoch=epoch)
    assert not call("vep", action="status")["active"]
    print("PASS finite source, two-port passivity, port currents and asymmetric matrix orientation")


def invalid_and_short(call):
    call("new_design")
    part = call("add_part", type="vep_terminal", label="T")["id"]
    line = [dict(part=part, mode="line", resistance_ohm=50)]
    drive = [dict(part=part, a_V=5)]
    epoch = start(call, line)
    call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=drive)
    assert not call("vep", action="status")["active"]
    call("connect", wires=[["T.plus", "T.minus"]])
    fresh = start(call, line)
    assert fresh != epoch
    sample = step(call, fresh, 0, drive)[part]
    near(sample["v_V"], 0)
    near(sample["i_A"], -.1, 1e-9)
    near(sample["b_V"], -5)
    call("vep", action="stop", epoch=fresh)

    # Two separately wired islands should not acquire a common ground through
    # a read-only observer, even when both observer pins have physical contacts.
    call("new_design")
    probe = call("add_part", type="vep_terminal", label="P")["id"]
    bindings, drives = [], []
    for label, pin, volts in (("A", "plus", 5), ("B", "minus", 3)):
        call("add_part", type="resistor", label=label)
        source = call("add_part", type="vep_terminal", label=label + "src")["id"]
        bindings.append(dict(part=source, mode="source", resistance_ohm=50))
        drives.append(dict(part=source, e_V=volts))
        call("connect", wires=[[label + "src.plus", label + ".pin0"],
                               [label + "src.minus", label + ".pin1"],
                               ["P." + pin, label + ".pin0"]])
    epoch = start(call, bindings)
    assert len(step(call, epoch, 0, drives)) == 2
    call("vep", action="stop", epoch=epoch)
    epoch = start(call, bindings + [dict(part=probe, mode="observe")])
    call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=drives)
    assert not call("vep", action="status")["active"]
    print("PASS floating input and cross-island probe rejected, short sends a full negative reflection")


def high_impedance(call):
    call("new_design")
    port = call("add_part", type="vep_terminal", label="T")["id"]
    call("add_part", type="battery", label="B", properties={"voltage": "5V"})
    call("add_part", type="resistor", label="R", properties={"resistance": "1GΩ"})
    call("connect", wires=[["B.plus", "R.pin0"], ["R.pin1", "T.plus"], ["B.minus", "T.minus"]])
    epoch = start(call, [dict(part=port, mode="observe")])
    near(step(call, epoch, 0, [])[port]["v_V"], 5)
    call("vep", action="stop", epoch=epoch)
    print("PASS 1 GΩ series resistor does not load an observation")


def scope(call):
    call("new_design")
    port = call("add_part", type="vep_terminal", label="T")["id"]
    probe = call("add_part", type="tbs1052b", label="OSC", properties={"timeDiv": "100us"})["id"]
    call("connect", wires=[["T.plus", "OSC.ch1"], ["T.minus", "OSC.gnd"]])
    session = call("vep", action="start", step_s=.001,
                   bindings=[dict(part=port, mode="source", resistance_ohm=50)])
    call("control_scope", error=True, part=probe, action="run")
    for tick in range(2):
        call("vep", action="step", epoch=session["epoch"], tick=tick, inputs=[dict(part=port, e_V=5)])
    data = call("read_scope", part=probe, limit=0)
    near(data["simulatedSeconds"], .002)
    near(data["channels"]["CH1"]["meanV"], 5, .01)
    call("vep", action="stop", epoch=session["epoch"])
    assert call("read_scope", part=probe, limit=0)["total"] == 0
    print("PASS oscilloscope reads the external clock without advancing it")


def transient(call):
    call("new_design")
    part = call("add_part", type="vep_terminal", label="S")["id"]
    call("add_part", type="capacitor_ceramic", label="C", properties={"capacitance": "100nF"})
    call("connect", wires=[["S.plus", "C.pin0"], ["S.minus", "C.pin1"]])
    bindings = [dict(part=part, mode="source", resistance_ohm=50)]
    for _ in range(2):
        epoch = start(call, bindings)
        voltage = 0
        for tick, drive in enumerate([6, 6, 0]):
            # Backward Euler with RC = 5 us. A repeated request must not charge C twice.
            voltage = (5 * voltage + drive) / 6
            inputs = [dict(part=part, e_V=drive)]
            near(step(call, epoch, tick, inputs)[part]["v_V"], voltage)
            call("vep", error=True, action="step", epoch=epoch, tick=tick, inputs=inputs)
        call("vep", action="stop", epoch=epoch)
    print("PASS capacitor state advances in microsecond windows, resets across epochs")


def nonconvergent(call):
    call("new_design")
    source = call("add_part", type="vep_terminal", label="S")["id"]
    call("add_part", type="74hc04", label="U")
    # An inverter driving its own input has no stable Boolean solution.
    call("connect", wires=[["S.plus", "U.VCC"], ["S.minus", "U.GND"], ["U.1Y", "U.1A"]])
    epoch = start(call, [dict(part=source, mode="source", resistance_ohm=1)])
    call("vep", error=True, action="step", epoch=epoch, tick=0, inputs=[dict(part=source, e_V=5)])
    assert not call("vep", action="status")["active"]
    print("PASS nonconvergent feedback discards the session")


def main(exe, root):
    os.environ.pop("PV_DOCUMENT_OPERATIONS_DIR", None)
    os.environ["PV_MCP_PROTOCOL_ERRORS"] = "legacy"
    with McpStdioClient(exe, root) as client:
        schema = {t["name"]: t["outputSchema"] for t in client.request("tools/list")["tools"]}
        assert "vep" in schema, "vep missing from tools/list"

        def call(name, error=False, **args):
            result = client.request("tools/call", {"name": name, "arguments": args})
            assert result["isError"] == error, (name, args, result)
            if error:
                return
            data = result["structuredContent"]
            assert json.loads(result["content"][0]["text"]) == data
            errors = schema_errors(schema[name], data)
            assert not errors, (name, errors, data)
            return data

        manufacturing(call, root)
        line(call, root / "line.pvt")
        twoport(call)
        transient(call)
        invalid_and_short(call)
        high_impedance(call)
        scope(call)
        nonconvergent(call)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="pv-vep-") as tmp:
        main(sys.argv[1], Path(tmp))
