#!/usr/bin/env python3
"""Bounded MCP stdio client for ProtoVirtuo headless evidence.

The client spawns one executable with ``--mcp --standalone`` inside a fresh,
caller-owned data root. It enforces one id per request, one line per JSON
message, a per-request deadline and a total deadline, and it never swallows
stderr. Use :class:`McpStdioClient` directly or ``run_scenario`` for JSONL
replay with a written report.

Exit codes of the CLI: 0 = all requests answered, 1 = protocol/transport
failure, 2 = usage error. Timeouts are reported, never retried.
"""

import argparse
import json
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time


class McpError(RuntimeError):
    """A protocol or transport failure with a stable machine-readable code."""

    def __init__(self, code, message, *, stderr_tail="", response=None):
        super().__init__(message)
        self.code = code
        self.stderr_tail = stderr_tail
        self.response = response


ISOLATED_ENV_KEYS = (
    "XDG_DATA_HOME",
    "XDG_CONFIG_HOME",
    "XDG_CACHE_HOME",
    "XDG_RUNTIME_DIR",
    "TMPDIR",
    "DE_HISTORY_DIR",
    "DE_PARTS_DIR",
    "DE_LIVE_DIR",
    "PV_DATA_DIR",
)


def isolated_environment(root):
    """Fresh domain roots under ``root``; caller's HOME is preserved."""
    root = pathlib.Path(root).resolve()
    env = {
        key: value
        for key, value in os.environ.items()
        if key not in {"DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"}
        and not key.startswith("SDL_")
        and key not in ISOLATED_ENV_KEYS
    }
    for key in ISOLATED_ENV_KEYS:
        path = root / key.lower()
        path.mkdir(mode=0o700, exist_ok=True)
        env[key] = str(path)
    env.update(SDL_AUDIO_DRIVER="dummy", DE_NO_LIVE="1", LC_ALL="C.UTF-8")
    return env


class McpStdioClient:
    """One process, one outstanding request at a time."""

    def __init__(self, executable, root, *, request_timeout=15.0, total_timeout=120.0,
                 protocol_version="2025-06-18"):
        self.executable = str(pathlib.Path(executable).resolve(strict=True))
        self.root = pathlib.Path(root).resolve()
        self.root.mkdir(parents=True, exist_ok=True)
        self.request_timeout = float(request_timeout)
        self.deadline = time.monotonic() + float(total_timeout)
        self.protocol_version = protocol_version
        self._proc = None
        self._next_id = 0
        self._stderr_path = self.root / "mcp-stderr.log"
        self._stderr = None
        self.trace = []

    # -- lifecycle -------------------------------------------------------
    def __enter__(self):
        env = isolated_environment(self.root)
        self._stderr = self._stderr_path.open("wb")
        self._proc = subprocess.Popen(
            [self.executable, "--mcp", "--standalone"],
            env=env,
            cwd=str(self.root),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=self._stderr,
            start_new_session=True,
        )
        self.initialize()
        return self

    def __exit__(self, *exc):
        self.close()
        return False

    def close(self):
        proc, self._proc = self._proc, None
        if proc is not None:
            try:
                if proc.stdin:
                    proc.stdin.close()
            except OSError:
                pass
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._signal_group(proc, signal.SIGTERM)
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    self._signal_group(proc, signal.SIGKILL)
                    proc.wait(timeout=3)
        if self._stderr is not None:
            self._stderr.close()
            self._stderr = None
        for stream in (getattr(proc, "stdout", None), getattr(proc, "stdin", None)):
            try:
                if stream is not None:
                    stream.close()
            except OSError:
                pass
        return proc.returncode if proc is not None else None

    @staticmethod
    def _signal_group(proc, sig):
        try:
            os.killpg(proc.pid, sig)
        except ProcessLookupError:
            pass
        except OSError:
            pass

    # -- plumbing --------------------------------------------------------
    def _stderr_tail(self, limit=4096):
        try:
            data = self._stderr_path.read_bytes()
        except OSError:
            return ""
        return data[-limit:].decode("utf-8", "replace")

    def _remaining(self):
        return self.deadline - time.monotonic()

    def _exchange(self, message, *, timeout=None):
        proc = self._proc
        if proc is None:
            raise McpError("NOT_RUNNING", "client is not running")
        budget = min(self._remaining(), self.request_timeout if timeout is None else float(timeout))
        if budget <= 0:
            raise McpError("TOTAL_DEADLINE", "scenario total deadline exceeded",
                           stderr_tail=self._stderr_tail())
        payload = (json.dumps(message, ensure_ascii=False) + "\n").encode("utf-8")
        try:
            proc.stdin.write(payload)
            proc.stdin.flush()
        except (BrokenPipeError, OSError) as exc:
            raise McpError("EARLY_EXIT", f"process closed stdin: {exc}",
                           stderr_tail=self._stderr_tail()) from exc
        deadline = time.monotonic() + budget
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                self._signal_group(proc, signal.SIGTERM)
                raise McpError("TIMEOUT", f"no response within {budget:.3f}s",
                               stderr_tail=self._stderr_tail())
            line = self._read_line(left)
            if line is None:
                raise McpError("EARLY_EXIT", f"process exited with {proc.poll()}",
                               stderr_tail=self._stderr_tail())
            try:
                response = json.loads(line)
            except json.JSONDecodeError as exc:
                raise McpError("MALFORMED_LINE", f"not one JSON object per line: {line[:200]!r}",
                               stderr_tail=self._stderr_tail()) from exc
            if not isinstance(response, dict):
                raise McpError("MALFORMED_LINE", "response is not a JSON object",
                               stderr_tail=self._stderr_tail())
            if response.get("id") != message.get("id"):
                raise McpError("UNEXPECTED_ID",
                               f"wanted id {message.get('id')!r}, got {response.get('id')!r}",
                               stderr_tail=self._stderr_tail(), response=response)
            return response

    def _read_line(self, budget):
        """Read one line within ``budget``; None means the stream ended."""
        proc = self._proc
        deadline = time.monotonic() + budget
        chunks = bytearray()
        fd = proc.stdout.fileno()
        while b"\n" not in chunks:
            left = deadline - time.monotonic()
            if left <= 0:
                raise McpError("TIMEOUT", "no line within the deadline",
                               stderr_tail=self._stderr_tail())
            import select

            ready, _, _ = select.select([fd], [], [], left)
            if not ready:
                raise McpError("TIMEOUT", "no line within the deadline",
                               stderr_tail=self._stderr_tail())
            chunk = os.read(fd, 65536)
            if not chunk:
                if chunks:
                    break
                return None
            chunks.extend(chunk)
        line, _, _rest = chunks.partition(b"\n")
        return line.decode("utf-8", "replace")

    # -- protocol --------------------------------------------------------
    def request(self, method, params=None, *, timeout=None):
        self._next_id += 1
        message = {"jsonrpc": "2.0", "id": self._next_id, "method": method}
        if params is not None:
            message["params"] = params
        started = time.monotonic()
        response = self._exchange(message, timeout=timeout)
        self.trace.append({"id": message["id"], "method": method,
                           "seconds": round(time.monotonic() - started, 6),
                           "error": "error" in response})
        if "error" in response:
            raise McpError("RPC_ERROR", f"{method} failed: {response['error']}",
                           stderr_tail=self._stderr_tail(), response=response)
        if "result" not in response:
            raise McpError("MALFORMED_LINE", f"{method} response has no result",
                           stderr_tail=self._stderr_tail(), response=response)
        return response["result"]

    def initialize(self):
        return self.request("initialize", {"protocolVersion": self.protocol_version})

    def call_tool(self, name, arguments=None, *, timeout=None):
        params = {"name": name}
        if arguments is not None:
            params["arguments"] = arguments
        result = self.request("tools/call", params, timeout=timeout)
        if not isinstance(result, dict) or "content" not in result:
            raise McpError("MALFORMED_RESULT", f"{name} result lacks content", response=result)
        text = result["content"][0].get("text", "") if result["content"] else ""
        parsed = None
        try:
            parsed = json.loads(text)
        except (json.JSONDecodeError, TypeError):
            pass
        return {"isError": bool(result.get("isError")), "text": text, "json": parsed}


