#!/usr/bin/env python3
"""ProtoVirtuo repo-owned GUI interaction suite (G4/A19).

Drives the REAL native binary as an ordinary GUI session on an isolated Xvfb
display and interacts with it through **genuine X11 input**: every pointer action
is an XTEST event injected by ``xdotool`` into the real window; every screenshot
is a real X11 capture of that window (``import -window``, or ``xwd`` + ImageMagick
``convert``). Nothing is dispatched inside the process: the app is started
without ``--screenshot``/``--events``/``--sheet``/``--size``, so the only way the
asserted state can change is the X server delivering the injected events.

Each scenario gets its own Xvfb display, data tree and bounded process group, and
asserts both a user-visible log/state line and a fresh, structurally valid,
non-trivial PNG of the real window.

Run it with::

    PV_TEST_BINARY=/path/to/designElectronics bash tests/gui/run.sh

Standard library only for Python. External test toolchain (reported at startup
and recorded in the report): ``Xvfb``, ``xdotool`` (XTEST) and one of
``import`` (ImageMagick) / ``xwd`` + ``convert``.

PASS/FAIL/BLOCKED are reported separately; a scenario that cannot be driven
through XTEST is reported BLOCKED with the exact gap, never silently driven some
other way. Exit codes: 0 = every selected scenario PASS; 1 = at least one FAIL;
2 = no FAIL but at least one BLOCKED.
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

WINDOW_TITLE = "designElectronics"
WINDOW_WIDTH, WINDOW_HEIGHT = 1280, 800
SCREEN_SIZE = "1600x1000x24"
SCREEN_DPI = "96"
DISPLAY_START = 140
DISPLAY_SCAN = 60
_DISPLAY_CURSOR = DISPLAY_START
WINDOW_READY_TIMEOUT = 30.0
LOG_POLL = 0.05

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

# The window is an ordinary 1360x860 default; the suite resizes it to the fixed
# evidence viewport with a real X resize, then all interaction coordinates are
# window points in that viewport (UI scale s = 1 at 96 dpi, default font size).
VIEW_MENU = (199, 25)          # top bar "View" button
SETTINGS_ITEM = (276, 511)     # View -> "Settings…" (last item of that menu)
RESOURCES_ENTRY = (640, 151)   # Settings sheet -> "Resources & assemblies…"
CANVAS_PART = (475, 390)       # canvas centre: fitted view centres the example part
ASSEMBLIES_TAB = (429, 112)
KIND_COMBO = (250, 154)
KIND_OPTIONS = {"templates": (210, 195), "components": (210, 229),
                "catalogs": (210, 263), "assemblies": (210, 297)}
IMPORT_ROW_0 = (250, 530)
TEMPLATE_ROW_0 = (250, 218)
COPY_AS_NEW = (700, 339)
COMMIT = (835, 337)
CHECK_REMOVAL = (1040, 312)
CAPTURE = (268, 344)
SAVE_CAPTURE = (526, 344)
USE_SELECTION_ANCHOR = (462, 546)
USE_ORIGIN_ANCHOR = (613, 548)
PREVIEW_INSERT = (247, 649)
APPLY_INSERT = (486, 649)


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


class ScenarioFailure(RuntimeError):
    """A scenario ran but a required observable did not happen."""


class BlockedEnvironment(RuntimeError):
    """The host cannot run this scenario; report BLOCKED, never a fake pass."""


# ---------------------------------------------------------------------------
# Process-group ownership (bounded teardown of exactly what we started)
# ---------------------------------------------------------------------------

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


def terminate_group(process, term_grace=3.0, kill_grace=3.0):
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
        if not _drain_group(process, term_grace):
            signal_group(signal.SIGKILL)
            _drain_group(process, kill_grace)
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


# ---------------------------------------------------------------------------
# Xvfb allocation
# ---------------------------------------------------------------------------

def _display_answers(number, timeout=10.0):
    """Whether an X server already answers on this display (xdpyinfo probe)."""
    probe_binary = shutil.which("xdpyinfo")
    if not probe_binary:
        return None  # no probe available; the lock file check is the fallback
    try:
        probe = subprocess.run([probe_binary, "-display", f":{number}"],
                               capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False
    return probe.returncode == 0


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
            time.sleep(0.3)
            return True
        time.sleep(0.05)
    return False


def start_xvfb(run_dir):
    """Start a fresh Xvfb on a display number this suite has not used yet."""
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


# ---------------------------------------------------------------------------
# Real X11 session: launch an ordinary GUI, inject input with XTEST, capture
# ---------------------------------------------------------------------------

class GuiSession:
    """One real GUI process on one Xvfb display, driven only through X11."""

    def __init__(self, binary, run_dir, env, document, toolchain):
        self.binary = Path(binary)
        self.run_dir = run_dir
        self.env = env
        self.document = document
        self.tools = toolchain
        self.process = None
        self.window_id = None
        self.log_path = run_dir / "log" / "app.log"
        self.log_offset = 0
        self.input_events = []
        self.captures = []
        self.log_handle = None
        self.duration = None
        self.exit_code = None
        self.teardown_signals = []
        self.group_left = []
        self.deadline = None

    # -- lifecycle ------------------------------------------------------
    def start(self):
        self.log_handle = open(self.log_path, "wb")
        argv = [str(self.binary)]
        if self.document is not None:
            argv.append(str(self.document))
        self.argv = argv
        started = time.monotonic()
        # An ordinary GUI session: no --screenshot/--events/--sheet/--size.
        self.process = subprocess.Popen(
            argv, cwd=str(self.run_dir / "work"), env=self.env,
            stdin=subprocess.DEVNULL, stdout=self.log_handle, stderr=subprocess.STDOUT,
            start_new_session=True)
        self._wait_window(WINDOW_READY_TIMEOUT)
        self._resize_window()
        self.duration = time.monotonic() - started

    def _require_tool(self, name):
        path = self.tools.get(name)
        if not path:
            raise BlockedEnvironment(f"{name} is not installed on this host")
        return path

    def _xdotool(self, *arguments, timeout=15):
        self._check_deadline()
        tool = self._require_tool("xdotool")
        command = [tool, *arguments]
        result = subprocess.run(command, env=self.env, capture_output=True, text=True,
                                timeout=timeout)
        self.input_events.append({
            "command": command,
            "returncode": result.returncode,
            "stdout": result.stdout.strip()[:400],
            "stderr": result.stderr.strip()[:400],
        })
        if result.returncode != 0:
            raise ScenarioFailure(
                f"xdotool {' '.join(arguments)} failed ({result.returncode}): "
                f"{result.stderr.strip()[:200]}")
        return result.stdout

    def _wait_window(self, timeout):
        """Wait for the real X window the app created (xdotool search --sync)."""
        tool = self._require_tool("xdotool")
        try:
            result = subprocess.run(
                [tool, "search", "--sync", "--onlyvisible", "--name", WINDOW_TITLE],
                env=self.env, capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            raise ScenarioFailure(
                f"no X window titled {WINDOW_TITLE!r} appeared within {timeout}s")
        ids = [line.strip() for line in result.stdout.splitlines() if line.strip().isdigit()]
        if result.returncode != 0 or not ids:
            stderr = result.stderr.strip()[:200]
            raise ScenarioFailure(
                f"could not find the GUI window (search exit {result.returncode}: {stderr})")
        self.window_id = ids[0]

    def _check_deadline(self):
        if self.deadline is not None and time.monotonic() > self.deadline:
            raise ScenarioFailure("scenario exceeded its overall deadline")

    def _geometry_size(self):
        geometry = self._xdotool("getwindowgeometry", "--shell", self.window_id)
        values = {}
        for line in geometry.splitlines():
            key, _, value = line.partition("=")
            values[key.strip()] = value.strip()
        return int(values.get("WIDTH", "0")), int(values.get("HEIGHT", "0"))

    def _resize_window(self):
        """Resize the real X window and wait for the server to apply it.

        XResizeWindow is asynchronous and the window may still be in SDL's
        initial mapping, so the size is re-requested and polled until the X
        server reports the fixed evidence viewport.
        """
        last = (0, 0)
        for attempt in range(10):
            self._xdotool("windowsize", self.window_id, str(WINDOW_WIDTH), str(WINDOW_HEIGHT))
            deadline = time.monotonic() + 2.0
            while time.monotonic() < deadline:
                last = self._geometry_size()
                if last == (WINDOW_WIDTH, WINDOW_HEIGHT):
                    # Give SDL the resize event and one rendered frame.
                    time.sleep(0.4)
                    return
                time.sleep(0.05)
        raise ScenarioFailure(
            f"window resize did not take effect after 10 attempts: {last[0]}x{last[1]}")

    # -- real input -----------------------------------------------------
    def click(self, point, settle=0.35):
        x, y = point
        self._xdotool("mousemove", "--window", self.window_id, str(x), str(y))
        time.sleep(0.04)
        self._xdotool("click", "1")
        time.sleep(settle)

    def key(self, key_name, settle=0.35):
        self._xdotool("key", "--window", self.window_id, key_name)
        time.sleep(settle)

    # -- observation ----------------------------------------------------
    def log_text(self):
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")
        except FileNotFoundError:
            return ""

    def _read_new_log(self):
        text = self.log_text()
        chunk = text[self.log_offset:]
        return chunk

    def wait_log(self, needle, timeout=15.0):
        """Wait for a log line after the previously consumed position."""
        self._check_deadline()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            chunk = self._read_new_log()
            position = chunk.find(needle)
            if position >= 0:
                end = chunk.find("\n", position)
                consumed = len(chunk) if end < 0 else end + 1
                self.log_offset += consumed
                return chunk[position:consumed].strip()
            if self.process.poll() is not None:
                raise ScenarioFailure(
                    f"the GUI exited ({self.process.returncode}) while waiting for {needle!r}")
            time.sleep(LOG_POLL)
        raise ScenarioFailure(f"no log line containing {needle!r} within {timeout}s")

    def capture(self, path, expected_width=WINDOW_WIDTH, expected_height=WINDOW_HEIGHT):
        """Real X11 capture of the app window (import, else xwd + convert)."""
        self._check_deadline()
        path = Path(path)
        if path.exists():
            path.unlink()
        started = time.time()
        if self.tools.get("import"):
            command = [self.tools["import"], "-window", self.window_id, str(path)]
        elif self.tools.get("xwd") and self.tools.get("convert"):
            raw = path.with_suffix(".xwd")
            command = [self.tools["xwd"], "-silent", "-id", self.window_id, "-out", str(raw)]
        else:
            raise BlockedEnvironment("no X11 capture tool (import, or xwd + convert)")
        result = subprocess.run(command, env=self.env, capture_output=True, text=True,
                                timeout=30)
        self.captures.append({
            "command": command,
            "returncode": result.returncode,
            "stderr": result.stderr.strip()[:300],
        })
        if result.returncode != 0:
            raise ScenarioFailure(f"window capture failed: {result.stderr.strip()[:200]}")
        if self.tools.get("import") is None:
            convert = subprocess.run([self.tools["convert"], str(path.with_suffix(".xwd")), str(path)],
                                     capture_output=True, text=True, timeout=30)
            if convert.returncode != 0:
                raise ScenarioFailure(f"xwd->png conversion failed: {convert.stderr.strip()[:200]}")
            path.with_suffix(".xwd").unlink(missing_ok=True)
        if not path.is_file():
            raise ScenarioFailure(f"capture did not produce {path}")
        if path.stat().st_mtime < started - 1.0:
            raise ScenarioFailure("capture file is not fresh")
        stats = pngcheck.inspect(path, expected_width, expected_height)
        stats["window_id"] = self.window_id
        stats["capture_tool"] = "import" if self.tools.get("import") else "xwd+convert"
        return stats

    # -- teardown -------------------------------------------------------
    def stop(self):
        if self.process is None:
            return
        self.teardown_signals, self.group_left = terminate_group(self.process)
        self.exit_code = self.process.returncode
        if self.log_handle is not None:
            self.log_handle.close()
            self.log_handle = None

    def evidence(self):
        return {
            "argv": self.argv,
            "cwd": str(self.run_dir / "work"),
            "window_id": self.window_id,
            "window_size": f"{WINDOW_WIDTH}x{WINDOW_HEIGHT}",
            "input_transport": "XTEST via xdotool (real X server events)",
            "input_commands": self.input_events,
            "captures": self.captures,
            "startup_seconds": round(self.duration, 3) if self.duration else None,
            "exit_code": self.exit_code,
            "teardown_signals": self.teardown_signals,
            "group_members_left": self.group_left,
            "log_tail": self.log_text().splitlines()[-80:],
        }


# ---------------------------------------------------------------------------
# Fixture provenance (the committed fixtures must stay derived from the docs)
# ---------------------------------------------------------------------------

def _read_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def _json_diffs(left, right, path=""):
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
# Scenario table. The navigation prefix is the same real click path for every
# scenario: View menu -> Settings... -> Resources & assemblies...; scenarios
# that capture a canvas selection click the fitted part first (canvas centre).
# ---------------------------------------------------------------------------

def open_resources_page(session):
    session.click(VIEW_MENU, settle=0.35)
    session.click(SETTINGS_ITEM, settle=0.55)
    session.click(RESOURCES_ENTRY, settle=0.7)
    session.wait_log("[resource-manager] session ready=1")


SCENARIOS = [
    {
        "name": "s1-resources-four-kinds",
        "goal": ("boot -> View/Settings -> Resources & assemblies page -> all four "
                 "resource kinds -> select a builtin template preview"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 120.0,
        "steps": lambda session: [
            open_resources_page(session),
            session.click(KIND_COMBO), session.click(KIND_OPTIONS["components"]),
            session.wait_log("[resource-manager] kind=component rows=0"),
            session.click(KIND_COMBO), session.click(KIND_OPTIONS["catalogs"]),
            session.wait_log("[resource-manager] kind=catalog rows=0"),
            session.click(KIND_COMBO), session.click(KIND_OPTIONS["assemblies"]),
            session.wait_log("[resource-manager] kind=assembly rows=0"),
            session.click(KIND_COMBO), session.click(KIND_OPTIONS["templates"]),
            session.wait_log("[resource-manager] kind=template rows=4"),
            session.click(TEMPLATE_ROW_0),
            session.wait_log("[resource-manager] select ref=template:full-plus@"),
        ],
        "expect": [
            "[resource-manager] session ready=1 builtins=4",
            "[resource-manager] kind=component rows=0",
            "[resource-manager] kind=catalog rows=0",
            "[resource-manager] kind=assembly rows=0",
            "[resource-manager] kind=template rows=4",
            "[resource-manager] select ref=template:full-plus@",
        ],
        "forbid": [],
        "extra": None,
    },
    {
        "name": "s2-invalid-import",
        "goal": "invalid bundle import keeps the typed error pointer /resources",
        "document": "project-offset.v4.json",
        "fixtures": ["invalid.pvbundle"],
        "timeout": 90.0,
        "steps": lambda session: [
            open_resources_page(session),
            session.click(IMPORT_ROW_0),
            session.wait_log("preview file=invalid.pvbundle ok=0"),
        ],
        "expect": [
            "[resource-manager] files=1",
            "[resource-manager] import file=invalid.pvbundle",
            ("[resource-manager] preview file=invalid.pvbundle ok=0 "
             "code=CLOSURE_REQUIRED pointer=/resources"),
        ],
        "forbid": ["preview file=invalid.pvbundle ok=1"],
        "extra": None,
    },
    {
        "name": "s3-conflict-copy-as-new",
        "goal": ("exact-ref conflict preview -> choose \"Copy as new\" -> the plan "
                 "becomes ready and commits durably"),
        "document": "project-offset.v4.json",
        "fixtures": ["conflict-mini.pvtemplate"],
        "timeout": 150.0,
        "steps": lambda session: [
            open_resources_page(session),
            session.click(IMPORT_ROW_0),
            session.wait_log("preview file=conflict-mini.pvtemplate ok=0 "
                             "code=RESOURCE_CONFLICT pointer=/choices/0"),
            session.click(COPY_AS_NEW, settle=0.9),
            session.wait_log("decision=Copy as new"),
            session.wait_log("preview file=conflict-mini.pvtemplate ok=1"),
            session.click(COMMIT, settle=0.5),
            session.wait_log("[resource-manager] commit done state=committed", timeout=45.0),
        ],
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
        "extra": None,
    },
    {
        "name": "s4-catalog-bundle",
        "goal": ("catalog bundle preview -> commit -> removal review reports "
                 "UNINSTALL_REQUIRES_STORE_REMOVAL performed=0"),
        "document": "project-offset.v4.json",
        "fixtures": ["catalog-gui.pvbundle"],
        "timeout": 150.0,
        "steps": lambda session: [
            open_resources_page(session),
            session.click(IMPORT_ROW_0),
            session.wait_log("preview file=catalog-gui.pvbundle ok=1"),
            session.click(COMMIT, settle=0.5),
            session.wait_log("[resource-manager] commit done state=committed", timeout=45.0),
            session.click(CHECK_REMOVAL, settle=0.8),
            session.wait_log("[resource-manager] removal review"),
        ],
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
        "extra": None,
    },
    {
        "name": "s5-assembly-capture-insert",
        "goal": ("select the part on the real canvas -> capture it -> save the bundle "
                 "-> insert preview -> apply (revision 0->1)"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 120.0,
        "steps": lambda session: [
            session.click(CANVAS_PART, settle=0.5),   # real canvas click selects the part
            open_resources_page(session),
            session.click(ASSEMBLIES_TAB),
            session.wait_log("[resource-manager] page=assemblies"),
            session.click(CAPTURE),
            session.wait_log("[resource-manager] capture ok=1 parts=1"),
            session.click(SAVE_CAPTURE),
            session.wait_log("[resource-manager] capture save path="),
            session.click(USE_SELECTION_ANCHOR),
            session.click(PREVIEW_INSERT),
            session.wait_log("[resource-manager] insert apply=0 ok=1"),
            session.click(APPLY_INSERT, settle=0.6),
            session.wait_log("insert apply=1 ok=1"),
        ],
        "expect": [
            "[resource-manager] session ready=1",
            "[resource-manager] page=assemblies",
            "[resource-manager] capture ok=1 parts=1",
            "[resource-manager] capture save path=",
            "[resource-manager] insert apply=0 ok=1",
            "[resource-manager] insert apply=1 ok=1",
            "applied=1 undo=1 revision=0->1 partition=1",
        ],
        "forbid": ["insert apply=1 ok=0"],
        "extra": check_saved_assembly,
    },
    {
        "name": "s6-occupied-hole-rejected",
        "goal": ("select the part on the real canvas -> capture -> insert at the origin "
                 "anchor is rejected with ASSEMBLY_HOST_HOLE_OCCUPIED and revision stays 0"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 120.0,
        "steps": lambda session: [
            session.click(CANVAS_PART, settle=0.5),
            open_resources_page(session),
            session.click(ASSEMBLIES_TAB),
            session.wait_log("[resource-manager] page=assemblies"),
            session.click(CAPTURE),
            session.wait_log("[resource-manager] capture ok=1 parts=1"),
            session.click(SAVE_CAPTURE),
            session.wait_log("[resource-manager] capture save path="),
            session.click(USE_ORIGIN_ANCHOR),
            session.click(PREVIEW_INSERT),
            session.wait_log("code=ASSEMBLY_HOST_HOLE_OCCUPIED"),
            session.click(APPLY_INSERT, settle=0.6),
            session.wait_log("insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED"),
        ],
        "expect": [
            "[resource-manager] session ready=1",
            "[resource-manager] page=assemblies",
            "[resource-manager] capture ok=1 parts=1",
            "[resource-manager] capture save path=",
            ("[resource-manager] insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED "
             "pointer=/views/breadboard"),
            "[resource-manager] insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED",
            "revision=0->0 partition=0",
        ],
        "forbid": ["applied=1", "revision=0->1"],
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


def prepare_run_dir(scenario, out_root):
    run_dir = out_root / scenario["name"]
    for relative in ("home", "work", "out", "log", "fixtures",
                     *ISOLATED_DIRS.values()):
        (run_dir / relative).mkdir(parents=True, mode=0o700, exist_ok=True)
    (run_dir / "pv-data" / "imports").mkdir(parents=True, mode=0o700, exist_ok=True)
    for fixture in scenario["fixtures"]:
        shutil.copy2(FIXTURES / fixture, run_dir / "pv-data" / "imports" / fixture)
    if scenario.get("document"):
        shutil.copy2(FIXTURES / scenario["document"], run_dir / "fixtures" / scenario["document"])
    return run_dir


def discover_toolchain():
    tools = {
        "Xvfb": shutil.which("Xvfb"),
        "xdotool": shutil.which("xdotool"),
        "import": shutil.which("import"),
        "xwd": shutil.which("xwd"),
        "convert": shutil.which("convert"),
        "xdpyinfo": shutil.which("xdpyinfo"),
    }
    missing = []
    if not tools["Xvfb"]:
        missing.append("Xvfb")
    if not tools["xdotool"]:
        missing.append("xdotool (XTEST input)")
    if not (tools["import"] or (tools["xwd"] and tools["convert"])):
        missing.append("import (ImageMagick) or xwd + convert (X11 capture)")
    return tools, missing


def run_scenario(scenario, binary, out_root, fixture_status, toolchain):
    result = {
        "name": scenario["name"],
        "goal": scenario["goal"],
        "status": FAIL,
        "detail": "",
        "checks": [],
        "document": scenario.get("document"),
        "fixtures": list(scenario["fixtures"]),
        "expect": list(scenario["expect"]),
        "forbid": list(scenario["forbid"]),
    }

    def record(ok, label, detail=""):
        result["checks"].append({"check": label, "status": PASS if ok else FAIL,
                                 "detail": detail})
        return ok

    for fixture in scenario["fixtures"] + ([scenario["document"]] if scenario.get("document") else []):
        ok, detail = fixture_status[fixture]
        if not record(ok, f"fixture provenance: {fixture}", detail):
            result["detail"] = f"fixture provenance failed for {fixture}: {detail}"
            return result

    try:
        run_dir = prepare_run_dir(scenario, out_root)
        document = (run_dir / "fixtures" / scenario["document"]) if scenario.get("document") else None
        png_path = run_dir / "out" / f"{scenario['name']}.png"
        result["run_dir"] = str(run_dir)
        result["png"] = str(png_path)
        xvfb = None
        session = None
        try:
            xvfb, display = start_xvfb(run_dir)
            env = build_environment(run_dir, display)
            result["display"] = display
            result["environment"] = env
            session = GuiSession(binary, run_dir, env, document, toolchain)
            session.start()
            session.deadline = time.monotonic() + scenario["timeout"]
            # The step list is built eagerly: every session call either observes
            # the expected log line or raises ScenarioFailure/BlockedEnvironment.
            scenario["steps"](session)
            stats = session.capture(png_path)
            result["png_stats"] = stats
        except ScenarioFailure as failure:
            result["detail"] = str(failure)
            record(False, "interaction", str(failure))
            return result
        finally:
            if session is not None:
                session.stop()
                result["gui"] = session.evidence()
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

    # ---- assertions on the real session ---------------------------------
    log_lines = result["gui"]["log_tail"]

    if session.group_left:
        record(False, "process group torn down", f"left={session.group_left}")
        result["detail"] = "process group was not fully reclaimed"
        return result
    record(True, "process group torn down",
           f"signals={session.teardown_signals} left=[]")

    if not record(any("Library startup complete" in line for line in log_lines),
                  "ordinary GUI session started",
                  f"window {session.window_id}, no --screenshot/--events/--sheet/--size flags"):
        result["detail"] = "the app did not report a normal GUI startup"
        return result

    missing = ordered_missing(log_lines, scenario["expect"])
    if not record(missing is None, "state/log assertions",
                  f"all {len(scenario['expect'])} lines observed in order" if missing is None
                  else f"missing log line: {missing}"):
        result["detail"] = f"missing log line: {missing}"
        return result

    for forbidden in scenario["forbid"]:
        hit = next((line for line in log_lines if forbidden in line), None)
        if not record(hit is None, f"forbidden line absent: {forbidden}",
                      "absent" if hit is None else hit):
            result["detail"] = f"unexpected line: {hit}"
            return result

    stats = result.get("png_stats") or {}
    record(True, "real X11 window capture",
           f"{stats.get('capture_tool')} window {stats.get('window_id')} -> "
           f"{stats.get('width')}x{stats.get('height')} {stats.get('bytes')} bytes, "
           f"{stats.get('sampled_colours')} sampled colours")

    if scenario["extra"] is not None:
        ok, detail = scenario["extra"](run_dir)
        if not record(ok, "scenario evidence", detail):
            result["detail"] = f"scenario evidence failed: {detail}"
            return result

    result["status"] = PASS
    result["detail"] = (f"{len(session.input_events)} XTEST commands, "
                        f"PNG {stats.get('bytes')} bytes")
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
    toolchain, missing = discover_toolchain()
    if missing:
        print(f"{BLOCKED} preflight: missing real-input/capture tools: {', '.join(missing)}")
        return 2
    print(f"binary:    {binary}")
    print(f"binary sha256: {sha256_of(binary)}")
    print(f"input:     XTEST via {toolchain['xdotool']}")
    print(f"capture:   {toolchain['import'] or toolchain['xwd'] + ' + ' + toolchain['convert']}")
    print(f"Xvfb:      {toolchain['Xvfb']}")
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
        result = run_scenario(scenario, binary, out_root, fixture_status, toolchain)
        result["wall_seconds"] = round(time.monotonic() - started, 3)
        results.append(result)
        print(f"{result['status']} {scenario['name']}: {result['detail']}")
        if result["status"] != PASS:
            for check in result["checks"]:
                if check["status"] != PASS:
                    print(f"      {check['status']} {check['check']}"
                          + (f" — {check['detail']}" if check["detail"] else ""))
            gui = result.get("gui") or {}
            for line in (gui.get("log_tail") or [])[-12:]:
                print(f"      log: {line}")
        print()

    report = {
        "suite": "tests/gui",
        "requirement": "G4/A19",
        "input_transport": "XTEST (xdotool) into the real X11 window; no in-process event injection",
        "capture_transport": "X11 window capture (import, or xwd + convert)",
        "binary": str(binary),
        "binary_sha256": sha256_of(binary),
        "toolchain": toolchain,
        "python": sys.version.split()[0],
        "platform": sys.platform,
        "scratch": str(out_root),
        "window_size": f"{WINDOW_WIDTH}x{WINDOW_HEIGHT}",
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
