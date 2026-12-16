#!/usr/bin/env python3
"""Real GUI/MCP wiring, replay and Ctrl+Z. Usage: wiring_live.py /path/to/ProtoVirtuo"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

TESTS = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TESTS / "gui"), str(TESTS / "harness")]
import run as gui
from mcp_stdio_client import McpStdioClient


def target_for(app):
    # Read only this GUI's target. Discovery tokens never enter the report.
    end = time.monotonic() + 15
    while time.monotonic() < end:
        for path in Path(app.env["DE_LIVE_DIR"]).glob("*.json"):
            try:
                record = json.loads(path.read_text())
            except (OSError, ValueError):
                continue
            if record.get("pid") == app.process.pid and record.get("target"):
                return record["target"]
        time.sleep(0.05)
    raise TimeoutError("no target for this GUI PID")


def check_wiring(app, client):
    def tool(name, args=None, **metadata):
        reply = client.request("tools/call", {"name": name, "arguments": args or {}, **metadata})
        assert not reply["isError"], reply["content"][0]["text"]
        return reply["structuredContent"]

    def edit(name, args, target):
        # The same payload, operation id and pre-edit revision must replay once.
        key = "op-" + name
        value = tool(name, args, target=target, operation_id=key)
        assert tool(name, args, target=target, operation_id=key) == value
        locator = {"scope": {"domain": "document", **{k: v for k, v in target.items() if k != "revision"}},
                   "operation_id": key}
        receipt = client.request("operations/query", {"locator": locator})["receipt"]
        assert receipt["state"] == "committed" and receipt["changed"]
        assert receipt["before_revision"] == target["revision"]
        assert receipt["after_revision"] == target["revision"] + 1
        print("PASS", name, "replay and one revision", receipt["after_revision"])
        return value

    first = target_for(app)
    initial = tool("get_design")
    assert not initial.get("standalone") and initial["title"] == "SYB wiring" and not initial["wires"]
    pairs = [["BB1.1u1", "BB1.1j8"], ["BB1.1a8", "BB1.1u15"]]
    failure = client.request("tools/call", {"name": "connect", "target": first,
                             "arguments": {"wires": [pairs[0], ["BB1.bad", "BB1.1j1"]]}})
    assert failure["isError"] and initial == tool("get_design")
    assert failure["structuredContent"]["issues"][0]["pointer"] == "/wires/1/0"
    batch = edit("connect", {"wires": pairs}, first)
    wired = tool("get_design")
    assert len(batch["connected"]) == len(wired["wires"]) == 2
    assert [[w["from"], w["to"]] for w in wired["wires"]] == pairs
    second = {**first, "revision": first["revision"] + 1}
    assert edit("tidy_wires", {}, second)["tidied"] == 2
    assert wired == tool("get_design")
    app.capture(app.run_dir / "out/tidy.png")
    app.key("ctrl+z")
    assert wired == tool("get_design"), "undo tidy must keep both connections"
    app.key("ctrl+z")
    assert initial == tool("get_design"), "undo batch must remove both wires"
    app.capture(app.run_dir / "out/undo.png")
    print("PASS rejected pair, attached document, Ctrl+Z tidy and batch")


def main(binary):
    root = Path(tempfile.mkdtemp(prefix="pv-mcp-wiring-"))
    print("evidence", root, flush=True)
    out = gui.prepare_run_dir({"name": "live", "fixtures": []}, root)
    fixture = out / "fixtures/syb.pvt"
    with McpStdioClient(binary, root / "standalone") as seed:
        for name, args in [("new_design", {"title": "SYB wiring"}),
                           ("add_part", {"type": "breadboard", "properties": {"size": "SYB-500"}}),
                           ("save_design", {"path": str(fixture)})]:
            assert not seed.request("tools/call", {"name": name, "arguments": args})["isError"]
    xvfb, display = gui.start_xvfb(out)
    env = gui.build_environment(out, display, {"HOME": os.environ["HOME"]})
    env.pop("DE_NO_LIVE")
    app = gui.GuiSession(binary, out, env, fixture, gui.discover_toolchain()[0])
    client = McpStdioClient(binary, root / "attach")
    try:
        app.start()
        with (out / "log/mcp.log").open("wb") as log:
            client._proc = subprocess.Popen([str(binary), "--mcp", "--attach"], env=env,
                                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=log, start_new_session=True)
            client.initialize()
            check_wiring(app, client)
    finally:
        rc = client.close()
        app.stop()
        gui.stop_xvfb(xvfb, display)
        report = {"gui": app.evidence(), "mcp_exit": rc, "rpc": client.trace, "display": display}
        (out / "out/run.json").write_text(json.dumps(report, indent=2))
    assert rc == 0 and not app.group_left


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(strict=True))
