#!/usr/bin/env python3
"""JSONL scenario replay for the bounded MCP stdio client, with fault injection.

The replay layer sits on top of :mod:`mcp_stdio_client`; it never duplicates the
process, deadline or framing plumbing. One JSONL file describes one session:

* a ``config`` line (optional, mergeable) with ``faults``, ``request_timeout``,
  ``total_timeout``, ``max_seconds`` and ``settle_ms``;
* ``request`` steps (``method`` + optional ``params``/``request_id``);
* ``tools_call`` steps (``name`` + optional ``arguments``/``request_id``);
* ``notify`` steps (no response expected).

Faults are executed by the cooperating fake server used in the tests (see
``tests/fixtures/acceptance/fake_mcp_server.py``); the plan is handed over as
``PV_FAKE_MCP_FAULTS`` JSON, so the replay layer stays product-agnostic and can
also drive a real binary with an empty fault plan.

Required fault classes and their expected classification:

====================  =========================  ======================
injected fault        server behaviour           reported code
====================  =========================  ======================
lost response         drop the response          ``TIMEOUT``
delay past deadline   answer after ``delay_ms``  ``TIMEOUT``
kill mid-request      exit before answering      ``EARLY_EXIT``
duplicate request id  replay layer refuses the   ``DUPLICATED_REQUEST_ID``
                      second use of the same id
====================  =========================  ======================

An extra ``duplicate_response`` mode proves stray-response detection
(``DUPLICATED_RESPONSE``): the server writes the same response line twice and the
replay layer notices the leftover line instead of letting it corrupt the next
request.

Every step is bounded: per-request timeout, scenario ``max_seconds`` and the
client's own total deadline. A scenario that exceeds its budget reports
``HARNESS_TIMEOUT``; the runner never waits forever.
"""

from __future__ import annotations

import argparse
import contextlib
import json
import os
import select
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from mcp_stdio_client import McpError, McpStdioClient

TERMINAL_CODES = frozenset({"TIMEOUT", "EARLY_EXIT", "TOTAL_DEADLINE", "NOT_RUNNING"})
FAULT_MODES = frozenset({"drop_response", "delay_response", "exit_before_response",
                         "duplicate_response", "wrong_id_response"})
STEP_TYPES = frozenset({"request", "tools_call", "notify"})


class ReplayError(RuntimeError):
    """A malformed scenario or report, with a stable machine-readable code."""

    def __init__(self, code, detail=""):
        super().__init__(f"{code}: {detail}" if detail else code)
        self.code = code
        self.detail = detail


