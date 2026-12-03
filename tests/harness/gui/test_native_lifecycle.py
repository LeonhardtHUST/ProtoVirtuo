"""Run with python3 -B -m unittest discover -s tests/harness/gui -v."""

import fcntl
import json
import os
from pathlib import Path
import platform
import signal
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from native_lifecycle import NativeRun


def python(source, *args):
    return [sys.executable, "-u", "-c", source, *args]


def has_marker(path, payload="ready"):
    try:
        return path.read_text(encoding="utf-8") == payload
    except FileNotFoundError:
        return False


@unittest.skipUnless(platform.system() == "Linux", "Linux process groups required")
class NativeLifecycleTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.run_root = Path(tmp.name)
        self.run = NativeRun(self.run_root, revision="synthetic")

    def report(self, run=None):
        return json.loads(((run or self.run).artifacts / "report.json").read_text())

    def test_distinct_dirs_clean_environment_and_log_evidence(self):
        poison = dict.fromkeys(("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS",
                               "PV_UNKNOWN_PATH", "DE_HISTORY_DIR", "PV_DATA_DIR", "XDG_DATA_HOME",
                               "SDL_VIDEODRIVER", "SDL_VIDEO_DRIVER"), "must-not-be-inherited")
        env_patch = patch.dict(os.environ, poison, clear=False)
        env_patch.start()
        self.addCleanup(env_patch.stop)
        runs = [NativeRun(self.run_root, revision="synthetic") for _ in range(2)]
        command = python("""
import json, os, sys
from pathlib import Path
Path('relative-output').write_text('work only')
Path(os.environ['PV_DATA_DIR'], 'saved').write_text('data only')
print(json.dumps({'cwd': os.getcwd(), 'group': os.getpgrp(),
                  'env': {k: os.environ[k] for k in sys.argv[1:] if k in os.environ}}))
print('synthetic stderr', file=sys.stderr)
""", *poison, 'HOME', 'SDL_RENDER_DRIVER', 'DE_NO_LIVE', 'XDG_CONFIG_HOME', 'XDG_CACHE_HOME',
        'XDG_RUNTIME_DIR', 'XDG_STATE_HOME', 'TMPDIR', 'DE_PARTS_DIR', 'DE_LIVE_DIR')
        seen = set()
        for run in runs:
            with run.launch(command, term_grace=0.01) as child:
                self.assertEqual(child.wait_exit(timeout=3), 0)
            report = self.report(run)
            output = json.loads((run.artifacts / report["stdout"]).read_text())
            self.assertEqual(report["revision"], "synthetic")
            self.assertEqual(report["argv"], command)
            self.assertEqual(report["exit_code"], 0)
            self.assertEqual(output["cwd"], str(run.work))
            self.assertEqual(output["group"], report["pid"])
            self.assertNotEqual(output["group"], os.getpgrp())
            self.assertEqual((run.work / "relative-output").read_text(), "work only")
            self.assertEqual((run.artifacts / report["stderr"]).read_text(), "synthetic stderr\n")
            env = output["env"]
            self.assertEqual(env.get("HOME"), os.environ.get("HOME"))
            for key in poison:
                self.assertNotEqual(env.get(key), poison[key])
            for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS",
                        "PV_UNKNOWN_PATH", "SDL_VIDEODRIVER"):
                self.assertNotIn(key, env)
            self.assertEqual(env["SDL_VIDEO_DRIVER"], "x11")
            self.assertEqual(env["SDL_RENDER_DRIVER"], "software")
            self.assertEqual(env["DE_NO_LIVE"], "1")
            for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                        "XDG_STATE_HOME", "TMPDIR", "PV_DATA_DIR", "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR"):
                directory = Path(env[key])
                self.assertEqual(directory.parent, run.root)
                self.assertEqual(directory.stat().st_mode & 0o777, 0o700)
                self.assertNotIn(directory, seen)
                seen.add(directory)
            self.assertEqual((Path(env["PV_DATA_DIR"]) / "saved").read_text(), "data only")

    def test_named_fake_readiness_then_orderly_exit(self):
        started = self.run.work / "started"
        marker = self.run.work / "ready"
        release = self.run.work / "release"
        command = python("""
from pathlib import Path
import time
Path('started').write_text('ready')
while not Path('request').exists():
    time.sleep(.01)
Path('ready').write_text('fixture loaded')
while not Path('release').exists():
    time.sleep(.01)
""")
        with self.run.launch(command, term_grace=0.01) as child:
            child.wait_ready("fixture child started", lambda: has_marker(started), timeout=3)
            self.assertFalse(marker.exists())

            def fixture_loaded():
                (self.run.work / "request").touch()
                return has_marker(marker, "fixture loaded")

            child.wait_ready("fixture loaded", fixture_loaded, timeout=3)
            release.touch()
            self.assertEqual(child.wait_exit(timeout=3), 0)
        report = self.report()
        self.assertEqual([r["status"] for r in report["readiness"]], ["observed", "observed"])
        self.assertEqual(report["exit_code_before_cleanup"], 0)

    def test_live_process_without_readback_times_out_and_is_reaped(self):
        with self.assertRaisesRegex(TimeoutError, "no readback for missing marker"):
            with self.run.launch(python("import time; time.sleep(30)"), term_grace=0.05) as child:
                with self.assertRaisesRegex(TimeoutError, "did not exit"):
                    child.wait_exit(timeout=0.05)
                child.wait_ready("missing marker", lambda: False, timeout=0.1, interval=0.01)
        report = self.report()
        self.assertEqual(report["readiness"][0]["status"], "timeout")
        self.assertIsNone(report["exit_code_before_cleanup"])
        self.assertEqual(report["exit_code"], -signal.SIGTERM)
        with self.assertRaises(ChildProcessError):
            os.waitpid(report["pid"], os.WNOHANG)

    def test_zero_exit_before_readiness_is_not_success(self):
        with self.assertRaisesRegex(RuntimeError, r"exited \(0\) before ready"):
            with self.run.launch(python("pass"), term_grace=0.01) as child:
                child.wait_ready("ready", lambda: False, timeout=3)
        report = self.report()
        self.assertEqual(report["readiness"][0]["status"], "exited")
        self.assertEqual(report["exit_code"], 0)

    def test_interrupt_unwinds_and_escalates_for_term_ignoring_child(self):
        marker = self.run.work / "armed"
        command = python("""
from pathlib import Path
import signal, time
signal.signal(signal.SIGTERM, signal.SIG_IGN)
Path('armed').write_text('ready')
time.sleep(30)
""")
        with self.assertRaises(KeyboardInterrupt):
            with self.run.launch(command, term_grace=0.05) as child:
                child.wait_ready("TERM ignored", lambda: has_marker(marker), timeout=3)
                raise KeyboardInterrupt
        report = self.report()
        self.assertEqual(report["error"]["type"], "KeyboardInterrupt")
        self.assertEqual(report["cleanup_signals_sent"], ["SIGTERM", "SIGKILL"])
        self.assertEqual(report["exit_code"], -signal.SIGKILL)

    def test_real_sigint_after_spawn_before_ownership(self):
        real_popen = subprocess.Popen
        spawned = []

        def interrupt_before_return(*args, **kwargs):
            child = real_popen(*args, **kwargs)
            spawned.append(child)
            self.addCleanup(child.wait, timeout=3)
            os.kill(os.getpid(), signal.SIGINT)
            return child

        handler = signal.getsignal(signal.SIGINT)
        signal.signal(signal.SIGINT, signal.default_int_handler)
        self.addCleanup(signal.signal, signal.SIGINT, handler)
        with patch("native_lifecycle.subprocess.Popen", side_effect=interrupt_before_return):
            with self.assertRaises(KeyboardInterrupt):
                with self.run.launch(python("import time; time.sleep(2)"), term_grace=0.01):
                    self.fail("SIGINT was not replayed after ownership")
        report = self.report()
        self.assertEqual(report["pid"], spawned[0].pid)
        self.assertEqual(report["error"]["type"], "KeyboardInterrupt")
        self.assertEqual(report["cleanup_status"], "verified_no_live_members")
        self.assertIn(report["exit_code"], (-signal.SIGTERM, -signal.SIGKILL))
        self.assertIs(signal.getsignal(signal.SIGINT), signal.default_int_handler)
        with self.assertRaises(ChildProcessError):
            os.waitpid(report["pid"], os.WNOHANG)

    def test_real_sigint_at_cleanup_entry_still_reaps_child(self):
        class InterruptOnCleanup(dict):
            def update(self, *args, **kwargs):
                if "cleanup_status" in kwargs:
                    os.kill(os.getpid(), signal.SIGINT)
                return super().update(*args, **kwargs)

        handler = signal.getsignal(signal.SIGINT)
        signal.signal(signal.SIGINT, signal.default_int_handler)
        self.addCleanup(signal.signal, signal.SIGINT, handler)
        self.run.report = InterruptOnCleanup(self.run.report)
        with self.assertRaises(KeyboardInterrupt):
            with self.run.launch(python("import time; time.sleep(2)"), term_grace=0.01):
                pass
        report = self.report()
        self.assertEqual(report["cleanup_status"], "verified_no_live_members")
        self.assertNotIn("cleanup_error", report)
        with self.assertRaises(ChildProcessError):
            os.waitpid(report["pid"], os.WNOHANG)

    def test_cleanup_stops_same_group_descendant_after_leader_exit(self):
        descendant = """
import fcntl, signal, time
from pathlib import Path
with open('held', 'wb') as held:
    fcntl.flock(held, fcntl.LOCK_EX)
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    Path('locked').write_text('ready')
    time.sleep(30)
"""
        leader = python("""
import subprocess, sys, time
from pathlib import Path
child = subprocess.Popen([sys.executable, '-c', sys.argv[1]])
deadline = time.monotonic() + 2
while not Path('locked').exists():
    if child.poll() is not None or time.monotonic() >= deadline:
        sys.exit(1)
    time.sleep(.01)
""", descendant)
        with self.run.launch(leader, term_grace=0.05) as child:
            self.assertEqual(child.wait_exit(timeout=3), 0)
            held = (self.run.work / "held").open("rb")
            self.addCleanup(held.close)
            with self.assertRaises(BlockingIOError):
                fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)
        fcntl.flock(held, fcntl.LOCK_EX | fcntl.LOCK_NB)  # No polling after cleanup returns.
        report = self.report()
        self.assertEqual(report["exit_code_before_cleanup"], 0)
        self.assertEqual(report["exit_code"], 0)
        self.assertEqual(report["cleanup_status"], "verified_no_live_members")

    def test_cleanup_fails_closed_when_membership_does_not_clear(self):
        with patch("native_lifecycle._group_has_live_members", return_value=True) as probe:
            with self.assertRaisesRegex(TimeoutError, "verification deadline exceeded"):
                with self.run.launch(python("pass"), term_grace=0.01, kill_timeout=0.05) as child:
                    self.assertEqual(child.wait_exit(timeout=3), 0)
        report = self.report()
        probe.assert_called()
        self.assertEqual(probe.call_args.args[0], report["pid"])
        self.assertEqual(report["cleanup_status"], "unverified")
        self.assertEqual(report["cleanup_error"]["type"], "TimeoutError")
        self.assertEqual(report["exit_code"], 0)

    def test_cleanup_fails_closed_without_a_complete_proc_view(self):
        with patch("native_lifecycle._require_proc_view", side_effect=PermissionError("procfs hidden")):
            with self.assertRaisesRegex(PermissionError, "procfs hidden"):
                with self.run.launch(python("pass"), term_grace=0.01) as child:
                    self.assertEqual(child.wait_exit(timeout=3), 0)
        report = self.report()
        self.assertEqual(report["cleanup_status"], "unverified")
        self.assertEqual(report["cleanup_error"]["type"], "PermissionError")
        self.assertEqual(report["exit_code"], 0)

    def test_launch_failure_keeps_logs_and_error(self):
        with self.assertRaises(FileNotFoundError):
            with self.run.launch([self.run.work / "missing-executable"]):
                self.fail("unexpected launch")
        report = self.report()
        self.assertEqual(report["error"]["type"], "FileNotFoundError")
        self.assertIsNone(report["pid"])
        self.assertTrue((self.run.artifacts / report["stdout"]).is_file())
        self.assertTrue((self.run.artifacts / report["stderr"]).is_file())
        with self.assertRaisesRegex(RuntimeError, "fresh NativeRun"):
            with self.run.launch(python("pass")):
                self.fail("a run must not be reused")
