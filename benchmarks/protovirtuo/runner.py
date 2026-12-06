#!/usr/bin/env python3
"""Deterministic, dependency-free no-model replay runner (T18, benchmark v1.1.0).

What it does, in order:

1. Validates every ``tasks/*.json`` manifest (schema, ids, fixture and transcript
   paths, assertion shapes, track/split invariants, adversarial and legacy
   coverage). Any error aborts with exit code 2 before a tool call is made.
2. Replays each task's recorded JSONL transcript through the bounded stdio client
   (``tests/harness/mcp_stdio_client.py``) against one fresh
   ``designElectronics --mcp --standalone`` process per task and repetition, in
   an isolated data root. Dynamic arguments are re-bound from prior responses.
3. Scores ``PASS`` / ``FAIL`` / ``UNKNOWN`` from machine-checkable assertions, and
   emits deterministic JSON + Markdown.
4. Never calls a model: the runner imports the standard library only, reports
   ``model_calls: 0`` and fails the verdict if a known model/network client
   module appears in ``sys.modules``.

Exit codes: 0 = every scored task passed and the run is deterministic; 1 = a
task failed (or a repetition was non-deterministic); 2 = manifest/setup error.

Usage::

    PV_TEST_BINARY=/path/to/designElectronics \\
        python3 -B benchmarks/protovirtuo/runner.py --out /tmp/result

The bounded client is reused unchanged; the runner uses its ``request`` plumbing
(instead of ``call_tool``) only so a tool result's ``structuredContent`` stays
available for typed error-code assertions.
"""

import argparse
import hashlib
import json
import os
import pathlib
import platform
import re
import shutil
import sys
import time
import traceback

HERE = pathlib.Path(__file__).resolve().parent
BENCH_ROOT = HERE
DEFAULT_TASKS = HERE / "tasks"
DEFAULT_TRANSCRIPTS = HERE / "transcripts"
DEFAULT_FIXTURES = HERE
PREREGISTRATION = HERE / "PREREGISTRATION.md"
PROTOCOL_VERSION = "2025-06-18"
TASK_SET_VERSION = "1.1.0"
NOT_RUN_REASON = "NO_MODEL_EXECUTION_AUTHORIZED"
FORBIDDEN_MODULES = {
    "openai", "anthropic", "google.generativeai", "cohere", "mistralai",
    "requests", "httpx", "aiohttp", "urllib.request", "http.client", "socket",
}

TRACKS = {"product", "development"}
SPLITS = {"dev", "heldout"}
SCORED_KINDS = {"design", "legacy", "library", "assembly", "catalog", "bundle"}
OPS = {
    "eq", "ne", "gt", "gte", "lt", "lte", "contains", "not_contains",
    "matches", "exists", "absent_or_empty", "type", "equals_step",
    "file_exists", "file_contains", "file_min_bytes",
}
TYPE_NAMES = {"string", "integer", "number", "boolean", "array", "object", "null"}
MISSING = object()


class ManifestError(RuntimeError):
    def __init__(self, errors):
        super().__init__("; ".join(errors))
        self.errors = errors


class ReplayError(RuntimeError):
    def __init__(self, code, message, step=None):
        super().__init__(f"{code}: {message}")
        self.code = code
        self.step = step


# --------------------------------------------------------------------------
# small utilities
# --------------------------------------------------------------------------
def canonical_bytes(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True,
                      separators=(",", ":")).encode("utf-8")


def digest(value):
    return hashlib.sha256(canonical_bytes(value)).hexdigest()


def file_digest(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def safe_relative(root, relative, *, must_exist=False):
    """Resolve ``relative`` under ``root``; refuse escapes and absolute paths."""
    root = pathlib.Path(root).resolve()
    if not isinstance(relative, str) or not relative or relative.startswith(("/", "\\")):
        raise ValueError(f"not a relative path: {relative!r}")
    candidate = (root / relative).resolve()
    try:
        candidate.relative_to(root)
    except ValueError as exc:
        raise ValueError(f"path escapes {root}: {relative!r}") from exc
    if must_exist and not candidate.exists():
        raise ValueError(f"path does not exist: {relative!r}")
    return candidate


def iter_strings(value):
    if isinstance(value, str):
        yield value
    elif isinstance(value, dict):
        for item in value.values():
            yield from iter_strings(item)
    elif isinstance(value, list):
        for item in value:
            yield from iter_strings(item)


# --------------------------------------------------------------------------
# JSON path + assertions
# --------------------------------------------------------------------------
_PATH_TOKEN = re.compile(r"([^.\[\]]+)|\[(\d+|\*)\]")


def get_path(document, expression):
    """Read ``$.json.a.b[0].c[*].d``-style paths; ``length`` is a pseudo-key.

    A wildcard anywhere in the path yields the list of matched values; a missing
    key/index anywhere yields the ``MISSING`` sentinel.
    """
    if expression in ("$", "$.", ""):
        return document
    if not expression.startswith("$"):
        raise ValueError(f"path must start with '$': {expression!r}")
    rest = expression[1:]
    if rest.startswith("."):
        rest = rest[1:]
    tokens = []
    for match in _PATH_TOKEN.finditer(rest):
        if match.group(1) is not None:
            tokens.append(match.group(1))
        else:
            tokens.append("*" if match.group(2) == "*" else int(match.group(2)))
    values = [document]
    wildcard = False
    for token in tokens:
        following = []
        for value in values:
            if token == "*":
                wildcard = True
                if isinstance(value, list):
                    following.extend(value)
                elif isinstance(value, dict):
                    following.extend(value.values())
                else:
                    return MISSING
            elif isinstance(token, int):
                if isinstance(value, list) and -len(value) <= token < len(value):
                    following.append(value[token])
                else:
                    return MISSING
            elif token == "length" and isinstance(value, (list, dict, str)):
                following.append(len(value))
            elif isinstance(value, dict) and token in value:
                following.append(value[token])
            else:
                return MISSING
        if not following:
            return MISSING
        values = following
    return values if wildcard else values[0]


def _type_name(value):
    if value is None:
        return "null"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, int):
        return "integer"
    if isinstance(value, float):
        return "number"
    if isinstance(value, str):
        return "string"
    if isinstance(value, list):
        return "array"
    if isinstance(value, dict):
        return "object"
    return type(value).__name__


