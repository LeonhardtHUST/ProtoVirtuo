"""Linux process/evidence helpers for one trusted native headless test command.

Pass an argv that provisions its own X server (e.g. the existing runner's
xvfb-run invocation). This module does not allocate displays, define app
readiness, validate screenshots, or sandbox a child. Use synthetic inputs; argv
and child output are retained. HOME is preserved per the repository convention.
DE_NO_LIVE suppresses live discovery records; it is not a network sandbox.
"""

from contextlib import contextmanager
import json
import math
import os
from pathlib import Path
import platform
import signal
import subprocess
import tempfile
import threading
import time


_PATHS = {
    "XDG_DATA_HOME": "data",
    "XDG_CONFIG_HOME": "config",
    "XDG_CACHE_HOME": "cache",
    "XDG_STATE_HOME": "state",
    "XDG_RUNTIME_DIR": "runtime",
    "TMPDIR": "tmp",
    "DE_HISTORY_DIR": "history",
    "DE_PARTS_DIR": "parts",
    "DE_LIVE_DIR": "live",
    "PV_DATA_DIR": "pv-data",
}


def _seconds(value):
    if not math.isfinite(value) or value <= 0:
        raise ValueError("timeouts and polling intervals must be finite and positive")
    return value


@contextmanager
def _defer_sigint():
    """Record SIGINT in the parent without passing a blocked mask to the child."""
    if threading.current_thread() is not threading.main_thread():
        raise RuntimeError("NativeRun.launch must run on the main thread")
    previous = signal.getsignal(signal.SIGINT)
    if previous == signal.SIG_IGN:
        yield lambda: None
        return
    if not callable(previous):
        raise RuntimeError("NativeRun.launch requires a Python SIGINT handler or SIG_IGN")
    pending = []

    def record(signum, frame):
        pending[:] = [(signum, frame)]

    def checkpoint():
        if pending:
            previous(*pending.pop())

    signal.signal(signal.SIGINT, record)
    try:
        yield checkpoint
    finally:
        signal.signal(signal.SIGINT, previous)
    # Deliver a cleanup-time interrupt only after successful teardown. An
    # existing body or cleanup error takes precedence and is not masked.
    checkpoint()


def _proc_identity(path):
    # comm is parenthesized and can itself contain spaces and close parens.
    row = path.read_bytes()
    pid_and_comm, sep, fields = row.rpartition(b") ")
    fields = fields.split()
    if not sep or len(fields) < 18:
        raise RuntimeError(f"cannot parse process identity in {path}")
    pid = int(pid_and_comm.split(b" ", 1)[0])
    # stat fields 1, 3, 5, 6, and 20, respectively.
    return pid, fields[0], int(fields[2]), int(fields[3]), int(fields[17])


def _require_proc_view():
    # A hidden PID can be indistinguishable from a vanished one in a scan.
    views = []
    for row in Path("/proc/self/mountinfo").read_bytes().splitlines():
        mount, _, fs = row.partition(b" - ")
        mountpoint = mount.split()[4]
        if mountpoint == b"/proc":
            views.append((mount.split()[3], fs.split()))
        elif mountpoint.startswith(b"/proc/") and mountpoint[6:].split(b"/", 1)[0].isdigit():
            raise RuntimeError("procfs PID entries are overmounted; group verification unavailable")
    if len(views) == 1:
        root, fs = views[0]
        if root == b"/" and fs[0] == b"proc" and all(
            not opt.startswith(b"hidepid=") or opt in (b"hidepid=0", b"hidepid=off")
            for opt in fs[2].split(b",")
        ):
            return
    raise RuntimeError("unrestricted procfs PID visibility required for group verification")


