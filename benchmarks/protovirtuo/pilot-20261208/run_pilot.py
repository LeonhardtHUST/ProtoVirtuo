#!/usr/bin/env python3
"""One authorized model-evaluation pilot sample: benchmark task P01.

This is NOT a no-model replay: a model (route dsh-opencode-go/deepseek-v4.1-flash,
reasoning=high) acted as the product agent and drove the shipped MCP server. The
driver below records the action sequence verbatim as evidence.

It spawns the pinned pilot binary with ``--mcp --standalone`` through the
repository's bounded stdio client (tests/harness/mcp_stdio_client.py), sends the
P01 steps, and writes:

  transcript.jsonl  every JSON-RPC request and its full response, one per line
  result.json       route, assertions, budget accounting, exact commands, cost

Budget (preregistered for this pilot): <= 30 MCP calls, <= 600 s wall, <= 1 tool
error. Stop conditions are checked before each call; a stop is recorded, not
retried.

Exit code: 0 when every scored assertion passes and no stop condition fired,
1 when an assertion fails or a stop fires (the evidence is still written).
"""

import hashlib
import json
import pathlib
import platform
import shutil
import sys
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parents[3]
PILOT = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(REPO / "tests" / "harness"))

from mcp_stdio_client import McpStdioClient  # noqa: E402  (bounded transport)

BINARY = pathlib.Path("/root/Projects/GitHub/designElectronics/.agents/build/pv-1.0/ProtoVirtuo")
FIXTURE = REPO / "benchmarks/protovirtuo/fixtures/projects/arduino-blink.dez"
MANIFEST = REPO / "benchmarks/protovirtuo/tasks/P01-blink-simulate-save.json"
PREREG = REPO / "benchmarks/protovirtuo/PREREGISTRATION.md"
TASK_ID = "P01-blink-simulate-save"

MAX_MCP_CALLS = 30
MAX_WALL_SECONDS = 600.0
MAX_TOOL_ERRORS = 1

ROUTE = "dsh-opencode-go/deepseek-v4.1-flash"
REASONING = "high"
COST = "unknown (no token metering exposed)"


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


class RecordingClient(McpStdioClient):
    """Bounded stdio client that journals every request/response pair."""

    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.exchanges = []

    def _exchange(self, message, *, timeout=None):
        began = time.monotonic()
        response = super()._exchange(message, timeout=timeout)
        self.exchanges.append({
            "request": message,
            "response": response,
            "seconds": round(time.monotonic() - began, 4),
        })
        return response

    def raw_call(self, method, params=None):
        """Send one JSON-RPC request without raising on a JSON-RPC error object."""
        self._next_id += 1
        message = {"jsonrpc": "2.0", "id": self._next_id, "method": method}
        if params is not None:
            message["params"] = params
        began = time.monotonic()
        response = self._exchange(message)
        return message, response, round(time.monotonic() - began, 4)


# --- JSONPath subset used by the task manifest -----------------------------
class _Missing:
    def __repr__(self):
        return "<missing>"


MISSING = _Missing()


def json_path(document, expression):
    """Resolve ``$.a.b.length``. Missing keys resolve to MISSING."""
    if not expression.startswith("$."):
        raise ValueError(f"unsupported path {expression!r}")
    node = document
    for token in expression[2:].split("."):
        if node is MISSING:
            return MISSING
        if token == "length":
            if isinstance(node, (list, dict, str)):
                node = len(node)
                continue
            return MISSING
        if isinstance(node, dict) and token in node:
            node = node[token]
        elif isinstance(node, list) and token.isdigit() and int(token) < len(node):
            node = node[int(token)]
        else:
            return MISSING
    return node


def normalise(response):
    """The shape assertions are written against: isError + parsed content JSON."""
    result = response.get("result") or {}
    is_error = bool(result.get("isError")) or "error" in response
    text = ""
    content = result.get("content") or []
    if content and isinstance(content[0], dict):
        text = content[0].get("text", "")
    try:
        parsed = json.loads(text)
    except (json.JSONDecodeError, TypeError):
        parsed = None
    return {"isError": is_error, "text": text, "json": parsed}