def _comparison(actual, expected):
    if isinstance(actual, bool) != isinstance(expected, bool):
        return False
    return actual == expected


def evaluate_assertion(assertion, results, bench_root, run_root):
    step = assertion["step"]
    path = assertion["path"]
    op = assertion["op"]
    expected = assertion.get("value")
    row = {
        "id": assertion["id"],
        "step": step,
        "path": path,
        "op": op,
        "description": assertion.get("description", ""),
        "expected": expected if op not in ("equals_step",) else {
            "step": assertion["other_step"], "path": assertion["other_path"]},
        "actual": None,
        "ok": False,
    }
    actual = get_path(results[step], path) if step in results else MISSING
    if actual is MISSING:
        row["actual"] = "<missing>"
    else:
        try:
            json.dumps(actual)
            row["actual"] = actual
        except (TypeError, ValueError):
            row["actual"] = repr(actual)

    if op == "exists":
        row["ok"] = actual is not MISSING
    elif op == "absent_or_empty":
        row["ok"] = actual is MISSING or actual in (None, [], "")
    elif actual is MISSING:
        row["ok"] = False
    elif op == "eq":
        row["ok"] = _comparison(actual, expected)
    elif op == "ne":
        row["ok"] = not _comparison(actual, expected)
    elif op in ("gt", "gte", "lt", "lte"):
        numbers = (int, float)
        row["ok"] = (isinstance(actual, numbers) and not isinstance(actual, bool)
                     and isinstance(expected, numbers) and not isinstance(expected, bool)
                     and {"gt": actual > expected, "gte": actual >= expected,
                          "lt": actual < expected, "lte": actual <= expected}[op])
    elif op == "contains":
        if isinstance(actual, list):
            row["ok"] = expected in actual
        elif isinstance(actual, str):
            row["ok"] = str(expected) in actual
        else:
            row["ok"] = False
    elif op == "not_contains":
        if isinstance(actual, list):
            row["ok"] = expected not in actual
        elif isinstance(actual, str):
            row["ok"] = str(expected) not in actual
        else:
            row["ok"] = False
    elif op == "matches":
        row["ok"] = isinstance(actual, str) and re.search(str(expected), actual) is not None
    elif op == "type":
        row["ok"] = _type_name(actual) == expected
    elif op == "equals_step":
        other = get_path(results.get(assertion["other_step"], {}), assertion["other_path"])
        row["ok"] = other is not MISSING and _comparison(actual, other)
        row["expected"] = {"step": assertion["other_step"], "path": assertion["other_path"],
                           "value": None if other is MISSING or other is None else other}
    elif op in ("file_exists", "file_contains", "file_min_bytes"):
        ok = False
        if isinstance(actual, str):
            target = pathlib.Path(actual)
            try:
                target.resolve().relative_to(pathlib.Path(run_root).resolve())
                inside = True
            except ValueError:
                inside = False
            if inside and target.is_file() and target.stat().st_size > 0:
                if op == "file_exists":
                    ok = True
                elif op == "file_min_bytes":
                    ok = target.stat().st_size >= int(expected)
                else:
                    ok = str(expected) in target.read_text(encoding="utf-8", errors="replace")
        row["ok"] = ok
    else:  # pragma: no cover - validated earlier
        raise ValueError(f"unsupported op {op}")
    return row


# --------------------------------------------------------------------------
# transcript templating
# --------------------------------------------------------------------------
_FULL_TEMPLATE = re.compile(r"^\$\{([A-Za-z0-9_]+)\.([^}]+)\}$")
_INLINE_TEMPLATE = re.compile(r"\$\{([A-Za-z0-9_]+)\.([^}]+)\}")


def _template_value(step, path, results):
    if step not in results:
        raise ReplayError("TEMPLATE_STEP_MISSING", f"step {step!r} has no recorded response",
                          step=step)
    expression = path if path.startswith("$") else "$." + path
    value = get_path(results[step], expression)
    if value is MISSING:
        raise ReplayError("TEMPLATE_PATH_MISSING", f"{step}.{path} is not in the response",
                          step=step)
    return value