def _group_has_live_members(pgid, deadline):
    proc = Path("/proc")
    if (_proc_identity(proc / "self" / "stat")[0] != os.getpid() or
            _proc_identity(proc / str(pgid) / "stat")[2:4] != (pgid, pgid)):
        raise RuntimeError("procfs does not expose the owned session in our PID namespace")
    with os.scandir(proc) as entries:
        for entry in entries:
            if time.monotonic() >= deadline:
                raise TimeoutError("owned process-group verification deadline exceeded")
            if not entry.name.isascii() or not entry.name.isdecimal():
                continue
            try:
                _, state, group, session, threads = _proc_identity(Path(entry.path) / "stat")
            except (FileNotFoundError, ProcessLookupError):
                continue  # Process vanished while enumerating procfs.
            if (group, session) == (pgid, pgid) and (state not in (b"Z", b"X") or threads > 1):
                # A zombie thread-group leader can still have live worker threads.
                return True
    return False


class NativeRun:
    """Own a fresh work/data tree, one process group, and its retained evidence."""

    def __init__(self, output_root, *, revision):
        if platform.system() != "Linux":
            raise RuntimeError("NativeRun requires Linux process-group and waitid support")
        output_root = Path(output_root).resolve()
        output_root.mkdir(parents=True, exist_ok=True)
        self.root = Path(tempfile.mkdtemp(prefix="native-", dir=output_root))
        self.work = self.root / "work"
        self.artifacts = self.root / "artifacts"
        requested = {key: str(self.root / name) for key, name in _PATHS.items()}
        for path in (self.work, self.artifacts, *(Path(p) for p in requested.values())):
            path.mkdir(mode=0o700)
        # Allowlist instead of inheriting a display, app override, or session bus.
        self._env = {key: os.environ[key] for key in ("HOME", "PATH") if key in os.environ}
        self._env.update(requested, LC_ALL="C.UTF-8", SDL_VIDEO_DRIVER="x11",
                         SDL_RENDER_DRIVER="software", SDL_AUDIO_DRIVER="dummy", DE_NO_LIVE="1")
        self.report = {
            "revision": revision, "platform": platform.system(), "kernel": platform.release(),
            "cwd": str(self.work),
            "requested_environment": {k: v for k, v in self._env.items() if k not in ("HOME", "PATH")},
            "stdout": "stdout.log", "stderr": "stderr.log", "readiness": [],
        }
        self._save()

    def _save(self):
        pending = self.artifacts / "report.json.tmp"
        pending.write_text(json.dumps(self.report, indent=2) + "\n", encoding="utf-8")
        pending.replace(self.artifacts / "report.json")

    @contextmanager
    def launch(self, argv, *, term_grace=0.25, kill_timeout=2.0):
        """Launch once, then send TERM and KILL to this group before reaping its leader.

        Main thread only. SIGINT is delivered cooperatively at bounded waits or
        after teardown, never in the ownership or cleanup transitions. Keep any
        caller code in this context bounded. Other signals are caller-managed.
        Cleanup requires procfs visibility of the owned group in this PID namespace.
        Children that leave the group and hard termination of the harness are
        outside this lifecycle. Don't reap this child from another handler/thread.
        """
        _seconds(term_grace)
        _seconds(kill_timeout)
        if not argv or isinstance(argv, (str, bytes)):
            raise ValueError("expected nonempty argv, not a shell command")
        if "argv" in self.report:
            raise RuntimeError("allocate a fresh NativeRun for each launch")
        command = [os.fsdecode(arg) for arg in argv]
        self.report.update(argv=command, pid=None, exit_code=None)
        self._save()
        started = time.monotonic()
        process = None
        with _defer_sigint() as checkpoint:
            try:
                with (self.artifacts / "stdout.log").open("xb") as stdout, (
                    self.artifacts / "stderr.log"
                ).open("xb") as stderr:
                    child = subprocess.Popen(command, cwd=self.work, env=self._env,
                                             stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                                             start_new_session=True)
                    process = _OwnedGroup(child, self, checkpoint)
                    self.report["pid"] = child.pid
                checkpoint()
                self._save()
                yield process
            except BaseException as exc:
                self.report["error"] = {"type": type(exc).__name__, "message": str(exc)}
                raise
            finally:
                try:
                    if process is not None:
                        self.report.update(cleanup_status="unverified", cleanup_timeout_seconds=kill_timeout)
                        process._close(term_grace, kill_timeout)
                except BaseException as exc:
                    self.report["cleanup_error"] = {"type": type(exc).__name__, "message": str(exc)}
                    raise
                finally:
                    self.report["duration_seconds"] = round(time.monotonic() - started, 6)
                    self._save()


