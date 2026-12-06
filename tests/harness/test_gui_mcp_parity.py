#!/usr/bin/env python3
"""GUI/MCP parity for one invalid resource diagnostic (T17, opt-in).

The same bad bytes — ``tests/fixtures/gui/invalid.pvbundle`` (the committed
GUI-suite fixture) — are handed to both public entry points of the product:

* the real binary over stdio MCP, calling ``library_validate`` with the fixture
  bytes as ``source.inline`` and reading the structured validation report
  (``issues.issues[*].code`` / ``.pointer`` / ``.severity``);
* the real GUI, driven by the committed XTEST interaction suite
  (``tests/gui/run.sh`` -> ``tests/gui/run.py``, scenario
  ``s2-invalid-import``), whose log line
  ``[resource-manager] preview file=invalid.pvbundle ok=0 code=… pointer=…``
  is the user-visible diagnostic for the very same fixture.

The two sides are compared exactly: same diagnostic ``code`` and same JSON
``pointer``, and both must be a *domain validation* error — not an
argument/schema error. Over stdio MCP, argument/schema failures come back as a
tool error (``isError: true`` with an ``Error: …`` text); a domain validation
failure instead returns ``isError: false`` with an ``ok: false`` issue page.
The GUI preview line carries the validator's typed ``code``/``pointer`` for an
``ok=0`` preview.

Deliberately no product flag is used to synthesize the GUI side: no
``--events``/``--screenshot``/in-process injection. This module shells out to
the committed suite, which drives the ordinary GUI window through XTEST. There
is no second XTEST harness here; the only other helper it reuses is the
committed bounded stdio client ``mcp_stdio_client.py`` (same directory).

Run from the worktree root::

    PV_TEST_BINARY=/path/to/designElectronics \\
        python3 -B -m unittest discover -s tests/harness \\
        -p 'test_gui_mcp_parity.py' -v

The test skips cleanly when ``PV_TEST_BINARY``, ``Xvfb``, ``xdotool`` or
``import`` is unavailable. Otherwise it runs exactly one GUI launch bounded at
180 s and fails on any mismatch. It leaves no process behind: the GUI suite is
started with a unique marker in its environment (inherited by its Xvfb) and the
test also checks the scenario run directory is not referenced by any process.
"""

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import uuid

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
FIXTURE = REPO / "tests" / "fixtures" / "gui" / "invalid.pvbundle"
GUI_SUITE = REPO / "tests" / "gui" / "run.sh"
SCENARIO = "s2-invalid-import"
GUI_BUDGET_SECONDS = 180.0
MARKER_VAR = "PV_PARITY_MARKER"

sys.path.insert(0, str(HERE))
from mcp_stdio_client import McpError, McpStdioClient  # noqa: E402

# The committed GUI suite's invalid-import observable. ``pointer`` may be empty
# in general, so it is matched as a possibly empty token.
PREVIEW_LINE = re.compile(
    r"\[resource-manager\] preview file=(?P<file>\S+) ok=0 "
    r"code=(?P<code>\S+) pointer=(?P<pointer>\S*)"
    r"(?: errors=(?P<errors>\d+))?"
)
SEVERITIES = {"error", "warning", "info"}


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def _tail(text, limit=4000):
    text = text or ""
    return text[-limit:]


def _numeric_pids():
    try:
        entries = list(Path("/proc").iterdir())
    except OSError:
        return []
    return [int(entry.name) for entry in entries if entry.name.isdigit()]


def _pids_with_cmdline(needle):
    """PIDs whose NUL-separated argv contains ``needle``."""
    wanted = needle.encode("utf-8", "surrogateescape")
    found = set()
    for pid in _numeric_pids():
        try:
            data = (Path("/proc") / str(pid) / "cmdline").read_bytes()
        except OSError:
            continue
        if wanted in data:
            found.add(pid)
    return found


def _pids_with_env(needle):
    """PIDs whose environment contains ``needle`` (same-user/root only)."""
    wanted = needle.encode("utf-8", "surrogateescape")
    found = set()
    for pid in _numeric_pids():
        try:
            data = (Path("/proc") / str(pid) / "environ").read_bytes()
        except OSError:
            continue
        if wanted in data:
            found.add(pid)
    return found


def kill_pids(pids):
    for pid in sorted(pids):
        try:
            os.kill(pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError, OSError):
            pass


@unittest.skipUnless(os.environ.get("PV_TEST_BINARY"),
                     "set PV_TEST_BINARY to a built designElectronics executable")