def compare(spec, steps):
    path, op = spec["path"], spec["op"]

    def resolve(step_id, expression):
        return json_path(steps[step_id], expression)

    if op == "equals_step":
        left = resolve(spec["step"], path)
        right = resolve(spec["other_step"], spec["other_path"])
        detail = {"left": left if left is not MISSING else "<missing>",
                  "right": right if right is not MISSING else "<missing>"}
        return (left is not MISSING and left == right), detail

    value = resolve(spec["step"], path)

    if op in ("file_exists", "file_min_bytes"):
        target = pathlib.Path(str(value)) if value is not MISSING else None
        size = target.stat().st_size if target and target.is_file() else 0
        if op == "file_exists":
            return bool(size > 0), {"resolved": str(value), "bytes": size}
        return size >= spec["value"], {"resolved": str(value), "bytes": size,
                                      "min_bytes": spec["value"]}

    if value is MISSING:
        return False, {"resolved": "<missing>", "path": path}
    if op == "eq":
        return value == spec["value"], {"actual": value, "expected": spec["value"]}
    if op == "gte":
        return value >= spec["value"], {"actual": value, "min": spec["value"]}
    if op == "contains":
        return spec["value"] in str(value), {"actual": value, "needle": spec["value"]}
    raise ValueError(f"unsupported op {op!r}")


