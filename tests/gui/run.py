#!/usr/bin/env python3
"""ProtoVirtuo repo-owned GUI interaction suite (G4/A19).

Drives the REAL native binary through real X11 pointer/keyboard events on an
isolated Xvfb display. Every scenario starts its own process with an isolated
HOME, XDG tree and data roots, uses the shipped ``--sheet settings``,
``--size``, ``--frames``, ``--events`` and ``--select`` entry points (no product
hooks), and asserts both a user-visible log/state line and a fresh, structurally
valid, non-trivial PNG.

Run it with::

    PV_TEST_BINARY=/path/to/designElectronics bash tests/gui/run.sh

Standard library only. One scenario = one fresh Xvfb display, one fresh data
tree, one bounded process group. PASS/FAIL/BLOCKED are reported separately; a
scenario that cannot be driven is reported BLOCKED with the exact capability
gap instead of a fake pass.

Exit codes: 0 = every selected scenario PASS; 1 = at least one FAIL;
2 = no FAIL but at least one BLOCKED (environment/capability gap).
"""

import argparse
import hashlib
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import pngcheck  # noqa: E402  (local, stdlib-only)

REPO = HERE.parents[1]
FIXTURES = REPO / "tests" / "fixtures" / "gui"
DOCS_PROJECT = REPO / "docs" / "contracts" / "examples" / "project.v4.json"
BUILTIN_MINI = REPO / "resources" / "templates" / "mini.pvtemplate"

WINDOW_SIZE = "1280x800"
SCREEN_SIZE = "1600x1000x24"
SCREEN_DPI = "96"
DISPLAY_START = 140
DISPLAY_SCAN = 60
_DISPLAY_CURSOR = DISPLAY_START
STARTUP_DEADLINE = 40.0
TERM_GRACE = 3.0
KILL_GRACE = 3.0

PASS = "PASS"
FAIL = "FAIL"
BLOCKED = "BLOCKED"

# Fixture authoring constant: the docs project/contract example places its part
# at the origin. A capture of that part inserted at the default origin anchor
# would land back on its own host sockets. The interaction fixture is the same
# document with every placement shifted by this offset, so "Use selection" can
# place a non-colliding copy while "Use origin" still exercises the occupied
# hole rejection. The suite re-derives the fixture from the docs file on every
# run, so a drift in either direction is a failure.
PROJECT_PLACEMENT_OFFSET = 5000

# Per-run isolated roots; HOME is per-run as required for this suite (the
# native lifecycle harness keeps the caller HOME, this GUI suite isolates it).
ISOLATED_DIRS = {
    "XDG_DATA_HOME": "data",
    "XDG_CONFIG_HOME": "config",
    "XDG_CACHE_HOME": "cache",
    "XDG_STATE_HOME": "state",
    "XDG_RUNTIME_DIR": "runtime",
    "TMPDIR": "tmp",
    "PV_DATA_DIR": "pv-data",
    "DE_HISTORY_DIR": "history",
    "DE_PARTS_DIR": "parts",
    "DE_LIVE_DIR": "live",
}

OPEN_RESOURCES = "4:d:640:151,4:u:640:151"
ASSEMBLIES_TAB = "6:d:429:112,6:u:429:112"
CAPTURE = "8:d:268:344,8:u:268:344"
SAVE_CAPTURE = "10:d:526:344,10:u:526:344"
USE_SELECTION_ANCHOR = "12:d:462:546,12:u:462:546"
USE_ORIGIN_ANCHOR = "12:d:613:548,12:u:613:548"
PREVIEW_INSERT = "14:d:247:649,14:u:247:649"
APPLY_INSERT = "16:d:486:649,16:u:486:649"


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def _pid_in_group(pgid):
    members = []
    proc = Path("/proc")
    try:
        entries = list(proc.iterdir())
    except OSError:
        return members
    for entry in entries:
        if not entry.name.isdigit():
            continue
        try:
            raw = (entry / "stat").read_bytes()
        except (FileNotFoundError, ProcessLookupError, PermissionError, OSError):
            continue
        try:
            _, tail = raw.rsplit(b") ", 1)
            fields = tail.split()
            group = int(fields[2])
        except (ValueError, IndexError):
            continue
        if group == pgid:
            members.append(int(entry.name))
    return members


