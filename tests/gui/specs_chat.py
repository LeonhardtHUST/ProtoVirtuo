#!/usr/bin/env python3
"""Native X11 smoke, real input and live readback. Uses only synthetic agents.

    python3 -B tests/gui/specs_chat.py /path/to/ProtoVirtuo
"""
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
import time

import run as gui
import pngcheck

sys.path.insert(0, str(gui.REPO / "tests/harness"))
from mcp_stdio_client import McpStdioClient


def fake_agent(root):
    # The discovery shell reports just this executable, regardless of the
    # developer's login shell and locally installed agents.
    agent = root / "claude"
    agent.write_text('''#!/usr/bin/python3
import json, sys, time
from pathlib import Path
root = Path(__file__).parent
with (root / "runs.jsonl").open("a") as f:
    f.write(json.dumps(sys.argv) + "\\n")
root.joinpath("started").touch()
def emit(items):
    print(json.dumps({"type":"assistant","message":{"content": items}}), flush=True)
print(json.dumps({"type":"system","subtype":"init","session_id":"sess-test"}), flush=True)
emit([{"type":"text","text":"Synthetic α 测试"}])
emit([{"type":"tool_use","name":"mcp__ProtoVirtuo__"+name,"input":{}}
      for name in ["measure","look","tidy_wires"]])
emit([{"type":"text","text":"Initial reply"}])
end = time.monotonic()+60
for stage in ["more","last"]:
    while not root.joinpath(stage).exists() and time.monotonic()<end:
        time.sleep(.05)
    if stage == "last":
        emit([{"type":"text","text":chr(0x200b)*500+"测"*400}])
    emit([{"type":"text","text":"\\n".join(stage+" row "+str(i) for i in range(30))}])
    root.joinpath(stage+"-sent").touch()
print('{"type":"result","is_error":false}', flush=True)
''')
    shell = root / "discover"
    shell.write_text(f"#!/bin/sh\necho '{agent}'\n")
    for path in (shell, agent):
        path.chmod(0o700)
    return str(shell)


def capture(binary, root, name, args):
    out = gui.prepare_run_dir({"name": name, "fixtures": []}, root)
    xvfb, display = gui.start_xvfb(out)
    try:
        env = gui.build_environment(out, display, {"HOME": os.environ["HOME"], "SHELL": fake_agent(out)})
        picture = out / "out/window.png"
        cmd = [str(binary), "--screenshot", str(picture), "--frames", "10", "--size", "1280x800", *args]
        result = subprocess.run(cmd, cwd=out / "work", env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=55)
        (out / "log/app.log").write_text(result.stdout)
        assert not (out / "started").exists(), "unexpected default agent"
        assert result.returncode == 0 and "FAILED" not in result.stdout, (result.returncode, result.stdout[:500])
        assert "gui_render: video=x11 renderer=software" in result.stdout
        stats = pngcheck.inspect(picture, 1280, 800)
        (out / "out/info.json").write_text(json.dumps(dict(command=cmd, display=display,
            returncode=result.returncode, png=stats), indent=2))
        return result.stdout
    finally:
        gui.stop_xvfb(xvfb, display)


def wait_for(test, message, timeout=18):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if test():
            return
        time.sleep(.08)
    raise AssertionError(message)