def main():
    started = time.monotonic()
    run_root = pathlib.Path(tempfile.mkdtemp(prefix="pv-pilot-P01-"))
    transcript_path = PILOT / "transcript.jsonl"
    result_path = PILOT / "result.json"
    saved_path = run_root / "P01-blink.dez"

    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    lines = []
    steps = {}
    step_calls = []
    mcp_calls = 0
    tool_errors = 0
    stop_reason = None

    def emit(row):
        lines.append(json.dumps(row, ensure_ascii=False))
        transcript_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def record_exchange(step_id, client):
        """Journal the most recent exchange under its step id."""
        exchange = client.exchanges[-1]
        response = exchange["response"]
        view = normalise(response)
        steps[step_id] = view
        emit({"step": step_id, "kind": "jsonrpc", "seconds": exchange["seconds"],
              "request": exchange["request"], "response": response})
        return view

    emit({
        "kind": "pilot_transcript_meta",
        "schema_version": 1,
        "task": TASK_ID,
        "track": "product",
        "pilot": "single authorized model-evaluation sample",
        "route": ROUTE,
        "reasoning": REASONING,
        "binary": str(BINARY),
        "binary_sha256": sha256_file(BINARY),
        "fixture": str(FIXTURE.relative_to(REPO)),
        "fixture_sha256": sha256_file(FIXTURE),
        "task_manifest_sha256": sha256_file(MANIFEST),
        "preregistration_sha256": sha256_file(PREREG),
        "protocol_version": "2025-06-18",
        "recorded_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "host": platform.platform(),
        "note": "Agent-driven pilot transcript, not a preregistered no-model replay. "
                "Every JSON-RPC request and its full response is recorded.",
    })

    client = RecordingClient(BINARY, run_root, request_timeout=30.0,
                            total_timeout=MAX_WALL_SECONDS)
    try:
        client.__enter__()  # spawns the process and performs initialize
        mcp_calls += 1
        record_exchange("initialize", client)

        plan = [
            ("s1", "open_design", {"path": str(FIXTURE)}),
            ("s2", "get_design", None),
            ("s3", "simulate", {}),
            ("s4", "save_design", {"path": str(saved_path), "message": "P01 pilot save"}),
            ("s5", "open_design", {"path": str(saved_path)}),
            ("s6", "get_design", None),
        ]

        for step_id, tool, arguments in plan:
            if client._remaining() <= 0:
                stop_reason = (f"wall budget: {MAX_WALL_SECONDS:.0f}s exceeded "
                               f"before {step_id}")
                break
            if mcp_calls >= MAX_MCP_CALLS:
                stop_reason = f"MCP call budget: {MAX_MCP_CALLS} calls reached before {step_id}"
                break
            if tool_errors > MAX_TOOL_ERRORS:
                stop_reason = f"tool error budget: {MAX_TOOL_ERRORS} exceeded before {step_id}"
                break

            params = {"name": tool}
            if arguments is not None:
                params["arguments"] = arguments
            try:
                _, _, seconds = client.raw_call("tools/call", params)
            except Exception as exc:  # no retry: one transport failure ends the pilot
                stop_reason = f"transport failure at {step_id}: {type(exc).__name__}: {exc}"
                emit({"step": step_id, "kind": "transport_error",
                      "request": {"method": "tools/call", "params": params},
                      "error": str(exc)})
                mcp_calls += 1
                break
            mcp_calls += 1
            view = record_exchange(step_id, client)
            if view["isError"]:
                tool_errors += 1
            step_calls.append({"step": step_id, "tool": tool,
                               "arguments": arguments or {},
                               "seconds": seconds, "isError": view["isError"]})

        # --- score the manifest assertions --------------------------------
        assertions = []
        for spec in manifest["assertions"]:
            if spec["step"] not in steps:
                assertions.append({"id": spec["id"], "step": spec["step"],
                                   "description": spec["description"],
                                   "passed": False,
                                   "detail": {"resolved": "<step not run>"}})
                continue
            passed, detail = compare(spec, steps)
            assertions.append({"id": spec["id"], "step": spec["step"],
                               "description": spec["description"],
                               "path": spec["path"], "op": spec["op"],
                               "expected": spec.get("value", "<cross-step>"),
                               "passed": bool(passed), "detail": detail})

        # --- the three required behaviours from the task brief -------------
        by_id = {row["id"]: row["passed"] for row in assertions}

        def group(ids):
            rows = [{"id": i, "passed": by_id.get(i, False)} for i in ids]
            return {"passed": all(row["passed"] for row in rows) and bool(rows),
                    "assertions": rows}

        required = {
            "1_open_reports_7_parts_3_nets": group(
                ["open-ok", "open-parts", "open-nets"]),
            "2_simulate_led1_bright": group(["sim-status", "led-on"]),
            "3_save_and_reopen_7_parts_3_nets": group(
                ["save-artifact", "save-size", "reopen-parts", "reopen-path"]),
        }

        wall = round(time.monotonic() - started, 3)
        passed = sum(1 for row in assertions if row["passed"])
        all_passed = passed == len(assertions) and stop_reason is None
        exit_code = 0 if all_passed else 1

        result = {
            "schema_version": 1,
            "pilot": "single authorized model-evaluation sample (NOT a full A18 evaluation)",
            "run_id": "pilot-20261208",
            "task": TASK_ID,
            "track": "product",
            "split": "dev",
            "route": ROUTE,
            "reasoning": REASONING,
            "status": "PASS" if all_passed else "FAIL",
            "wall_seconds": wall,
            "step_count": len(step_calls),
            "mcp_calls": mcp_calls,
            "mcp_call_budget": MAX_MCP_CALLS,
            "wall_budget_seconds": MAX_WALL_SECONDS,
            "tool_errors": tool_errors,
            "stop_reason": stop_reason,
            "cost": COST,
            "assertions": assertions,
            "assertion_summary": {"passed": passed, "total": len(assertions)},
            "required_behaviour": required,
            "steps": step_calls,
            "commands": [
                f"cd {REPO}",
                f"{sys.executable} -B benchmarks/protovirtuo/pilot-20261208/run_pilot.py",
                f"{BINARY} --mcp --standalone   # spawned by tests/harness/mcp_stdio_client.py",
            ],
            "environment": {
                "binary": str(BINARY),
                "binary_sha256": sha256_file(BINARY),
                "preregistration_pinned_binary_sha256":
                    "493a249f5e989845e5fbc61c1ffee0b3a89de0850322edbb0190472c123d8697",
                "binary_matches_preregistration": False,
                "binary_mismatch_note":
                    "The pilot brief pins the pv-1.0 ProtoVirtuo build; the "
                    "preregistration pinned the designElectronics pv-integration build. "
                    "Per PREREGISTRATION.md §11 this is a provenance warning, not a failure.",
                "fixture": str(FIXTURE.relative_to(REPO)),
                "fixture_sha256": sha256_file(FIXTURE),
                "task_manifest_sha256": sha256_file(MANIFEST),
                "preregistration_sha256": sha256_file(PREREG),
                "protocol_version": "2025-06-18",
                "scratch_root": str(run_root),
                "host": platform.platform(),
                "python": sys.version.split()[0],
            },
            "leakage_note":
                "P01 is in the dev split; its manifest and transcript are public by "
                "preregistration §6. The pilot brief additionally required reading "
                "tasks/P01-blink-simulate-save.json before acting, so this sample is "
                "not a blind held-out score.",
            "transcript": "benchmarks/protovirtuo/pilot-20261208/transcript.jsonl",
        }
        result_path.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n",
                               encoding="utf-8")
        print(json.dumps({"status": result["status"], "passed": passed,
                          "total": len(assertions), "wall_seconds": wall,
                          "mcp_calls": mcp_calls, "stop_reason": stop_reason,
                          "required": {k: v["passed"] for k, v in required.items()}},
                         indent=2))
        return exit_code
    finally:
        try:
            client.close()
        finally:
            shutil.rmtree(run_root, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
