#!/usr/bin/env python3
"""Check late-attach eligibility against a synthetic loopback peer, never a real app."""
import json
import os
from pathlib import Path
import queue
import socketserver
import subprocess
import sys
import tempfile
import threading
import time

from standalone import isolated_env


TOKEN = "synthetic-t03"


class Peer(socketserver.StreamRequestHandler):
    def handle(self):
        self.connection.settimeout(5)
        for line in self.rfile:
            request = json.loads(line)
            authenticated = request.get("token") == TOKEN
            if request.get("method") == "hello":
                reply = {"ok": authenticated, "protocol": 1, "pid": os.getpid(),
                         "app": "designElectronics", "version": "test"}
            else:
                reply = {"isError": not authenticated,
                         "text": json.dumps({"peer": request.get("name"), "title": "Synthetic live peer"})}
            self.wfile.write((json.dumps(reply) + "\n").encode())


def scenario(executable, port, root, edited):
    env = isolated_env(root)
    with subprocess.Popen([executable, "--mcp"], cwd=root, env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True) as client:
        assert client.stdin is not None and client.stdout is not None
        lines = queue.Queue()

        def read_replies():
            for line in client.stdout:
                lines.put(line)
            lines.put(None)

        reader = threading.Thread(target=read_replies, daemon=True)
        reader.start()
        n = 0

        def rpc(method, params):
            nonlocal n
            n += 1
            client.stdin.write(json.dumps({"jsonrpc": "2.0", "id": n, "method": method, "params": params}) + "\n")
            client.stdin.flush()
            try:
                line = lines.get(timeout=5)
            except queue.Empty as exc:
                raise AssertionError(f"timed out waiting for RPC reply {n}") from exc
            assert line is not None, "MCP server closed its output"
            reply = json.loads(line)
            assert reply["id"] == n, reply
            return reply["result"]

        def tool(name, arguments):
            return rpc("tools/call", {"name": name, "arguments": arguments})

        try:
            rpc("initialize", {"protocolVersion": "2025-06-18"})
            assert tool("unknown_test_tool", {})["isError"] is True
            assert tool("load_example", {"name": -1})["isError"] is True
            assert tool("load_example", {})["isError"] is False
            if edited:
                assert tool("new_design", {"title": "Private fixture"})["isError"] is False

            now = int(time.time() * 1000)
            record = Path(env["DE_LIVE_DIR"]) / f"{os.getpid()}.json"
            record.write_text(json.dumps({"protocol": 1, "pid": os.getpid(), "port": port,
                                          "token": TOKEN, "version": "test", "exe": executable,
                                          "startedAt": now, "focusAt": now}), encoding="utf-8")
            design = tool("get_design", {})
            assert design["isError"] is False
            body = json.loads(design["content"][0]["text"])
            if edited:
                assert body.get("standalone") and body.get("title") == "Private fixture", body
            else:
                assert body == {"peer": "get_design", "title": "Synthetic live peer"}, body
        finally:
            client.stdin.close()
            try:
                client.wait(timeout=5)
            except subprocess.TimeoutExpired:
                client.kill()
                client.wait(timeout=5)
            reader.join(timeout=1)
        assert client.returncode == 0, client.returncode


def main(executable):
    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Peer) as server:
        server.daemon_threads = True
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            for edited in (False, True):
                with tempfile.TemporaryDirectory(prefix="pv-t03-late-attach-") as temp:
                    scenario(executable, server.server_address[1], Path(temp), edited)
        finally:
            server.shutdown()
            thread.join(timeout=2)
    print("PASS: rejected calls and example listing allow late attach; a committed edit pins the private design")


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve(strict=True)))
