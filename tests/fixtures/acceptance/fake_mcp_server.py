#!/usr/bin/env python3
"""Deterministic fake MCP stdio server with a fault plan (test fixture only).

It speaks just enough JSON-RPC 2.0 for ``tests/harness/mcp_stdio_client.py``:
``initialize``, ``tools/list``, ``tools/call`` and ``ping``. The fault plan is a
JSON array in ``PV_FAKE_MCP_FAULTS``; each rule matches on the 1-based request
ordinal (``initialize`` is 1) and/or the method/tool name:

    {"match": {"ordinal": 2}, "mode": "drop_response", "times": 1}
    {"match": {"tool": "slow"}, "mode": "delay_response", "delay_ms": 1500}
    {"match": {"method": "tools/list"}, "mode": "duplicate_response"}

Modes: ``drop_response`` (never answer), ``delay_response`` (answer late),
``exit_before_response`` (die mid-request), ``duplicate_response`` (answer
twice), ``wrong_id_response`` (answer with a mismatching id).

Every consumed rule appends a JSON line to ``PV_FAKE_MCP_LOG`` so the replay
report can show which fault actually fired.
"""

import json
import os
import sys
import time

DEFAULT_IGNORED = object()


def load_faults():
    raw = os.environ.get("PV_FAKE_MCP_FAULTS", "[]")
    try:
        faults = json.loads(raw)
    except json.JSONDecodeError:
        return []
    return faults if isinstance(faults, list) else []


def match_rule(rule, message, ordinal):
    match = rule.get("match") if isinstance(rule.get("match"), dict) else {}
    if "ordinal" in match and int(match["ordinal"]) != ordinal:
        return False
    if "method" in match and match["method"] != message.get("method"):
        return False
    if "tool" in match:
        params = message.get("params") if isinstance(message.get("params"), dict) else {}
        if params.get("name") != match["tool"]:
            return False
    if "id" in match and match["id"] != message.get("id"):
        return False
    return True


def pick_fault(faults, counters, message, ordinal):
    for index, rule in enumerate(faults):
        if not isinstance(rule, dict):
            continue
        if counters[index] >= int(rule.get("times", 1)):
            continue
        if not match_rule(rule, message, ordinal):
            continue
        counters[index] += 1
        return rule
    return None


def handle(message):
    method = message.get("method")
    request_id = message.get("id")
    if method == "initialize":
        params = message.get("params") if isinstance(message.get("params"), dict) else {}
        return {"jsonrpc": "2.0", "id": request_id,
                "result": {"protocolVersion": params.get("protocolVersion", "2025-06-18"),
                           "capabilities": {"tools": {"listChanged": False}},
                           "serverInfo": {"name": "pv-fake-mcp", "version": "1.0.0"}}}
    if method == "tools/list":
        return {"jsonrpc": "2.0", "id": request_id, "result": {"tools": [
            {"name": "echo", "description": "Echo the arguments",
             "inputSchema": {"type": "object"}},
            {"name": "exit_now", "description": "Ask the server to exit",
             "inputSchema": {"type": "object"}}]}}
    if method == "tools/call":
        params = message.get("params") if isinstance(message.get("params"), dict) else {}
        name = params.get("name")
        if name == "exit_now":
            os._exit(23)
        result = {"content": [{"type": "text",
                               "text": json.dumps({"tool": name,
                                                   "arguments": params.get("arguments", {})})}],
                  "isError": False}
        return {"jsonrpc": "2.0", "id": request_id, "result": result}
    if method == "ping":
        return {"jsonrpc": "2.0", "id": request_id, "result": {}}
    return {"jsonrpc": "2.0", "id": request_id,
            "error": {"code": -32601, "message": "Method not found"}}


def main():
    faults = load_faults()
    counters = [0] * len(faults)
    log_path = os.environ.get("PV_FAKE_MCP_LOG")
    log = open(log_path, "a", encoding="utf-8") if log_path else None
    ordinal = 0
    try:
        while True:
            line = sys.stdin.readline()
            if not line:
                return 0
            if not line.strip():
                continue
            try:
                message = json.loads(line)
            except json.JSONDecodeError:
                return 1
            if not isinstance(message, dict):
                return 1
            if "id" not in message:
                continue  # notification: no response
            ordinal += 1
            rule = pick_fault(faults, counters, message, ordinal)
            mode = rule.get("mode") if rule else None
            if log is not None:
                params = message.get("params") if isinstance(message.get("params"), dict) else {}
                log.write(json.dumps({"ordinal": ordinal, "method": message.get("method"),
                                      "tool": params.get("name"), "id": message.get("id"),
                                      "mode": mode, "t": round(time.time(), 6)}) + "\n")
                log.flush()
            if mode == "exit_before_response":
                os._exit(17)
            if mode == "delay_response":
                time.sleep(max(0.0, float(rule.get("delay_ms", 1000))) / 1000.0)
            elif mode == "drop_response":
                continue
            response = handle(message)
            if mode == "wrong_id_response" and isinstance(response.get("id"), int):
                response["id"] = response["id"] + 1000
            payload = json.dumps(response, ensure_ascii=False) + "\n"
            try:
                sys.stdout.write(payload)
                sys.stdout.flush()
            except BrokenPipeError:
                return 0
            if mode == "duplicate_response":
                time.sleep(max(0.0, float(rule.get("dup_gap_ms", 150))) / 1000.0)
                try:
                    sys.stdout.write(payload)
                    sys.stdout.flush()
                except BrokenPipeError:
                    return 0
    finally:
        if log is not None:
            log.close()


if __name__ == "__main__":
    sys.exit(main())