def exercise(s, client):
    out = s.run_dir / "out"

    def tool(name, **args):
        result = client.request("tools/call", {"name": name, "arguments": args})
        assert not result["isError"], result["content"][0]["text"][:256]
        return result["structuredContent"]

    def specs():
        return tool("get_design").get("specs", [])

    def shot(name):
        s.capture(out / (name + ".png"))

    def field(point, text):
        s.click(point)
        s.key("ctrl+a")
        s.type_text(text)

    def copied():
        return subprocess.check_output(["xsel", "--clipboard", "--output"], env=s.env,
                                       text=True, timeout=5)

    def mark(stage):
        (s.run_dir / stage).touch()
        wait_for((s.run_dir / (stage+"-sent")).exists, "synthetic output timed out")
        time.sleep(.65)

    def pixels(geometry):
        return subprocess.check_output(["import", "-window", s.window_id, "-crop", geometry,
                                        "-depth", "8", "rgb:-"], env=s.env, timeout=10)

    def sheet_open():
        return pixels("1x1+15+310")[0] < 200

    first = tool("get_design")
    assert first["title"] == "Spec and chat test" and not first.get("standalone")
    shot("00-start")
    s.click((325, 24))
    shot("01-menu")
    s.click((370, 140), settle=1)
    wait_for(sheet_open, "menu did not open specs")
    shot("02-sheet")
    field((721, 202), "missing")
    s.click((877, 315))
    assert not specs(), "invalid signal accepted"
    field((721, 202), "LED1")
    field((409, 267), "5")
    s.click((877, 315))
    assert not specs(), "inverted limits accepted"
    field((409, 267), "0")
    s.click((877, 315), settle=1.1)
    shot("03-added")
    saved = specs()
    assert len(saved) == 1 and saved[0]["signal"] == "LED1" and saved[0]["author"] == "user", saved
    s.click((838, 370), settle=1.8)

    def has_green(geometry):
        data = pixels(geometry)
        return any(g > r+40 and g > b+20 for r,g,b in zip(*[iter(data)]*3))

    def badge_ready():
        return has_green("160x28+780+60")

    wait_for(lambda: has_green("400x18+355+480"), "no completed tolerance result row", 45)
    shot("04-scan")
    checked = tool("check_specs", tolerances=True)["specs"][0]
    assert checked["pass"] and checked["tolerance"]["holds"], checked
    s.click((902, 450), settle=1)
    shot("04-removed")
    assert not specs(), "remove did not delete requirement"
    s.key("Escape")
    s.key("ctrl+z")
    wait_for(lambda: specs() == saved, "undo removal")
    wait_for(badge_ready, "nominal result after undo")
    s.key("ctrl+y")
    wait_for(lambda: not specs(), "redo removal")
    s.key("ctrl+z")
    wait_for(lambda: specs() == saved, "restore requirement")
    wait_for(badge_ready, "nominal result before save")
    s.key("ctrl+s")
    wait_for(lambda: json.loads(s.document.read_text()).get("specs"), "save missing specs")
    shot("05-badge")
    s.click((875, 76))
    wait_for(sheet_open, "badge did not open specs")
    shot("06-reopened")
    s.key("Escape")
    wait_for(lambda: not sheet_open(), "spec sheet did not close")
    print("PASS live add/remove/preview, tolerance, undo/redo and save", flush=True)

    s.click((303, 494))  # LED1 body on the fixed fixture
    s.key("Delete")
    broken = tool("check_specs")["specs"][0]
    assert broken.get("error") and not broken["pass"], broken
    wait_for(lambda: not badge_ready(), "badge still green after removal")
    shot("06a-signal-removed")
    s.click((700, 100))
    s.key("ctrl+z")
    wait_for(lambda: tool("check_specs")["specs"][0]["pass"], "undo did not restore signal")
    wait_for(badge_ready, "badge did not recover")
    shot("06b-signal-restored")

    s.click((1225, 67), settle=.7)
    shot("07-chat")
    s.click((1030, 520))
    s.type_text("hello")
    s.key("Return")
    wait_for((s.run_dir / "started").exists, "stand-in did not start")
    time.sleep(1.3)
    group = pixels("235x46+987+284")
    shot("08-tools")
    s.click((1050, 321))
    assert pixels("235x46+987+284") != group, "tool group did not expand"
    shot("09-expanded")
    s.key("ctrl+a")
    s.key("ctrl+c")
    selected = copied()
    assert "Synthetic α 测试" in selected and "Tidying wires" in selected, selected[:180]
    s.key("Escape")
    mark("more")
    def rows():
        return pixels("245x115+975+238")

    bottom = rows()
    shot("10-bottom")
    s._xdotool("mousemove", "--window", s.window_id, "1020", "375", "click", "--repeat", "8", "4")
    time.sleep(.5)
    history = rows()
    assert history != bottom, "wheel did not scroll"
    shot("11-history")
    mark("last")
    assert rows() == history, "stream interrupted reading"
    shot("12-still-history")
    s.click((1115, 469))
    wait_for(lambda: rows() != history, "latest did not resume following")
    shot("13-latest")
    s.click((1115, 580))
    transcript = copied()
    assert "last row 29" in transcript and "more row 0" in transcript, transcript[:180]
    assert "测"*400 in transcript
    print("PASS tool expansion, UTF-8 selection and transcript copy", flush=True)
    runs = s.run_dir / "runs.jsonl"
    first_run = json.loads(runs.read_text().splitlines()[0])
    assert "--mcp-config" in first_run and "--strict-mcp-config" in first_run, first_run
    assert "--resume" not in first_run, first_run

    # MCP tab: copy the guided prompt and manual config, then send the prompt to
    # the active session with the temporary per-run MCP config attached.
    time.sleep(0.8)
    s.click((1190, 100), settle=0.6)
    shot("14-mcp")
    s.click((1195, 460), settle=0.4)
    prompt = copied()
    assert "get_design" in prompt and "ProtoVirtuo MCP" in prompt, prompt
    s._xdotool("mousemove", "--window", s.window_id, "1115", "350", "click", "--repeat", "12", "5")
    time.sleep(0.6)
    shot("15-mcp-manual")
    s.click((1115, 560), settle=0.4)
    config = copied()
    assert '"mcpServers"' in config and '"--mcp"' in config, config
    s._xdotool("mousemove", "--window", s.window_id, "1115", "350", "click", "--repeat", "12", "4")
    time.sleep(0.6)
    s.click((1048, 460), settle=0.5)
    wait_for(lambda: len(runs.read_text().splitlines()) >= 2, "guided prompt did not start the active session")
    second_run = json.loads(runs.read_text().splitlines()[1])
    assert "--resume" in second_run and "sess-test" in second_run, second_run
    assert "--mcp-config" in second_run and "--strict-mcp-config" in second_run, second_run
    assert any("get_design" in a for a in second_run), second_run
    time.sleep(0.8)
    shot("16-mcp-sent")
    print("PASS MCP tab manual config and guided temporary MCP prompt", flush=True)
    return saved


