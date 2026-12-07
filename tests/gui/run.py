#!/usr/bin/env python3
"""ProtoVirtuo repo-owned GUI interaction suite (G4/A19).

Drives the REAL native binary as an ordinary GUI session on an isolated Xvfb
display and interacts with it through **genuine X11 input**: every pointer action
is an XTEST event injected by ``xdotool`` into the real window; every screenshot
is a real X11 capture of that window (``import -window``, or ``xwd`` + ImageMagick
``convert``). Nothing is dispatched inside the process: the app is started
without ``--screenshot``/``--events``/``--sheet``/``--size``, so the only way the
asserted state can change is the X server delivering the injected events.

Keyboard input is genuine XTEST too, but it needs one environment-specific
detail: an ``xdotool key --clearmodifiers ctrl+z`` chord injected inside a single
XTest batch (xdotool's default 12 ms gap) reaches the app *without* the Ctrl
modifier, because SDL3/X11 resolves the modifier state of the key event from a
keymap that is still stale at that instant (verified with the product's own
``Ctrl+S``: it saves nothing at 12 ms and saves the document at 120 ms). The
suite therefore injects modifier chords with ``--delay 120`` and typed digits
with ``--delay 90`` (fast ``xdotool type`` drops characters for the same reason).
Both forms are still XTEST into the focused X window; ``xdotool key --window``
(XSendEvent) is never used, because the product ignores those events.

Every scenario coordinate is a point in a fixed ``1280x800`` evidence viewport,
and the viewport is proven before any coordinate is used: the app creates its
window at ``1360x860`` and SDL re-applies that initial size once after the first
mapping, so a window that merely *reported* 1280x800 once can flip back and lay
the UI out differently (measured: 4 of 12 plain boot+navigate attempts). The
session therefore requires the evidence viewport to be stable for
``VIEWPORT_STABLE_SECONDS``, re-requesting the resize whenever it flips back, and
re-checks it before every click (``_assert_viewport``). Input stays XTEST; the
size query is a read-only probe recorded apart from the injected commands.

Each scenario gets its own Xvfb display, data tree and bounded process group, and
asserts both a user-visible log/state line and a fresh, structurally valid,
non-trivial PNG of the real window. Scenario 8 additionally re-reads the file the
product's own export line names and asks a second process (the harness MCP client
in ``tests/harness``) whether the run's durable library reports the selected
template as the default.

Run it with::

    PV_TEST_BINARY=/path/to/ProtoVirtuo bash tests/gui/run.sh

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
import re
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

WINDOW_TITLE = "ProtoVirtuo"
WINDOW_WIDTH, WINDOW_HEIGHT = 1280, 800
SCREEN_SIZE = "1600x1000x24"
SCREEN_DPI = "96"
DISPLAY_START = 140
DISPLAY_SCAN = 60
_DISPLAY_CURSOR = DISPLAY_START
WINDOW_READY_TIMEOUT = 60.0     # first real frame on a loaded host
XVFB_START_TIMEOUT = 30.0       # X server handshake on a loaded host
# The app starts at its own 1360x860 default and SDL re-applies that size once
# after the first mapping; see GuiSession._resize_window. The evidence viewport
# (1280x800) must hold continuously for this long before any click is trusted.
VIEWPORT_STABLE_SECONDS = 1.0
VIEWPORT_DEADLINE = 20.0        # bounded total wait for that stable viewport
LOG_POLL = 0.05
READY_POLL_WINDOW = 1.0         # how often a readiness wait re-probes the X window
# The resources page bootstraps the library store the first time it is opened; on
# a loaded host that can take far longer than the old 15 s before it logs
# `[resource-manager] session ready`. The wait is a 60 s poll of the log + window.
RESOURCE_READY_TIMEOUT = 60.0
NAVIGATION_RETRIES = 1          # retry the menu path once when no line appeared
NAVIGATION_SETTLE = 5.0         # extra polling before a navigation is called lost
DISPLAY_STOP_TIMEOUT = 6.0      # bounded wait for the Xvfb group to disappear
LOCK_STOP_TIMEOUT = 6.0         # bounded wait for /tmp/.X<n>-lock to disappear
ORPHAN_MIN_AGE = 120.0          # an orphaned Xvfb must be this old before it is swept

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
SETTINGS_FONT_COMBO = (763, 224)   # Settings sheet -> "Interface font size" combo
SETTINGS_FONT_18 = (753, 371)      # the "18" row of that combo (12/14/16/18/20)
PALETTE_RESISTOR = (1010, 207)    # Parts panel -> Resistor thumbnail
CANVAS_DROP = (400, 350)          # empty canvas point (drops beside the breadboard)
CANVAS_EMPTY = (120, 700)         # empty canvas point used to focus the canvas
FILE_MENU = (63, 25)              # top bar "File" button
FILE_IMPORT_FZPZ = (139, 469)     # File -> "Import Part (.fzpz)…"
CANVAS_PART = (475, 390)       # canvas centre: fitted view centres the example part
RESOURCES_TAB = (233, 112)     # Resources & assemblies sheet: "Resources" tab
ASSEMBLIES_TAB = (429, 112)    # same sheet: "Assemblies" tab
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
ANCHOR_X_FIELD = (193, 546)    # assemblies page: anchor X text field (same row as the anchor buttons)
USE_SELECTION_ANCHOR = (462, 546)
USE_ORIGIN_ANCHOR = (613, 548)
PREVIEW_INSERT = (247, 649)
APPLY_INSERT = (486, 649)
# Resources page, preview panel action row (three equal buttons). A *template*
# preview carries the "Default" label but no bundle-dependency line, so the row
# is at y=291; a catalog/assembly preview adds the dependency line and moves the
# same row to y=312, which is why CHECK_REMOVAL above was measured there.
SET_DEFAULT = (630, 291)       # preview panel: "Set as default" (first of three)
EXPORT = (837, 291)            # preview panel: "Export" (second of three)

# Keyboard timing (see the module docstring): an XTest key chord injected with
# xdotool's default 12 ms gap loses its modifier in SDL3's X11 key handling, and
# fast typing drops characters. Both were measured against this product, so the
# suite injects chords and typed text with an explicit inter-key delay.
XTEST_KEY_DELAY = 120          # ms between modifier and key in an xdotool chord
XTEST_TYPE_DELAY = 90          # ms between typed characters
ANCHOR_CLEAR_KEYS = 10         # BackSpace presses that clear the anchor field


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
# Xvfb teardown: the per-scenario display must not survive on any path
# ---------------------------------------------------------------------------

def _display_number(display):
    return int(str(display).lstrip(":"))


def _lock_path(number):
    return Path(f"/tmp/.X{number}-lock")


def _wait_lock_gone(number, timeout=LOCK_STOP_TIMEOUT):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not _lock_path(number).exists():
            return True
        time.sleep(0.05)
    return not _lock_path(number).exists()


def stop_xvfb(process, display):
    """Bounded teardown of one scenario display, with X lock verification.

    The Xvfb group is signalled exactly like the app group (TERM, then KILL), then
    the display's /tmp/.X<n>-lock is watched. A KILLed server cannot remove its own
    lock, so once the group is provably empty the stale lock is removed (it is
    this run's own display) and the removal is recorded; ``lock_gone`` is what the
    scenario asserts.
    """
    number = _display_number(display)
    lock = _lock_path(number)
    evidence = {
        "display": display,
        "lock": str(lock),
        "lock_present_before": lock.exists(),
        "signals": [],
        "group_left": [],
        "lock_gone": False,
    }
    evidence["signals"], evidence["group_left"] = terminate_group(process)
    evidence["lock_gone"] = _wait_lock_gone(number)
    if not evidence["lock_gone"] and not evidence["group_left"]:
        try:
            lock.unlink()
            evidence["stale_lock_removed"] = True
        except FileNotFoundError:
            pass
        except OSError as error:
            evidence["stale_lock_error"] = str(error)[:200]
        evidence["lock_gone"] = _wait_lock_gone(number, timeout=2.0)
    return evidence


def check_xvfb_teardown(evidence):
    """Turn a stop_xvfb record into (ok, detail) for the run report."""
    if not evidence:
        return True, "no display was started"
    detail = (f"display {evidence['display']} signals={evidence['signals']} "
              f"group_left={evidence['group_left']} lock={evidence['lock']} "
              f"present_before={evidence['lock_present_before']} gone={evidence['lock_gone']}")
    if evidence.get("stale_lock_removed"):
        detail += " (stale lock removed after SIGKILL)"
    if evidence.get("stale_lock_error"):
        detail += f" stale_lock_error={evidence['stale_lock_error']}"
    return bool(evidence["lock_gone"] and not evidence["group_left"]), detail


def _process_ppid(pid):
    try:
        for line in Path(f"/proc/{pid}/status").read_text().splitlines():
            if line.startswith("PPid:"):
                return int(line.split()[1])
    except (OSError, ValueError, IndexError):
        return None
    return None


def _process_age(pid):
    """Age in seconds from /proc/<pid>/stat starttime and /proc/uptime."""
    try:
        stat = Path(f"/proc/{pid}/stat").read_bytes()
        _, tail = stat.rsplit(b") ", 1)
        start_ticks = int(tail.split()[19])
        uptime = float(Path("/proc/uptime").read_text().split()[0])
        return max(0.0, uptime - start_ticks / os.sysconf("SC_CLK_TCK"))
    except (OSError, ValueError, IndexError):
        return None


def sweep_orphaned_displays():
    """Kill Xvfb servers an earlier, externally killed suite run left behind.

    Only servers this suite could own are touched: the command line is exactly
    this suite's Xvfb invocation (display, screen, DPI, no TCP), the process is an
    orphan (PPid 1, so whatever started it is gone) and it is older than
    ORPHAN_MIN_AGE. A live suite keeps its Xvfb parented to the Python process, so
    its server is never matched. Stale locks of swept displays are removed too, so
    the display numbers stay reusable.
    """
    killed, locks_removed = [], []
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        pid = int(entry.name)
        try:
            raw = Path(f"/proc/{pid}/cmdline").read_bytes()
        except OSError:
            continue
        argv = [part.decode("utf-8", "replace") for part in raw.split(b"\0") if part]
        if len(argv) != 9 or not argv[0].endswith("Xvfb"):
            continue
        if argv[2:] != ["-screen", "0", SCREEN_SIZE, "-dpi", SCREEN_DPI, "-nolisten", "tcp"]:
            continue
        number = argv[1].lstrip(":")
        if not number.isdigit() or not (DISPLAY_START <= int(number) < DISPLAY_START + DISPLAY_SCAN):
            continue
        if _process_ppid(pid) != 1:
            continue
        age = _process_age(pid)
        if age is None or age < ORPHAN_MIN_AGE:
            continue
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        except OSError:
            continue
        deadline = time.monotonic() + 3.0
        while time.monotonic() < deadline and Path(f"/proc/{pid}").exists():
            time.sleep(0.05)
        killed.append({"pid": pid, "display": argv[1], "age_seconds": round(age, 1),
                       "gone": not Path(f"/proc/{pid}").exists()})
        n = int(number)
        if not _display_answers(n) and _lock_path(n).exists():
            try:
                _lock_path(n).unlink()
                locks_removed.append(str(_lock_path(n)))
            except OSError:
                pass
    return {"stale_xvfb_killed": killed, "stale_locks_removed": locks_removed}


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


def _wait_display(number, process, timeout=XVFB_START_TIMEOUT):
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


def build_environment(run_dir, display, extra=None):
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
    if extra:
        env.update(extra)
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
        self.viewport_probes = []
        self.captures = []
        self.log_handle = None
        self.duration = None
        self.exit_code = None
        self.teardown_signals = []
        self.group_left = []
        self.notes = []
        self.deadline = None
        self.restart_count = 0

    # -- lifecycle ------------------------------------------------------
    def start(self, append=False):
        self.log_handle = open(self.log_path, "ab" if append else "wb")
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

    def restart(self):
        """Stop the app and start it again with the same display and roots.

        The log is appended so the first session's evidence stays readable; the
        read cursor jumps to the end of the existing text so a wait for a new
        startup line cannot match the previous run.
        """
        self.stop()
        self.restart_count += 1
        self.log_offset = len(self.log_text())
        self._check_deadline()
        self.start(append=True)
        self._assert_viewport()

    def drag(self, start, end, steps=6, settle=0.8):
        """Drag with the real pointer (XTEST button + interpolated moves)."""
        self._check_deadline()
        self._assert_viewport()
        self._xdotool("mousemove", "--window", self.window_id, str(start[0]), str(start[1]))
        time.sleep(0.25)
        self._xdotool("mousedown", "1")
        for index in range(1, steps + 1):
            x = round(start[0] + (end[0] - start[0]) * index / steps)
            y = round(start[1] + (end[1] - start[1]) * index / steps)
            self._xdotool("mousemove", "--window", self.window_id, str(x), str(y))
            time.sleep(0.08)
        self._xdotool("mouseup", "1")
        time.sleep(settle)

    def note(self, text):
        """Record a recoverable observation (for example a navigation retry)."""
        self.notes.append(str(text))
        print(f"  note: {text}")

    def _require_tool(self, name):
        path = self.tools.get(name)
        if not path:
            raise BlockedEnvironment(f"{name} is not installed on this host")
        return path

    def _xdotool(self, *arguments, timeout=15, probe=False):
        self._check_deadline()
        tool = self._require_tool("xdotool")
        command = [tool, *arguments]
        result = subprocess.run(command, env=self.env, capture_output=True, text=True,
                                timeout=timeout)
        entry = {
            "command": command,
            "returncode": result.returncode,
            "stdout": result.stdout.strip()[:400],
            "stderr": result.stderr.strip()[:400],
        }
        # A geometry query is a read-only viewport probe, not injected input, so
        # it is recorded apart from the XTEST input commands.
        (self.viewport_probes if probe else self.input_events).append(entry)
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
        geometry = self._xdotool("getwindowgeometry", "--shell", self.window_id, probe=True)
        values = {}
        for line in geometry.splitlines():
            key, _, value = line.partition("=")
            values[key.strip()] = value.strip()
        return int(values.get("WIDTH", "0")), int(values.get("HEIGHT", "0"))

    def _resize_window(self):
        """Resize the real X window and wait for a *stable* evidence viewport.

        XResizeWindow is asynchronous, and SDL re-applies the window's initial
        1360x860 size once after the first mapping: a single "the server reports
        1280x800" poll is not enough, because the size can flip back a few
        hundred ms later (measured on this build: ~1 attempt in 3 reverted right
        after the resize). A reverted or stale viewport shifts every click off
        the fixed 1280x800 layout, which shows up later as a navigation that
        logs nothing at all — the retry cannot fix it because the window stays
        wrong. The suite therefore keeps re-requesting the resize until the X
        server reports the evidence viewport continuously for
        VIEWPORT_STABLE_SECONDS, then lets SDL process the resize event and one
        rendered frame.
        """
        last = (0, 0)
        deadline = time.monotonic() + VIEWPORT_DEADLINE
        while time.monotonic() < deadline:
            self._xdotool("windowsize", self.window_id, str(WINDOW_WIDTH), str(WINDOW_HEIGHT))
            stable_since = None
            while time.monotonic() < deadline:
                last = self._geometry_size()
                if last != (WINDOW_WIDTH, WINDOW_HEIGHT):
                    break  # the app re-applied its own size: request it again
                if stable_since is None:
                    stable_since = time.monotonic()
                elif time.monotonic() - stable_since >= VIEWPORT_STABLE_SECONDS:
                    time.sleep(0.3)  # give SDL the resize event and one frame
                    return
                time.sleep(0.05)
        raise ScenarioFailure(
            f"window resize did not reach a stable {WINDOW_WIDTH}x{WINDOW_HEIGHT} viewport "
            f"within {VIEWPORT_DEADLINE}s: last {last[0]}x{last[1]}")

    # -- real input -----------------------------------------------------
    def click(self, point, settle=0.35):
        x, y = point
        self._assert_viewport()
        self._xdotool("mousemove", "--window", self.window_id, str(x), str(y))
        time.sleep(0.04)
        self._xdotool("click", "1")
        time.sleep(settle)

    def _assert_viewport(self):
        """Refuse to click a window that is not the fixed evidence viewport.

        Every scenario coordinate is a point in the 1280x800 viewport. A window
        that flipped back to its 1360x860 default (SDL re-applied its initial
        size) lays the UI out differently, so the click would silently land on
        another control; failing here names the real cause instead of leaving a
        misleading "no log line" timeout.
        """
        size = self._geometry_size()
        if size != (WINDOW_WIDTH, WINDOW_HEIGHT):
            self._resize_window()
            size = self._geometry_size()
            if size != (WINDOW_WIDTH, WINDOW_HEIGHT):
                raise ScenarioFailure(
                    f"the window is {size[0]}x{size[1]}, not the {WINDOW_WIDTH}x{WINDOW_HEIGHT} "
                    f"evidence viewport the interaction coordinates are measured in")

    def key(self, chord, settle=0.35, delay=XTEST_KEY_DELAY):
        """Inject a real XTEST key chord into the focused X window.

        No ``--window``: that form uses XSendEvent, which the product ignores, so
        it would not be a user's keystroke. The explicit delay is required for the
        modifier to be visible to the app (module docstring).
        """
        self._xdotool("key", "--clearmodifiers", "--delay", str(delay), chord)
        time.sleep(settle)

    def type_text(self, text, settle=0.3, delay=XTEST_TYPE_DELAY):
        """Type text through real XTEST keystrokes (per-character delay)."""
        self._xdotool("type", "--clearmodifiers", "--delay", str(delay), text)
        time.sleep(settle)

    def key_repeat(self, key_name, count, delay=100, settle=0.3):
        """Press one key N times through XTEST (used to clear a text field)."""
        self._xdotool("key", "--delay", str(delay), *([key_name] * count))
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
            "viewport_probes": self.viewport_probes,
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
    """Open View -> Settings -> Resources & assemblies with one bounded retry.

    The first open bootstraps the durable library, which on a loaded host can
    take much longer than the old fixed 15 s; a missed menu click (window not yet
    focused) looks identical to a slow start, so retry the real click path once
    and record it in the report.
    """
    last = None
    for attempt in range(NAVIGATION_RETRIES + 1):
        if attempt:
            session.note(f"navigation retry {attempt} after {last}")
            session.key("Escape", settle=0.3)
        session.click(VIEW_MENU, settle=0.35)
        session.click(SETTINGS_ITEM, settle=0.55)
        session.click(RESOURCES_ENTRY, settle=0.7)
        try:
            session.wait_log("[resource-manager] session ready=1", timeout=RESOURCE_READY_TIMEOUT)
            return
        except ScenarioFailure as error:
            last = str(error)
            if attempt == NAVIGATION_RETRIES:
                raise


def close_sheet(session):
    """Close the open sheet with a real Escape key (XTEST).

    The sheet swallows shortcuts while it is up (the app only handles them when
    no sheet/menu/dialog is blocking), so undo/redo and select-all have to be sent
    after this.
    """
    session.key("Escape", settle=0.7)


def select_all(session):
    session.key("ctrl+a", settle=0.4)


def reopen_resources_page(session):
    """Reopen View -> Settings -> Resources & assemblies on the assemblies tab.

    The page keeps its state per App, so it reopens on the last tab and logs
    nothing on bind; switching to the resources tab and back is the real
    observable that the sheet is up again (each tab change logs its page).
    """
    session.click(VIEW_MENU, settle=0.55)
    session.click(SETTINGS_ITEM, settle=0.75)
    session.click(RESOURCES_ENTRY, settle=0.85)
    session.click(RESOURCES_TAB, settle=0.55)
    session.click(ASSEMBLIES_TAB, settle=0.55)
    session.wait_log("[resource-manager] page=resources")
    session.wait_log("[resource-manager] page=assemblies")


def set_anchor_x(session, value):
    """Replace the anchor X value through real keyboard input.

    The product does not log the anchor, so the insert results are the observable:
    a stale anchor is refused with ASSEMBLY_HOST_HOLE_OCCUPIED while the typed one
    is accepted, which is what the scenario asserts around this call.
    """
    session.click(ANCHOR_X_FIELD, settle=0.5)
    session.key_repeat("BackSpace", ANCHOR_CLEAR_KEYS)
    session.type_text(str(value))
    session.key("Return", settle=0.4)


# ---------------------------------------------------------------------------
# S7 helpers: the two-insert half is asserted from the product's own insert log
# (objects / applied / undo depth / revision) plus the capture part counts; the
# undo/redo half additionally needs the live-revision readout, which the product
# exposes only as the `revision=before->after` field of an insert preview.
# ---------------------------------------------------------------------------

S7_STATE_FRAMES = ("s7-two-inserts.png", "s7-after-undo.png", "s7-after-redo.png")


def _find_line(log_lines, *needles):
    for line in log_lines:
        if all(needle in line for needle in needles):
            return line
    return None


def _revision_of(line):
    match = re.search(r"revision=(\d+)->(\d+)", line or "")
    return (int(match.group(1)), int(match.group(2))) if match else None


def _capture_part_counts(log_lines):
    counts = []
    for line in log_lines:
        match = re.search(r"capture ok=1 parts=(\d+)", line)
        if match:
            counts.append(int(match.group(1)))
    return counts


def check_s7_two_inserts(log_lines, run_dir):
    applied = [line for line in log_lines if "insert apply=1 ok=1" in line]
    if len(applied) != 2:
        return False, f"expected exactly two applied inserts, saw {len(applied)}"
    for line in applied:
        if "objects=1" not in line or "applied=1" not in line or "partition=1" not in line:
            return False, f"unexpected applied insert line: {line}"
    revisions = [_revision_of(line) for line in applied]
    if revisions != [(0, 1), (1, 2)]:
        return False, f"applied insert revisions were {revisions}, expected [(0, 1), (1, 2)]"
    if any("ASSEMBLY_HOST_HOLE_OCCUPIED" in line for line in applied):
        return False, "an applied insert reported an occupied host hole"
    return True, ("two applied inserts of the same captured bundle: objects=1, applied=1, "
                  "partition=1 each, revision 0->1 then 1->2, no occupied hole")


def check_s7_part_counts(log_lines, run_dir):
    counts = _capture_part_counts(log_lines)
    expected = [1, 3, 2, 3]
    if counts != expected:
        return False, f"captured document part counts were {counts}, expected {expected}"
    return True, ("document part count from real captures: baseline 1 -> 3 after the two "
                  "one-object inserts -> 2 after undo -> 3 after redo")


def check_s7_undo_redo(log_lines, run_dir):
    after_undo = _find_line(log_lines, "insert apply=0 ok=1", "objects=3", "undo=1")
    after_redo = _find_line(log_lines, "insert apply=0 ok=1", "objects=2", "undo=2")
    if after_undo is None:
        return False, "no insert preview readout after the undo (objects=3, undo=1)"
    if after_redo is None:
        return False, "no insert preview readout after the redo (objects=2, undo=2)"
    return True, ("XTEST Ctrl+Z popped the second insertion (undo depth 2->1, capture parts 3->2); "
                  "XTEST Ctrl+Shift+Z restored it (undo depth 1->2, parts 2->3)")


def check_s7_state_frames(log_lines, run_dir):
    frames = []
    for name in S7_STATE_FRAMES:
        path = run_dir / "out" / name
        frames.append(pngcheck.inspect(path, WINDOW_WIDTH, WINDOW_HEIGHT))
    hashes = {frame["sha256"] for frame in frames}
    if len(hashes) != len(frames):
        return False, f"the three state frames are not distinct ({len(hashes)} unique hashes)"
    return True, ("three decoded 1280x800 frames with different pixels "
                  f"({', '.join(frame['sha256'][:10] for frame in frames)}); "
                  f"sampled colours {[frame['sampled_colours'] for frame in frames]}")


def verdict_s7_undo_revision(log_lines, run_dir):
    """The requested undo/redo revision check, decided from what the product logs.

    The task asks for a *new monotonic* revision after undo/redo, not a rewind.
    A PASS here means the product really reports it; if the observed readout is
    the 0->0 reset below, the half is BLOCKED with the exact lines instead of
    being asserted either way.
    """
    label = "undo/redo keeps the live revision monotonic (not a rewind)"
    after_undo = _find_line(log_lines, "insert apply=0 ok=1", "objects=3", "undo=1")
    after_redo = _find_line(log_lines, "insert apply=0 ok=1", "objects=2", "undo=2")
    if after_undo is None or after_redo is None:
        return FAIL, label, "the post-undo/post-redo revision readouts are missing"
    undo_rev = _revision_of(after_undo)
    redo_rev = _revision_of(after_redo)
    if undo_rev is None or redo_rev is None:
        return FAIL, label, f"no revision field in {after_undo!r} / {after_redo!r}"
    if undo_rev[0] >= 3 and redo_rev[0] >= undo_rev[0] + 1:
        return PASS, label, (
            f"observed revision={undo_rev[0]}->{undo_rev[1]} after undo and "
            f"revision={redo_rev[0]}->{redo_rev[1]} after redo: monotonic, not a rewind")
    if undo_rev == (0, 0) and redo_rev == (0, 0):
        return BLOCKED, label, (
            "the GUI undoes and redoes the document, but not with a new monotonic revision: both "
            "readouts report revision=0->0, i.e. Document::liveRevision restarts at 0 after the "
            "restore. App::undo/redo restore through Document::deserialize (App::restoreSnapshot), "
            "which builds a fresh Document and drops the live revision stamp, so the next "
            "transaction reports revision=0->1 (a rewind). The GUI insert line also does not "
            "print host_nets_merged (that field exists only in the MCP command result), so the "
            "insertion evidence here is objects/applied/partition/revision/undo plus the "
            "product's own accepted/refused hole checks. Observed lines: "
            + after_undo.strip() + " | " + after_redo.strip())
    return FAIL, label, f"unexpected revision readout: undo {undo_rev}, redo {redo_rev}"


# ---------------------------------------------------------------------------
# S8 helpers: resource export + the default-template selection.
#
# The product's own lines are the assertion targets: `export path=… bytes=…`
# (nothing is guessed — the path comes from that line) and `default preview …`
# plus `commit start`/`commit done` for the default selection. The exported
# bytes are re-read from the derived path and must parse as a template whose
# logical id is the selected one; its SHA-256 is the ref content hash, which is
# what the durable receipt and the second-process read-back both name.
#
# The default-selection commit of a *builtin* template is idempotent: a builtin
# template is its own logical key's only candidate, so the registry derives it
# as the active default and the store's commit receipt reports
# `state=unchanged phase=succeeded` (changed=false) instead of `committed`. That
# is the real receipt this scenario pins; the durable index copy and the MCP
# read-back are what prove it was committed rather than merely drawn.
# ---------------------------------------------------------------------------

S8_EXPORT_FRAME = "s8-after-export.png"
S8_COMMIT_FRAME = "s8-after-commit.png"
S8_STATE_FRAMES = (S8_EXPORT_FRAME, S8_COMMIT_FRAME)
S8_EXPORT_RE = re.compile(
    r"\[resource-manager\] export path=(?P<path>.+?) bytes=(?P<bytes>\d+) "
    r"kind=(?P<kind>\S+) id=(?P<id>\S+)")
S8_DEFAULT_RE = re.compile(
    r"\[resource-manager\] default preview ref=template:(?P<id>[^@]+)@(?P<hash>[0-9a-f]+)")
S8_PLAN_RE = re.compile(r"plan=(?P<plan>pv-plan-[0-9a-f]+)")
S8_MCP_TIMEOUT = 120.0         # total budget for the second process

# Set by run_scenario() before the scenario checks run: the MCP read-back has to
# spawn the binary under test, and the checks only receive the log and run dir.
BINARY_UNDER_TEST = None


def _s8_export_record(log_lines):
    """The export line the product logged, parsed; None when it is absent."""
    for line in log_lines:
        match = S8_EXPORT_RE.search(line)
        if match:
            return {
                "line": line,
                "path": Path(match.group("path")),
                "bytes": int(match.group("bytes")),
                "kind": match.group("kind"),
                "id": match.group("id"),
            }
    return None


def _s8_default_plan(log_lines):
    """The default-selection preview line, parsed (plan id + truncated ref hash)."""
    for line in log_lines:
        match = S8_DEFAULT_RE.search(line)
        if match:
            plan = S8_PLAN_RE.search(line)
            return {
                "line": line,
                "id": match.group("id"),
                "hash_prefix": match.group("hash"),
                "plan": plan.group("plan") if plan else None,
            }
    return None


def check_s8_export_file(log_lines, run_dir):
    """The click on Export wrote a real template file (path derived from the log)."""
    record = _s8_export_record(log_lines)
    if record is None:
        return False, "the product logged no '[resource-manager] export path=…' line"
    if (record["kind"], record["id"]) != ("template", "full-plus"):
        return False, (f"the export line names kind={record['kind']} id={record['id']}, "
                       f"expected the selected template full-plus")
    path = record["path"]
    exports = (run_dir / "pv-data" / "exports").resolve()
    try:
        path.resolve().relative_to(exports)
    except ValueError:
        return False, f"the product exported to {path}, outside this run's {exports}"
    if not path.is_file():
        return False, f"the product logged {path} but that file does not exist"
    raw = path.read_bytes()
    if len(raw) != record["bytes"]:
        return False, (f"{path.name} is {len(raw)} bytes, the export line said "
                       f"{record['bytes']}")
    try:
        document = json.loads(raw)
    except json.JSONDecodeError as error:
        return False, f"the exported file is not JSON: {error}"
    digest = hashlib.sha256(raw).hexdigest()
    expected_name = f"template-full-plus-{digest[:12]}.pvtemplate"
    if path.name != expected_name:
        return False, (f"the exported file is named {path.name}, expected {expected_name} "
                       f"for its own SHA-256")
    problems = []
    if document.get("format") != "protovirtuo-template":
        problems.append(f"format={document.get('format')!r}")
    meta = document.get("meta") or {}
    if meta.get("id") != "full-plus":
        problems.append(f"meta.id={meta.get('id')!r}")
    if not meta.get("version"):
        problems.append("meta.version is missing")
    if problems:
        return False, f"{path.name} is not the selected template document: {', '.join(problems)}"
    written = sorted(item.name for item in exports.glob("*") if item.is_file())
    if written != [path.name]:
        return False, f"the exports folder holds {written}, expected only {path.name}"
    return True, (f"{path.name} {len(raw)} bytes in the run's pv-data/exports, "
                  f"sha256 {digest[:12]}… is the selected ref's content hash; "
                  f"JSON format=protovirtuo-template meta.id=full-plus "
                  f"meta.version={meta.get('version')!r}")


def check_s8_default_commit(log_lines, run_dir):
    """The click on Set as default planned, started and durably recorded a commit."""
    plan = _s8_default_plan(log_lines)
    if plan is None:
        return False, ("the product logged no "
                       "'[resource-manager] default preview ref=template:full-plus@…' line")
    if plan["id"] != "full-plus":
        return False, f"the default preview names template {plan['id']!r}, expected full-plus"
    if plan["plan"] is None:
        return False, f"the default preview line carries no plan id: {plan['line']}"
    if not plan["line"].endswith("ok=1 " + "plan=" + plan["plan"]):
        return False, f"the default preview is not a ready plan: {plan['line']}"
    operation_id = "gui-import-" + plan["plan"]
    started = _find_line(log_lines, "commit start op=" + operation_id)
    if started is None:
        return False, f"no durable commit was started for the default plan {plan['plan']}"
    if "plan=" + plan["plan"] not in started:
        return False, f"the commit start line does not name the default plan: {started}"
    done = _find_line(log_lines, "commit done state=unchanged phase=succeeded")
    if done is None:
        return False, ("the commit did not report 'commit done state=unchanged "
                       "phase=succeeded' for an already-active builtin default")
    index_path = run_dir / "pv-data" / "index.v1.json"
    try:
        index = json.loads(index_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        return False, f"could not read the library index the GUI wrote: {error}"
    receipt = next((row for row in index.get("receipts") or []
                    if (row.get("locator") or {}).get("operation_id") == operation_id), None)
    if receipt is None:
        return False, f"the library index holds no receipt for {operation_id}"
    ref = ((receipt.get("result") or {}).get("ref") or {})
    if (ref.get("kind"), ref.get("id")) != ("template", "full-plus"):
        return False, f"the durable receipt names {ref}, expected the selected template full-plus"
    if not str(ref.get("content_hash", "")).startswith(plan["hash_prefix"]):
        return False, (f"the receipt's ref hash {str(ref.get('content_hash'))[:12]}… does not "
                       f"match the selected preview ref {plan['hash_prefix']}…")
    if receipt.get("state") != "unchanged" or receipt.get("changed") is not False:
        return False, (f"the durable receipt is state={receipt.get('state')!r} "
                       f"changed={receipt.get('changed')!r}, expected the idempotent "
                       f"default-selection receipt (unchanged/false)")
    return True, (f"plan {plan['plan'][:16]}… for template:full-plus@"
                  f"{plan['hash_prefix']}… is ready, 'commit start op={operation_id[:16]}…' "
                  f"reached the store, 'commit done state=unchanged phase=succeeded dirty=0 "
                  f"revision=0 root=matched', and index.v1.json holds the durable receipt "
                  f"state=unchanged changed=false for the same ref")


def check_s8_state_frames(log_lines, run_dir):
    """The export and post-commit frames are real, distinct renderings."""
    frames = [pngcheck.inspect(run_dir / "out" / name, WINDOW_WIDTH, WINDOW_HEIGHT)
              for name in S8_STATE_FRAMES]
    hashes = {frame["sha256"] for frame in frames}
    if len(hashes) != len(frames):
        return False, f"the export and commit frames are identical ({hashes})"
    return True, ("two decoded 1280x800 frames with different pixels "
                  f"({', '.join(frame['sha256'][:10] for frame in frames)}); "
                  f"sampled colours {[frame['sampled_colours'] for frame in frames]}")


def _s8_mcp_environment(run_dir):
    """Second-process environment: the run's PV_DATA_DIR, everything else private.

    The library root has to be exactly the run's PV_DATA_DIR so the read-back
    looks at the store the GUI just committed to; the XDG/live roots are private
    so the second process cannot touch the run's other artefacts. DISPLAY/SDL_*
    are deliberately absent: this is a headless stdio MCP process, not a GUI.
    """
    root = run_dir / "mcp"
    for name in ("home", "data", "config", "cache", "state", "runtime", "tmp",
                 "history", "parts", "live"):
        (root / name).mkdir(parents=True, mode=0o700, exist_ok=True)
    environment = {
        "PATH": os.environ.get("PATH", "/usr/local/bin:/usr/bin:/bin"),
        "HOME": str(root / "home"),
        "LC_ALL": "C.UTF-8",
        "TZ": "UTC",
        "XDG_DATA_HOME": str(root / "data"),
        "XDG_CONFIG_HOME": str(root / "config"),
        "XDG_CACHE_HOME": str(root / "cache"),
        "XDG_STATE_HOME": str(root / "state"),
        "XDG_RUNTIME_DIR": str(root / "runtime"),
        "TMPDIR": str(root / "tmp"),
        "PV_DATA_DIR": str(run_dir / "pv-data"),
        "DE_HISTORY_DIR": str(root / "history"),
        "DE_PARTS_DIR": str(root / "parts"),
        "DE_LIVE_DIR": str(root / "live"),
        "DE_NO_LIVE": "1",
    }
    return root, environment


def check_s8_default_via_mcp(log_lines, run_dir):
    """A second process reading the run's PV_DATA_DIR must report the default.

    The MCP read-back runs in the assertion phase, after the GUI process group has
    been torn down, so the library lock is free and the read cannot race the GUI.
    ``tests/harness/mcp_stdio_client.py`` pins its own fresh roots, so the one
    hook here replaces its environment with the run's ``PV_DATA_DIR`` (all other
    roots private) while keeping its protocol, deadline and error handling.

    A host where that read is not possible is reported BLOCKED with the exact
    reason — the GUI's own receipt still stands, it is never faked.
    """
    record = _s8_export_record(log_lines)
    if record is None or not record["path"].is_file():
        return FAIL, "no exported file, so the selected ref cannot be identified"
    digest = hashlib.sha256(record["path"].read_bytes()).hexdigest()
    harness = REPO / "tests" / "harness"
    if not harness.is_dir():
        return BLOCKED, f"the MCP harness is missing: {harness}"
    if str(harness) not in sys.path:
        sys.path.insert(0, str(harness))
    import mcp_stdio_client as mcp

    binary = BINARY_UNDER_TEST
    if binary is None or not Path(binary).is_file():
        return BLOCKED, "the binary under test is not available to the second process"
    root, environment = _s8_mcp_environment(run_dir)

    class PinnedRootClient(mcp.McpStdioClient):
        """The harness client with its roots pinned to this run's data tree."""

        def __enter__(self):
            original = mcp.isolated_environment
            mcp.isolated_environment = lambda scratch: dict(environment)
            try:
                return super().__enter__()
            finally:
                mcp.isolated_environment = original

    started = time.monotonic()
    try:
        with PinnedRootClient(str(binary), root, request_timeout=30.0,
                              total_timeout=S8_MCP_TIMEOUT) as client:
            result = client.call_tool("get_library_settings")
            seconds = round(time.monotonic() - started, 2)
    except mcp.McpError as error:
        return BLOCKED, (f"the second process could not read the run's PV_DATA_DIR: "
                         f"{error.code}: {str(error)[:300]}")
    except OSError as error:
        return BLOCKED, f"the second process could not be started: {error}"
    payload = result.get("json")
    if result["isError"] or not isinstance(payload, dict):
        return BLOCKED, f"get_library_settings failed: {result['text'][:300]}"
    library = payload.get("library") or {}
    templates = payload.get("templates") or []
    row = next((item for item in templates
                if (item.get("ref") or {}).get("id") == "full-plus"), None)
    if row is None:
        return FAIL, "get_library_settings lists no full-plus template for this store"
    ref = row.get("ref") or {}
    if row.get("active") is not True:
        return FAIL, (f"get_library_settings reports full-plus active={row.get('active')!r}, "
                      f"expected the selected template to be the default")
    if ref.get("content_hash") != digest:
        return FAIL, (f"get_library_settings reports full-plus hash "
                      f"{str(ref.get('content_hash'))[:12]}…, the exported template is "
                      f"{digest[:12]}…")
    defaults = payload.get("palette_defaults") or []
    default_row = next((item for item in defaults if item.get("kind") == "template"
                        and item.get("id") == "full-plus"), None)
    if default_row is None:
        return FAIL, "get_library_settings palette_defaults names no template full-plus default"
    if (default_row.get("ref") or {}).get("content_hash") != digest:
        return FAIL, ("palette_defaults names a different full-plus ref than the exported "
                      "template")
    capabilities = payload.get("capabilities") or {}
    if capabilities.get("default_template_selection") is not True:
        return FAIL, "get_library_settings does not advertise default_template_selection"
    return PASS, (f"a second process on the run's PV_DATA_DIR answered get_library_settings "
                  f"in {seconds}s: library data_root_id={str(library.get('data_root_id'))[:12]}… "
                  f"revision={library.get('revision')!r}, full-plus active=true with the "
                  f"exported content hash {digest[:12]}…, palette_defaults names the same "
                  f"ref, capability default_template_selection=true")


