#!/usr/bin/env python3
"""Click-routing and color regression via XTEST. Usage: python3 tests/gui/route.py BINARY."""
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
    doc["title"] = "Route test"
    doc["project_notes"] = ""
    doc["notes"], doc["wires"] = [], []
    path.write_text(json.dumps(doc), encoding="utf8")
    return doc


def exercise(s, out, initial):
    def save(name):
        before = s.document.stat().st_mtime_ns
        s.key("ctrl+s")
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if s.document.stat().st_mtime_ns > before:
                doc = json.loads(s.document.read_text(encoding="utf8"))
                (out / (name + ".json")).write_text(json.dumps(doc["wires"], indent=2))
                return doc
            time.sleep(0.05)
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
    s.key("shift+w")
    s.click(start)
    s.click(xy(100, -350))
    s.click(xy(2000, -350))
    s.key("5")
    s.capture(out / "preview.png")
    s.key("Escape")
    doc = save("cancel")
    assert not doc["wires"] and doc["nextId"] == initial["nextId"], doc["wires"]

    s.click(start)
    s.click(xy(100, -350))
    s.click(xy(2000, -350))
    s.click(xy(2500, -350))
    s.key("BackSpace")
    # Outside the 40 mil hole but still inside the secondary 12 px snap radius.
    s.click((end[0] + 11, end[1]))
    s.capture(out / "connected.png")
    first = wire("connected")
    assert first["from"]["pin"] == "tp1" and first["to"]["pin"] == "j21", first
    assert first["color"] == "#dc3232", first
    assert first["points"] == [[100, 0], [100, -350], [2000, -350], [2000, 300]], first

    s.key("ctrl+z")
    assert not save("undo")["wires"]
    s.key("ctrl+y")
    assert wire("redo") == first
    s.drag(xy(1000, -350), xy(1000, -250))
    moved = wire("slide")
    assert moved["points"] == [[100, 0], [100, -250], [2000, -250], [2000, 300]], moved
    assert moved["from"] == first["from"] and moved["to"] == first["to"], moved
    s.key("ctrl+z")
    assert wire("slide-undo") == first
    s.key("ctrl+y")
    assert wire("slide-redo") == moved

    s.click(xy(100, 1700))
    s.click(xy(700, 1400))
    wires = save("ground")["wires"]
    assert len(wires) == 2 and wires[-1]["color"] == "#282828", wires
    s.key("5")
    wires = save("green")["wires"]
    assert wires[-1]["color"] == "#28aa50" and wires[0] == moved, wires
    s.key("0")
    assert save("fit")["wires"] == wires
    s.key("shift+0")
    assert save("black")["wires"][-1]["color"] == "#282828"
    s.key("ctrl+z")
    assert save("color-undo")["wires"] == wires
    s.capture(out / "final.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--out", type=Path, default=Path(tempfile.gettempdir()))
    args = parser.parse_args()
    tools, missing = gui.discover_toolchain()
    if missing:
        raise gui.BlockedEnvironment(str(missing))
    args.out.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="route-", dir=args.out.resolve()))
    print(out, flush=True)
    work = gui.prepare_run_dir({"name": "session", "fixtures": []}, out)
    path = work / "fixtures" / "route.pvt"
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