def live(binary, root):
    out = gui.prepare_run_dir({"name": "live", "fixtures": []}, root)
    fixture = out / "fixtures/example.pvt"
    data = json.loads((gui.REPO / "examples/LED_with_battery.dez").read_text())
    data["title"] = "Spec and chat test"
    fixture.write_text(json.dumps(data))
    xvfb, display = gui.start_xvfb(out)
    env = gui.build_environment(out, display, {"HOME": os.environ["HOME"], "SHELL": fake_agent(out)})
    env.pop("DE_NO_LIVE")
    app = gui.GuiSession(binary, out, env, fixture, gui.discover_toolchain()[0])
    client = McpStdioClient(binary, root / "attach", request_timeout=45, total_timeout=240)
    result = "FAIL"
    try:
        app.start()
        app.deadline = time.monotonic() + 230
        wait_for((Path(env["DE_LIVE_DIR"]) / f"{app.process.pid}.json").exists, "GUI target unavailable")
        with (out / "log/mcp.log").open("wb") as log:
            client._proc = subprocess.Popen([str(binary), "--mcp", "--attach"], env=env,
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, start_new_session=True)
            client.initialize()
            saved = exercise(app, client)
        with McpStdioClient(binary, root / "reopen") as reader:
            opened = reader.request("tools/call", {"name": "open_design", "arguments": {"path": str(fixture)}})
            assert not opened["isError"]
            loaded = reader.request("tools/call", {"name": "get_design", "arguments": {}})
            assert loaded["structuredContent"]["specs"] == saved
        result = "PASS"
    finally:
        rc = client.close()
        app.stop()
        teardown = gui.stop_xvfb(xvfb, display)
        stats = app.evidence() if hasattr(app, "argv") else {}
        stats.update(status=result, mcp_exit=rc, display=teardown, platform=platform.platform(),
                     commit=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=gui.REPO, text=True).strip(),
                     binary_sha256=gui.sha256_of(binary))
        (out / "out/report.json").write_text(json.dumps(stats, indent=2))
    assert rc == 0 and not app.group_left and gui.check_xvfb_teardown(teardown)[0]


def main(binary):
    root = Path(tempfile.mkdtemp(prefix="pv-specs-chat-"))
    print(root, flush=True)
    trace = capture(binary, root, "custom", ["--lang", "en", "--ai", "TEST",
                      "--agent-cmd", "/usr/bin/echo CUSTOM_AGENT_OK"])
    assert "CUSTOM_AGENT_OK" in trace, trace[:500]
    print("PASS screenshot uses custom agent", flush=True)
    for lang in ("en", "zh-CN"):
        capture(binary, root, lang, ["--lang", lang, "--sheet", "specs", "--example", "0"])
    print("PASS English and Chinese frames", flush=True)
    live(binary, root)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(strict=True))