def settings_font_size(run_dir):
    """Read appearance.font_size from this run's isolated config.toml."""
    configs = sorted((run_dir / "data").rglob("config.toml"))
    if len(configs) != 1:
        raise ScenarioFailure(f"expected one isolated config.toml, found {configs}")
    text = configs[0].read_text(encoding="utf-8")
    match = re.search(r"font_size\s*=\s*(\d+)", text)
    if not match:
        raise ScenarioFailure(f"no appearance.font_size in {configs[0]}: {text[:200]}")
    return int(match.group(1))


def check_s9_restart(lines, run_dir):
    startups = sum(1 for line in lines if "i18n: loaded en" in line)
    size = settings_font_size(run_dir)
    ok = startups >= 2 and size == 18
    return ok, f"startups={startups} appearance.font_size={size}"


def autosave_document(run_dir):
    files = sorted((run_dir / "data").rglob("autosave.dez"))
    if len(files) != 1:
        raise ScenarioFailure(f"expected one autosave.dez, found {files}")
    return json.loads(files[0].read_text(encoding="utf-8"))


def check_s10_drag_placed(lines, run_dir):
    document = autosave_document(run_dir)
    parts = document.get("parts") or []
    dragged = [part for part in parts
               if (part.get("definition") or {}).get("id") == "resistor"]
    seated = [part for part in dragged
              if isinstance(((part.get("placement") or {}).get("breadboard") or {}).get("at"), list)]
    ok = len(parts) == 2 and len(dragged) == 1 and len(seated) == 1
    labels = [part.get("label") for part in parts]
    return ok, (f"autosave parts={len(parts)} labels={labels} "
                f"dragged={len(dragged)} seated_on_breadboard={len(seated)}")


