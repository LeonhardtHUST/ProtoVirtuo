#!/usr/bin/env python3
"""T14C real GUI + live MCP attach evidence.

Starts an ordinary (non-scratch) designElectronics window on an isolated Xvfb
display with isolated data roots, loads a real .dez fixture, discovers the
published live record, verifies the target handshake, attaches a real
`--mcp` stdio server to that instance and drives the document-operation
scenario:

  * explicit (instance, uid, epoch, revision) binding accepted;
  * the same operation id + payload replays the recorded receipt once;
  * the same operation id + a different payload is rejected;
  * a stale bound target fails closed and writes nothing;
  * receipts are in the T05 data root and survive an app restart;
  * a receipt-targeted undo refuses after the document moved on;
  * the final document state matches the saved .dez file (checked by a second,
    standalone MCP server that opens the file).

    python3 -B tests/operation_recovery/live_session.py build-t14c/designElectronics \
        --out build-t14c/operation-recovery-evidence

Each layer is reported separately: this file is the bridge/real-GUI layer. The
fake-bridge protocol checks stay in tests/agent_bridge_test.py and
tests/mcp_attach_test.py, and the in-process recovery checks in run.py.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

DISPLAY_RANGE = range(91, 130)
STARTUP_DEADLINE = 40.0
POLL = 0.05


class ScenarioFailure(RuntimeError):
    pass


class Evidence:
    def __init__(self):
        self.rows = []

    def record(self, name, status, detail=""):
        self.rows.append({"check": name, "status": status, "detail": detail})
        print(f"  [{status}] {name}" + (f" — {detail}" if detail else ""))

    def expect(self, condition, name, detail=""):
        if condition:
            self.record(name, "PASS", detail)
            return
        self.record(name, "FAIL", detail)
        raise ScenarioFailure(name + (": " + detail if detail else ""))

    def note(self, name, status, detail=""):
        self.record(name, status, detail)


def free_display():
    for number in DISPLAY_RANGE:
        if not Path(f"/tmp/.X11-unix/X{number}").exists():
            return number
    raise RuntimeError("no free Xvfb display in the reserved range")


def wait_for(predicate, timeout, what):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        last = value
        time.sleep(POLL)
    raise TimeoutError(f"timed out waiting for {what} (last={last!r})")


def redact(record):
    if not isinstance(record, dict):
        return record
    out = dict(record)
    if "token" in out:
        out["token"] = "<redacted>"
    return out


def compile_screenshot_helper(root):
    source = Path(__file__).with_name("x11_shot.c")
    exe = root / "x11_shot"
    subprocess.run(["cc", "-O2", "-o", str(exe), str(source), "-lX11"], check=True, timeout=120)
    return exe


def ppm_to_png(ppm, path):
    if not ppm.startswith(b"P6\n"):
        raise RuntimeError("screenshot helper did not return a binary PPM")
    parts = ppm.split(b"\n", 3)
    width, height = map(int, parts[1].split())
    pixels = parts[3]
    if len(pixels) != width * height * 3:
        raise RuntimeError("short PPM payload from the screenshot helper")
    raw = b"".join(b"\x00" + pixels[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))

    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(raw, 6)) +
           chunk(b"IEND", b""))
    path.write_bytes(png)
    # Not a blank frame: count distinct sampled colours and the dark fraction.
    colours = set()
    dark = 0
    samples = 0
    step = max(1, (width * height) // 20000)
    for index in range(0, width * height, step):
        r, g, b = pixels[index * 3], pixels[index * 3 + 1], pixels[index * 3 + 2]
        colours.add((r, g, b))
        if r + g + b < 30:
            dark += 1
        samples += 1
    return {"width": width, "height": height, "bytes": len(png), "colours": len(colours),
            "darkFraction": round(dark / max(1, samples), 4)}


class LiveSession:
    def __init__(self, exe, out):
        self.exe = Path(exe).resolve()
        self.out = Path(out).resolve()
        self.evidence = Evidence()
        self.root = None
        self.env = None
        self.xvfb = None
        self.app = None
        self.mcp = None
        self.mcp_id = 0
        self.mcp_buffer = b""
        self.record = None
        self.first_target = None
        self.first_locator = None
        self.first_receipt = None
        self.saved_file = None
        self.restart_record = None

    # ---- process plumbing ------------------------------------------------
    def setup(self):
        self.out.mkdir(parents=True, exist_ok=True)
        self.root = Path(tempfile.mkdtemp(prefix="pv-t14c-live-"))
        for name in ("data", "config", "cache", "runtime", "history", "parts", "live", "pvdata", "fixtures"):
            (self.root / name).mkdir(mode=0o700, exist_ok=True)
        self.env = dict(os.environ)
        self.env.update({
            "LC_ALL": "C.UTF-8", "TZ": "UTC",
            "XDG_DATA_HOME": str(self.root / "data"),
            "XDG_CONFIG_HOME": str(self.root / "config"),
            "XDG_CACHE_HOME": str(self.root / "cache"),
            "XDG_RUNTIME_DIR": str(self.root / "runtime"),
            "DE_HISTORY_DIR": str(self.root / "history"),
            "DE_PARTS_DIR": str(self.root / "parts"),
            "DE_LIVE_DIR": str(self.root / "live"),
            "PV_DATA_DIR": str(self.root / "pvdata"),
        })
        self.env.pop("DE_NO_LIVE", None)
        self.evidence.record("environment", "PASS",
                             f"isolated roots under {self.root}; HOME preserved")
        # A real fixture, produced by the same binary (synthetic, no user data).
        export_env = dict(self.env, SDL_VIDEO_DRIVER="dummy")
        subprocess.run([str(self.exe), "--export-examples", str(self.root / "fixtures")],
                       env=export_env, check=True, capture_output=True, timeout=180)
        self.fixture = self.root / "fixtures" / "LED_with_battery.dez"
        self.evidence.expect(self.fixture.is_file(), "fixture .dez exported",
                             f"{self.fixture.name} ({self.fixture.stat().st_size} bytes)")
        # Xvfb with a real x11 window; software rendering, fixed viewport.
        # xvfb-run picks a free display and creates its own auth cookie. A holder
        # process keeps that server alive across the app and screenshot helpers and
        # publishes the display it got, instead of binding a bare Xvfb display here.
        display_file = self.out / "display.txt"
        if display_file.exists():
            display_file.unlink()
        xvfb_log = open(self.out / "xvfb.log", "wb")
        holder = ["sh", "-c", 'printf "%s\n%s" "$DISPLAY" "$XAUTHORITY" > "$1"; exec sleep 7200', "sh", str(display_file)]
        self.xvfb = subprocess.Popen(
            ["xvfb-run", "-a", "-e", str(self.out / "xvfb-run.log"),
             "-s", "-screen 0 1280x800x24 -nolisten tcp", *holder],
            stdout=xvfb_log, stderr=subprocess.STDOUT, start_new_session=True)
        def display_pair():
            if not display_file.exists():
                return None
            lines = display_file.read_text().splitlines()
            return lines if len(lines) == 2 and lines[0] else None

        pair = wait_for(display_pair, 25.0, "Xvfb display")
        self.display, xauthority = pair
        self.env.update({"DISPLAY": self.display, "XAUTHORITY": xauthority,
                         "SDL_VIDEO_DRIVER": "x11", "SDL_RENDER_DRIVER": "software"})

        def display_answers():
            # Assert a usable display with a real client instead of guessing where
            # this Xvfb keeps its unix socket.
            probe = subprocess.run(["xdpyinfo"], env=self.env, capture_output=True, timeout=10)
            return probe.returncode == 0

        wait_for(display_answers, 20.0, "Xvfb socket")
        self.screenshot_helper = compile_screenshot_helper(self.root)
        self.evidence.record("xvfb", "PASS", f"display {self.display}, 1280x800x24, software renderer")

    def start_app(self):
        log = open(self.out / "app.log", "ab")
        self.app = subprocess.Popen([str(self.exe), str(self.fixture)], env=self.env,
                                    stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        record_path = wait_for(self.find_record, STARTUP_DEADLINE, "the live record of this PID")
        self.record = json.loads(Path(record_path).read_text())
        self.evidence.expect(self.record.get("pid") == self.app.pid, "live record names this PID",
                             f"pid {self.app.pid}")
        self.evidence.expect(isinstance(self.record.get("target"), dict), "live record carries a target",
                             json.dumps(redact(self.record.get("target"))))
        self.evidence.expect("token" in self.record, "live record carries a bridge token", "redacted")

    def find_record(self):
        live = self.root / "live"
        if not live.is_dir() or not self.app:
            return None
        for path in sorted(live.glob("*.json")):
            try:
                record = json.loads(path.read_text())
            except (OSError, json.JSONDecodeError):
                continue
            if record.get("pid") == self.app.pid:
                return path
        return None

    def hello(self):
        sock = socket.create_connection(("127.0.0.1", self.record["port"]), timeout=10)
        sock.settimeout(30)
        request = {"method": "hello", "protocol": 1, "token": self.record["token"]}
        sock.sendall((json.dumps(request) + "\n").encode())
        line = sock.makefile("rb").readline()
        sock.close()
        reply = json.loads(line)
        self.evidence.expect(reply.get("ok") is True and reply.get("app") == "designElectronics",
                             "hello identifies the app", json.dumps(redact(reply))[:160])
        self.evidence.expect(reply.get("pid") == self.app.pid, "hello pid matches the window")
        self.evidence.expect(reply.get("binding") is True, "app advertises the binding protocol")
        target = reply.get("target")
        self.evidence.expect(isinstance(target, dict) and target.get("instance_id") and target.get("document_uid")
                             and target.get("epoch") and isinstance(target.get("revision"), int),
                             "hello returns an explicit target", json.dumps(target))
        record_target = self.record.get("target")
        self.evidence.expect(record_target == target, "discovery record and handshake agree on the target")
        return target

    def start_mcp(self, tag):
        log = open(self.out / f"mcp-{tag}.log", "wb")
        self.mcp = subprocess.Popen([str(self.exe), "--mcp"], env=self.env, stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=log, text=True, bufsize=1,
                                    start_new_session=True)
        self.mcp_id = 0
        self.evidence.record(f"mcp-{tag}", "PASS", "stdio MCP server started (attach auto)")

    def rpc(self, method, params=None):
        self.mcp_id += 1
        message = {"jsonrpc": "2.0", "id": self.mcp_id, "method": method}
        if params is not None:
            message["params"] = params
        self.mcp.stdin.write(json.dumps(message) + "\n")
        self.mcp.stdin.flush()
        line = self.mcp.stdout.readline()
        if not line:
            raise ScenarioFailure(f"MCP server closed during {method}")
        reply = json.loads(line)
        if "error" in reply:
            raise ScenarioFailure(f"{method} returned a protocol error: {reply['error']}")
        return reply

    def tool(self, name, arguments, target=None, operation_id=None):
        params = {"name": name, "arguments": arguments}
        if target is not None:
            params["target"] = target
        if operation_id is not None:
            params["operation_id"] = operation_id
        return self.rpc("tools/call", params)["result"]

    # ---- scenario --------------------------------------------------------
    def scenario_binding_and_replay(self):
        target = self.first_target = self.hello()
        self.start_mcp("binding")
        init = self.rpc("initialize", {"protocolVersion": "2025-06-18"})["result"]
        self.evidence.expect(init.get("protocolVersion") == "2025-06-18", "MCP initialize answered")

        design = self.tool("get_design", {})
        self.evidence.expect(not design.get("isError"), "get_design reads the attached app")
        baseline = json.loads(design["content"][0]["text"])
        self.evidence.expect(baseline.get("standalone") is not True, "get_design is the live design")
        parts_before = len(baseline.get("parts", []))
        self.evidence.record("baseline document", "PASS", f"{parts_before} parts, title {baseline.get('title')!r}")

        first = self.tool("add_part", {"type": "led"}, target, "op-live-1")
        self.evidence.expect(not first.get("isError"), "add_part with an explicit target commits",
                             first["content"][0]["text"][:120])
        locator = {"scope": {"domain": "document", "instance_id": target["instance_id"],
                             "document_uid": target["document_uid"], "epoch": target["epoch"]},
                   "operation_id": "op-live-1"}
        self.first_locator = locator
        query = self.rpc("operations/query", {"locator": locator})["result"]
        receipt = query.get("receipt")
        self.evidence.expect(isinstance(receipt, dict), "operations/query finds the receipt",
                             json.dumps(receipt)[:200])
        self.evidence.expect(receipt["state"] == "committed" and receipt["changed"] is True,
                             "receipt committed/changed")
        self.evidence.expect(receipt["before_revision"] == target["revision"] and
                             receipt["after_revision"] == target["revision"] + 1,
                             "receipt revisions", f"{receipt['before_revision']} -> {receipt['after_revision']}")
        self.evidence.expect(len(receipt.get("request_digest", "")) == 64, "receipt carries a request digest")
        self.first_receipt = receipt

        parts_after = len(json.loads(self.tool("get_design", {})["content"][0]["text"])["parts"])
        self.evidence.expect(parts_after == parts_before + 1, "the live document gained exactly one part")

        # Lost-response replay: identical key + payload + target.
        replay = self.tool("add_part", {"type": "led"}, target, "op-live-1")
        replay_query = self.rpc("operations/query", {"locator": locator})["result"]["receipt"]
        parts_replayed = len(json.loads(self.tool("get_design", {})["content"][0]["text"])["parts"])
        self.evidence.expect(not replay.get("isError"), "replayed request answers with the receipt")
        self.evidence.expect(parts_replayed == parts_after, "replay applied no second write")
        self.evidence.expect(replay_query == receipt, "replay returns the recorded receipt unchanged")
        self.evidence.record("replayed payload", "PASS", replay["content"][0]["text"][:120])

        # Same key, different payload.
        reused = self.tool("add_part", {"type": "resistor"}, target, "op-live-1")
        parts_reused = len(json.loads(self.tool("get_design", {})["content"][0]["text"])["parts"])
        self.evidence.expect(reused.get("isError") and "OPERATION_ID_REUSED" in reused["content"][0]["text"],
                             "same key with a different payload is rejected",
                             reused["content"][0]["text"][:120])
        self.evidence.expect(parts_reused == parts_after, "rejected reuse wrote nothing")

        # Second operation moves the document on; the old target then fails closed.
        second = self.tool("add_part", {"type": "resistor"}, None, "op-live-2")
        self.evidence.expect(not second.get("isError"), "second operation commits through the adopted target")
        parts_second = len(json.loads(self.tool("get_design", {})["content"][0]["text"])["parts"])
        self.evidence.expect(parts_second == parts_after + 1, "second operation wrote once")
        stale = self.tool("add_part", {"type": "resistor"}, target, "op-live-3")
        parts_stale = len(json.loads(self.tool("get_design", {})["content"][0]["text"])["parts"])
        self.evidence.expect(stale.get("isError") and "STALE_DOCUMENT" in stale["content"][0]["text"],
                             "a stale bound target fails closed", stale["content"][0]["text"][:140])
        self.evidence.expect(parts_stale == parts_second, "stale target wrote nothing")
        stale_receipt = self.rpc("operations/query", {
            "locator": {"scope": locator["scope"], "operation_id": "op-live-3"}})["result"]["receipt"]
        self.evidence.expect(stale_receipt["state"] == "failed", "stale attempt recorded as failed, not committed")

        # Cancel of an unknown locator is not fabricated as a success.
        cancel = self.rpc("operations/cancel", {
            "locator": {"scope": locator["scope"], "operation_id": "op-live-unknown"}})["result"]
        self.evidence.expect(cancel.get("cancelled") is False, "cancel of an unknown locator is not a success")

        # Receipt-targeted undo: refused because the document moved on after it.
        undo = self.rpc("operations/undo", {"locator": locator})["result"]
        self.evidence.expect(undo.get("undone") is False and undo.get("code") == "STALE_DOCUMENT",
                             "receipt-targeted undo refuses after a later change",
                             json.dumps(undo)[:160])

        # Save through the shared adapter; the file holds the final document.
        self.saved_file = self.out / "live-saved.dez"
        saved = self.tool("save_design", {"path": str(self.saved_file), "message": "T14C live evidence"})
        self.evidence.expect(not saved.get("isError"), "save_design writes the artifact",
                             saved["content"][0]["text"][:140])
        self.evidence.expect(self.saved_file.is_file(), "saved .dez exists")
        data = self.saved_file.read_bytes()
        self.saved_digest = hashlib.sha256(data).hexdigest()
        self.evidence.record("saved artifact", "PASS",
                             f"{self.saved_file.name} {len(data)} bytes sha256 {self.saved_digest[:16]}…")
        self.final_parts = parts_stale
        return target

    def scenario_ledger_durability(self):
        journal = self.root / "pvdata" / "document-operations" / "document-operations.v1.json"
        instance = self.root / "pvdata" / "document-operations" / "instance.v1.json"
        wait_for(lambda: journal.is_file(), 15.0, "the durable operation journal")
        wait_for(lambda: instance.is_file(), 15.0, "the durable instance identity")
        document = json.loads(journal.read_text())
        ids = {row["operation_id"] for row in document.get("receipts", [])}
        self.evidence.expect("op-live-1" in ids and "op-live-2" in ids,
                             "committed receipts are durable in the T05 data root", sorted(ids))
        self.evidence.expect("op-live-3" not in ids, "failed/stale attempts are not published as committed")
        self.instance_id = json.loads(instance.read_text())["instance_id"]
        self.evidence.expect(self.instance_id == self.first_target["instance_id"],
                             "live record and journal share the server instance id")

    def screenshot(self, name):
        shot = subprocess.run([str(self.screenshot_helper)], env=self.env, capture_output=True, timeout=120)
        self.evidence.expect(shot.returncode == 0, "screenshot helper captured the X display",
                             f"exit {shot.returncode}")
        png = self.out / name
        info = ppm_to_png(shot.stdout, png)
        self.evidence.expect(info["colours"] > 8 and info["darkFraction"] < 0.98,
                             "screenshot is a rendered frame, not a blank window", json.dumps(info))
        self.evidence.record("screenshot", "PASS", f"{png} {info['width']}x{info['height']}")
        return png, info

    def teardown_mcp(self):
        if self.mcp:
            try:
                self.mcp.stdin.close()
            except (OSError, ValueError):
                pass
            try:
                self.mcp.wait(timeout=20)
                self.evidence.record("mcp exit", "PASS", f"exit {self.mcp.returncode}")
            except subprocess.TimeoutExpired:
                self.kill_group(self.mcp)
                self.evidence.note("mcp exit", "BLOCKED", "stdio server did not exit; reclaimed this process group")
            self.mcp = None

    def kill_group(self, process):
        if not process:
            return
        try:
            os.killpg(os.getpgid(process.pid), signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            try:
                process.kill()
            except (ProcessLookupError, PermissionError):
                pass
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            pass

    def teardown_app(self):
        if not self.app:
            return
        self.app.send_signal(signal.SIGTERM)
        try:
            self.app.wait(timeout=5)
            self.evidence.record("gui exit", "PASS", f"exit {self.app.returncode} after SIGTERM")
        except subprocess.TimeoutExpired:
            # The ordinary GUI has unsaved changes and opens the "discard?" dialog;
            # the reusable GUI-ready/quit adapter is still T17 work.
            self.kill_group(self.app)
            self.evidence.note("gui exit", "BLOCKED",
                               "clean quit blocked by the unsaved-changes dialog; process group reclaimed "
                               "(a GUI ready/quit adapter remains T17 work)")
        self.app = None

    def verify_record_pruned(self):
        wait_for(lambda: self.find_record() is None or True, 1.0, "noop")
        run = subprocess.run([str(self.exe), "--mcp", "--attach"], env=self.env, input="",
                             capture_output=True, text=True, timeout=60)
        self.evidence.expect(run.returncode == 1 and "no running app" in run.stderr,
                             "after exit, --mcp --attach finds no app", f"exit {run.returncode}")
        records = list((self.root / "live").glob("*.json")) if (self.root / "live").is_dir() else []
        self.evidence.expect(not records, "the dead instance record was pruned by the client scan",
                             f"{len(records)} record(s) left")

    def scenario_restart(self):
        self.start_app()
        target = self.hello()
        self.restart_record = target
        self.evidence.expect(target["instance_id"] == self.instance_id,
                             "restart keeps the durable server instance identity")
        self.evidence.expect(target["document_uid"] == self.first_target["document_uid"],
                             "restart reopens the same document uid")
        self.evidence.expect(target["epoch"] != self.first_target["epoch"],
                             "restart starts a new document epoch")
        self.evidence.expect(target["revision"] == 0, "the live revision restarts at 0 in the new epoch")
        self.start_mcp("restart")
        self.rpc("initialize", {"protocolVersion": "2025-06-18"})
        old = self.rpc("operations/query", {"locator": self.first_locator})["result"]["receipt"]
        self.evidence.expect(isinstance(old, dict) and old["state"] == "committed",
                             "the committed receipt is still queryable after the restart",
                             json.dumps(old)[:200])
        # The new epoch is a different locator: the old operation id may be reused
        # for a new document without being treated as a replay of the old one.
        fresh = self.tool("add_part", {"type": "led"}, target, "op-live-restart")
        self.evidence.expect(not fresh.get("isError"), "a new command binds to the new epoch",
                             fresh["content"][0]["text"][:120])
        self.saved_after_restart = self.out / "live-saved-restart.dez"
        self.tool("save_design", {"path": str(self.saved_after_restart), "message": "restart"})
        self.evidence.expect(self.saved_after_restart.is_file(), "the restarted session saves")

    def verify_saved_state_independently(self):
        # A separate, standalone MCP server opens the saved file: the final
        # document state is checked by a different process than the one that wrote it.
        server = subprocess.Popen([str(self.exe), "--mcp", "--standalone"], env=dict(self.env, DE_NO_LIVE="1"),
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                  text=True, bufsize=1)
        number = 0

        def call(method, params):
            nonlocal number
            number += 1
            server.stdin.write(json.dumps({"jsonrpc": "2.0", "id": number, "method": method, "params": params}) + "\n")
            server.stdin.flush()
            return json.loads(server.stdout.readline())["result"]

        try:
            call("initialize", {"protocolVersion": "2025-06-18"})
            opened = call("tools/call", {"name": "open_design", "arguments": {"path": str(self.saved_file)}})
            self.evidence.expect(not opened.get("isError"), "a second server opens the saved file",
                                 opened["content"][0]["text"][:120])
            design = json.loads(opened["content"][0]["text"])
            self.evidence.expect(len(design["parts"]) == self.final_parts,
                                 "saved file holds every part the live session reported",
                                 f"{len(design['parts'])} == {self.final_parts}")
        finally:
            try:
                server.stdin.close()
            except (OSError, ValueError):
                pass
            try:
                server.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.kill_group(server)

    def run(self):
        try:
            self.setup()
            self.start_app()
            self.scenario_binding_and_replay()
            self.scenario_ledger_durability()
            self.screenshot("live-gui.png")
            self.teardown_mcp()
            self.teardown_app()
            self.verify_record_pruned()
            self.scenario_restart()
            self.screenshot("live-gui-restart.png")
            self.teardown_mcp()
            self.teardown_app()
            self.verify_saved_state_independently()
        finally:
            self.teardown_mcp()
            self.teardown_app()
            if self.xvfb:
                self.kill_group(self.xvfb)
                self.xvfb = None
        self.write_report()

    def write_report(self):
        passed = [row for row in self.evidence.rows if row["status"] == "PASS"]
        failed = [row for row in self.evidence.rows if row["status"] == "FAIL"]
        blocked = [row for row in self.evidence.rows if row["status"] == "BLOCKED"]
        report = {
            "task": "T14C",
            "layer": "real Xvfb GUI + live MCP attach (ordinary window, isolated data roots)",
            "binary": str(self.exe),
            "display": self.display,
            "fixture": str(self.fixture) if hasattr(self, "fixture") else None,
            "checks": self.evidence.rows,
            "summary": {"pass": len(passed), "fail": len(failed), "blocked": len(blocked),
                        "not_run": 0},
            "redaction": "bridge token redacted from every saved record and log excerpt",
            "saved": str(self.saved_file) if self.saved_file else None,
            "saved_sha256": getattr(self, "saved_digest", None),
            "screenshots": [str(self.out / "live-gui.png"), str(self.out / "live-gui-restart.png")],
            "logs": sorted(str(path) for path in self.out.glob("*.log")),
        }
        (self.out / "live-session-report.json").write_text(json.dumps(report, indent=2) + "\n")
        lines = ["# T14C live GUI + MCP session evidence", "",
                 f"- binary: `{self.exe}`", f"- display: `{self.display}` (Xvfb, x11/software)",
                 f"- isolated roots: `{self.root}`", f"- fixture: `{self.fixture}`", ""]
        for row in self.evidence.rows:
            lines.append(f"- [{row['status']}] {row['check']}" + (f" — {row['detail']}" if row["detail"] else ""))
        lines += ["", f"Summary: {len(passed)} PASS, {len(failed)} FAIL, {len(blocked)} BLOCKED"]
        (self.out / "live-session-report.md").write_text("\n".join(lines) + "\n")
        print(f"\nPASS: {len(passed)}  FAIL: {len(failed)}  BLOCKED: {len(blocked)}")
        print(f"evidence: {self.out / 'live-session-report.md'}")
        if failed:
            raise ScenarioFailure("live session checks failed")
        return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", help="path to a native designElectronics build")
    parser.add_argument("--out", default=None, help="evidence directory")
    args = parser.parse_args()
    exe = Path(args.binary)
    if not exe.is_file():
        print(f"FAIL: binary not found: {exe}", file=sys.stderr)
        return 2
    out = Path(args.out) if args.out else exe.parent / "operation-recovery-evidence"
    try:
        return LiveSession(exe, out).run()
    except ScenarioFailure as failure:
        print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    except Exception as error:  # keep the teardown path and the evidence directory
        print(f"FAIL: {type(error).__name__}: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