def _stringify(value):
    if isinstance(value, str):
        return value
    return json.dumps(value, ensure_ascii=False)


def resolve_value(value, results, bench_root, run_root):
    """Resolve ``${step.path}``, ``$run:``, ``$path:`` and ``$file:`` placeholders."""
    if isinstance(value, dict):
        return {key: resolve_value(item, results, bench_root, run_root)
                for key, item in value.items()}
    if isinstance(value, list):
        return [resolve_value(item, results, bench_root, run_root) for item in value]
    if not isinstance(value, str):
        return value
    if value.startswith("$run:"):
        return str(safe_relative(run_root, value[len("$run:"):]))
    if value.startswith("$path:"):
        return str(safe_relative(bench_root, value[len("$path:"):], must_exist=True))
    if value.startswith("$file:"):
        target = safe_relative(bench_root, value[len("$file:"):], must_exist=True)
        return target.read_text(encoding="utf-8")
    full = _FULL_TEMPLATE.match(value)
    if full:
        return _template_value(full.group(1), full.group(2), results)
    return _INLINE_TEMPLATE.sub(
        lambda match: _stringify(_template_value(match.group(1), match.group(2), results)),
        value)


# --------------------------------------------------------------------------
# replay
# --------------------------------------------------------------------------
def _load_client_module():
    harness = HERE.parent.parent / "tests" / "harness"
    if str(harness) not in sys.path:
        sys.path.insert(0, str(harness))
    import mcp_stdio_client  # noqa: E402
    return mcp_stdio_client


def normalize_tool_result(result):
    if not isinstance(result, dict):
        raise ReplayError("MALFORMED_RESULT", f"tools/call result is {type(result).__name__}")
    content = result.get("content")
    text = ""
    if isinstance(content, list) and content and isinstance(content[0], dict):
        text = content[0].get("text", "") or ""
    parsed = None
    stripped = text.strip()
    if stripped:
        try:
            parsed = json.loads(stripped)
        except json.JSONDecodeError:
            parsed = None
    return {
        "isError": bool(result.get("isError")),
        "text": text,
        "json": parsed,
        "structured": result.get("structuredContent"),
    }


def call_tool(client, params, timeout):
    message = {"name": params["name"]}
    if "arguments" in params and params["arguments"] is not None:
        message["arguments"] = params["arguments"]
    return normalize_tool_result(client.request("tools/call", message, timeout=timeout))


def replay_once(task, transcript, exe, bench_root, out_dir, index, request_timeout):
    run_root = out_dir / "runs" / f"{task['id']}-r{index}"
    if run_root.exists():
        shutil.rmtree(run_root)
    run_root.mkdir(parents=True)
    mcp = _load_client_module()
    client = mcp.McpStdioClient(exe, run_root, request_timeout=request_timeout,
                                total_timeout=task["budget"]["max_wall_seconds"],
                                protocol_version=PROTOCOL_VERSION)
    results = {}
    steps = []
    error = None
    started = time.monotonic()
    try:
        # Start the child explicitly instead of using `with`: the context
        # manager closes it on exit, which would make the explicit close below
        # return None and lose the exit code.
        client.__enter__()
        for line in transcript["steps"]:
            params = resolve_value(line["params"], results, bench_root, run_root)
            step_started = time.monotonic()
            response = call_tool(client, params, request_timeout)
            results[line["step"]] = response
            steps.append({
                "step": line["step"],
                "name": params.get("name"),
                "seconds": round(time.monotonic() - step_started, 6),
                "isError": response["isError"],
            })
    except mcp.McpError as exc:
        error = {"step": getattr(exc, "step", None), "code": exc.code, "message": str(exc)}
    except ReplayError as exc:
        error = {"step": exc.step, "code": exc.code, "message": str(exc)}
    finally:
        exit_code = client.close()
    wall = round(time.monotonic() - started, 6)
    stderr_tail = ""
    try:
        stderr_tail = client._stderr_tail(2048).replace(str(run_root), "<run>")
    except Exception:  # pragma: no cover - evidence only
        stderr_tail = ""

    assertions = []
    if task["track"] == "product":
        assertions = [evaluate_assertion(item, results, bench_root, run_root)
                      for item in task["assertions"]]
        if error is not None:
            score = "FAIL"
        else:
            score = "PASS" if all(row["ok"] for row in assertions) else "FAIL"
        precondition = None
        acceptance = None
        unknown_reason = None
    else:
        precondition = [evaluate_assertion(item, results, bench_root, run_root)
                        for item in task["preconditions"]]
        acceptance = {
            "status": "UNKNOWN",
            "reason": NOT_RUN_REASON,
            "requires_model": True,
            "assertions": [{"id": item["id"], "description": item.get("description", "")}
                           for item in task["acceptance"]["assertions"]],
        }
        if error is not None or not all(row["ok"] for row in precondition):
            score = "FAIL"
            unknown_reason = None
        else:
            score = "UNKNOWN"
            unknown_reason = NOT_RUN_REASON

    return {
        "task": task["id"],
        "track": task["track"],
        "split": task["split"],
        "score": score,
        "unknown_reason": unknown_reason,
        "replay": {
            "ok": error is None,
            "error": error,
            "exit_code": exit_code,
            "steps_replayed": len(steps),
            "steps_expected": len(transcript["steps"]),
            "steps": steps,
            "stderr_tail": stderr_tail,
        },
        "assertions": assertions,
        "precondition": precondition,
        "acceptance": acceptance,
        "wall_seconds": wall,
        "model_calls": 0,
        "estimated_model_cost_usd": 0.0,
        "prompt_tokens": None,
        "completion_tokens": None,
        "rework_iterations": None,
    }


