#!/usr/bin/env python3
"""Compare standalone and attached tool results against a normal SDL window.

    xvfb-run -a -s '-screen 0 1440x960x24 -dpi 96 -nolisten tcp' \
      python3 -B tests/mcp_contract/live_parity.py build/ProtoVirtuo --undo

--undo needs xdotool and a dedicated display. No account or model is used.
"""
import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "harness"))
from mcp_stdio_client import isolated_environment

READ = ("get_design", {})
SCENARIO = [READ, ("add_part", {"type": "led"}), READ,
            ("remove_part", {"part": 99999}), READ,
            ("simulate", {"pressed": ["missing-button"]}), READ]


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def run(exe, env, mode, calls, target=None):
    env = dict(env, PV_MCP_HINTS="1")
    messages = [("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}})]
    for name, args in calls:
        params = {"name": name, "arguments": args}
        if target and name == "add_part":
            params["target"] = target
        messages.append(("tools/call", params))
    data = "".join(json.dumps(dict(jsonrpc="2.0", id=i, method=m, params=p)) + "\n"
                   for i, (m, p) in enumerate(messages, 1))
    proc = subprocess.run([exe, "--mcp", mode], input=data, env=env, cwd=env["TMPDIR"],
                          stdout=subprocess.PIPE, text=True, timeout=30, check=True)
    replies = [json.loads(line) for line in proc.stdout.splitlines()]
    check([r.get("id") for r in replies] == list(range(1, len(messages) + 1)),
          f"{mode} missing or unordered replies")
    check(all("result" in r for r in replies), f"{mode} unexpected JSON-RPC error")
    return [r["result"] for r in replies[1:]]


def success(result):
    check(result["isError"] is False, "expected successful tool call")
    body = result["structuredContent"]
    check(json.loads(result["content"][0]["text"]) == body, "text and structured result differ")
    return body


def verify(results, live):
    initial, added, edited, bad_write, after_write, bad_read, after_read = results
    before = success(initial)
    check("analyze_placement" in added["content"][1]["text"], "missing placement hint")
    check("get_design" in bad_write["content"][1]["text"], "missing recovery hint")
    check(len(bad_read["content"]) == 1, "duplicate recovery hint")
    if live:
        check("look" in edited["content"][1]["text"], "missing live inspection hint")
    check(before["title"] == "Parity" and not before["parts"], "wrong fixture")
    check(before.get("standalone", False) is (not live), "wrong attachment mode")
    part, current = success(added), success(edited)
    check(len(current["parts"]) == 1 and current["parts"][0]["id"] == part["id"]
          and current["parts"][0]["type"] == "led", "successful edit not observed")
    check(success(after_write) == current == success(after_read), "rejection changed the design")
    failures = []
    for name, error in (("remove_part", bad_write), ("simulate", bad_read)):
        check(error["isError"] is True, f"{name} failed to reject a nonexistent part")
        issues = error.get("structuredContent", {}).get("issues")
        check(issues and len(issues) == 1 and issues[0]["code"] == "PART_NOT_FOUND"
              and issues[0]["severity"] == "error" and isinstance(issues[0]["pointer"], str)
              and issues[0]["message"], f"{name} missing structured PART_NOT_FOUND (live={live})")
        failures.append((issues, error["content"][0]["text"]))
    return before, failures


def wait_target(app, env):
    path = Path(env["DE_LIVE_DIR"]) / f"{app.pid}.json"
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        check(app.poll() is None, "GUI exited before publishing its target")
        try:
            record = json.loads(path.read_text())
            if record.get("pid") == app.pid and record.get("target"):
                return record["target"]
        except (FileNotFoundError, json.JSONDecodeError):
            pass  # record is republished during startup and after edits
        time.sleep(0.05)
    raise TimeoutError("GUI did not publish a target")


@contextmanager
def live_session(exe, root, fixture):
    """Share one isolated SDL session and wait for a successful read before any edits."""
    gui = root / "gui"
    gui.mkdir()
    env = isolated_environment(gui)
    env.pop("DE_NO_LIVE")
    env.update(DISPLAY=os.environ["DISPLAY"], SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software")
    if "XAUTHORITY" in os.environ:
        env["XAUTHORITY"] = os.environ["XAUTHORITY"]
    app = subprocess.Popen([exe, fixture], cwd=gui, env=env)
    try:
        proxy = root / "proxy"
        proxy.mkdir()
        client = isolated_environment(proxy)
        client.pop("DE_NO_LIVE")
        client["DE_LIVE_DIR"] = env["DE_LIVE_DIR"]
        # Discovery may be published before the first window focus rewrite.
        deadline = time.monotonic() + 25
        while True:
            target = wait_target(app, env)
            try:
                success(run(exe, client, "--attach", [READ])[0])
                break
            except subprocess.CalledProcessError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.1)
        yield app, env, client, target
    finally:
        if app.poll() is None:
            app.terminate()
            try:
                app.wait(timeout=2)
            except subprocess.TimeoutExpired:
                app.kill()
                app.wait(timeout=2)


def exercise(args, root):
    fixture = root / "fixture.pvt"
    isolated = isolated_environment(root)
    seed = [("new_design", {"title": "Parity"}), ("save_design", {"path": str(fixture)})]
    new, saved, *local = run(args.exe, isolated, "--standalone", seed + SCENARIO)
    success(new)
    success(saved)
    _, expected = verify(local, False)

    with live_session(args.exe, root, fixture) as (app, env, client, target):
        attached = run(args.exe, client, "--attach", SCENARIO, target)
        before = success(attached[0])
        brief = run(args.exe, client, "--attach", [("get_design", {"summary": True})])[0]
        check(success(brief)["parts"] == [{k: p[k] for k in ("id", "label", "type")}
                                          for p in success(attached[2])["parts"]], "live part identities")
        check("summary" in success(brief) and "\n" not in brief["content"][0]["text"], "compact live summary")
        check(wait_target(app, env) == dict(target, revision=target["revision"] + 1),
              "expected one revision on the original document")
        image, invalid = run(args.exe, client, "--attach", [("look", {"view": "breadboard"}), ("look", {"view": "bad"})])
        check(success(image)["bytes"] > 0 and image["content"][1]["type"] == "image"
              and image["content"][1]["data"].startswith("iVBORw0KGgo"), "expected a live PNG")
        check(invalid["isError"] and all(block["type"] == "text" for block in invalid["content"]),
              "a rejected request must not repeat the earlier image")
        if args.undo:
            # Use XTEST and a modifier delay for SDL's X11 keymap (tests/gui/run.py).
            subprocess.run(["xdotool", "search", "--onlyvisible", "--pid", str(app.pid), "--name", ".",
                            "windowfocus", "--sync", "key", "--clearmodifiers", "--delay", "120",
                            "ctrl+z"], env=env, check=True, timeout=5)
            deadline = time.monotonic() + 5
            while success(run(args.exe, client, "--attach", [READ])[0]) != before:
                if time.monotonic() > deadline:
                    raise TimeoutError("UI undo did not restore the original design")
                time.sleep(0.1)
            print("PASS: Ctrl+Z restored the original design on fresh attach")
        _, actual = verify(attached, True)
        check(actual == expected, "live and standalone issues or error text differ")
    print("PASS: live target, one edit, unchanged state on rejection, read/write issue parity")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=lambda s: Path(s).resolve(strict=True))
    parser.add_argument("--undo", action="store_true")
    with tempfile.TemporaryDirectory(prefix="pv-live-parity-") as scratch:
        exercise(parser.parse_args(), Path(scratch))
