#!/usr/bin/env python3
"""Freehand, endpoint inheritance and view rotation regression via XTEST. Usage: python3 tests/gui/freehand.py BINARY."""
import argparse
import json
import os
from pathlib import Path
import platform
import subprocess
import tempfile
import time

import run as gui


def board_fixture(path):
    """Keep only the half+ board, including the exact published template."""
    doc = json.loads((gui.REPO / "examples/LED_with_battery.dez").read_text(encoding="utf8"))
    doc["parts"] = [p for p in doc["parts"] if p["label"] == "BB1"]
    doc["resources"] = [r for r in doc["resources"] if r["id"] == "breadboard-half-plus"]
    doc["title"] = "Wire test"
    doc["project_notes"] = ""
    doc["notes"], doc["wires"] = [], []
    path.write_text(json.dumps(doc), encoding="utf8")
    return doc


def exercise(s, out, initial):
    def save(name):
        before = s.document.stat().st_mtime_ns
        s.key("ctrl+s", delay=300)
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if s.document.stat().st_mtime_ns > before:
                doc = json.loads(s.document.read_text(encoding="utf8"))
                (out / (name + ".json")).write_text(json.dumps(doc["wires"], indent=2))
                return doc
            time.sleep(0.05)
        s.capture(out / (name+"-failed.png"))
        raise gui.ScenarioFailure("save did not update " + str(s.document))

    def wire(name):
        wires = save(name)["wires"]
        assert len(wires) == 1, wires
        return wires[0]

    # Fit after the stable 1280x800 resize. Board center (1450, 850) mil.
    def xy(x, y):
        zoom = 950 * 0.92 / 3600
        return round(475 + (x - 1450) * zoom), round(394 + (y - 850) * zoom)

    start, end = xy(100, 0), xy(2000, 300)
    s.key("0")
    def stroke(points, alt=False):
        def move(pt):
            s._xdotool("mousemove", "--window", s.window_id, *map(str, pt))
            time.sleep(.14)
        move(points[0])
        if alt:
            s._xdotool("keydown", "Alt_L")
        s._xdotool("mousedown", "1")
        time.sleep(.14)
        for pt in points[1:]:
            move(pt)
        s._xdotool("mouseup", "1")
        if alt:
            s._xdotool("keyup", "Alt_L")
        time.sleep(.35)

    # Draw above the board. Drag the loose tip without Alt through a second
    # arc to a pin. Moving only the last vertex would miss the second arc.
    loose = xy(1450, -200)
    stroke([xy(400, 0), xy(600, -300), xy(900, -420), xy(1200, -450), loose], True)
    original = save("loose")["wires"]
    assert original[-1]["freehand"] and original[-1]["to"] is None
    stroke([loose, xy(1650, -350), xy(2000, -460), xy(2400, -350), xy(2600, 300)])
    s.capture(out / "continued.png")
    extended = save("continued")["wires"]
    assert len(extended) == len(original)
    curve = extended[-1]
    assert curve["freehand"] and curve["from"] == original[-1]["from"] and curve["to"]["pin"] == "j27"
    assert sum(x > 1550 and y < -300 for x, y in curve["points"]) > 3
    assert min(y for x, y in curve["points"] if x < 1200) < -300
    s.key("ctrl+z", delay=300)
    assert save("undo-extension")["wires"] == original
    s.key("ctrl+z", delay=300)
    assert not save("undo-loose")["wires"]

    stroke([start, xy(300,-200), xy(600,-350), xy(1250,-400), xy(1800,-180), end], True)
    s.capture(out / "curve.png")
    first = wire("curve")
    assert first["freehand"] and len(first["points"]) > 6
    assert first["from"]["pin"] == "tp1" and first["to"]["pin"] == "j21"
    assert min(y for x,y in first["points"]) < -250
    s.key("Escape")
    stroke([end, xy(2350,50), xy(2700,300)])
    s.capture(out / "second.png")
    second = save("second")["wires"]
    assert len(second)==2 and second[-1]["freehand"] and second[-1]["from"]["pin"] == "j21"

    s.click((1032,586))
    regular = save("regular")["wires"][-1]
    assert not regular.get("freehand") and regular["from"] == second[-1]["from"]
    s.click((1195,586))
    assert save("free")["wires"][-1]["freehand"]
    s.key("ctrl+z", delay=300)
    assert save("undo")["wires"][-1] == regular
    s.key("Escape")
    stroke([end, xy(1100,800), xy(800,1100)])
    wires = save("inherited")["wires"]
    assert len(wires)==3 and not wires[-1].get("freehand")
    assert wires[-1]["from"] == regular["from"]
    s.click((1085,770))
    s.capture(out / "turn.png")
    for _ in range(3):
        s.click((1085,770))
    assert save("turns")["wires"] == wires

    # Rotate the camera left, then add the first library item (resistor).
    s.key("Escape")
    s.click((1085, 770))
    s.click((1014, 207))
    s.capture(out / "placed.png")

    def rotation(name):
        doc = save(name)
        assert doc["wires"] == wires
        resistor = next(p for p in doc["parts"] if p["label"] == "R1")
        return resistor["placement"]["breadboard"].get("rotation", 0)

    assert rotation("placed") == 90
    s.key("space", delay=200)
    assert rotation("clockwise") == 180
    s.key("shift+space", delay=200)
    assert rotation("counterclockwise") == 90

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--out", type=Path, default=Path(tempfile.gettempdir()))
    args = parser.parse_args()
    tools, missing = gui.discover_toolchain()
    if missing:
        raise gui.BlockedEnvironment(str(missing))
    args.out.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="stroke-", dir=args.out.resolve()))
    print(out, flush=True)
    work = gui.prepare_run_dir({"name": "session", "fixtures": []}, out)
    path = work / "fixtures" / "wire.pvt"
    initial = board_fixture(path)
    xvfb, display = gui.start_xvfb(work)
    env = gui.build_environment(work, display, {"HOME": os.environ["HOME"]})
    session = gui.GuiSession(args.binary.resolve(), work, env, path, tools)
    session.deadline = time.monotonic() + 150
    verdict = "FAIL"
    try:
        session.start()
        exercise(session, out, initial)
        verdict = "PASS"
    finally:
        session.stop()
        display_log = gui.stop_xvfb(xvfb, display)
        ok, detail = gui.check_xvfb_teardown(display_log)
        info = session.evidence() if hasattr(session, "argv") else {}
        commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=gui.REPO, capture_output=True, text=True)
        info.update(result=verdict if ok else "FAIL", display=display_log,
                    commit=commit.stdout.strip(), binary_sha256=gui.sha256_of(args.binary),
                    os=platform.platform(), environment={k: env[k] for k in gui.ISOLATED_DIRS | {
                        "SDL_VIDEO_DRIVER": "", "SDL_RENDER_DRIVER": "", "DISPLAY": ""}})
        (out / "report.json").write_text(json.dumps(info, indent=2))
        assert ok, detail
    print(verdict)


if __name__ == "__main__":
    main()