class ScenarioClient(McpStdioClient):
    """A :class:`McpStdioClient` that can pin JSON-RPC ids and send notifications.

    Reusing the base class keeps a single process/deadline implementation; the
    only additions are the explicit request id (needed to *inject* a duplicate id
    at the scenario level) and one-way notifications.
    """

    def request_with_id(self, request_id, method, params=None, *, timeout=None):
        """Send a request with an explicit JSON-RPC id (scenario-level id reuse)."""
        request_id = int(request_id)
        previous = self._next_id
        self._next_id = request_id - 1
        try:
            return self.request(method, params, timeout=timeout)
        finally:
            self._next_id = max(previous, request_id)

    def notify(self, method, params=None):
        message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        proc = self._proc
        if proc is None:
            raise McpError("NOT_RUNNING", "client is not running")
        payload = (json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8")
        try:
            proc.stdin.write(payload)
            proc.stdin.flush()
        except (BrokenPipeError, OSError) as exc:
            raise McpError("EARLY_EXIT", f"process closed stdin: {exc}") from exc


# ---------------------------------------------------------------------------
# Scenario loading
# ---------------------------------------------------------------------------

def load_scenario(path):
    """Read a JSONL scenario into ``(config, steps)``."""
    config = {"faults": [], "request_timeout": 15.0, "total_timeout": 120.0,
              "max_seconds": 60.0, "settle_ms": 0}
    steps = []
    text = Path(path).read_text(encoding="utf-8")
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip():
            continue
        try:
            item = json.loads(line)
        except json.JSONDecodeError as exc:
            raise ReplayError("SCENARIO_INVALID", f"line {number}: {exc}") from None
        if not isinstance(item, dict):
            raise ReplayError("SCENARIO_INVALID", f"line {number}: not an object")
        kind = item.pop("type", None)
        if kind == "config":
            for key in ("request_timeout", "total_timeout", "max_seconds", "settle_ms"):
                if key in item:
                    config[key] = float(item.pop(key))
            if "faults" in item:
                faults = item.pop("faults")
                if not isinstance(faults, list):
                    raise ReplayError("SCENARIO_INVALID", f"line {number}: faults is not an array")
                for rule in faults:
                    if not isinstance(rule, dict) or rule.get("mode") not in FAULT_MODES:
                        raise ReplayError("SCENARIO_INVALID", f"line {number}: bad fault rule")
                config["faults"] = faults
            if item:
                raise ReplayError("SCENARIO_INVALID", f"line {number}: unknown config keys {sorted(item)}")
            continue
        if kind not in STEP_TYPES:
            raise ReplayError("SCENARIO_INVALID", f"line {number}: unknown step type {kind!r}")
        if kind in ("request", "tools_call") and not item.get("method") and not item.get("name"):
            raise ReplayError("SCENARIO_INVALID", f"line {number}: step needs a method or a name")
        item["type"] = kind
        item["_line"] = number
        steps.append(item)
    if not steps:
        raise ReplayError("SCENARIO_EMPTY", str(path))
    return config, steps


# ---------------------------------------------------------------------------
# Small plumbing helpers
# ---------------------------------------------------------------------------

@contextlib.contextmanager
def _temporary_env(values):
    marker = object()
    saved = {}
    try:
        for key, value in values.items():
            saved[key] = os.environ.get(key, marker)
            os.environ[key] = str(value)
        yield
    finally:
        for key, value in saved.items():
            if value is marker:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value


def _read_pending_line(client, wait_ms):
    """Return one buffered stdout line, or ``None`` inside the settle window."""
    proc = client._proc
    if proc is None or proc.stdout is None:
        return None
    fd = proc.stdout.fileno()
    deadline = time.monotonic() + max(0.0, wait_ms) / 1000.0
    while True:
        left = deadline - time.monotonic()
        if left <= 0:
            return None
        ready, _, _ = select.select([fd], [], [], min(left, 0.05))
        if not ready:
            continue
        chunk = os.read(fd, 65536)
        if not chunk:
            return None
        line, _, _rest = chunk.partition(b"\n")
        if not line.strip():
            continue
        return line.decode("utf-8", "replace")


def _expected(step):
    expected = step.get("expect", "ok")
    if isinstance(expected, str):
        return [expected]
    if isinstance(expected, list) and all(isinstance(item, str) for item in expected):
        return expected
    raise ReplayError("SCENARIO_INVALID", f"line {step.get('_line')}: expect is not a code or list")


def _describe(step):
    if step["type"] == "tools_call":
        return {"type": "tools_call", "tool": step.get("name")}
    if step["type"] == "notify":
        return {"type": "notify", "method": step.get("method")}
    return {"type": "request", "method": step.get("method")}


def _reclaim_process(client, report):
    """Recover the server process group after a terminal fault, without hanging."""
    proc = client._proc
    if proc is None or proc.poll() is not None:
        return False
    ScenarioClient._signal_group(proc, signal.SIGTERM)
    try:
        proc.wait(timeout=1.0)
    except subprocess.TimeoutExpired:
        ScenarioClient._signal_group(proc, signal.SIGKILL)
        try:
            proc.wait(timeout=2.0)
        except subprocess.TimeoutExpired:
            report["process_reclaim_failed"] = True
            return False
    report["process_reclaimed"] = True
    return True


def _read_fault_log(path):
    hits = []
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError:
        return hits
    for line in text.splitlines():
        try:
            hits.append(json.loads(line))
        except json.JSONDecodeError:
            continue
    return hits


# ---------------------------------------------------------------------------
# Replay
# ---------------------------------------------------------------------------

def run_scenario(executable, scenario_path, report_path, *, root=None, request_timeout=None,
                 max_seconds=None, settle_ms=None):
    """Replay one JSONL scenario and write a report JSON. Returns the report."""
    config, steps = load_scenario(scenario_path)
    request_timeout = float(config["request_timeout"] if request_timeout is None else request_timeout)
    max_seconds = float(config["max_seconds"] if max_seconds is None else max_seconds)
    settle_ms = float(config["settle_ms"] if settle_ms is None else settle_ms)
    total_timeout = min(float(config["total_timeout"]), max_seconds)

    root = Path(root).resolve() if root else Path(tempfile.mkdtemp(prefix="pv-replay-"))
    root.mkdir(parents=True, exist_ok=True)
    fault_log = root / "fault-server.log"
    out = Path(report_path).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)

    report = {"scope": "mcp_replay", "scenario": str(Path(scenario_path)),
              "executable": str(Path(executable).resolve()), "root": str(root),
              "request_timeout": request_timeout, "max_seconds": max_seconds,
              "settle_ms": settle_ms, "status": "running", "steps": [],
              "fault_hits": [], "duration_seconds": 0.0}

    def save():
        out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    env = {"PV_FAKE_MCP_FAULTS": json.dumps(config["faults"]),
           "PV_FAKE_MCP_LOG": str(fault_log)}
    used_ids = set()
    started = time.monotonic()
    session_dead = False
    client = ScenarioClient(executable, root, request_timeout=request_timeout,
                            total_timeout=total_timeout)
    save()
    try:
        with _temporary_env(env):
            try:
                client.__enter__()
                used_ids.add(1)  # the implicit initialize request already used id 1
            except McpError as exc:
                session_dead = True
                report["steps"].append({"index": 0, "type": "initialize", "expected": ["ok"],
                                        "classification": exc.code, "matched": False,
                                        "message": str(exc)})
            if not session_dead:
                for index, step in enumerate(steps, 1):
                    elapsed = time.monotonic() - started
                    if elapsed > max_seconds:
                        session_dead = True
                        report["status"] = "HARNESS_TIMEOUT"
                        report["matched"] = False
                        report["steps"].append({"index": index, "type": step["type"],
                                                "expected": _expected(step),
                                                "classification": "HARNESS_TIMEOUT",
                                                "matched": False,
                                                "message": f"scenario exceeded {max_seconds:.3f}s"})
                        break
                    row = dict(_describe(step))
                    row.update(index=index, expected=_expected(step))
                    row["seconds"] = 0.0
                    step_started = time.monotonic()
                    request_id = step.get("request_id")
                    try:
                        if step.get("type") == "notify":
                            client.notify(step.get("method"), step.get("params"))
                            row["classification"] = "ok"
                        else:
                            if request_id is not None:
                                if request_id in used_ids:
                                    row["classification"] = "DUPLICATED_REQUEST_ID"
                                    row["matched"] = "DUPLICATED_REQUEST_ID" in row["expected"]
                                    row["seconds"] = round(time.monotonic() - step_started, 6)
                                    report["steps"].append(row)
                                    continue
                                used_ids.add(request_id)
                            if step["type"] == "tools_call":
                                params = {"name": step.get("name")}
                                if step.get("arguments") is not None:
                                    params["arguments"] = step["arguments"]
                                if request_id is None:
                                    client.call_tool(step.get("name"), step.get("arguments"),
                                                     timeout=request_timeout)
                                else:
                                    client.request_with_id(request_id, "tools/call", params,
                                                           timeout=request_timeout)
                            elif request_id is None:
                                client.request(step.get("method"), step.get("params"),
                                               timeout=request_timeout)
                            else:
                                client.request_with_id(request_id, step.get("method"),
                                                       step.get("params"), timeout=request_timeout)
                            row["classification"] = "ok"
                            completed_id = request_id
                            if completed_id is None and client.trace:
                                completed_id = client.trace[-1].get("id")
                            # Stray/duplicate response detection: the fake server can
                            # write one response line twice; the second line stays in
                            # the pipe and must be reported, not silently consumed later.
                            if settle_ms > 0:
                                pending = _read_pending_line(client, settle_ms)
                                if pending is not None:
                                    code = "UNEXPECTED_RESPONSE"
                                    try:
                                        parsed = json.loads(pending)
                                        if isinstance(parsed, dict) and parsed.get("id") == completed_id:
                                            code = "DUPLICATED_RESPONSE"
                                    except json.JSONDecodeError:
                                        code = "MALFORMED_RESPONSE"
                                    row["classification"] = code
                    except McpError as exc:
                        row["classification"] = exc.code
                        row["message"] = str(exc)
                        if exc.code in TERMINAL_CODES:
                            session_dead = True
                    finally:
                        row["seconds"] = round(time.monotonic() - step_started, 6)
                    row["matched"] = row["classification"] in row["expected"]
                    report["steps"].append(row)
                    save()
                    if session_dead:
                        for remaining, pending_step in enumerate(steps[index:], index + 1):
                            report["steps"].append({"index": remaining,
                                                    "type": pending_step["type"],
                                                    "expected": _expected(pending_step),
                                                    "classification": "skipped",
                                                    "matched": None})
                        break
        if not session_dead:
            remaining = max_seconds - (time.monotonic() - started)
            if remaining < 0:
                report["status"] = "HARNESS_TIMEOUT"
                report["matched"] = False
                report["message"] = f"scenario exceeded {max_seconds:.3f}s"
    finally:
        _reclaim_process(client, report)
        report["exit_code"] = client.close()
        report["fault_hits"] = _read_fault_log(fault_log)
        report["duration_seconds"] = round(time.monotonic() - started, 6)
        if report["status"] == "running":
            attempted = [row for row in report["steps"] if row.get("classification") != "skipped"]
            matched = bool(attempted) and all(row.get("matched") for row in attempted)
            report["status"] = "ok" if matched else "failed"
            report["matched"] = matched
        save()
    return report


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True,
                        help="MCP server executable (real binary or the fake fault server)")
    parser.add_argument("--scenario", required=True, help="JSONL scenario file")
    parser.add_argument("--out", required=True, help="report JSON output path")
    parser.add_argument("--root", help="scratch root (default: a fresh temporary directory)")
    parser.add_argument("--request-timeout", type=float, help="override the scenario timeout")
    parser.add_argument("--max-seconds", type=float, help="override the scenario wall-clock cap")
    args = parser.parse_args(argv)
    if not Path(args.exe).is_file():
        parser.error("--exe is not a file")
    try:
        report = run_scenario(args.exe, args.scenario, args.out, root=args.root,
                              request_timeout=args.request_timeout,
                              max_seconds=args.max_seconds)
    except ReplayError as exc:
        print(f"replay error: {exc}", file=sys.stderr)
        return 2
    except FileNotFoundError as exc:
        print(f"replay error: {exc}", file=sys.stderr)
        return 2
    print(f"{report['status']}: {len(report['steps'])} step(s); report {args.out}")
    if report["status"] == "ok" and report.get("matched"):
        return 0
    if report["status"] == "HARNESS_TIMEOUT":
        return 3
    return 1


if __name__ == "__main__":
    sys.exit(main())
