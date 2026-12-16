#!/usr/bin/env python3
"""MCP bench checks. Pass --live under a dedicated Xvfb to check GUI acquisition."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from contract import schema_errors
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "harness"))
from mcp_stdio_client import McpStdioClient, isolated_environment


def assert_trace(data):
    assert data["total"] > 8 and len(data["x"]) == 8, data
    sine, dc = data["channels"]["CH1"], data["channels"]["CH2"]
    assert len(sine["volts"]) == len(dc["volts"]) == 8
    assert abs(sine["frequencyHz"] - 1000) < 1 and abs(sine["vpp"] - 4) < .01, sine
    assert abs(dc["meanV"] - 2) < .01 and "frequencyHz" not in dc, dc


def standalone(exe, root):
    with McpStdioClient(exe, root, request_timeout=40) as client:
        descriptors = {t["name"]: t for t in client.request("tools/list")["tools"]}

        def call(tool, error=False, **args):
            result = client.request("tools/call", {"name": tool, "arguments": args})
            assert result["isError"] == error, (tool, result)
            if error:
                return
            data = result["structuredContent"]
            assert json.loads(result["content"][0]["text"]) == data
            assert not schema_errors(descriptors[tool]["outputSchema"], data), (tool, data)
            return data

        call("load_example", name="Instrument bench")
        call("save_design", path=str(root.parent/"bench.pvt"))
        status = call("bench_status")
        assert not status["live"] and status["mode"] == "breadboard"
        parts = {p["type"]: p for p in status["parts"]}
        assert parts["test_probe"]["tipContacts"]
        osc = parts["tbs1052b"]["id"]
        assert call("read_scope", part=osc)["state"] == "idle"
        call("control_scope", part=osc, action="run")
        call("control_scope", part=osc, action="stop")
        trace = call("read_scope", part=osc, limit=8)
        assert_trace(trace)
        assert trace["state"] == "stop"
        assert call("read_scope", part=osc, offset=4, limit=4)["x"] == trace["x"][4:]
        call("read_scope", part=osc, limit=4097, error=True)
        call("control_scope", part="PS1", action="run", error=True)
        call("set_part_properties", part=osc, properties={"trigger": "CH2", "level": "9V"})
        assert call("read_scope", part=osc)["total"] == 0
        assert call("control_scope", part=osc, action="single")["state"] == "single"
        assert call("control_scope", part=osc, action="step")["state"] == "single"
        assert call("control_scope", part=osc, action="force")["state"] == "stop"
        assert call("read_scope", part=osc, limit=0)["trigger"] == "complete"
        call("new_design")
        board = call("add_part", type="breadboard", properties={"size": "SYB-500"})["id"]
        for pin, size in [("1u15", 15), ("1u16", 20), ("1j1", 5), ("P3_1", 25), ("J1B", 1)]:
            assert len(call("bench_status", board=board, hole=pin)["hole"]["bus"]) == size
        probe = call("attach_probe", part=board, pin="1u15", color="Blue", rotation=90)
        assert probe["lead"] == "lead" and probe["properties"]["color"] == "Blue"
        call("attach_probe", part=probe["id"], pin="tip", error=True)
        supply = call("add_part", type="utp1306")["id"]
        call("connect", from_part=probe["id"], from_pin="lead", to_part=supply, to_pin="plus")
        lead, = call("get_design")["wires"]
        assert lead["style"] == "freehand", lead
        original = call("get_wire", wire=lead["id"])
        for style in ("routed", "freehand"):
            wire = call("set_wire_style", wire=lead["id"], style=style)
            assert wire["style"] == style
            assert all(wire["points"][i] == original["points"][i] for i in (0, -1))
        linked = call("bench_status", board=board, hole="1u1")["hole"]
        assert "PS1.plus" in linked["externalPins"], linked
        assert call("bench_status", board=board, hole="1u16")["hole"]["net"] != linked["net"]
        assert call("set_project_mode", mode="multi_view")["mode"] == "multi_view"
        assert call("bench_status")["mode"] == "multi_view"
        assert call("set_project_mode", mode="breadboard")["mode"] == "breadboard"
        print("PASS standalone acquisition, trigger, paging, physical probe, SYB-500 and project mode")
        call("new_design")
        call("set_project_mode", mode="multi_view")
        call("add_part", type="resistor", x=0, y=0)
        call("add_part", type="resistor", x=2000, y=0)
        pair = dict(from_part="R1", from_pin="pin0", to_part="R2", to_pin="pin0")
        samples = [{"x": 400, "y": -380}, {"x": 1100, "y": -480}]
        call("connect", **pair, views=["breadboard"])
        call("connect", **pair, views=["schematic"], points=samples)
        call("connect", **pair, views=["pcb"], style="freehand", error=True)
        call("connect", **pair, views=["pcb"])
        bb, sch, pcb = call("get_design")["wires"]
        assert bb["style"] == pcb["style"] == "routed"
        assert sch["style"] == "freehand" and call("get_wire", wire=sch["id"])["pointCount"] > 4
        call("set_wire_style", wire=pcb["id"], style="freehand", error=True)
        stroke = call("set_wire_style", wire=bb["id"], style="freehand", points=samples)
        assert min(p["y"] for p in stroke["points"]) < -400
        saved = str(root.parent/"paths.pvt")
        call("save_design", path=saved)
        call("open_design", path=saved)
        assert call("get_wire", wire=bb["id"]) == stroke
        assert call("set_wire_style", wire=sch["id"], style="routed")["style"] == "routed"
        call("add_part", type="resistor", x=3300, y=500)
        branch = dict(from_part="R2", from_pin="pin0", to_part="R3", to_pin="pin0")
        call("connect", **branch, views=["breadboard"])
        assert call("get_design")["wires"][-1]["style"] == "freehand"
        call("connect", **branch, views=["schematic"])
        assert call("get_design")["wires"][-1]["style"] == "routed"
        print("PASS freehand defaults, conversion, curves, persistence and PCB exclusion")


def live(exe, root):
    # Public discovery records contain the private bridge token. Only check
    # for our own process and its target, never print the record.
    env = isolated_environment(root)
    env.pop("DE_NO_LIVE")
    env.update(DISPLAY=os.environ["DISPLAY"], SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software")
    if "XAUTHORITY" in os.environ:
        env["XAUTHORITY"] = os.environ["XAUTHORITY"]
    # A GUI on its welcome screen has no project and publishes no bridge.
    gui = subprocess.Popen([exe, root.parent/"bench.pvt"], env=env, cwd=root)
    try:
        record = Path(env["DE_LIVE_DIR"]) / f"{gui.pid}.json"
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            assert gui.poll() is None
            try:
                if json.loads(record.read_text()).get("target"):
                    break
            except (FileNotFoundError, json.JSONDecodeError):
                pass
            time.sleep(.1)
        else:
            raise TimeoutError("GUI did not publish an isolated target")

        proxy = root.parent/"proxy"
        proxy.mkdir()
        client = isolated_environment(proxy)
        client.pop("DE_NO_LIVE")
        client["DE_LIVE_DIR"] = env["DE_LIVE_DIR"]

        def call(tool, **args):
            msg = {"jsonrpc": "2.0", "method": "tools/call", "id": 1,
                   "params": {"name": tool, "arguments": args}}
            # Discovery records are rewritten on focus. Retry only a failed
            # initial attach, before the command could have reached the GUI.
            until = time.monotonic()+10
            while True:
                response = subprocess.run([exe, "--mcp", "--attach"], env=client, cwd=proxy,
                                          input=json.dumps(msg)+"\n", capture_output=True,
                                          text=True, timeout=30)
                if response.returncode == 0:
                    break
                if time.monotonic() > until or "no running app to attach to" not in response.stderr:
                    response.check_returncode()
                time.sleep(.1)
            result = json.loads(response.stdout)["result"]
            assert not result["isError"], (tool, result)
            return result["structuredContent"]

        assert call("get_design")["title"] == "Instrument bench"
        assert call("bench_status")["live"]
        assert call("control_scope", part="OSC1", action="run")["live"]
        deadline = time.monotonic()+20
        while True:
            trace = call("read_scope", part="OSC1", limit=8)
            if trace.get("channels", {}).get("CH1", {}).get("frequencyHz"):
                break
            if time.monotonic() > deadline:
                raise TimeoutError("No live scope trace")
            time.sleep(.1)
        assert_trace(trace)
        call("control_scope", part="OSC1", action="stop")
        one = call("read_scope", part="OSC1", limit=8)
        two = call("read_scope", part="OSC1", limit=8)
        assert one["state"] == "stop" and one["channels"] == two["channels"]
        assert one["x"] == two["x"] and two["simulatedSeconds"] > one["simulatedSeconds"]
        wire = call("get_design")["wires"][0]
        style = "routed" if wire["style"] == "freehand" else "freehand"
        call("set_wire_style", wire=wire["id"], style=style)
        assert call("get_wire", wire=wire["id"])["style"] == style
        assert call("set_project_mode", mode="multi_view")["mode"] == "multi_view"
        assert call("bench_status")["mode"] == "multi_view"
        print("PASS live GUI acquisition, stopped trace with advancing clock and project mode")
    finally:
        if gui.poll() is None:
            gui.terminate()
            try:
                gui.wait(timeout=4)
            except subprocess.TimeoutExpired:
                gui.kill()
                gui.wait()


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="pv-mcp-bench-") as tmp:
        directory = Path(tmp)
        os.environ["PV_DOCUMENT_OPERATIONS_DIR"] = str(directory/"operations")
        standalone(binary, directory/"stdio")
        if "--live" in sys.argv:
            (directory/"gui").mkdir()
            live(binary, directory/"gui")