class GuiMcpParityTests(unittest.TestCase):
    """The real GUI and the real stdio MCP server must report one identical issue."""

    def setUp(self):
        self.binary = Path(os.environ["PV_TEST_BINARY"]).expanduser().resolve()
        if not self.binary.is_file():
            self.skipTest(f"PV_TEST_BINARY is not a file: {self.binary}")
        missing = [name for name in ("bash", "Xvfb", "xdotool", "import")
                   if shutil.which(name) is None]
        if missing:
            self.skipTest("missing real-GUI test tool(s): " + ", ".join(missing))
        for required in (FIXTURE, GUI_SUITE):
            if not required.is_file():
                self.fail(f"required committed file is missing: {required}")
        self.cleanup = tempfile.TemporaryDirectory(prefix="pv-parity-")
        self.addCleanup(self.cleanup.cleanup)
        self.root = Path(self.cleanup.name)

    # -- MCP side --------------------------------------------------------
    def _mcp_validate(self):
        """Drive the real stdio MCP server and record the structured issue page."""
        fixture_bytes = FIXTURE.read_bytes()
        fixture_text = fixture_bytes.decode("utf-8")
        mcp_root = self.root / "mcp"
        mcp_root.mkdir()
        client = McpStdioClient(str(self.binary), mcp_root,
                                request_timeout=30.0, total_timeout=90.0)
        try:
            try:
                client.__enter__()
                result = client.call_tool("library_validate",
                                          {"source": {"inline": fixture_text}})
            finally:
                # Also covers a failed initialize, where __exit__ never runs.
                client.close()
        except McpError as error:
            self.fail(f"library_validate transport failure ({error.code}): {error}; "
                      f"stderr tail: {error.stderr_tail[-1500:]!r}")

        # A domain validation failure is a successful tool call carrying an
        # issue page. An argument/schema failure is a tool error instead.
        self.assertFalse(result["isError"],
                         "library_validate returned a tool error, not a domain "
                         f"validation report: {result['text'][:800]!r}")
        payload = result["json"]
        self.assertIsInstance(payload, dict,
                              f"library_validate result is not a JSON object: {result['text'][:800]!r}")
        self.assertNotIn("error", payload,
                         "domain validation must not be reported as a protocol/tool error")
        self.assertFalse(payload.get("ok"),
                         "an invalid resource must not validate as ok")
        self.assertEqual(payload.get("input_digest"), sha256_of(FIXTURE),
                         "MCP must have validated exactly the committed fixture bytes")
        page = payload.get("issues")
        self.assertIsInstance(page, dict, "library_validate result has no issue page")
        self.assertFalse(page.get("ok"))
        self.assertGreaterEqual(int(page.get("error_count", 0)), 1,
                                "the invalid fixture must produce at least one domain error")

        rows = []
        for row in page.get("issues") or []:
            self.assertIsInstance(row, dict)
            self.assertIn(row.get("severity"), SEVERITIES,
                          f"issue row has no domain severity: {row!r}")
            self.assertIsInstance(row.get("code"), str)
            self.assertIsInstance(row.get("pointer"), str)
            rows.append({"code": row["code"], "pointer": row["pointer"],
                         "severity": row["severity"]})
        self.assertTrue(rows, "library_validate reported no structured issue")
        errors = [row for row in rows if row["severity"] == "error"]
        self.assertTrue(errors, f"no error-severity issue in the MCP report: {rows!r}")
        return {"rows": rows, "errors": errors,
                "error_count": int(page.get("error_count", 0)),
                "input_digest": payload.get("input_digest")}

    # -- GUI side --------------------------------------------------------
    def _sweep(self, marker, token):
        """Best-effort teardown of anything this test started (used on failure)."""
        kill_pids(_pids_with_cmdline(marker) | _pids_with_env(MARKER_VAR + "=" + token))

    def _assert_no_leaks(self, marker, token, label, timeout=3.0):
        deadline = time.monotonic() + timeout
        while True:
            leaked = _pids_with_cmdline(marker) | _pids_with_env(MARKER_VAR + "=" + token)
            if not leaked or time.monotonic() >= deadline:
                break
            time.sleep(0.05)
        if leaked:
            kill_pids(leaked)
            self.fail(f"{label} left process(es) behind: {sorted(leaked)}")

    def _run_gui_suite(self):
        """Drive the committed XTEST suite's invalid-import scenario once."""
        scratch = self.root / "gui"
        scratch.mkdir()
        token = uuid.uuid4().hex
        env = {
            "PATH": os.environ.get("PATH", "/usr/local/bin:/usr/bin:/bin"),
            "LC_ALL": "C.UTF-8",
            "TZ": "UTC",
            "PV_TEST_BINARY": str(self.binary),
            "PV_TEST_ONLY": SCENARIO,
            "PV_TEST_OUT": str(scratch),
            # Inherited by the suite and by its Xvfb child, never by the app
            # (the suite builds the app environment itself), so leak checks are
            # precise even if another worker uses the same binary.
            MARKER_VAR: token,
        }
        command = [shutil.which("bash"), str(GUI_SUITE)]
        started = time.monotonic()
        process = subprocess.Popen(
            command, cwd=str(REPO), env=env,
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, start_new_session=True)
        # Registered before waiting: any assertion failure below still tears
        # down exactly what this launch started.
        self.addCleanup(self._sweep, str(scratch), token)
        timed_out = False
        try:
            output, _ = process.communicate(timeout=GUI_BUDGET_SECONDS)
        except subprocess.TimeoutExpired:
            timed_out = True
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except (ProcessLookupError, PermissionError, OSError):
                pass
            try:
                output, _ = process.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                output = ""
        elapsed = time.monotonic() - started
        if timed_out:
            self._sweep(str(scratch), token)
            self.fail(f"GUI suite exceeded its {GUI_BUDGET_SECONDS:.0f}s budget; "
                      f"output tail:\n{_tail(output)}")
        self.assertLessEqual(elapsed, GUI_BUDGET_SECONDS,
                             f"GUI suite took {elapsed:.1f}s > {GUI_BUDGET_SECONDS:.0f}s")
        output_tail = _tail(output)
        if process.returncode == 2 and "BLOCKED" in (output or ""):
            self.skipTest("committed GUI suite reported BLOCKED: "
                          + " | ".join(line for line in (output or "").splitlines()
                                       if "BLOCKED" in line))
        self.assertEqual(process.returncode, 0,
                         f"GUI suite exited {process.returncode}; output tail:\n{output_tail}")

        report_path = scratch / "report.json"
        self.assertTrue(report_path.is_file(), "GUI suite wrote no report.json")
        report = json.loads(report_path.read_text(encoding="utf-8"))
        results = report.get("results") or []
        self.assertEqual(len(results), 1,
                         f"expected exactly one GUI launch/scenario, got {len(results)}")
        row = results[0]
        self.assertEqual(row.get("name"), SCENARIO)
        self.assertEqual(row.get("status"), "PASS",
                         f"GUI scenario did not pass: {row.get('detail')!r}")
        run_dir = Path(row.get("run_dir") or (scratch / SCENARIO))

        # Same bytes: the suite copied the committed fixture into its isolated
        # import directory before the real XTEST import.
        copied = run_dir / "pv-data" / "imports" / FIXTURE.name
        self.assertTrue(copied.is_file(), f"GUI suite did not stage {FIXTURE.name}")
        self.assertEqual(sha256_of(copied), sha256_of(FIXTURE),
                         "GUI imported different bytes than the committed fixture")

        log_path = run_dir / "log" / "app.log"
        if log_path.is_file():
            log_text = log_path.read_text(encoding="utf-8", errors="replace")
        else:
            log_text = "\n".join((row.get("gui") or {}).get("log_tail") or [])
        self.assertNotIn(f"preview file={FIXTURE.name} ok=1", log_text,
                         "the GUI accepted the invalid fixture")
        matches = [match.groupdict() for line in log_text.splitlines()
                   for match in [PREVIEW_LINE.search(line)] if match]
        matches = [match for match in matches if match["file"] == FIXTURE.name]
        self.assertTrue(matches,
                        f"no GUI invalid-import diagnostic for {FIXTURE.name}; "
                        f"log tail:\n{_tail(log_text, 2500)}")
        diagnostic = matches[-1]

        self._assert_no_leaks(str(scratch), token, "GUI suite")
        return {"code": diagnostic["code"], "pointer": diagnostic["pointer"],
                "errors": int(diagnostic["errors"]) if diagnostic["errors"] else None,
                "run_dir": str(run_dir), "wall_seconds": round(elapsed, 3),
                "app_log": str(log_path)}

    # -- parity ----------------------------------------------------------
    def test_gui_and_mcp_report_the_same_invalid_bundle_diagnostic(self):
        mcp = self._mcp_validate()
        gui = self._run_gui_suite()

        mcp_error = self._single_error(mcp)
        self.assertTrue(gui["code"], "the GUI diagnostic carries an empty code")
        self.assertTrue(gui["pointer"] == "" or gui["pointer"].startswith("/"),
                        f"the GUI diagnostic pointer is not a JSON pointer: {gui['pointer']!r}")
        self.assertEqual(gui["code"], mcp_error["code"],
                         "GUI and MCP disagree on the diagnostic code")
        self.assertEqual(gui["pointer"], mcp_error["pointer"],
                         "GUI and MCP disagree on the JSON pointer")
        self.assertEqual(mcp_error["severity"], "error",
                         "the shared diagnostic must be an error-severity domain issue")
        if gui["errors"] is not None:
            self.assertEqual(gui["errors"], mcp["error_count"],
                             "GUI and MCP disagree on the domain error count")

        print("gui/mcp parity: " + json.dumps({
            "fixture": str(FIXTURE),
            "fixture_sha256": sha256_of(FIXTURE),
            "mcp": {"code": mcp_error["code"], "pointer": mcp_error["pointer"],
                    "severity": mcp_error["severity"],
                    "error_count": mcp["error_count"],
                    "input_digest": mcp["input_digest"]},
            "gui": {"code": gui["code"], "pointer": gui["pointer"],
                    "errors": gui["errors"], "run_dir": gui["run_dir"],
                    "wall_seconds": gui["wall_seconds"]},
        }, sort_keys=True))

    @staticmethod
    def _single_error(mcp):
        errors = mcp["errors"]
        if len(errors) != 1:
            raise AssertionError(
                f"expected exactly one error-severity issue for the invalid fixture, "
                f"got {len(errors)}: {errors!r}")
        return errors[0]


if __name__ == "__main__":
    unittest.main()