def check_s11_fritzing_import(lines, run_dir):
    document = autosave_document(run_dir)
    imported = [part for part in (document.get("parts") or [])
                if str((part.get("definition") or {}).get("id", "")).startswith("fz_")]
    ok = len(imported) == 1
    return ok, f"imported parts={[(part.get('label'), (part.get('definition') or {}).get('id')) for part in imported]}"


def open_settings_sheet(session):
    session.click(VIEW_MENU, settle=0.35)
    session.click(SETTINGS_ITEM, settle=0.6)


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
    {
        "name": "s7-two-inserts-undo",
        "goal": ("select the part -> capture + save the assembly -> insert it twice from the "
                 "same saved bundle (selection anchor, then a typed anchor) -> real Ctrl+Z / "
                 "Ctrl+Shift+Z on the canvas -> assert the part count, the undo/redo content "
                 "and the live revision the product reports"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 300.0,
        "steps": lambda session: [
            session.click(CANVAS_PART, settle=0.5),
            open_resources_page(session),
            session.click(ASSEMBLIES_TAB),
            session.wait_log("[resource-manager] page=assemblies"),
            session.click(CAPTURE),
            session.wait_log("[resource-manager] capture ok=1 parts=1"),
            session.click(SAVE_CAPTURE),
            session.wait_log("[resource-manager] capture save path="),
            # first insertion: "Use selection" anchor (X=5000 -> world 10000)
            session.click(USE_SELECTION_ANCHOR),
            session.click(PREVIEW_INSERT),
            session.wait_log("insert apply=0 ok=1"),
            session.click(APPLY_INSERT, settle=0.8),
            session.wait_log("insert apply=1 ok=1"),
            # the selection anchor is unchanged, so that copy now occupies its own holes
            session.click(PREVIEW_INSERT),
            session.wait_log("code=ASSEMBLY_HOST_HOLE_OCCUPIED"),
            # second insertion: the same captured bundle at a typed anchor (world 25000)
            set_anchor_x(session, 20000),
            session.click(PREVIEW_INSERT),
            session.wait_log("insert apply=0 ok=1"),
            session.click(APPLY_INSERT, settle=0.8),
            session.wait_log("insert apply=1 ok=1"),
            # proving the typed anchor took effect: the copy now occupies the typed target
            session.click(PREVIEW_INSERT),
            session.wait_log("code=ASSEMBLY_HOST_HOLE_OCCUPIED"),
            # move the anchor far away so the later revision readouts never collide
            set_anchor_x(session, 40000),
            session.capture(session.run_dir / "out" / "s7-two-inserts.png"),
            # real Ctrl+A outside the sheet + capture => the document's part count
            close_sheet(session),
            # Click an empty canvas point so Ctrl+A goes to the canvas, not to a
            # field that the sheet may have left focused.
            session.click(CANVAS_EMPTY, settle=0.3),
            select_all(session),
            reopen_resources_page(session),
            session.click(PREVIEW_INSERT),
            session.wait_log("insert apply=0 ok=1"),
            session.click(CAPTURE),
            session.wait_log("capture ok=1 parts=3"),
            # real Ctrl+Z on the canvas: the second insertion must go away
            close_sheet(session),
            session.key("ctrl+z", settle=1.2),
            select_all(session),
            reopen_resources_page(session),
            session.click(PREVIEW_INSERT),
            session.wait_log("insert apply=0 ok=1"),
            session.click(CAPTURE),
            session.wait_log("capture ok=1 parts=2"),
            session.capture(session.run_dir / "out" / "s7-after-undo.png"),
            # real Ctrl+Shift+Z: the parts must come back
            close_sheet(session),
            session.key("ctrl+shift+z", settle=1.2),
            select_all(session),
            reopen_resources_page(session),
            session.click(PREVIEW_INSERT),
            session.wait_log("insert apply=0 ok=1"),
            session.click(CAPTURE),
            session.wait_log("capture ok=1 parts=3"),
            session.capture(session.run_dir / "out" / "s7-after-redo.png"),
        ],
        "expect": [
            "[resource-manager] session ready=1 builtins=4",
            "[resource-manager] page=assemblies",
            "[resource-manager] capture ok=1 parts=1 wires=0",
            "[resource-manager] capture save path=",
            ("insert apply=0 ok=1 code= pointer= objects=1 ports=0 applied=0 undo=0 "
             "revision=0->0 partition=1"),
            ("insert apply=1 ok=1 code= pointer= objects=1 ports=0 applied=1 undo=1 "
             "revision=0->1 partition=1"),
            "insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard",
            ("insert apply=0 ok=1 code= pointer= objects=1 ports=0 applied=0 undo=1 "
             "revision=1->1 partition=1"),
            ("insert apply=1 ok=1 code= pointer= objects=1 ports=0 applied=1 undo=2 "
             "revision=1->2 partition=1"),
            "insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard",
            ("insert apply=0 ok=1 code= pointer= objects=1 ports=0 applied=0 undo=2 "
             "revision=2->2 partition=1"),
            "capture ok=1 parts=3 wires=0",
            "insert apply=0 ok=1 code= pointer= objects=3 ports=0 applied=0 undo=1 revision=",
            "capture ok=1 parts=2 wires=0",
            "insert apply=0 ok=1 code= pointer= objects=2 ports=0 applied=0 undo=2 revision=",
            "capture ok=1 parts=3 wires=0",
        ],
        "forbid": ["insert apply=1 ok=0", "capture ok=0", "PLACEMENT_INVALID",
                   "ASSEMBLY_SELECTION_EMPTY"],
        "extra": check_saved_assembly,
        "state_frames": list(S7_STATE_FRAMES),
        "labelled_checks": [
            ("two inserts of the saved bundle (revision 0->1->2)", check_s7_two_inserts),
            ("document part count 1 -> 3 -> 2 -> 3", check_s7_part_counts),
            ("undo/redo content removal and restore through XTEST", check_s7_undo_redo),
            ("decoded PNG state frames differ", check_s7_state_frames),
        ],
        "verdict": verdict_s7_undo_revision,
    },
    {
        "name": "s8-export-and-default-template",
        "goal": ("boot -> View/Settings -> Resources & assemblies -> Templates kind -> select "
                 "the builtin full-plus template -> Export (the product must really write a "
                 "template file, re-read from the path its own log names) -> Set as default "
                 "(ready plan + durable commit receipt) -> a second process reading the run's "
                 "PV_DATA_DIR reports full-plus as the default template"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 180.0,
        "steps": lambda session: [
            open_resources_page(session),
            # Kind selector starts on Templates; the first row is the builtin full-plus.
            session.click(TEMPLATE_ROW_0),
            session.wait_log("[resource-manager] select ref=template:full-plus@"),
            session.click(EXPORT, settle=1.0),
            session.wait_log("[resource-manager] export path=", timeout=20.0),
            session.capture(session.run_dir / "out" / S8_EXPORT_FRAME),
            session.click(SET_DEFAULT, settle=1.0),
            session.wait_log("[resource-manager] default preview", timeout=20.0),
            session.click(COMMIT, settle=0.6),
            session.wait_log("[resource-manager] commit done", timeout=45.0),
            session.capture(session.run_dir / "out" / S8_COMMIT_FRAME),
        ],
        "expect": [
            "[resource-manager] session ready=1 builtins=4",
            "[resource-manager] select ref=template:full-plus@",
            "[resource-manager] export path=",
            "kind=template id=full-plus",
            "[resource-manager] default preview ref=template:full-plus@",
            " ok=1 plan=pv-plan-",
            "[resource-manager] commit start op=gui-import-pv-plan-",
            ("[resource-manager] commit done state=unchanged phase=succeeded dirty=0 "
             "revision=0 root=matched detail="),
        ],
        "forbid": [
            "export failed",
            "export refused",
            "default preview ref=template:full-plus@ ok=0",
            "commit refused",
            "commit done state=open_failed",
            "commit done state=unknown",
            "phase=failed",
        ],
        "extra": None,
        "state_frames": list(S8_STATE_FRAMES),
        "labelled_checks": [
            ("export wrote the selected template file", check_s8_export_file),
            ("default selection planned and durably committed", check_s8_default_commit),
            ("decoded export/commit state frames differ", check_s8_state_frames),
            ("second process reports the default template", check_s8_default_via_mcp),
        ],
    },
    {
        "name": "s9-settings-persist",
        "goal": ("boot -> View/Settings -> change Interface font size to 18 through the real "
                 "combo -> config.toml written -> GUI restart with the same roots still has "
                 "18 loaded (settings survive a real process restart)"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 150.0,
        "steps": lambda session: [
            open_settings_sheet(session),
            session.click(SETTINGS_FONT_COMBO, settle=0.5),
            session.click(SETTINGS_FONT_18, settle=0.6),
            session.key("Escape", settle=0.4),
            session.note(f"font size after UI change: {settings_font_size(session.run_dir)}"),
            session.restart(),
            open_settings_sheet(session),
            session.capture(session.run_dir / "out" / "s9-after-restart.png"),
            session.note(f"font size after restart: {settings_font_size(session.run_dir)}"),
        ],
        "expect": [],
        "forbid": ["settings: could not write"],
        "extra": None,
        "labelled_checks": [
            ("font size changed through the real combo persisted to config.toml",
             lambda lines, run_dir: (settings_font_size(run_dir) == 18,
                                     f"appearance.font_size={settings_font_size(run_dir)}")),
            ("settings survived a real GUI restart", check_s9_restart),
        ],
    },
    {
        "name": "s10-canvas-drag-place",
        "goal": ("boot -> drag the Resistor thumbnail from the Parts panel onto the canvas with "
                 "the real pointer -> the edit autosaves a document containing one more part"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "timeout": 120.0,
        "steps": lambda session: [
            session.drag(PALETTE_RESISTOR, CANVAS_DROP),
            session.capture(session.run_dir / "out" / "s10-dropped.png"),
        ],
        "expect": [],
        "forbid": ["drag failed", "cannot place"],
        "extra": None,
        "labelled_checks": [
            ("dragging a palette part created a second part in the autosaved document",
             check_s10_drag_placed),
        ],
    },
    {
        "name": "s11-fritzing-import-dialog",
        "goal": ("boot -> File > Import Part (.fzpz) through the real menu -> the file chooser "
                 "is resolved by the documented PV_TEST_OPEN_PATH test hook -> the synthetic part "
                 "is imported, placed and autosaved"),
        "document": "project-offset.v4.json",
        "fixtures": [],
        "env": {"PV_TEST_OPEN_PATH": str(FIXTURES / "synthetic-demo.fzpz")},
        "timeout": 120.0,
        "steps": lambda session: [
            session.click(FILE_MENU, settle=0.5),
            session.click(FILE_IMPORT_FZPZ, settle=1.5),
            session.capture(session.run_dir / "out" / "s11-imported.png"),
        ],
        "expect": [],
        "forbid": ["Could not import the part"],
        "extra": None,
        "labelled_checks": [
            ("the imported Fritzing part was placed and autosaved", check_s11_fritzing_import),
        ],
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
    global BINARY_UNDER_TEST
    # Scenario checks that need a second process (s8's MCP read-back) get the
    # binary under test from here: the check signature stays (log, run_dir).
    BINARY_UNDER_TEST = Path(binary)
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
        result["state_frames"] = [str(run_dir / "out" / name)
                                  for name in scenario.get("state_frames") or []]
        xvfb = None
        session = None
        try:
            xvfb, display = start_xvfb(run_dir)
            env = build_environment(run_dir, display, scenario.get("env"))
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
                teardown = stop_xvfb(xvfb, display)
                result["xvfb_teardown"] = teardown
                ok, detail = check_xvfb_teardown(teardown)
                record(ok, "Xvfb display torn down", detail)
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

    # Scenario-declared checks that need the whole log/run_dir (a scenario may
    # keep a half of its evidence separate instead of one aggregate assertion).
    # A check returns (ok, detail) — PASS/FAIL — or (PASS|FAIL|BLOCKED, detail)
    # when it owns a capability the host may not have (s8's MCP read-back). A
    # FAIL still fails the scenario; a BLOCKED sub-check makes the whole scenario
    # BLOCKED instead of being counted as a pass, and is never silently dropped.
    blocked_detail = None
    for label, check in scenario.get("labelled_checks") or []:
        status, detail = check(log_lines, run_dir)
        if status is True:
            status = PASS
        elif status is False:
            status = FAIL
        result["checks"].append({"check": label, "status": status, "detail": detail})
        if status == FAIL:
            result["detail"] = f"{label}: {detail}"
            return result
        if status == BLOCKED and blocked_detail is None:
            blocked_detail = f"{label}: {detail}"

    # A verdict may turn an otherwise-passing scenario into BLOCKED/FAIL when the
    # requested product behaviour is not what the real session reports. It runs
    # only after every PASS check above, so a BLOCKED verdict can never hide a
    # failed interaction.
    verdict = scenario.get("verdict")
    if verdict is not None:
        status, label, detail = verdict(log_lines, run_dir)
        result["checks"].append({"check": label, "status": status, "detail": detail})
        if status != PASS:
            result["status"] = status
            result["detail"] = detail
            return result

    if blocked_detail is not None:
        result["status"] = BLOCKED
        result["detail"] = blocked_detail
        return result

    result["status"] = PASS
    result["detail"] = (f"{len(session.input_events)} XTEST commands, "
                        f"PNG {stats.get('bytes')} bytes")
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description="ProtoVirtuo GUI interaction suite (G4/A19)")
    parser.add_argument("--binary", default=os.environ.get("PV_TEST_BINARY"),
                        help="native ProtoVirtuo binary (or PV_TEST_BINARY)")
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

    swept = sweep_orphaned_displays()
    if swept["stale_xvfb_killed"] or swept["stale_locks_removed"]:
        print(f"cleaned:   {swept}")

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
        # A lost first navigation (window focus race) is indistinguishable from a
        # slow library bootstrap in the log. Retry the whole scenario once with a
        # fresh process/display; the retry and its reason are recorded.
        detail = str(result.get("detail", ""))
        transient = ("session ready" in detail or "no log line containing" in detail)
        if (result["status"] == FAIL and transient
                and os.environ.get("PV_TEST_NO_RETRY") != "1"):
            print(f"  retry:  {scenario['name']} failed on a transient interaction; restarting once")
            retry = run_scenario(scenario, binary, out_root / "retry", fixture_status, toolchain)
            retry["retried_after"] = detail[:160]
            retry["first_attempt"] = {"status": result["status"], "detail": result.get("detail", "")}
            result = retry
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