# --------------------------------------------------------------------------
# manifest loading and validation
# --------------------------------------------------------------------------
def load_transcript(path):
    lines = [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()
             if line.strip()]
    if not lines or lines[0].get("kind") != "transcript_meta":
        raise ManifestError([f"{path.name}: first line must be a transcript_meta object"])
    meta = lines[0]
    steps = lines[1:]
    ids = [step.get("step") for step in steps]
    errors = []
    if ids != [f"s{index}" for index in range(1, len(steps) + 1)]:
        errors.append(f"{path.name}: step ids must be s1..sN in order, got {ids}")
    for step in steps:
        if step.get("method") != "tools/call":
            errors.append(f"{path.name}: unsupported method {step.get('method')!r}")
        params = step.get("params")
        if not isinstance(params, dict) or not isinstance(params.get("name"), str):
            errors.append(f"{path.name}: {step.get('step')} needs params.name")
        if not isinstance(step.get("observed"), dict):
            errors.append(f"{path.name}: {step.get('step')} needs the recorder's observed block")
    if errors:
        raise ManifestError(errors)
    return {"meta": meta, "steps": steps}


def _validate_assertions(rows, label, step_ids, errors):
    if not isinstance(rows, list) or not rows:
        errors.append(f"{label}: needs a non-empty assertion list")
        return
    seen = set()
    for row in rows:
        where = f"{label}[{row.get('id', '?')}]"
        if not isinstance(row, dict):
            errors.append(f"{label}: assertion is not an object")
            continue
        for key in ("id", "step", "path", "op"):
            if not isinstance(row.get(key), str) or not row.get(key):
                errors.append(f"{where}: missing {key}")
        if row.get("id") in seen:
            errors.append(f"{where}: duplicate assertion id")
        seen.add(row.get("id"))
        if row.get("step") not in step_ids:
            errors.append(f"{where}: unknown step {row.get('step')!r}")
        op = row.get("op")
        if op not in OPS:
            errors.append(f"{where}: unsupported op {op!r}")
        if op == "equals_step":
            if not isinstance(row.get("other_step"), str) or row.get("other_step") not in step_ids:
                errors.append(f"{where}: equals_step needs a known other_step")
            if not isinstance(row.get("other_path"), str) or not row.get("other_path"):
                errors.append(f"{where}: equals_step needs other_path")
        elif op == "type":
            if row.get("value") not in TYPE_NAMES:
                errors.append(f"{where}: type value must be one of {sorted(TYPE_NAMES)}")
        elif op in ("file_exists", "exists", "absent_or_empty"):
            pass
        elif "value" not in row:
            errors.append(f"{where}: op {op!r} needs a value")
        if not isinstance(row.get("description"), str) or not row.get("description"):
            errors.append(f"{where}: needs a description")


