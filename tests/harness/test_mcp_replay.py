"""Tests for the JSONL scenario replay / fault-injection harness.

Run with:
    python3 -B -m unittest discover -s tests/harness -p 'test_mcp_replay.py' -v

Every fault case is deterministic: the cooperating fake MCP server
(``tests/fixtures/acceptance/fake_mcp_server.py``) follows a fault plan supplied
through the environment, while ``mcp_replay`` reuses the bounded stdio client for
all process, framing and deadline plumbing. Each test also asserts the scenario
returned inside its wall-clock budget, so a regression that hangs fails instead
of blocking the suite.
"""

import contextlib
import os
import tempfile
import time
import unittest
from pathlib import Path

import mcp_replay

HERE = Path(__file__).resolve().parent
ACCEPTANCE = HERE.parent / "fixtures" / "acceptance"
FAKE_SERVER = ACCEPTANCE / "fake_mcp_server.py"
REPLAY = ACCEPTANCE / "replay"

# ``initialize`` is session setup, not the behaviour under test.  The fake
# server is a fresh Python interpreter per scenario, and the fault scenarios
# deliberately use a tight per-request deadline (0.4 s for ``delay_timeout``
# and ``lost_response``).  The bounded client applies that same per-session
# timeout to the handshake, so on a loaded runner the interpreter cold start
# can consume the deadline and the replay fails at ``initialize`` before the
# injected fault is ever consumed.  Give only the handshake a generous budget;
# every scenario step keeps the deadline from its config.
HANDSHAKE_TIMEOUT = 15.0


class _HandshakeTolerantClient(mcp_replay.ScenarioClient):
    """Replay client whose one-off ``initialize`` gets a settled-start budget."""

    def initialize(self):
        return self.request("initialize", {"protocolVersion": self.protocol_version},
                            timeout=HANDSHAKE_TIMEOUT)


@contextlib.contextmanager
def handshake_settled():
    """Scope :class:`_HandshakeTolerantClient` to one replay, then restore it."""
    original = mcp_replay.ScenarioClient
    mcp_replay.ScenarioClient = _HandshakeTolerantClient
    try:
        yield
    finally:
        mcp_replay.ScenarioClient = original


def scenario(name):
    return REPLAY / f"{name}.jsonl"


class ReplayHarnessTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def run_scenario(self, name, *, exe=None, timeout=None):
        report_path = self.root / f"{name}.json"
        started = time.monotonic()
        with handshake_settled():
            report = mcp_replay.run_scenario(exe or str(FAKE_SERVER), str(scenario(name)),
                                            str(report_path), root=self.root / name,
                                            request_timeout=timeout)
        elapsed = time.monotonic() - started
        self.assertTrue(report_path.is_file())
        self.assertLess(elapsed, float(report["max_seconds"]) + 15.0,
                        "replay exceeded a sane wall-clock bound")
        if report["status"] == "failed":
            steps = report["steps"]
            fault_fired = any(hit.get("mode") for hit in report.get("fault_hits") or [])
            if steps and steps[0].get("type") == "initialize" and not fault_fired:
                self.fail(f"{name}: the replay session failed during its initialize "
                          f"handshake, before any scenario step ran "
                          f"({steps[0].get('classification')}: {steps[0].get('message')}); "
                          f"the handshake was given {HANDSHAKE_TIMEOUT:.0f}s, so this is a "
                          "harness/environment failure, not the behaviour under test")
        return report

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_happy_path_reports_every_step(self):
        report = self.run_scenario("happy_path")
        self.assertEqual(report["status"], "ok")
        self.assertTrue(report["matched"])
        self.assertEqual(len(report["steps"]), 4)
        self.assertEqual([step["classification"] for step in report["steps"]], ["ok"] * 4)
        self.assertEqual(report["fault_hits"][0]["method"], "initialize")

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_lost_response_is_classified_timeout_without_hanging(self):
        report = self.run_scenario("lost_response")
        self.assertEqual(report["status"], "ok")
        step = report["steps"][0]
        self.assertEqual(step["classification"], "TIMEOUT")
        self.assertTrue(step["matched"])
        self.assertLess(step["seconds"], 2.0)
        self.assertTrue(report.get("process_reclaimed"))
        self.assertEqual(report["fault_hits"][-1]["mode"], "drop_response")

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_delayed_response_past_deadline_is_timeout(self):
        report = self.run_scenario("delay_timeout")
        self.assertEqual(report["status"], "ok", report)
        step = report["steps"][0]
        self.assertEqual(step["classification"], "TIMEOUT")
        # The deadline is 0.4 s: the answer is due after 1.5 s, so the harness
        # must give up first and reclaim the process instead of waiting for it.
        self.assertLess(step["seconds"], 1.2)
        self.assertTrue(report.get("process_reclaimed"))
        self.assertEqual(report["fault_hits"][-1]["mode"], "delay_response")

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_server_killed_mid_request_is_early_exit(self):
        report = self.run_scenario("kill_mid_request")
        self.assertEqual(report["status"], "ok")
        step = report["steps"][0]
        self.assertEqual(step["classification"], "EARLY_EXIT")
        self.assertIn("17", step["message"] + " " + str(report.get("exit_code")))
        self.assertEqual(report["exit_code"], 17)

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_duplicate_request_id_is_refused(self):
        report = self.run_scenario("duplicate_request_id")
        self.assertEqual(report["status"], "ok")
        self.assertEqual([step["classification"] for step in report["steps"]],
                         ["ok", "DUPLICATED_REQUEST_ID", "ok"])
        # The duplicate id is refused before any bytes are written, so the next
        # request still gets its own response and the session stays healthy.
        self.assertFalse(report["steps"][1].get("message"))
        # Server evidence: id 7 was really used once, then the session moved on.
        ids = [hit["id"] for hit in report["fault_hits"]]
        self.assertEqual(ids.count(7), 1)
        self.assertIn(8, ids)

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_duplicate_response_is_detected_not_swallowed(self):
        report = self.run_scenario("duplicate_response")
        self.assertEqual(report["status"], "ok")
        step = report["steps"][0]
        self.assertEqual(step["classification"], "DUPLICATED_RESPONSE")
        self.assertEqual(report["fault_hits"][-1]["mode"], "duplicate_response")

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_mismatched_response_id_is_detected(self):
        report = self.run_scenario("wrong_id")
        self.assertEqual(report["status"], "ok")
        self.assertEqual(report["steps"][0]["classification"], "UNEXPECTED_ID")

    def test_malformed_scenario_is_rejected(self):
        path = self.root / "bad.jsonl"
        path.write_text('{"type": "request"}\n', encoding="utf-8")
        with self.assertRaises(mcp_replay.ReplayError) as caught:
            mcp_replay.load_scenario(path)
        self.assertEqual(caught.exception.code, "SCENARIO_INVALID")
        path.write_text('{"type": "config", "faults": [{"mode": "nope"}]}\n', encoding="utf-8")
        with self.assertRaises(mcp_replay.ReplayError):
            mcp_replay.load_scenario(path)
        path.write_text('{"type": "config", "request_timeout": 1}\n', encoding="utf-8")
        with self.assertRaises(mcp_replay.ReplayError) as caught:
            mcp_replay.load_scenario(path)
        self.assertEqual(caught.exception.code, "SCENARIO_EMPTY")

    @unittest.skipUnless(FAKE_SERVER.is_file() and os.access(FAKE_SERVER, os.X_OK),
                         "fake MCP server fixture is not executable")
    def test_every_shipped_scenario_has_a_budget_and_passes(self):
        for path in sorted(REPLAY.glob("*.jsonl")):
            if path.name == "real_binary_smoke.jsonl":
                continue  # needs the product binary
            with self.subTest(scenario=path.name):
                config, _ = mcp_replay.load_scenario(path)
                self.assertLessEqual(config["max_seconds"], 30.0)
                report = self.run_scenario(path.stem)
                self.assertEqual(report["status"], "ok", report)
                self.assertTrue(report["matched"], report)
                self.assertLess(report["duration_seconds"], config["max_seconds"] + 10.0)


@unittest.skipUnless(os.environ.get("PV_TEST_BINARY"), "set PV_TEST_BINARY for the real-binary replay smoke")
class RealBinaryReplayTests(unittest.TestCase):
    def test_real_server_replay(self):
        binary = os.environ["PV_TEST_BINARY"]
        if not Path(binary).is_file():
            self.skipTest(f"PV_TEST_BINARY is not a file: {binary}")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        report = mcp_replay.run_scenario(binary, str(REPLAY / "real_binary_smoke.jsonl"),
                                         str(Path(tmp.name) / "report.json"),
                                         root=Path(tmp.name) / "session")
        self.assertEqual(report["status"], "ok", report)
        self.assertEqual([step["classification"] for step in report["steps"]], ["ok", "ok"])
        self.assertEqual(report["steps"][0]["type"], "request")
        self.assertEqual(report["steps"][1]["tool"], "get_design")


if __name__ == "__main__":
    unittest.main()