def run_scenario(executable, root, requests, report_path, *, request_timeout=15.0,
                 total_timeout=120.0, protocol_version="2025-06-18"):
    """Replay ``requests`` ({"method": ..., "params": ...}) and write a report."""
    report = {"scope": "mcp_stdio_replay", "executable": str(pathlib.Path(executable).resolve()),
              "root": str(pathlib.Path(root).resolve()), "requests": [], "status": "running",
              "protocol_version": protocol_version}
    out = pathlib.Path(report_path).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)

    def save():
        out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    client = McpStdioClient(executable, root, request_timeout=request_timeout,
                            total_timeout=total_timeout, protocol_version=protocol_version)
    save()
    try:
        client.__enter__()
        for item in requests:
            row = {"method": item["method"], "status": "pending"}
            report["requests"].append(row)
            started = time.monotonic()
            try:
                if item["method"] == "tools/call":
                    row["result"] = client.call_tool(item["params"]["name"],
                                                     item["params"].get("arguments"))
                else:
                    row["result"] = client.request(item["method"], item.get("params"))
                row["status"] = "ok"
            except McpError as exc:
                row.update(status="error", code=exc.code, message=str(exc))
                save()
                raise
            finally:
                row["seconds"] = round(time.monotonic() - started, 6)
            save()
        report["status"] = "ok"
    except McpError as exc:
        report.update(status="failed", code=exc.code, message=str(exc))
    finally:
        report["exit_code"] = client.close()
        report["trace"] = client.trace
        report["stderr_tail"] = client._stderr_tail()
        save()
    return report


def _load_requests(path):
    rows = []
    for number, line in enumerate(pathlib.Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip():
            continue
        try:
            item = json.loads(line)
        except json.JSONDecodeError as exc:
            raise SystemExit(f"scenario line {number}: {exc}")
        if not isinstance(item, dict) or "method" not in item:
            raise SystemExit(f"scenario line {number}: needs a method")
        rows.append(item)
    return rows


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", required=True, help="designElectronics binary")
    parser.add_argument("--scenario", required=True, help="JSONL requests")
    parser.add_argument("--out", required=True, help="report JSON path")
    parser.add_argument("--root", help="scratch root (default: a fresh temporary directory)")
    parser.add_argument("--request-timeout", type=float, default=15.0)
    parser.add_argument("--total-timeout", type=float, default=120.0)
    parser.add_argument("--protocol-version", default="2025-06-18")
    args = parser.parse_args(argv)
    if not pathlib.Path(args.exe).is_file():
        parser.error("--exe is not a file")
    requests = _load_requests(args.scenario)
    if not requests:
        parser.error("scenario has no requests")
    root = args.root or tempfile.mkdtemp(prefix="pv-mcp-", dir=tempfile.gettempdir())
    report = run_scenario(args.exe, root, requests, args.out,
                          request_timeout=args.request_timeout,
                          total_timeout=args.total_timeout,
                          protocol_version=args.protocol_version)
    print(f"{report['status']}: {len(report['requests'])} request(s); report {args.out}")
    return 0 if report["status"] == "ok" else 1


if __name__ == "__main__":
    sys.exit(main())