def validate_task(task, path, fixtures_root, transcripts_root):
    errors = []
    if not isinstance(task, dict):
        raise ManifestError([f"{path.name}: task manifest is not an object"])
    prefix = path.name
    expected_keys = {"schema_version", "id", "track", "split", "title", "kind",
                     "description", "fixtures", "transcript", "budget"}
    for key in expected_keys:
        if key not in task:
            errors.append(f"{prefix}: missing {key}")
    if task.get("schema_version") != 1:
        errors.append(f"{prefix}: schema_version must be 1")
    task_id = task.get("id")
    if not isinstance(task_id, str) or not re.fullmatch(r"[A-Z][0-9]{2}-[a-z0-9-]+", task_id):
        errors.append(f"{prefix}: id must look like 'P01-lower-case'")
    elif path.name != f"{task_id}.json":
        errors.append(f"{prefix}: file name must be {task_id}.json")
    if task.get("track") not in TRACKS:
        errors.append(f"{prefix}: track must be one of {sorted(TRACKS)}")
    if task.get("split") not in SPLITS:
        errors.append(f"{prefix}: split must be one of {sorted(SPLITS)}")
    if task.get("kind") not in SCORED_KINDS:
        errors.append(f"{prefix}: unknown kind {task.get('kind')!r}")
    if not isinstance(task.get("title"), str) or not task.get("title"):
        errors.append(f"{prefix}: missing title")
    if not isinstance(task.get("description"), str) or not task.get("description"):
        errors.append(f"{prefix}: missing description")

    fixtures = task.get("fixtures")
    if not isinstance(fixtures, list) or not fixtures:
        errors.append(f"{prefix}: fixtures must be a non-empty list")
    else:
        for row in fixtures:
            if not isinstance(row, dict) or not isinstance(row.get("path"), str):
                errors.append(f"{prefix}: fixture rows need a path")
                continue
            if not isinstance(row.get("provenance"), str) or not row.get("provenance"):
                errors.append(f"{prefix}: fixture {row['path']} needs provenance")
            try:
                safe_relative(fixtures_root, row["path"], must_exist=True)
            except ValueError as exc:
                errors.append(f"{prefix}: fixture {row['path']}: {exc}")

    transcript_rel = task.get("transcript")
    transcript = None
    if not isinstance(transcript_rel, str):
        errors.append(f"{prefix}: transcript must be a relative path")
    else:
        try:
            transcript_path = safe_relative(transcripts_root, transcript_rel, must_exist=True)
            transcript = load_transcript(transcript_path)
        except (ValueError, ManifestError) as exc:
            errors.extend(getattr(exc, "errors", [f"{prefix}: transcript: {exc}"]))
    step_ids = {step["step"] for step in transcript["steps"]} if transcript else set()
    if transcript:
        if transcript["meta"].get("task") != task_id:
            errors.append(f"{prefix}: transcript meta names {transcript['meta'].get('task')!r}")
        if transcript["meta"].get("schema_version") != 1:
            errors.append(f"{prefix}: transcript meta schema_version must be 1")

    budget = task.get("budget")
    if not isinstance(budget, dict):
        errors.append(f"{prefix}: budget must be an object")
    else:
        for key in ("max_wall_seconds", "transcript_steps", "model_calls"):
            if key not in budget:
                errors.append(f"{prefix}: budget needs {key}")
        if budget.get("model_calls") != 0:
            errors.append(f"{prefix}: no-model replay tasks must declare budget.model_calls 0")
        if not isinstance(budget.get("max_wall_seconds"), int) or budget["max_wall_seconds"] <= 0:
            errors.append(f"{prefix}: budget.max_wall_seconds must be a positive integer")
        if transcript and budget.get("transcript_steps") != len(transcript["steps"]):
            errors.append(f"{prefix}: budget.transcript_steps must equal the recorded step count")

    if task.get("track") == "product":
        _validate_assertions(task.get("assertions"), f"{prefix}.assertions", step_ids, errors)
    elif task.get("track") == "development":
        _validate_assertions(task.get("preconditions"), f"{prefix}.preconditions", step_ids, errors)
        acceptance = task.get("acceptance")
        if not isinstance(acceptance, dict):
            errors.append(f"{prefix}: development tasks need an acceptance block")
        else:
            if acceptance.get("requires_model") is not True:
                errors.append(f"{prefix}: acceptance.requires_model must be true")
            if not isinstance(acceptance.get("command"), str) or not acceptance.get("command"):
                errors.append(f"{prefix}: acceptance needs the post-fix command/procedure")
            _validate_assertions(acceptance.get("assertions"),
                                 f"{prefix}.acceptance.assertions", step_ids, errors)
        if task.get("not_run_reason") != NOT_RUN_REASON:
            errors.append(f"{prefix}: development tasks must set not_run_reason {NOT_RUN_REASON}")
    return transcript, errors


def load_task_set(tasks_dir, fixtures_root, transcripts_root):
    errors = []
    tasks = []
    transcripts = {}
    for path in sorted(pathlib.Path(tasks_dir).glob("*.json")):
        try:
            task = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            errors.append(f"{path.name}: invalid JSON: {exc}")
            continue
        try:
            transcript, task_errors = validate_task(task, path, fixtures_root, transcripts_root)
        except ManifestError as exc:
            errors.extend(exc.errors)
            continue
        errors.extend(task_errors)
        tasks.append(task)
        if transcript is not None:
            transcripts[task.get("id")] = transcript
    ids = [task.get("id") for task in tasks]
    if len(ids) != len(set(ids)):
        errors.append("duplicate task id")
    if not 6 <= len(tasks) <= 10:
        errors.append(f"task set must hold 6–10 tasks, found {len(tasks)}")
    if not any(task.get("track") == "product" for task in tasks):
        errors.append("task set needs the product track")
    if not any(task.get("track") == "development" for task in tasks):
        errors.append("task set needs the development track")
    controls = [task["id"] for task in tasks
                if isinstance(task.get("controls"), list) and "adversarial" in task["controls"]]
    if len(controls) < 2:
        errors.append(f"task set needs at least 2 adversarial controls, found {controls}")
    legacy = [task["id"] for task in tasks if task.get("kind") == "legacy"]
    if not legacy:
        errors.append("task set needs at least one legacy-format task")
    splits = {task.get("split") for task in tasks}
    if "dev" not in splits or "heldout" not in splits:
        errors.append("dev/held-out split must both be non-empty")
    referenced = {task.get("transcript") for task in tasks}
    for extra in sorted(pathlib.Path(transcripts_root).glob("*.jsonl")):
        if extra.name not in referenced:
            errors.append(f"orphan transcript not referenced by any task: {extra.name}")
    if errors:
        raise ManifestError(errors)
    tasks.sort(key=lambda task: task["id"])
    return tasks, transcripts


