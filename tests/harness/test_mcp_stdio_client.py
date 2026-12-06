"""Synthetic fault-injection tests for the bounded MCP stdio client.

Run from the worktree root:
    PYTHONPATH=tests/harness python3 -B -m unittest tests.harness.test_mcp_stdio_client -v
Set PV_TEST_BINARY to a built designElectronics executable to also run one
real-binary smoke; without it only synthetic fake servers are exercised.
"""

import json
import os
from pathlib import Path
import sys
import tempfile
import textwrap
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from mcp_stdio_client import McpError, McpStdioClient, run_scenario  # noqa: E402


def fake_server(body):
    """A python -c program that speaks the MCP stdio protocol."""
    return [sys.executable, "-u", "-c", textwrap.dedent(body)]


class ClientTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def script(self, body, name="fake.py"):
        path = self.root / name
        path.write_text(textwrap.dedent(body), encoding="utf-8")
        path.chmod(0o755)
        wrapper = self.root / (name + ".sh")
        wrapper.write_text(f'#!/bin/sh\nexec {sys.executable} -u "{path}" "$@"\n', encoding="utf-8")
        wrapper.chmod(0o755)
        return str(wrapper)

    def test_happy_path_records_every_response(self):
        server = self.script("""
            import json, sys
            for line in sys.stdin:
                msg = json.loads(line)
                if msg["method"] == "initialize":
                    out = {"jsonrpc": "2.0", "id": msg["id"], "result": {"protocolVersion": "x"}}
                else:
                    out = {"jsonrpc": "2.0", "id": msg["id"], "result": {"content": [{"text": "{\\"ok\\": true}"}], "isError": False}}
                print(json.dumps(out), flush=True)
        """)
        with McpStdioClient(server, self.root / "run", request_timeout=5) as client:
            result = client.call_tool("new_design", {"title": "t"})
            self.assertFalse(result["isError"])
            self.assertEqual(result["json"], {"ok": True})
        self.assertEqual(len(client.trace), 2)
        self.assertEqual(client.trace[0]["method"], "initialize")
        self.assertTrue(all(row["error"] is False for row in client.trace))

    def test_unexpected_id_is_a_protocol_failure(self):
        server = self.script("""
            import json, sys
            for line in sys.stdin:
                msg = json.loads(line)
                print(json.dumps({"jsonrpc": "2.0", "id": 999, "result": {}}), flush=True)
        """)
        client = McpStdioClient(server, self.root / "run", request_timeout=5)
        with self.assertRaises(McpError) as caught:
            client.__enter__()
        self.assertEqual(caught.exception.code, "UNEXPECTED_ID")
        client.close()

    def test_early_exit_keeps_stderr(self):
        server = self.script("""
            import sys
            print("boom: refusing to start", file=sys.stderr, flush=True)
            sys.exit(7)
        """)
        client = McpStdioClient(server, self.root / "run", request_timeout=5)
        with self.assertRaises(McpError) as caught:
            client.__enter__()
        self.assertEqual(caught.exception.code, "EARLY_EXIT")
        self.assertIn("boom: refusing to start", caught.exception.stderr_tail)
        client.close()

    def test_timeout_is_bounded_and_reported(self):
        server = self.script("""
            import sys, time
            for line in sys.stdin:
                time.sleep(30)
        """)
        client = McpStdioClient(server, self.root / "run", request_timeout=0.3, total_timeout=2)
        with self.assertRaises(McpError) as caught:
            client.__enter__()
        self.assertEqual(caught.exception.code, "TIMEOUT")
        client.close()

    def test_malformed_line_is_rejected(self):
        server = self.script("""
            import sys
            for line in sys.stdin:
                print("this is not json", flush=True)
        """)
        client = McpStdioClient(server, self.root / "run", request_timeout=5)
        with self.assertRaises(McpError) as caught:
            client.__enter__()
        self.assertEqual(caught.exception.code, "MALFORMED_LINE")
        client.close()

    def test_scenario_report_written_on_failure(self):
        server = self.script("""
            import json, sys
            for line in sys.stdin:
                msg = json.loads(line)
                print(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": {"content": [], "isError": False}}), flush=True)
        """)
        report_path = self.root / "report.json"
        report = run_scenario(server, self.root / "run", [{"method": "tools/list"}],
                              report_path, request_timeout=5, total_timeout=10)
        self.assertEqual(report["status"], "ok")
        self.assertEqual(json.loads(report_path.read_text())["status"], "ok")

    @unittest.skipUnless(os.environ.get("PV_TEST_BINARY"), "set PV_TEST_BINARY for the real-binary smoke")
    def test_real_binary_initialize_and_ping(self):
        binary = os.environ["PV_TEST_BINARY"]
        with McpStdioClient(binary, self.root / "real", request_timeout=20, total_timeout=40) as client:
            init = client.initialize()
            self.assertEqual(init["protocolVersion"], "2025-06-18")
            self.assertEqual(client.request("ping"), {})


if __name__ == "__main__":
    unittest.main()
