"""One private MCP process per circuit. No network request selects a file or an MCP tool."""
import asyncio
from collections import deque
import json
import os
import secrets
from pathlib import Path


class Solver:
    def __init__(self, binary, project, allowed=None):
        self.binary, self.project, self.allowed = binary, project, allowed
        self.proc = self.epoch = None
        self.serial = 0

    async def open(self):
        env = {k: v for k, v in os.environ.items() if k not in ("VEP_TOKEN", "VEP_READ_TOKEN")}
        self.proc = await asyncio.create_subprocess_exec(
            self.binary, "--mcp", "--attach" if self.project is None else "--standalone",
            stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
            limit=32 << 20, env=env)
        await self.rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                     "clientInfo": {"name": "vep", "version": "1"}})
        self.proc.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
        if self.project:
            await self.tool("open_design", path=str(Path(self.project).resolve()))

    async def rpc(self, method, params):
        self.serial += 1
        msg = dict(jsonrpc="2.0", id=self.serial, method=method, params=params)
        self.proc.stdin.write(json.dumps(msg, allow_nan=False).encode() + b"\n")
        await self.proc.stdin.drain()
        reply = json.loads(await self.proc.stdout.readline())
        if reply.get("id") != self.serial or "result" not in reply:
            raise ValueError("MCP request rejected")
        return reply["result"]

    async def tool(self, name, **args):
        reply = await self.rpc("tools/call", {"name": name, "arguments": args})
        if reply.get("isError"):
            issues = reply.get("structuredContent", {}).get("issues", [])
            if args.get("action") == "stop" and any(i.get("code") == "VEP_STALE" for i in issues):
                return {}  # The app invalidated this session before we could stop it.
            raise ValueError(f"{name} failed")
        return reply["structuredContent"]

    def check(self, part):
        if type(part) is not int or (self.allowed is not None and part not in self.allowed):
            raise ValueError("part not authorized")

    async def ports(self):
        rows = (await self.tool("vep", action="list"))["ports"]
        return [r for r in rows if self.allowed is None or r["part"] in self.allowed]

    async def stop(self):
        if self.epoch is not None:
            epoch, self.epoch = self.epoch, None
            await self.tool("vep", action="stop", epoch=epoch)

    async def close(self):
        if not self.proc:
            return
        if self.proc.returncode is None:
            try:
                await asyncio.wait_for(self.stop(), 2)
                self.proc.stdin.close()
                await asyncio.wait_for(self.proc.wait(), 2)
            except (TimeoutError, asyncio.TimeoutError, OSError, ValueError, KeyError):
                if self.proc.returncode is None:
                    self.proc.kill()
        await self.proc.wait()


