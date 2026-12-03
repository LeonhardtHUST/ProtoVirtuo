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

        Callers own signal handling (e.g. turn SIGTERM into a context unwind).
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
        try:
            with (self.artifacts / "stdout.log").open("xb") as stdout, (
                self.artifacts / "stderr.log"
            ).open("xb") as stderr:
                child = subprocess.Popen(command, cwd=self.work, env=self._env,
                                         stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                                         start_new_session=True)
                process = _OwnedGroup(child, self)
            self.report["pid"] = child.pid
            self._save()
            yield process
        except BaseException as exc:
            self.report["error"] = {"type": type(exc).__name__, "message": str(exc)}
            raise
        finally:
            try:
                if process is not None:
                    process._close(term_grace, kill_timeout)
            except BaseException as exc:
                self.report["cleanup_error"] = {"type": type(exc).__name__, "message": str(exc)}
                raise
            finally:
                self.report["duration_seconds"] = round(time.monotonic() - started, 6)
                self._save()


class _OwnedGroup:
    def __init__(self, child, run):
        self._child = child
        self._run = run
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
            result["status"] = "timeout"
            raise TimeoutError(f"no readback for {label} within {timeout}s")
        finally:
            self._run._save()

    def wait_exit(self, *, timeout):
        """Observe the leader's exit code without reaping it or stopping its group."""
        deadline = time.monotonic() + _seconds(timeout)
        while time.monotonic() < deadline:
            code = self._exit_code()
            if code is not None:
                return code
            time.sleep(max(0, min(0.05, deadline - time.monotonic())))
        raise TimeoutError(f"process did not exit within {timeout}s")

    def _close(self, term_grace, kill_timeout):
        report = self._run.report
        # If another reaper invalidated our ownership, fail before sending signals.
        report["exit_code_before_cleanup"] = self._exit_code()
        signals = report["cleanup_signals_sent"] = []

        def send(sig):
            try:
                os.killpg(self._child.pid, sig)
            except ProcessLookupError:
                return
            signals.append(sig.name)

        try:
            send(signal.SIGTERM)
            # We can't infer descendant exit from leader exit, so give the whole
            # group its grace period and still stop any remaining members.
            time.sleep(term_grace)
        finally:
            send(signal.SIGKILL)
            self._closed = True
            report["exit_code"] = self._child.wait(timeout=kill_timeout)
