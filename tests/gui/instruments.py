"""Run with python3 -B tests/gui/instruments.py /path/to/ProtoVirtuo on X11."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

import run as gui
from freehand import board_fixture

sys.path.insert(0, str(gui.REPO / "tests/harness"))
from mcp_stdio_client import McpStdioClient


def fixture(binary, root, path, model):
    board_fixture(path)
    with McpStdioClient(binary, root / "fixture") as client:
        def tool(name, **args):
            result = client.request("tools/call", {"name": name, "arguments": args})
            assert not result["isError"], result

        tool("open_design", path=str(path))
        if model == "overlap":
            # One resistor pin is hidden by VT1, the other is exposed.
            for kind, x, y in [("resistor", 600, 500), ("vep_terminal", 500, 700),
                               ("vep_twoport", 1300, 700), ("resistor", 2100, 500),
                               ("multimeter", 2650, 1400)]:
                tool("add_part", type=kind, x=x, y=y)
            tool("save_design", path=str(path))
            return
        tool("add_part", type=model, x=1500, y=1900)
        tool("save_design", path=str(path))
    doc = json.loads(path.read_text(encoding="utf8"))
    part = next(p for p in doc["parts"] if p["label"] != "BB1")
    expected = {"utp1306": "PS1", "sdg1032x": "AWG1"}.get(model, "OSC1")
    assert part["label"] == expected, (model, part["label"])


def exercise_overlap(s):
    # Same fitted half+ board as freehand.py. All drags start on a hole.
    def xy(x, y):
        scale = 950 * .92 / 3600
        return round(475 + (x - 1450) * scale), round(394 + (y - 850) * scale)

    def save():
        before = s.document.stat().st_mtime_ns
        s.key("ctrl+s", delay=300)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if s.document.stat().st_mtime_ns > before:
                return json.loads(s.document.read_text(encoding="utf8"))
            time.sleep(.05)
        raise gui.ScenarioFailure("overlap fixture did not save")

    for label, x in [("VT1", 500), ("VT1", 600), ("VY1", 1500), ("R2", 2300)]:
        s.drag(xy(x, 500), xy(x, 800), steps=15)
        doc = save()
        assert not doc["wires"], (label, doc["wires"])
        positions = {p["label"]: p["placement"]["breadboard"]["at"] for p in doc["parts"]}
        assert positions[label][1] == (800 if label == "R2" else 1000), positions
        assert positions["BB1"] == [0, 300] and positions["R1"] == [600, 500], positions
        s.key("ctrl+z", delay=350)
        s.key("Escape")

    # Only the visible VEP socket and bare hole may receive the wire.
    s.drag(xy(500, 700), xy(200, 700), steps=15)
    doc = save()
    wire, = doc["wires"]
    assert wire["from"]["pin"] == "plus" and wire["to"]["pin"] == "f3", wire
    s.key("Escape")
    s.drag(xy(1300, 700), xy(1500, 500), steps=15)
    wire = save()["wires"][-1]
    assert wire["from"]["pin"] == "plus1" and wire["to"] is None, wire
    # The space between the meter leads is transparent, even inside its bounds.
    s.key("Escape")
    s.drag(xy(2700, 1200), xy(2400, 1200), steps=15)
    wire = save()["wires"][-1]
    assert wire["from"]["pin"] == "c28" and wire["to"]["pin"] == "c25", wire


def exercise(s, root, model):
    s.key("0")
    s.capture(root / "board.png")
    if model == "overlap":
        return exercise_overlap(s)
    # This pixel on the scope screen covers BB1.f16. A click-through
    # would select the board and leave the panel closed.
    s._xdotool("mousemove", "--window", s.window_id, "486", "356")
    s._xdotool("click", "--repeat", "2", "--delay", "130", "1")
    time.sleep(.6)
    s.capture(root / "scope.png")

    def pixels(region):
        return subprocess.check_output(["import", "-window", s.window_id, "-crop",
                                        region, "-depth", "8", "rgb:-"],
                                       env=s.env, timeout=10)

    def wait_pixels(region, reference, same, message):
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            frame = pixels(region)
            if (frame == reference) == same:
                return frame
            time.sleep(.05)
        s.capture(root / "interaction-failed.png")
        raise AssertionError((model, region, message))

    def readback():
        before = s.document.stat().st_mtime_ns
        s.key("ctrl+s", delay=300)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if s.document.stat().st_mtime_ns > before:
                doc = json.loads(s.document.read_text(encoding="utf8"))
                assert not doc["wires"]
                instrument = next(p for p in doc["parts"] if p["label"] != "BB1")
                return instrument["properties"]
            time.sleep(.05)
        raise gui.ScenarioFailure("scope controls did not update the document")

    def wheel(x, y):
        # The center crop excludes adjacent legends, status lights and LCD.
        r = 40 if model == "sdg1032x" else 22
        region = f"{2*r}x{r}+{x-r}+{y-r}"
        # The TBS face changes colour on hover. Wait for that frame before
        # comparing rotation, even if mouse motion and a redraw span two frames.
        cold = pixels(region) if model == "tbs1052b" else None
        s._xdotool("mousemove", "--window", s.window_id, str(x), str(y))
        if cold is not None:
            wait_pixels(region, cold, False, "no visible knob hover")
        time.sleep(.25)
        initial = pixels(region)
        s._xdotool("click", "4")
        time.sleep(.25)
        turned = wait_pixels(region, initial, False, "no visible rotation")
        if model == "utp1306":
            # Track the dark recess at twelve o'clock, independent of the flutes.
            def mark(frame):
                xs = [i % (2*r) for i, red in enumerate(frame[::3]) if red < 125]
                assert xs
                return sum(xs) / len(xs)
            assert mark(turned) > mark(initial) + 2, "positive wheel moved counterclockwise"
        s._xdotool("click", "5")
        time.sleep(.25)
        wait_pixels(region, initial, True, "reverse detent did not restore angle")
        s._xdotool("mousedown", "1")
        try:
            time.sleep(.18)
            wait_pixels(region, initial, False, "no visible press")
        finally:
            s._xdotool("mouseup", "1")
        time.sleep(.22)
        wait_pixels(region, initial, True, "press rotated the knob")

    if model == "utp1306":
        for y, key in [(411, "voltage"), (504, "limit")]:
            wheel(715, y)
            # Moving from twelve to three o'clock increases the setting.
            s._xdotool("mousemove", "--window", s.window_id, "715", str(y-26))
            s._xdotool("mousedown", "1")
            time.sleep(.18)
            s._xdotool("mousemove", "--window", s.window_id, "741", str(y))
            time.sleep(.18)
            s._xdotool("mouseup", "1")
            time.sleep(.2)
            props = readback()
            # The preceding short press selected the next decimal digit.
            expected = "05.06V" if key == "voltage" else "0.506A"
            assert props[key] == expected, props
            s._xdotool("click", "4")
            time.sleep(.24)
            assert readback()[key] == ("05.07V" if key == "voltage" else "0.507A")
        s._xdotool("mousemove", "--window", s.window_id, "425", "49")
        time.sleep(2.8)
        s.capture(root / "supply.png")
        return
    if model == "sdg1032x":
        wheel(969, 351)
        s._xdotool("click", "4")
        time.sleep(.25)
        assert readback()["hz1"] == "1001", "frequency did not advance by one digit"
        return
    if model == "sds824xhd":
        for x, y in [(790,222), (906,326), (1031,326), (906,488), (1031,488), (1157,488)]:
            wheel(x, y)
        props = readback()
        assert props["fine1"] == "Fine" and float(props["position1"]) == 0
        return
    # CH1 and CH2 have independent vertical offsets and scale modes.
    for channel, x in enumerate((856, 972), 1):
        wheel(x, 372)
        s._xdotool("click", "4")
        time.sleep(.25)
        assert float(readback()[f"pos{channel}"]) > 0
        s.click((x, 372))
        assert float(readback()[f"pos{channel}"]) == 0
        wheel(x, 502)
        props = readback()
        assert props[f"fine{channel}"] == "Fine" and props[f"scale{channel}"] == "1V"
        assert props[f"fine{3-channel}"] == "Coarse"
        s.click((x, 502))
        assert readback()[f"fine{channel}"] == "Coarse"
    # Horizontal Scale and the existing magnifier share a single zoom state.
    lamp = "36x14+904+231"
    unlit = pixels(lamp)
    wheel(1090, 502)
    wait_pixels(lamp, unlit, False, "horizontal Scale did not enable Zoom")
    s.click((1090, 502))
    wait_pixels(lamp, unlit, True, "horizontal Scale did not exit Zoom")
    wheel(1174,432)
    wheel(826,238)

    # Horizontal Position at the default 200 µs/div. The pointer stays
    # still so hover does not count as a change in the knob surface.
    dial = "40x40+1070+352"
    s._xdotool("mousemove", "--window", s.window_id, "1090", "372")
    time.sleep(.4)
    initial = pixels(dial)
    s._xdotool("click", "4")
    time.sleep(.4)
    turned = pixels(dial)
    s.capture(root / "turned.png")
    assert readback().get("delay", "0s") == "20µs", "wheel failed to advance Horizontal Position"
    assert turned != initial, "knob did not rotate"
    # Turning the rim back to its starting angle must not trigger Push to Set Zero.
    s._xdotool("mousemove", "--window", s.window_id, "1090", "353")
    s._xdotool("mousedown", "1")
    try:
        for x, y in [(1109, 372), (1090, 353)]:
            time.sleep(.22)
            s._xdotool("mousemove", "--window", s.window_id, str(x), str(y))
        time.sleep(.22)
    finally:
        s._xdotool("mouseup", "1")
    time.sleep(.2)
    assert readback()["delay"] == "20µs", "drag back triggered a push"
    s._xdotool("mousemove", "--window", s.window_id, "1090", "372")
    s._xdotool("mousedown", "1")
    try:
        time.sleep(.35)
        wait_pixels(dial, turned, False, "no visible knob press")
        s.capture(root / "pressed.png")
    finally:
        s._xdotool("mouseup", "1")
    time.sleep(.35)
    assert readback().get("delay", "0s") == "0s", "Horizontal Position click did not reset the delay"

    key = "54x24+979+274"
    s._xdotool("mousemove", "--window", s.window_id, "1006", "286")
    time.sleep(.4)
    raised = pixels(key)
    s._xdotool("mousedown", "1")
    try:
        time.sleep(.35)
        wait_pixels(key, raised, False, "no visible Function key press")
        s.capture(root / "function.png")
    finally:
        s._xdotool("mouseup", "1")


def main(binary, model):
    tools, missing = gui.discover_toolchain()
    if not tools["import"]:
        missing.append("ImageMagick import for pixel comparisons")
    if missing:
        raise gui.BlockedEnvironment(str(missing))
    root = Path(tempfile.mkdtemp(prefix="instruments-"))
    print(root, flush=True)
    work = gui.prepare_run_dir({"name": "session", "fixtures": []}, root)
    path = work / "fixtures/bench.pvt"
    fixture(binary, root, path, model)
    xvfb, display = gui.start_xvfb(work)
    env = gui.build_environment(work, display, {"HOME": os.environ["HOME"]})
    session = gui.GuiSession(binary, work, env, path, tools)
    session.deadline = time.monotonic() + 90
    try:
        session.start()
        exercise(session, root, model)
    finally:
        session.stop()
        ok, detail = gui.check_xvfb_teardown(gui.stop_xvfb(xvfb, display))
        assert ok, detail
    print("PASS")


if __name__ == "__main__":
    for model in sys.argv[2:] or ["overlap", "utp1306", "sdg1032x", "sds824xhd", "tbs1052b"]:
        print(model, flush=True)
        main(Path(sys.argv[1]).resolve(), model)