# --------------------------------------------------------------------------
# reporting
# --------------------------------------------------------------------------
def summarize(results, tasks):
    by_id = {task["id"]: task for task in tasks}
    counts = {"PASS": 0, "FAIL": 0, "UNKNOWN": 0}
    for row in results:
        counts[row["score"]] += 1
    track_counts = {}
    split_counts = {}
    for row in results:
        track_counts.setdefault(row["track"], {"PASS": 0, "FAIL": 0, "UNKNOWN": 0})
        track_counts[row["track"]][row["score"]] += 1
        split_counts.setdefault(row["split"], {"PASS": 0, "FAIL": 0, "UNKNOWN": 0})
        split_counts[row["split"]][row["score"]] += 1
    control_failures = [row["task"] for row in results
                        if "adversarial" in (by_id[row["task"]].get("controls") or [])
                        and row["score"] != "PASS"]
    total_wall = round(sum(row["wall_seconds"] for row in results), 6)
    passed = counts["PASS"]
    return {
        "tasks": len(results),
        "pass": counts["PASS"],
        "fail": counts["FAIL"],
        "unknown": counts["UNKNOWN"],
        "pass_rate": round(passed / (passed + counts["FAIL"]), 6)
        if (passed + counts["FAIL"]) else None,
        "unknown_rate": round(counts["UNKNOWN"] / len(results), 6) if results else None,
        "control_failures": control_failures,
        "total_wall_seconds": total_wall,
        "total_model_calls": sum(row["model_calls"] for row in results),
        "total_estimated_model_cost_usd": round(
            sum(row["estimated_model_cost_usd"] for row in results), 6),
        "cost_per_passed_task_usd": 0.0 if passed else None,
        "by_track": track_counts,
        "by_split": split_counts,
    }


def fingerprint(results):
    rows = []
    for row in results:
        rows.append({
            "task": row["task"],
            "score": row["score"],
            "replay_ok": row["replay"]["ok"],
            "assertions": [(item["id"], item["ok"]) for item in row["assertions"]],
            "precondition": [(item["id"], item["ok"]) for item in (row["precondition"] or [])],
        })
    return digest(rows)


def render_markdown(result):
    summary = result["summary"]
    lines = []
    lines.append(f"# T18 no-model replay result — {result['run']['run_id']}")
    lines.append("")
    lines.append("Deterministic no-model replay of the ProtoVirtuo benchmark. No model was "
                 "called; every model comparison is `NOT_RUN`.")
    lines.append("")
    lines.append(f"- Preregistration: `{result['frozen']['preregistration']['path']}` "
                 f"v{result['frozen']['preregistration']['version']} "
                 f"(`sha256:{result['frozen']['preregistration']['sha256']}`)")
    lines.append(f"- Product binary: `{result['run']['binary']}` "
                 f"(`sha256:{result['run']['binary_sha256'][:16]}…`)")
    lines.append(f"- Host: {result['run']['host']}")
    lines.append(f"- Repeats: {result['determinism']['repeats']} "
                 f"(identical score vectors: {str(result['determinism']['identical']).lower()})")
    lines.append(f"- Verdict: **{'OK' if result['verdict']['ok'] else 'FAILED'}**")
    lines.append("")
    lines.append("## Summary")
    lines.append("")
    lines.append("| metric | value |")
    lines.append("| --- | --- |")
    lines.append(f"| tasks | {summary['tasks']} |")
    lines.append(f"| pass / fail / unknown | {summary['pass']} / {summary['fail']} / "
                 f"{summary['unknown']} |")
    lines.append(f"| pass rate (PASS/(PASS+FAIL)) | {summary['pass_rate']} |")
    lines.append(f"| unknown rate | {summary['unknown_rate']} |")
    lines.append(f"| adversarial control failures | {summary['control_failures'] or 'none'} |")
    lines.append(f"| wall seconds | {summary['total_wall_seconds']} |")
    lines.append(f"| model calls | {summary['total_model_calls']} |")
    lines.append(f"| estimated model cost (USD) | "
                 f"{summary['total_estimated_model_cost_usd']:.2f} |")
    lines.append("")
    lines.append("## Tasks")
    lines.append("")
    lines.append("| task | track | split | score | steps | wall s | assertions failed |")
    lines.append("| --- | --- | --- | --- | --- | --- | --- |")
    for row in result["tasks"]:
        failed = [item["id"] for item in row["assertions"] if not item["ok"]]
        if row["precondition"]:
            failed += [item["id"] for item in row["precondition"] if not item["ok"]]
        lines.append(f"| {row['task']} | {row['track']} | {row['split']} | "
                     f"**{row['score']}** | {row['replay']['steps_replayed']} | "
                     f"{row['wall_seconds']} | {', '.join(failed) or '—'} |")
    lines.append("")
    failures = [row for row in result["tasks"] if row["score"] == "FAIL"]
    if failures:
        lines.append("## Failures")
        lines.append("")
        for row in failures:
            lines.append(f"### {row['task']}")
            lines.append("")
            if row["replay"]["error"]:
                lines.append(f"- replay error: `{row['replay']['error']['code']}` "
                             f"{row['replay']['error']['message']}")
            for item in row["assertions"] + (row["precondition"] or []):
                if not item["ok"]:
                    lines.append(f"- assertion `{item['id']}` ({item['description']}): "
                                 f"{item['step']} {item['path']} {item['op']} "
                                 f"expected={item['expected']!r} actual={item['actual']!r}")
            lines.append("")
    unknowns = [row for row in result["tasks"] if row["score"] == "UNKNOWN"]
    if unknowns:
        lines.append("## Unknown (no model run authorized)")
        lines.append("")
        lines.append("| task | reason | precondition | acceptance |")
        lines.append("| --- | --- | --- | --- |")
        for row in unknowns:
            precondition = "PASS" if all(item["ok"] for item in (row["precondition"] or [])) else "FAIL"
            lines.append(f"| {row['task']} | `{row['unknown_reason']}` | {precondition} | "
                         f"`{row['acceptance']['status']}` |")
        lines.append("")
        lines.append("These development tasks reproduce the recorded defect (precondition "
                     "`PASS`) and define the post-fix acceptance assertions, but the fix "
                     "requires a model-run build. Reason: **no separate budget "
                     "authorization for this session; the AU reference is already far "
                     "exceeded**.")
        lines.append("")
    lines.append("## Repetitions")
    lines.append("")
    lines.append("| repeat | fingerprint | scores |")
    lines.append("| --- | --- | --- |")
    for repeat in result["repeats"]:
        scores = ", ".join(f"{row['task']}={row['score']}" for row in repeat["tasks"])
        lines.append(f"| {repeat['index']} | `{repeat['fingerprint'][:16]}…` | {scores} |")
    lines.append("")
    lines.append("## Frozen artifacts")
    lines.append("")
    lines.append("| artifact | sha256 |")
    lines.append("| --- | --- |")
    lines.append(f"| PREREGISTRATION.md | `{result['frozen']['preregistration']['sha256']}` |")
    for task in result["frozen"]["tasks"]:
        lines.append(f"| tasks/{task['id']}.json | `{task['sha256']}` |")
    for transcript in result["frozen"]["transcripts"]:
        lines.append(f"| transcripts/{transcript['task']}.jsonl | `{transcript['sha256']}` |")
    lines.append("")
    return "\n".join(lines) + "\n"


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------
def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", default=os.environ.get("PV_TEST_BINARY"),
                        help="designElectronics binary (default: $PV_TEST_BINARY)")
    parser.add_argument("--tasks-dir", default=str(DEFAULT_TASKS))
    parser.add_argument("--transcripts-dir", default=str(DEFAULT_TRANSCRIPTS))
    parser.add_argument("--fixtures-root", default=str(DEFAULT_FIXTURES))
    parser.add_argument("--out", help="result directory (default: results/<run-id>)")
    parser.add_argument("--run-id", default=time.strftime("run-%Y%m%dT%H%M%SZ", time.gmtime()))
    parser.add_argument("--repeat", type=int, default=1, help="repetitions (determinism check)")
    parser.add_argument("--request-timeout", type=float, default=30.0)
    parser.add_argument("--protocol-version", default=PROTOCOL_VERSION)
    parser.add_argument("--task", action="append", default=[],
                        help="only run this task id (repeatable)")
    return parser.parse_args(argv)


