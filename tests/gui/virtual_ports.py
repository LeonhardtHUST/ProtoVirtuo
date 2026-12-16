"""Exercise the VEP clock in the actual desktop app with a live MCP client and XTEST."""
import asyncio
import json
import os
import secrets
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import run as gui
import pngcheck
sys.path.insert(0, str(gui.REPO / "tests/harness"))
from mcp_stdio_client import McpStdioClient

sys.path.insert(0, str(gui.REPO / "sdk"))
from vep import Client


def tool(client, name, **args):
    reply = client.request("tools/call", {"name": name, "arguments": args})
    assert not reply["isError"], reply
    return reply["structuredContent"]


async def exercise_gateway(binary, env, client, window, port, out):
    token = secrets.token_hex(24)
    env = dict(env, VEP_TOKEN=token, PYTHONPATH=str(gui.REPO / "sdk"))
    gateway = await asyncio.create_subprocess_exec(
        sys.executable, "-B", "-m", "vep.gateway", "--binary", str(binary), "--attach", "--tcp", "0",
        stdout=asyncio.subprocess.PIPE, env=env)
    try:
        address, = json.loads(await asyncio.wait_for(gateway.stdout.readline(), 30))
        sdk = Client(address, token)
        session = await sdk.call("start", bindings=[
            dict(part=port, mode="source", resistance_ohm=50)], step_s=1e-6)
        stream = sdk.samples()
        assert (await anext(stream))["ready"]
        result = await sdk.call("step", epoch=session["epoch"], tick=0, rows=[[dict(part=port, e_V=5)]])
        assert (await asyncio.wait_for(anext(stream), 5))["frames"] == result["frames"]
        assert abs(result["frames"][0]["samples"][0]["v_V"] - 2.5) < 1e-6
        await sdk.call("pause", epoch=session["epoch"])
        assert tool(client, "vep", action="status")["paused"]
        await sdk.call("resume", epoch=session["epoch"])
        window.click((325, 24))
        window.capture(out / "out/menu.png")
        window.click((370, 170), settle=.8)
        window.capture(out / "out/active.png")
        state = tool(client, "vep", action="status")
        assert state["time_s"] == 1e-6 and state["tick"] == 1 and not state["paused"]
        window.click((630, 602), settle=.7)
        window.capture(out / "out/offline.png")
        assert not tool(client, "vep", action="status")["active"]
        assert await asyncio.wait_for(anext(stream, None), 6) is None
        assert (await sdk.call("status"))["epoch"] is None
    finally:
        if gateway.returncode is None:
            gateway.terminate()
        await asyncio.wait_for(gateway.wait(), 15)
        assert gateway.returncode == 0


def render(binary, root, fixture, lang):
    out = gui.prepare_run_dir({"name": lang, "fixtures": []}, root)
    xvfb, display = gui.start_xvfb(out)
    try:
        env = gui.build_environment(out, display, {"HOME": os.environ["HOME"]})
        png = out / "out/window.png"
        proc = subprocess.run([binary, fixture, "--lang", lang, "--sheet", "vep",
                               "--screenshot", png, "--size", "1280x800", "--frames", "10"],
                              cwd=out / "work", env=env, capture_output=True, text=True, timeout=45, check=True)
        log = proc.stdout + proc.stderr
        (out / "log/render.log").write_text(log)
        assert "gui_render: video=x11 renderer=software" in log
        pngcheck.inspect(png, 1280, 800)
    finally:
        gui.stop_xvfb(xvfb, display)


def test_ports(binary, root):
    out = gui.prepare_run_dir({"name": "ports", "fixtures": []}, root)
    fixture = out / "fixtures/load.pvt"
    with McpStdioClient(binary, root / "fixture") as client:
        tool(client, "new_design", title="Virtual ports")
        port = tool(client, "add_part", type="vep_terminal", label="T", x=0, y=0)["id"]
        tool(client, "add_part", type="resistor", label="R", properties={"resistance": "50Ω"}, x=1200, y=0)
        tool(client, "add_part", type="vep_twoport", label="Y", x=2400, y=0)
        tool(client, "connect", wires=[["T.plus", "R.pin0"], ["T.minus", "R.pin1"]])
        tool(client, "save_design", path=str(fixture))

    for lang in ("en", "zh-CN"):
        render(binary, root, fixture, lang)
    xvfb, display = gui.start_xvfb(out)
    env = gui.build_environment(out, display, {"HOME": os.environ["HOME"]})
    env.pop("DE_NO_LIVE")
    window = gui.GuiSession(binary, out, env, fixture, gui.discover_toolchain()[0])
    client = McpStdioClient(binary, root / "attach", request_timeout=30)
    try:
        window.start()
        window.deadline = time.monotonic() + 100
        deadline = time.monotonic() + 20
        while not (Path(env["DE_LIVE_DIR"]) / f"{window.process.pid}.json").exists():
            assert time.monotonic() < deadline and window.process.poll() is None, "no live target"
            time.sleep(.05)
        with (out / "log/bridge.log").open("wb") as log:
            client._proc = subprocess.Popen([str(binary), "--mcp", "--attach"], env=env,
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, start_new_session=True)
            client.initialize()
            before = tool(client, "get_design")
            assert not before.get("standalone") and before["title"] == "Virtual ports"
            assert not tool(client, "vep", action="status")["active"]
            window.key("0")
            window.capture(out / "out/ports.png")
            # Drag from the unused two-port pin to the load in the fitted 1280x800 view.
            window.drag((739, 426), (527, 426), steps=48)
            lead = tool(client, "get_design")["wires"][-1]
            assert (lead["from"], lead["to"], lead["style"]) == ("Y.plus1", "R.pin1", "freehand"), lead
            window.key("ctrl+z")
            assert tool(client, "get_design") == before
            print("PASS freehand drag from a VEP pin and undo")
            asyncio.run(exercise_gateway(binary, env, client, window, port, out))
            assert tool(client, "get_design") == before
            window.key("Escape")
            original = tool(client, "vep", action="list")["ports"]
            for chord in ("ctrl+a", "ctrl+c", "ctrl+v"):
                window.key(chord)
            copied = tool(client, "vep", action="list")["ports"]
            assert len({p["part"] for p in copied}) == 2 * len(original)
            assert not tool(client, "vep", action="status")["active"]
            window.key("ctrl+z")
            assert tool(client, "vep", action="list")["ports"] == original
            print("PASS pasted ports have new IDs and remain offline after undo")
    finally:
        rc = client.close()
        window.stop()
        teardown = gui.stop_xvfb(xvfb, display)
    assert rc == 0 and not window.group_left and gui.check_xvfb_teardown(teardown)[0]
    print("PASS live clock, port menu, user disconnect and unchanged document")


if __name__ == "__main__":
    root = Path(tempfile.mkdtemp(prefix="pv-gui-vep-"))
    print(root, flush=True)
    test_ports(Path(sys.argv[1]).resolve(strict=True), root)