def _drain_group(process, timeout):
    """Reap the group leader while waiting for the whole group to disappear."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        process.poll()
        if not _pid_in_group(process.pid):
            return True
        time.sleep(0.02)
    process.poll()
    return not _pid_in_group(process.pid)


def terminate_group(process):
    """Bounded teardown of exactly this process group (TERM, then KILL)."""
    if process is None:
        return [], []
    signals_sent = []
    pid = process.pid

    def signal_group(sig):
        try:
            os.killpg(pid, sig)
            signals_sent.append(sig.name)
        except ProcessLookupError:
            pass

    if _pid_in_group(pid):
        signal_group(signal.SIGTERM)
        if not _drain_group(process, TERM_GRACE):
            signal_group(signal.SIGKILL)
            _drain_group(process, KILL_GRACE)
    else:
        process.poll()
    try:
        process.wait(timeout=1.0)
    except subprocess.TimeoutExpired:
        try:
            process.kill()
        except OSError:
            pass
    return signals_sent, _pid_in_group(pid)


def _display_answers(number, timeout=10.0):
    """Whether an X server already answers on this display (xdpyinfo probe)."""
    probe_binary = shutil.which("xdpyinfo")
    if not probe_binary:
        return None  # no probe available; fall back to the lock/socket check
    try:
        probe = subprocess.run([probe_binary, "-display", f":{number}"],
                               capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False
    return probe.returncode == 0


def start_xvfb(run_dir):
    """Start a fresh Xvfb on a display number this suite has not used yet.

    The display is probed with xdpyinfo rather than by looking for the
    ``/tmp/.X11-unix/X<n>`` file: on some hosts (container / user-namespace
    filesystems) the X server only creates the *abstract* socket, so the
    filesystem socket may never appear even though the display works. A stale
    lock file left by a hard-killed earlier run does not answer the probe; the
    attempt simply fails fast and the next number is tried.
    """
    global _DISPLAY_CURSOR
    log_path = run_dir / "log" / "xvfb.log"
    number = _DISPLAY_CURSOR
    while number < DISPLAY_START + DISPLAY_SCAN:
        _DISPLAY_CURSOR = max(_DISPLAY_CURSOR, number + 1)
        if _display_answers(number) is True:
            number += 1
            continue
        with open(log_path, "ab") as log:
            process = subprocess.Popen(
                ["Xvfb", f":{number}", "-screen", "0", SCREEN_SIZE, "-dpi", SCREEN_DPI,
                 "-nolisten", "tcp"],
                stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                start_new_session=True)
        if _wait_display(number, process):
            return process, f":{number}"
        terminate_group(process)
        number += 1
    raise BlockedEnvironment(
        f"no usable Xvfb display in :{DISPLAY_START}..:{DISPLAY_START + DISPLAY_SCAN - 1}")


class BlockedEnvironment(RuntimeError):
    """The host cannot run this scenario; report BLOCKED, never a fake pass."""


def _wait_display(number, process, timeout=15.0):
    probe_available = shutil.which("xdpyinfo") is not None
    lock_path = Path(f"/tmp/.X{number}-lock")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            return False
        if probe_available:
            if _display_answers(number):
                return True
        elif lock_path.exists():
            # No probe binary: the lock file is the best available readiness hint.
            time.sleep(0.3)
            return True
        time.sleep(0.05)
    return False


def build_environment(run_dir, display):
    env = {
        "PATH": os.environ.get("PATH", "/usr/local/bin:/usr/bin:/bin"),
        # Deliberate: this suite isolates HOME per run (task requirement), so a
        # developer's own settings and library can never influence a capture.
        "HOME": str(run_dir / "home"),
        "LC_ALL": "C.UTF-8",
        "TZ": "UTC",
        "DISPLAY": display,
        "SDL_VIDEO_DRIVER": "x11",
        "SDL_RENDER_DRIVER": "software",
        "SDL_AUDIO_DRIVER": "dummy",
        "DE_NO_LIVE": "1",
    }
    for variable, name in ISOLATED_DIRS.items():
        env[variable] = str(run_dir / name)
    return env


def run_binary(binary, argv, run_dir, env, deadline):
    """Run the binary once in its own process group with bounded teardown."""
    out_path = run_dir / "log" / "app.stdout.log"
    err_path = run_dir / "log" / "app.stderr.log"
    started = time.monotonic()
    timed_out = False
    with open(out_path, "wb") as out, open(err_path, "wb") as err:
        process = subprocess.Popen(
            [str(binary), *argv], cwd=str(run_dir / "work"), env=env,
            stdin=subprocess.DEVNULL, stdout=out, stderr=err, start_new_session=True)
        try:
            exit_code = process.wait(timeout=deadline)
        except subprocess.TimeoutExpired:
            timed_out = True
            exit_code = None
        signals_sent, leftover = terminate_group(process)
    duration = time.monotonic() - started
    stdout = out_path.read_text(encoding="utf-8", errors="replace")
    stderr = err_path.read_text(encoding="utf-8", errors="replace")
    return {
        "argv": [str(binary), *argv],
        "cwd": str(run_dir / "work"),
        "exit_code": exit_code,
        "timed_out": timed_out,
        "deadline_seconds": deadline,
        "duration_seconds": round(duration, 3),
        "teardown_signals": signals_sent,
        "group_members_left": leftover,
        "stdout": stdout,
        "stderr": stderr,
        "log_lines": stdout.splitlines(),
    }


# ---------------------------------------------------------------------------
# Fixture provenance (the committed fixtures must stay derived from the docs)
# ---------------------------------------------------------------------------

def _read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def _json_diffs(left, right, path=""):
    """Every JSON path that differs, deepest-first friendly."""
    diffs = []
    if type(left) is not type(right):
        return [path or "/"]
    if isinstance(left, dict):
        for key in sorted(set(left) | set(right)):
            child = path + "/" + key
            if key not in left or key not in right:
                diffs.append(child)
            else:
                diffs.extend(_json_diffs(left[key], right[key], child))
    elif isinstance(left, list):
        if len(left) != len(right):
            return [path or "/"]
        for index, (first, second) in enumerate(zip(left, right)):
            diffs.extend(_json_diffs(first, second, path + f"[{index}]"))
    elif left != right:
        diffs.append(path or "/")
    return diffs


def check_invalid_fixture():
    document = _read_json(FIXTURES / "invalid.pvbundle")
    ok = (document.get("format") == "protovirtuo-bundle" and document.get("version") == 1
          and document.get("kind") == "catalog"
          and "resources" not in document and "members" not in document)
    return ok, ("marker/version/kind only, no closure rows" if ok else
                f"unexpected invalid fixture shape: {sorted(document)}")


def check_conflict_fixture():
    builtin = _read_json(BUILTIN_MINI)
    fixture = _read_json(FIXTURES / "conflict-mini.pvtemplate")
    diffs = _json_diffs(builtin, fixture)
    ok = diffs == ["/meta/name"] and fixture["meta"]["id"] == builtin["meta"]["id"] == "mini"
    detail = (f"builtin mini with only /meta/name changed "
              f"({builtin['meta']['name']!r} -> {fixture['meta']['name']!r})")
    return ok, detail if ok else f"fixture drifts from resources/templates/mini.pvtemplate at {diffs}"


def check_catalog_fixture():
    project = _read_json(DOCS_PROJECT)
    row = project["resources"][0]
    catalog = _read_json(FIXTURES / "catalog-gui.pvbundle")
    member = {"kind": row["kind"], "id": row["id"],
              "content_hash": row["content_hash"], "variant": row["variant"]}
    closure = catalog.get("resources") or [{}]
    ok = (catalog.get("format") == "protovirtuo-bundle" and catalog.get("version") == 1
          and catalog.get("kind") == "catalog"
          and catalog.get("members") == [member]
          and closure[0].get("document") == row["document"]
          and closure[0].get("content_hash") == row["content_hash"])
    return ok, ("one-member catalog built from the shared project example's exact "
                f"{row['kind']} ref {row['id']}@{row['content_hash'][:12]}...")


def check_project_offset_fixture():
    source = _read_json(DOCS_PROJECT)
    expected = _read_json(DOCS_PROJECT)
    for part in expected["parts"]:
        for pose in part["placement"].values():
            pose["at"] = [pose["at"][0] + PROJECT_PLACEMENT_OFFSET, pose["at"][1]]
    fixture = _read_json(FIXTURES / "project-offset.v4.json")
    ok = fixture == expected and fixture["resources"] == source["resources"]
    return ok, (f"docs project example with every view placement shifted by "
                f"[{PROJECT_PLACEMENT_OFFSET},0]")


FIXTURE_CHECKS = {
    "invalid.pvbundle": check_invalid_fixture,
    "conflict-mini.pvtemplate": check_conflict_fixture,
    "catalog-gui.pvbundle": check_catalog_fixture,
    "project-offset.v4.json": check_project_offset_fixture,
}


# ---------------------------------------------------------------------------
# Scenario-specific evidence checks
# ---------------------------------------------------------------------------

def check_saved_assembly(run_dir):
    imports = run_dir / "pv-data" / "imports"
    bundles = sorted(imports.glob("assembly-*.pvbundle"))
    if len(bundles) != 1:
        return False, f"expected one saved assembly bundle in {imports}, found {len(bundles)}"
    raw = bundles[0].read_bytes()
    try:
        document = json.loads(raw)
    except json.JSONDecodeError as error:
        return False, f"saved bundle is not JSON: {error}"
    assembly = document.get("assembly") or {}
    parts = assembly.get("parts") or []
    ok = (document.get("format") == "protovirtuo-bundle" and document.get("version") == 1
          and document.get("kind") == "assembly" and len(parts) == 1
          and bool(document.get("resources")))
    detail = (f"{bundles[0].name} {len(raw)} bytes, kind=assembly, "
              f"{len(parts)} part, {len(document.get('resources') or [])} closure row")
    return ok, detail


# ---------------------------------------------------------------------------
# Scenario table. Coordinates are bound to --size 1280x800 at 96 DPI (UI scale
# 1); every event pair below was verified on the current binary (probe logs are
# in tests/gui/README.md).
# ---------------------------------------------------------------------------

SCENARIOS = [
    {
        "name": "s1-resources-four-kinds",
        "goal": ("boot -> Settings sheet -> Resources & assemblies page -> all four "
                 "resource kinds -> select a builtin template preview"),
        "frames": 60,
        "events": ",".join([
            OPEN_RESOURCES,
            "6:d:250:154,6:u:250:154", "8:d:210:229,8:u:210:229",      # kind -> component
            "10:d:250:154,10:u:250:154", "12:d:210:263,12:u:210:263",  # kind -> catalog
            "14:d:250:154,14:u:250:154", "16:d:210:297,16:u:210:297",  # kind -> assembly
            "18:d:250:154,18:u:250:154", "20:d:210:195,20:u:210:195",  # kind -> template
            "22:d:250:218,22:u:250:218",                              # first builtin row
        ]),
        "expect": [
            "[resource-manager] session ready=1 builtins=4",
            "[resource-manager] kind=component rows=0",
            "[resource-manager] kind=catalog rows=0",
            "[resource-manager] kind=assembly rows=0",
            "[resource-manager] kind=template rows=4",
            "[resource-manager] select ref=template:full-plus@",
        ],
        "forbid": [],
        "fixtures": [],
        "document": None,
        "extra": None,
    },
    {
        "name": "s2-invalid-import",
        "goal": "invalid bundle import keeps the typed error pointer /resources",
        "frames": 40,
        "events": ",".join([OPEN_RESOURCES, "6:d:250:530,6:u:250:530"]),
        "expect": [
            "[resource-manager] files=1",
            "[resource-manager] import file=invalid.pvbundle",
            ("[resource-manager] preview file=invalid.pvbundle ok=0 "
             "code=CLOSURE_REQUIRED pointer=/resources"),
        ],
        "forbid": ["preview file=invalid.pvbundle ok=1"],
        "fixtures": ["invalid.pvbundle"],
        "document": None,
        "extra": None,
    },
    {
        "name": "s3-conflict-copy-as-new",
        "goal": ("exact-ref conflict preview -> choose \"Copy as new\" -> the plan "
                 "becomes ready and commits durably"),
        "frames": 300,
        "events": ",".join([
            OPEN_RESOURCES,
            "6:d:250:530,6:u:250:530",       # conflict-mini.pvtemplate (row 0)
            "8:d:700:339,8:u:700:339",       # copy-as-new decision
            "12:d:835:337,12:u:835:337",     # commit the now-ready plan
        ]),
        "expect": [
            "[resource-manager] files=1",
            "[resource-manager] import file=conflict-mini.pvtemplate",
            ("[resource-manager] preview file=conflict-mini.pvtemplate ok=0 "
             "code=RESOURCE_CONFLICT pointer=/choices/0"),
            "[resource-manager] conflict decision ref=template:mini@",
            "decision=Copy as new",
            "[resource-manager] preview file=conflict-mini.pvtemplate ok=1",
            "choices=1 conflicts=0 rejects=0",
            "[resource-manager] commit done state=committed",
            "phase=succeeded dirty=0",
        ],
        "forbid": ["preview file=conflict-mini.pvtemplate ok=1 code="],
        "fixtures": ["conflict-mini.pvtemplate"],
        "document": None,
        "extra": None,
    },
    {
        "name": "s4-catalog-bundle",
        "goal": ("catalog bundle preview -> commit -> removal review reports "
                 "UNINSTALL_REQUIRES_STORE_REMOVAL performed=0"),
        "frames": 260,
        "events": ",".join([
            OPEN_RESOURCES,
            "6:d:250:530,6:u:250:530",       # catalog-gui.pvbundle (row 0)
            "8:d:835:337,8:u:835:337",       # commit the ready catalog plan
            "130:d:1040:312,130:u:1040:312", # check removal on the installed catalog
        ]),
        "expect": [
            "[resource-manager] files=1",
            "[resource-manager] import file=catalog-gui.pvbundle",
            "[resource-manager] preview file=catalog-gui.pvbundle ok=1",
            "[resource-manager] commit done state=committed",
            "[resource-manager] removal plan ref=catalog:gui-demo-catalog",
            ("[resource-manager] removal review "
             "code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0"),
        ],
        "forbid": ["removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=1"],
        "fixtures": ["catalog-gui.pvbundle"],
        "document": None,
        "extra": None,
    },
    {
        "name": "s5-assembly-capture-insert",
        "goal": ("capture the selected part from the docs project fixture -> save the "
                 "bundle -> insert preview -> apply (revision 0->1)"),
        "frames": 70,
        "events": ",".join([
            OPEN_RESOURCES, ASSEMBLIES_TAB, CAPTURE, SAVE_CAPTURE,
            USE_SELECTION_ANCHOR, PREVIEW_INSERT, APPLY_INSERT,
        ]),
        "expect": [
            "[resource-manager] session ready=1",
            "[resource-manager] page=assemblies",
            "[resource-manager] capture ok=1 parts=1",
            "[resource-manager] capture save path=",
            "[resource-manager] insert apply=0 ok=1",
            "[resource-manager] insert apply=1 ok=1",
            "applied=1 undo=1 revision=0->1 partition=1",
            "doc: 2 parts, 0 wires, 0 selected, undo=1",
        ],
        "forbid": ["insert apply=1 ok=0"],
        "fixtures": [],
        "document": "project-offset.v4.json",
        "extra": check_saved_assembly,
    },
    {
        "name": "s6-occupied-hole-rejected",
        "goal": ("assembly insert onto a hole occupied by the host part is rejected with "
                 "ASSEMBLY_HOST_HOLE_OCCUPIED and the document revision stays 0"),
        "frames": 70,
        "events": ",".join([
            OPEN_RESOURCES, ASSEMBLIES_TAB, CAPTURE, SAVE_CAPTURE,
            USE_ORIGIN_ANCHOR, PREVIEW_INSERT, APPLY_INSERT,
        ]),
        "expect": [
            "[resource-manager] session ready=1",
            "[resource-manager] page=assemblies",
            "[resource-manager] capture ok=1 parts=1",
            "[resource-manager] capture save path=",
            ("[resource-manager] insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED "
             "pointer=/views/breadboard"),
            "[resource-manager] insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED",
            "revision=0->0 partition=0",
            "doc: 1 parts, 0 wires, 1 selected, undo=0",
        ],
        "forbid": ["applied=1", "revision=0->1"],
        "fixtures": [],
        "document": "project-offset.v4.json",
        "extra": check_saved_assembly,
    },
]


def ordered_missing(lines, expectations):
    """Return the first expectation that is missing, honouring order.

    Two expectations may land on the same log line (e.g. a decision line names
    both the ref and the decision); the next expectation is searched from the
    line that satisfied the previous one.
    """
    index = 0
    for expected in expectations:
        for position in range(index, len(lines)):
            if expected in lines[position]:
                index = position
                break
        else:
            return expected
    return None


def scenario_argv(scenario, run_dir):
    png_path = run_dir / "out" / f"{scenario['name']}.png"
    argv = ["--screenshot", str(png_path),
            "--sheet", "settings",
            "--size", WINDOW_SIZE,
            "--frames", str(scenario["frames"]),
            "--events", scenario["events"]]
    if scenario.get("document"):
        argv += ["--select", "0"]
        argv.append(str(run_dir / "fixtures" / scenario["document"]))
    return argv, png_path


def prepare_run_dir(scenario, out_root):
    run_dir = out_root / scenario["name"]
    for relative in ("home", "work", "out", "log", "fixtures",
                     *ISOLATED_DIRS.values()):
        (run_dir / relative).mkdir(parents=True, mode=0o700, exist_ok=True)
    # PV_DATA_DIR is a real data root with its own imports directory.
    (run_dir / "pv-data" / "imports").mkdir(parents=True, mode=0o700, exist_ok=True)
    for fixture in scenario["fixtures"]:
        shutil.copy2(FIXTURES / fixture, run_dir / "pv-data" / "imports" / fixture)
    if scenario.get("document"):
        shutil.copy2(FIXTURES / scenario["document"], run_dir / "fixtures" / scenario["document"])
    return run_dir


def run_scenario(scenario, binary, out_root, fixture_status):
    result = {
        "name": scenario["name"],
        "goal": scenario["goal"],
        "status": FAIL,
        "detail": "",
        "checks": [],
        "frames": scenario["frames"],
        "events": scenario["events"],
        "document": scenario.get("document"),
        "fixtures": list(scenario["fixtures"]),
        "expect": list(scenario["expect"]),
        "forbid": list(scenario["forbid"]),
    }

    def record(ok, label, detail=""):
        result["checks"].append({"check": label, "status": PASS if ok else FAIL,
                                 "detail": detail})
        return ok

    # 1. Fixture provenance must hold before anything is driven.
    for fixture in scenario["fixtures"] + ([scenario["document"]] if scenario.get("document") else []):
        ok, detail = fixture_status[fixture]
        if not record(ok, f"fixture provenance: {fixture}", detail):
            result["detail"] = f"fixture provenance failed for {fixture}: {detail}"
            return result

    try:
        run_dir = prepare_run_dir(scenario, out_root)
        argv, png_path = scenario_argv(scenario, run_dir)
        result["run_dir"] = str(run_dir)
        result["png"] = str(png_path)
        if png_path.exists():
            png_path.unlink()
        deadline = STARTUP_DEADLINE + scenario["frames"] * 0.1 + 15.0
        xvfb = None
        try:
            xvfb, display = start_xvfb(run_dir)
            env = build_environment(run_dir, display)
            result["display"] = display
            result["environment"] = env
            run = run_binary(binary, argv, run_dir, env, deadline)
        finally:
            if xvfb is not None:
                result["xvfb_teardown"] = terminate_group(xvfb)[0]
    except BlockedEnvironment as blocked:
        result.update(status=BLOCKED, detail=str(blocked))
        record(False, "environment", str(blocked))
        return result
    except OSError as error:
        result["detail"] = f"could not start the isolated run: {error}"
        record(False, "environment", result["detail"])
        return result

    result["run"] = {key: run[key] for key in
                     ("argv", "cwd", "exit_code", "timed_out", "deadline_seconds",
                      "duration_seconds", "teardown_signals", "group_members_left")}
    result["log_lines"] = run["log_lines"][-80:]
    result["stderr_tail"] = run["stderr"].strip().splitlines()[-10:]

    # 2. Real-binary exit and capture contract.
    if not record(not run["timed_out"], "process exited within deadline",
                  f"exit={run['exit_code']} duration={run['duration_seconds']}s" if not run["timed_out"]
                  else f"timed out after {deadline:.0f}s"):
        result["detail"] = f"process did not exit within {deadline:.0f}s"
        return result
    if not record(run["exit_code"] == 0, "exit code 0", f"exit={run['exit_code']}"):
        result["detail"] = f"binary exited {run['exit_code']}"
        return result
    if not record(not run["group_members_left"], "process group torn down",
                  f"signals={run['teardown_signals']} left={run['group_members_left']}"):
        result["detail"] = "process group was not fully reclaimed"
        return result

    lines = run["log_lines"]
    if not record(any("gui_render: video=x11 renderer=software" in line for line in lines),
                  "real x11 + software renderer",
                  "gui_render: video=x11 renderer=software"):
        result["detail"] = "the app did not report the x11/software render path"
        return result

    # 3. The capture receipt is the exact new PNG path.
    capture_line = f"saved {png_path}"
    if not record(capture_line in lines, "capture receipt",
                  capture_line if capture_line in lines else "missing 'saved <png>' line"):
        result["detail"] = "no matching 'saved <png>' capture receipt"
        return result

    # 4. Ordered user-visible interaction/state lines.
    missing = ordered_missing(lines, scenario["expect"])
    if not record(missing is None, "state/log assertions",
                  f"all {len(scenario['expect'])} lines observed in order" if missing is None
                  else f"missing log line: {missing}"):
        result["detail"] = f"missing log line: {missing}"
        return result

    for forbidden in scenario["forbid"]:
        hit = next((line for line in lines if forbidden in line), None)
        if not record(hit is None, f"forbidden line absent: {forbidden}",
                      "absent" if hit is None else hit):
            result["detail"] = f"unexpected line: {hit}"
            return result

    # 5. Fresh, structurally valid, non-blank PNG at the fixed viewport.
    try:
        stats = pngcheck.inspect(png_path, 1280, 800)
    except pngcheck.PngError as error:
        record(False, "screenshot is a fresh non-trivial PNG", str(error))
        result["detail"] = f"PNG check failed: {error}"
        return result
    result["png_stats"] = stats
    record(True, "screenshot is a fresh non-trivial PNG",
           f"{stats['width']}x{stats['height']} {stats['bytes']} bytes, "
           f"{stats['sampled_colours']} sampled colours")

    # 6. Optional scenario-specific on-disk evidence.
    if scenario["extra"] is not None:
        ok, detail = scenario["extra"](run_dir)
        if not record(ok, "scenario evidence", detail):
            result["detail"] = f"scenario evidence failed: {detail}"
            return result

    result["status"] = PASS
    result["detail"] = f"{scenario['frames']} frames, PNG {stats['bytes']} bytes"
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description="ProtoVirtuo GUI interaction suite (G4/A19)")
    parser.add_argument("--binary", default=os.environ.get("PV_TEST_BINARY"),
                        help="native designElectronics binary (or PV_TEST_BINARY)")
    parser.add_argument("--out", default=os.environ.get("PV_TEST_OUT"),
                        help="scratch/evidence directory (or PV_TEST_OUT)")
    parser.add_argument("--only", default=os.environ.get("PV_TEST_ONLY"),
                        help="comma-separated scenario names (or PV_TEST_ONLY)")
    args = parser.parse_args(argv)

    print("== ProtoVirtuo real-GUI interaction suite (G4/A19) ==")
    if not args.binary:
        print(f"{BLOCKED} preflight: PV_TEST_BINARY is not set "
              f"(use PV_TEST_BINARY=<binary> bash tests/gui/run.sh)")
        return 2
    binary = Path(args.binary).expanduser().resolve()
    if not binary.is_file():
        print(f"{BLOCKED} preflight: binary not found: {binary}")
        return 2
    xvfb = shutil.which("Xvfb")
    if not xvfb:
        print(f"{BLOCKED} preflight: Xvfb is not installed on this host")
        return 2
    print(f"binary:    {binary}")
    print(f"binary sha256: {sha256_of(binary)}")
    print(f"Xvfb:      {xvfb}")
    print(f"platform:  {sys.platform} | python {sys.version.split()[0]}")

    out_root = (Path(args.out).expanduser().resolve() if args.out
                else Path(tempfile.mkdtemp(prefix="pv-gui-suite-")))
    out_root.mkdir(parents=True, exist_ok=True)
    print(f"scratch:   {out_root}")
    print("isolation: per-run HOME/XDG/PV_DATA_DIR, fresh Xvfb display, x11 + software, "
          "DE_NO_LIVE=1")
    print()

    selected = None
    if args.only:
        selected = {name.strip() for name in args.only.split(",") if name.strip()}
        unknown = selected - {scenario["name"] for scenario in SCENARIOS}
        if unknown:
            print(f"{FAIL} preflight: unknown scenario(s): {', '.join(sorted(unknown))}")
            return 1

    fixture_status = {}
    for name, check in FIXTURE_CHECKS.items():
        try:
            fixture_status[name] = check()
        except (OSError, ValueError, KeyError) as error:
            fixture_status[name] = (False, f"could not inspect fixture: {error}")

    results = []
    for scenario in SCENARIOS:
        if selected and scenario["name"] not in selected:
            continue
        print(f"... {scenario['name']}: {scenario['goal']}")
        started = time.monotonic()
        result = run_scenario(scenario, binary, out_root, fixture_status)
        result["wall_seconds"] = round(time.monotonic() - started, 3)
        results.append(result)
        print(f"{result['status']} {scenario['name']}: {result['detail']}")
        if result["status"] != PASS:
            for check in result["checks"]:
                if check["status"] != PASS:
                    print(f"      {check['status']} {check['check']}"
                          + (f" — {check['detail']}" if check["detail"] else ""))
        print()

    report = {
        "suite": "tests/gui",
        "requirement": "G4/A19",
        "binary": str(binary),
        "binary_sha256": sha256_of(binary),
        "python": sys.version.split()[0],
        "platform": sys.platform,
        "scratch": str(out_root),
        "window_size": WINDOW_SIZE,
        "xvfb_screen": f"{SCREEN_SIZE} @ {SCREEN_DPI} dpi",
        "results": results,
        "summary": {
            "pass": sum(1 for result in results if result["status"] == PASS),
            "fail": sum(1 for result in results if result["status"] == FAIL),
            "blocked": sum(1 for result in results if result["status"] == BLOCKED),
        },
    }
    (out_root / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    lines = [f"{result['status']} {result['name']}  {result['detail']}" for result in results]
    (out_root / "results.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    summary = report["summary"]
    print(f"SUMMARY PASS={summary['pass']} FAIL={summary['fail']} BLOCKED={summary['blocked']}")
    print(f"evidence:  {out_root}/report.json")
    for result in results:
        if result.get("png"):
            print(f"png:       {result['png']}")
    if summary["fail"]:
        return 1
    if summary["blocked"]:
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