class _OwnedGroup:
    def __init__(self, child, run, checkpoint):
        self._child = child
        self._run = run
        self._checkpoint = checkpoint
        self._closed = False

    def _exit_code(self):
        if self._closed:
            raise RuntimeError("process context is closed")
        # poll()/wait() would reap the leader. Keep its PID reserved until we're
        # done signalling the entire group, even when the leader exits early.
        info = os.waitid(os.P_PID, self._child.pid, os.WEXITED | os.WNOHANG | os.WNOWAIT)
        if info is not None:
            return info.si_status if info.si_code == os.CLD_EXITED else -info.si_status
        return None

    def wait_ready(self, label, probe, *, timeout, interval=0.05):
        """Wait for a named readback, not process survival. Probe must be nonblocking.

        A probe returns True on positive evidence, False while pending, or raises
        for a terminal readback error. A zero child exit is not readiness.
        """
        deadline = time.monotonic() + _seconds(timeout)
        _seconds(interval)
        result = {"label": label, "timeout_seconds": timeout, "attempts": 0, "status": "probe_error"}
        self._run.report["readiness"].append(result)
        try:
            while time.monotonic() < deadline:
                self._checkpoint()
                exit_code = self._exit_code()
                if exit_code is not None:
                    result.update(status="exited", exit_code=exit_code)
                    raise RuntimeError(f"process exited ({exit_code}) before {label}")
                result["attempts"] += 1
                if probe():
                    exit_code = self._exit_code()
                    if exit_code is not None:
                        result.update(status="exited", exit_code=exit_code)
                        raise RuntimeError(f"process exited ({exit_code}) during {label}")
                    if time.monotonic() < deadline:
                        result["status"] = "observed"
                        return
                time.sleep(max(0, min(interval, deadline - time.monotonic())))
            self._checkpoint()
            result["status"] = "timeout"
            raise TimeoutError(f"no readback for {label} within {timeout}s")
        finally:
            self._run._save()

    def wait_exit(self, *, timeout):
        """Observe the leader's exit code without reaping it or stopping its group."""
        deadline = time.monotonic() + _seconds(timeout)
        while time.monotonic() < deadline:
            self._checkpoint()
            code = self._exit_code()
            if code is not None:
                return code
            time.sleep(max(0, min(0.05, deadline - time.monotonic())))
        self._checkpoint()
        raise TimeoutError(f"process did not exit within {timeout}s")

    def _close(self, term_grace, kill_timeout):
        report = self._run.report
        # If another reaper invalidated our ownership, fail before sending signals.
        report["exit_code_before_cleanup"] = self._exit_code()
        signals = report["cleanup_signals_sent"] = []

        pgid = self._child.pid

        def send(sig):
            self._exit_code()  # Still our unreaped leader; do not target individual PIDs.
            try:
                os.killpg(pgid, sig)
            except ProcessLookupError:
                return
            signals.append(sig.name)

        try:
            send(signal.SIGTERM)
            # We can't infer descendant exit from leader exit, so give the whole
            # group its grace period and still stop any remaining members.
            time.sleep(term_grace)
        finally:
            deadline = time.monotonic() + kill_timeout
            try:
                send(signal.SIGKILL)
                _require_proc_view()
                while time.monotonic() < deadline:
                    if not _group_has_live_members(pgid, deadline) and time.monotonic() < deadline:
                        break
                    time.sleep(max(0, min(0.01, deadline - time.monotonic())))
                else:
                    raise TimeoutError("owned process-group verification deadline exceeded")
            finally:
                # Keep the leader pinned through the last verification probe. No
                # more group signals are allowed after this wait, even on failure.
                self._closed = True
                try:
                    report["exit_code"] = self._child.wait(timeout=max(0, deadline - time.monotonic()))
                except subprocess.TimeoutExpired as exc:
                    raise TimeoutError("owned group leader could not be reaped by cleanup deadline") from exc
            report["cleanup_status"] = "verified_no_live_members"