def main(argv=None):
    args = parse_args(argv)
    if args.repeat < 1:
        print("runner: --repeat must be >= 1", file=sys.stderr)
        return 2
    if not args.exe:
        print("runner: no binary; pass --exe or set PV_TEST_BINARY", file=sys.stderr)
        return 2
    exe = pathlib.Path(args.exe).resolve()
    if not exe.is_file() or not os.access(exe, os.X_OK):
        print(f"runner: not an executable file: {exe}", file=sys.stderr)
        return 2
    out_dir = pathlib.Path(args.out or (HERE / "results" / args.run_id)).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    try:
        tasks, transcripts = load_task_set(pathlib.Path(args.tasks_dir),
                                           pathlib.Path(args.fixtures_root),
                                           pathlib.Path(args.transcripts_dir))
    except ManifestError as exc:
        error = {
            "schema_version": 1,
            "scope": "protovirtuo_no_model_replay",
            "verdict": {"ok": False, "kind": "manifest_error"},
            "validation": {"errors": exc.errors, "warnings": []},
        }
        (out_dir / "result.json").write_text(
            json.dumps(error, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
            encoding="utf-8")
        (out_dir / "result.md").write_text(
            "# T18 no-model replay — manifest error\n\n" +
            "\n".join(f"- {line}" for line in exc.errors) + "\n", encoding="utf-8")
        print("runner: manifest error", file=sys.stderr)
        for line in exc.errors:
            print(f"  - {line}", file=sys.stderr)
        return 2

    if args.task:
        selected = set(args.task)
        missing = selected - {task["id"] for task in tasks}
        if missing:
            print(f"runner: unknown task(s): {sorted(missing)}", file=sys.stderr)
            return 2
        tasks = [task for task in tasks if task["id"] in selected]

    exe_sha = file_digest(exe)
    prereg_sha = file_digest(PREREGISTRATION)
    warnings = []
    for task in tasks:
        meta = transcripts[task["id"]]["meta"]
        if meta.get("binary_sha256") != exe_sha:
            warnings.append({
                "task": task["id"], "code": "BINARY_MISMATCH",
                "message": f"transcript recorded with {str(meta.get('binary_sha256'))[:16]}…, "
                           f"running {exe_sha[:16]}…",
            })
        if meta.get("preregistration_sha256") != prereg_sha:
            raise ManifestError(f"{task['id']}: transcript was recorded under a different "
                                f"preregistration hash ({str(meta.get('preregistration_sha256'))[:16]}…)")

    repeats = []
    all_results = []
    started = time.time()
    for index in range(1, args.repeat + 1):
        rows = [replay_once(task, transcripts[task["id"]], str(exe),
                            pathlib.Path(args.fixtures_root), out_dir, index,
                            args.request_timeout)
                for task in tasks]
        rows.sort(key=lambda row: row["task"])
        repeats.append({"index": index, "fingerprint": fingerprint(rows), "tasks": rows})
        if index == 1:
            all_results = rows

    determinism = {
        "repeats": args.repeat,
        "identical": len({repeat["fingerprint"] for repeat in repeats}) == 1,
        "fingerprint": repeats[0]["fingerprint"],
    }
    summary = summarize(all_results, tasks)
    forbidden = sorted(name for name in sys.modules if name in FORBIDDEN_MODULES)
    verdict_failures = []
    if not determinism["identical"]:
        verdict_failures.append("NON_DETERMINISTIC_REPETITIONS")
    if forbidden:
        verdict_failures.append(f"MODEL_OR_NETWORK_DEPENDENCY:{forbidden}")
    if summary["total_model_calls"] != 0:
        verdict_failures.append("MODEL_CALLS_NONZERO")
    if summary["fail"]:
        verdict_failures.append("TASK_FAILURES")
    if any(item["code"] == "BINARY_MISMATCH" for item in warnings):
        # Provenance warning only: the replay mechanics still stand.
        pass

    result = {
        "schema_version": 1,
        "scope": "protovirtuo_no_model_replay",
        "task_set_version": TASK_SET_VERSION,
        "run": {
            "run_id": args.run_id,
            "started_at": time.strftime("%Y-%m-%dT%H:%M:%S%z", time.localtime(started)),
            "finished_at": time.strftime("%Y-%m-%dT%H:%M:%S%z", time.localtime(time.time())),
            "binary": str(exe),
            "binary_sha256": exe_sha,
            "protocol_version": args.protocol_version,
            "host": f"{platform.system()} {platform.release()} {platform.machine()} "
                    f"(Python {platform.python_version()})",
            "repeat": args.repeat,
            "tasks_dir": str(pathlib.Path(args.tasks_dir).resolve()),
            "transcripts_dir": str(pathlib.Path(args.transcripts_dir).resolve()),
            "fixtures_root": str(pathlib.Path(args.fixtures_root).resolve()),
            "runner_sha256": file_digest(pathlib.Path(__file__).resolve()),
        },
        "frozen": {
            "preregistration": {
                "path": "benchmarks/protovirtuo/PREREGISTRATION.md",
                "version": "1.1.0",
                "sha256": prereg_sha,
            },
            "tasks": [{"id": task["id"],
                       "sha256": digest(task)} for task in tasks],
            "transcripts": [{"task": task["id"],
                             "sha256": file_digest(pathlib.Path(args.transcripts_dir)
                                                   / task["transcript"])}
                            for task in tasks],
        },
        "validation": {"errors": [], "warnings": warnings, "tasks": len(tasks)},
        "summary": summary,
        "determinism": determinism,
        "tasks": all_results,
        "repeats": [{"index": repeat["index"], "fingerprint": repeat["fingerprint"],
                     "tasks": [{"task": row["task"], "score": row["score"]}
                               for row in repeat["tasks"]]} for repeat in repeats],
        "verdict": {
            "ok": not verdict_failures,
            "failures": verdict_failures,
            "no_model": {"model_calls": 0, "estimated_model_cost_usd": 0.0,
                         "forbidden_modules_loaded": forbidden},
        },
    }
    (out_dir / "result.json").write_text(
        json.dumps(result, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
        encoding="utf-8")
    (out_dir / "result.md").write_text(render_markdown(result), encoding="utf-8")
    print(f"tasks={summary['tasks']} pass={summary['pass']} fail={summary['fail']} "
          f"unknown={summary['unknown']} deterministic={str(determinism['identical']).lower()} "
          f"model_calls=0 cost_usd=0.00")
    for row in all_results:
        print(f"  {row['task']}: {row['score']}"
              + (f" ({row['unknown_reason']})" if row["unknown_reason"] else ""))
    for warning in warnings:
        print(f"  warning {warning['code']} [{warning['task']}]: {warning['message']}",
              file=sys.stderr)
    print(f"result: {out_dir / 'result.json'}")
    return 0 if result["verdict"]["ok"] else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ManifestError as exc:  # pragma: no cover - main handles it
        for line in exc.errors:
            print(f"runner: {line}", file=sys.stderr)
        sys.exit(2)
    except KeyboardInterrupt:  # pragma: no cover
        sys.exit(130)
    except Exception:  # pragma: no cover - diagnostics for a broken runner
        traceback.print_exc()
        sys.exit(2)