class Circuit:
    """Serialize writes. Only acknowledge a window after both solvers succeed."""
    def __init__(self, primary, peer=None, record=None):
        self.primary, self.peer, self.record = primary, peer, record
        self.lock = asyncio.Lock()
        self.listeners = set()
        self.epoch = self.last = self.line = None
        self.tick = 0
        self.paused = False
        self.failed = False

    async def stop(self):
        self.epoch = self.last = self.line = None
        self.paused = False
        for queue in self.listeners:
            if queue.full():
                queue.get_nowait()
            queue.put_nowait(None)
        self.listeners.clear()
        solvers = [self.primary] + ([self.peer] if self.peer else [])
        try:
            await asyncio.wait_for(asyncio.gather(*(s.stop() for s in solvers)), 5)
        except (asyncio.TimeoutError, OSError, ValueError, KeyError):
            self.failed = True
            raise

    async def start(self, bindings, step_s, peer_part=None, delay_ticks=None):
        if self.epoch:
            raise ValueError("already bound")
        if (not isinstance(bindings, list) or not 1 <= len(bindings) <= 128
                or not all(isinstance(b, dict) for b in bindings)):
            raise ValueError("invalid bindings")
        for binding in bindings:
            self.primary.check(binding.get("part"))
        if peer_part is not None or delay_ticks is not None:
            if (not self.peer or len(bindings) != 1 or bindings[0].get("mode") != "line"
                    or type(peer_part) is not int or type(delay_ticks) is not int
                    or not 1 <= delay_ticks <= 1000000):
                raise ValueError("expected one line, a peer port and 1..1000000 delay ticks")
            self.peer.check(peer_part)
            self.line = deque([(0., 0.)] * delay_ticks)
        delay = {"delay_ticks": delay_ticks} if self.line else {}
        result = await self.primary.tool("vep", action="start", bindings=bindings, step_s=step_s, **delay)
        self.primary.epoch = result["epoch"]
        if self.line:
            self.ends = [bindings[0]["part"], peer_part]
            other = await self.peer.tool("vep", action="start", step_s=step_s,
                                         bindings=[dict(bindings[0], part=peer_part)], **delay)
            self.peer.epoch = other["epoch"]
        self.epoch, self.tick = secrets.token_hex(16), 0
        self.max_batch = min(128, 512 // len(bindings), delay_ticks or 128)
        return dict(epoch=self.epoch, tick=0, step_s=result["step_s"], max_batch=self.max_batch)

    async def advance(self, inputs):
        async def solve(solver, values):
            r = await solver.tool("vep", action="step", epoch=solver.epoch, tick=self.tick, inputs=values)
            if r["epoch"] != solver.epoch or r["tick"] != self.tick + 1:
                raise ValueError("MCP clocks disagree")
            return r

        if self.line:
            a, b = self.line[0]
            # The two incident waves are known before either solver is advanced.
            # The peer is always private. Commit it first so a failed peer
            # cannot display a spurious sample on an attached primary.
            right = await solve(self.peer, [{"part": self.ends[1], "a_V": b}])
            left = await solve(self.primary, [{"part": self.ends[0], "a_V": a}])
            if left["time_s"] != right["time_s"]:
                raise ValueError("MCP clocks disagree")
            self.line.popleft()
            self.line.append((right["samples"][0]["b_V"], left["samples"][0]["b_V"]))
            left["peer_samples"] = right["samples"]
        else:
            left = await solve(self.primary, inputs)
        self.tick += 1
        return dict(left, epoch=self.epoch)

    async def request(self, req, can_write):
        async with self.lock:
            action = req.get("action")
            if self.failed:
                raise ValueError("solver unavailable, restart the gateway")
            if self.epoch and self.primary.project is None:
                # An attached user may have stopped the clock or edited the
                # document. Do not serve cached replies for a replaced clock.
                state = await self.primary.tool("vep", action="status")
                if state.get("epoch") != self.primary.epoch or state.get("tick") != self.tick:
                    await self.stop()
            if action == "status":
                return dict(epoch=self.epoch, tick=self.tick, paused=self.paused)
            if not can_write:
                raise ValueError("read only")
            if action == "list":
                ports = dict(ports=await self.primary.ports())
                if self.peer:
                    ports["peer_ports"] = await self.peer.ports()
                return ports
            if action != "start" and (not self.epoch or req.get("epoch") != self.epoch):
                raise ValueError("inactive epoch")
            if action in ("pause", "resume"):
                try:
                    for solver in ([self.primary, self.peer] if self.line else [self.primary]):
                        await solver.tool("vep", action=action, epoch=solver.epoch)
                except BaseException:
                    await self.stop()
                    raise
                self.paused = action == "pause"
                return dict(tick=self.tick, paused=self.paused)
            if action == "stop":
                await self.stop()
                return {"stopped": True}
            if action == "step":
                request_key = json.dumps(req, sort_keys=True, allow_nan=False)
                if self.last and request_key == self.last[0]:
                    return self.last[1]
                if self.paused or type(req.get("tick")) is not int or req["tick"] != self.tick:
                    raise ValueError("paused or unexpected tick")
                rows = req.get("rows", [[]])
                if (set(req) - {"action", "epoch", "tick", "rows"} or not isinstance(rows, list)
                        or not 1 <= len(rows) <= self.max_batch
                        or any(not isinstance(r, list) or (self.line and r) for r in rows)):
                    raise ValueError("invalid batch")
            elif action != "start" or self.epoch:
                raise ValueError("unknown action or already running")
            try:
                if action == "start":
                    result = await self.start(**{k: v for k, v in req.items() if k != "action"})
                else:
                    frames = [await self.advance(row) for row in rows]
                    result = dict(epoch=self.epoch, tick=self.tick, frames=frames)
                    self.last = request_key, result
                if self.record:
                    self.record.write(json.dumps([req, result], allow_nan=False) + "\n")
                    self.record.flush()
                if action == "step":
                    for queue in self.listeners:
                        if queue.full():
                            queue.get_nowait()
                        queue.put_nowait(result)
                return result
            except BaseException:
                await self.stop()
                raise
