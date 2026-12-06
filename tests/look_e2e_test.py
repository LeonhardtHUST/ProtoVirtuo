#!/usr/bin/env python3
"""End-to-end `look`: a real app window on Xvfb draws the design the user has open,
and `--mcp` attached to it gets that PNG back as an MCP image content block.

    python3 tests/look_e2e_test.py path/to/designElectronics [examples/555_LED_blinker.dez]
"""
import base64
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

exe = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./build/designElectronics")
example = sys.argv[2] if len(sys.argv) > 2 else ""  # optional: a design file to open

scratch = tempfile.mkdtemp(prefix="pv-look-e2e-")
instances = os.path.join(scratch, "instances")
os.makedirs(instances, exist_ok=True)
display = ":" + str(90 + (os.getpid() % 9))
env = dict(os.environ)
env.update({
    "DE_LIVE_DIR": instances,
    "HOME": os.path.join(scratch, "home"),
    "XDG_DATA_HOME": os.path.join(scratch, "data"),
    "XDG_CONFIG_HOME": os.path.join(scratch, "config"),
    "XDG_CACHE_HOME": os.path.join(scratch, "cache"),
    "PV_DATA_DIR": os.path.join(scratch, "pv"),
    "DISPLAY": display,
    "SDL_VIDEO_DRIVER": "x11",
    "SDL_RENDER_DRIVER": "software",
})
for k in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "HOME", "PV_DATA_DIR"):
    os.makedirs(env[k], exist_ok=True)


def make_fixture(path):
    """A small design written by the binary itself (current format), so the test
    does not depend on the shipped example files being loadable."""
    mcp_env = dict(env, SDL_VIDEO_DRIVER="dummy")
    mcp_env.pop("DISPLAY", None)
    p = subprocess.Popen([exe, "--mcp", "--standalone"], env=mcp_env, stdin=subprocess.PIPE,
                         stdout=subprocess.PIPE, text=True)
    ids = [0]

    def rpc(method, params=None):
        ids[0] += 1
        msg = {"jsonrpc": "2.0", "id": ids[0], "method": method}
        if params is not None:
            msg["params"] = params
        p.stdin.write(json.dumps(msg) + "\n")
        p.stdin.flush()
        while True:
            r = json.loads(p.stdout.readline())
            if r.get("id") == ids[0]:
                return r

    def call(tool, **args):
        r = rpc("tools/call", {"name": tool, "arguments": args})["result"]
        if r.get("isError"):
            raise RuntimeError(tool + ": " + r["content"][0]["text"][:300])
        return r

    rpc("initialize", {"protocolVersion": "2025-06-18"})
    call("new_design", title="Look end-to-end")
    call("add_part", type="breadboard")
    call("add_part", type="resistor", properties={"resistance": "220"})
    call("add_part", type="led")
    call("place_on_breadboard", part="R1", pin="pin0", breadboard="BB1", hole="f6")
    call("connect", from_part="R1", from_pin="pin1", to_part="LED1", to_pin="anode",
         views=["schematic", "breadboard"])
    call("save_design", path=path)
    p.stdin.close()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()


fixture = os.path.join(scratch, "look.dez")
if example:
    shutil.copy(example, fixture)
else:
    make_fixture(fixture)

fails = []


def check(ok, msg):
    print(("  [ ok ] " if ok else "  [FAIL] ") + msg)
    if not ok:
        fails.append(msg)


def wait_port_free():
    for _ in range(50):
        s = socket.socket()
        try:
            s.bind(("127.0.0.1", 0))
            return True
        except OSError:
            time.sleep(0.1)
        finally:
            s.close()
    return False


xvfb = subprocess.Popen(["Xvfb", display, "-screen", "0", "1280x800x24", "-nolisten", "tcp"],
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
wait_port_free()
time.sleep(0.6)
app = None
try:
    app = subprocess.Popen([exe, fixture], env=env,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    # wait for the app to publish its bridge record
    deadline = time.time() + 40
    records = []
    while time.time() < deadline:
        records = [f for f in os.listdir(instances) if f.endswith(".json")]
        if records:
            break
        if app.poll() is not None:
            break
        time.sleep(0.2)
    check(bool(records), "the app published its live bridge record")
    if not records:
        print(app.stdout.read()[-1500:] if app.stdout else "")
        raise SystemExit(1)

    p = subprocess.Popen([exe, "--mcp"], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, text=True)
    ids = [0]

    def rpc(method, params):
        ids[0] += 1
        p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": ids[0], "method": method, "params": params}) + "\n")
        p.stdin.flush()
        return json.loads(p.stdout.readline())

    init = rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}})
    design = json.loads(rpc("tools/call", {"name": "get_design", "arguments": {}})["result"]["content"][0]["text"])
    check(design.get("standalone") is not True, "the server attached to the open app (not standalone)")
    for view in ("breadboard", "schematic", "pcb"):
        r = rpc("tools/call", {"name": "look", "arguments": {"view": view}})
        content = r["result"]["content"]
        images = [c for c in content if c.get("type") == "image"]
        try:
            body = json.loads(content[0]["text"])
        except json.JSONDecodeError:
            body = {}
            print("   reply text:", content[0]["text"][:400])
        ok = bool(images) and images[0].get("mimeType") == "image/png"
        png = base64.b64decode(images[0]["data"]) if ok else b""
        if ok:
            sig_ok = png[:8] == b"\x89PNG\r\n\x1a\n"
            w, h = struct.unpack(">II", png[16:24])
            ok = sig_ok and w >= 200 and h >= 100 and len(png) > 5000
            print(f"  {view}: {w}x{h}, {len(png)} bytes, blocks={len(content)}")
            out = os.path.join(scratch, f"look-{view}.png")
            open(out, "wb").write(png)
        check(ok, f"look returned a real PNG for {view} (view={body.get('view')})")
    p.stdin.close()
    try:
        p.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()

    # A standalone server has no window to draw: look must fail with guidance.
    p2 = subprocess.Popen([exe, "--mcp", "--standalone"], env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    p2.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                               "params": {"protocolVersion": "2025-06-18", "capabilities": {}}}) + "\n")
    p2.stdin.write(json.dumps({"jsonrpc": "2.0", "id": 2, "method": "tools/call",
                               "params": {"name": "look", "arguments": {}}}) + "\n")
    p2.stdin.flush()
    reply = None
    for _ in range(2):
        line = p2.stdout.readline()
        msg = json.loads(line)
        if msg.get("id") == 2:
            reply = msg
    p2.stdin.close()
    try:
        p2.wait(timeout=10)
    except subprocess.TimeoutExpired:
        p2.kill()
    text = reply["result"]["content"][0]["text"] if reply else ""
    check(reply and reply["result"]["isError"] and "needs the open app" in text,
          "standalone look fails with guidance: " + text[:80])
finally:
    if app and app.poll() is None:
        app.terminate()
        try:
            app.wait(timeout=10)
        except subprocess.TimeoutExpired:
            app.kill()
    if xvfb.poll() is None:
        xvfb.terminate()
        try:
            xvfb.wait(timeout=10)
        except subprocess.TimeoutExpired:
            xvfb.kill()
    print("scratch:", scratch)

print()
if fails:
    print(f"FAIL: {len(fails)} assertion(s) failed")
    sys.exit(1)
print("PASS look end-to-end: the attached server sees the design the app has open")
