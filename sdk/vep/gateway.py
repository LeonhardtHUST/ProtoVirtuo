"""Explicit opt-in bridge for local circuits. Serve only VEP operations."""
import argparse
import asyncio
from contextlib import AsyncExitStack
import json
import math
import os
import signal
from pathlib import Path
import secrets
import ssl

from . import MAX_FRAME, encode, frame, packet
from .solver import Circuit, Solver


def decode(data):
    def finite(text):
        value = float(text)
        if not math.isfinite(value):
            raise ValueError("non-finite number")
        return value

    result = json.loads(data.decode("utf-8"), parse_constant=finite, parse_float=finite)
    if not isinstance(result, dict):
        raise ValueError("expected a JSON object")
    return result


async def request(reader, http):
    if not http:
        wrapper = decode(await packet(reader))
        if wrapper.get("version") != 1 or not isinstance(wrapper.get("request"), dict):
            raise ValueError("expected VEP/1")
        return wrapper.get("token"), wrapper["request"]

    # One HTTP/1.1 request per connection. No pipelining or ambiguous framing.
    head = await reader.readuntil(b"\r\n\r\n")
    line, *fields = head[:-4].decode("ascii").split("\r\n")
    headers = {}
    for field in fields:
        key, value = field.split(":", 1)
        if key.lower() in headers or key.lower() == "transfer-encoding":
            raise ValueError("invalid headers")
        headers[key.lower()] = value.strip()
    auth = headers.get("authorization", "")
    if not auth.startswith("Bearer "):
        raise ValueError("missing authorization")
    if line == "GET /vep/1/samples HTTP/1.1":
        return auth[7:], {"action": "watch"}
    if line == "DELETE /vep/1 HTTP/1.1":
        return auth[7:], {"action": "stop", "epoch": headers.get("vep-epoch")}
    if line != "POST /vep/1 HTTP/1.1":
        raise ValueError("unknown method")
    length = int(headers["content-length"])
    if not 0 < length <= MAX_FRAME:
        raise ValueError("invalid length")
    return auth[7:], decode(await reader.readexactly(length))


class Gateway:
    def __init__(self, circuit, token, observer=None):
        if (not token or token == observer or any(len(t) < 24 or not t.isascii() or not t.isprintable()
                                                  for t in (token, observer) if t)):
            raise ValueError("use distinct random tokens of at least 24 characters")
        self.circuit, self.token, self.observer = circuit, token, observer
        self.writers = set()
        self.closing = False

    async def shutdown(self):
        self.closing = True
        for writer in self.writers:
            writer.close()
        async with self.circuit.lock:
            await self.circuit.stop()

    async def watch(self, reader, send):
        c = self.circuit
        queue = asyncio.Queue(maxsize=4)
        async with c.lock:
            if not c.epoch:
                raise ValueError("no running session")
            c.listeners.add(queue)
            epoch, tick = c.epoch, c.tick
        disconnect = asyncio.create_task(reader.read(1))
        try:
            await send({"result": dict(ready=True, epoch=epoch, tick=tick)})
            while True:
                update = asyncio.create_task(queue.get())
                try:
                    await asyncio.wait([disconnect, update], return_when=asyncio.FIRST_COMPLETED)
                    if disconnect.done():
                        await disconnect
                        return
                    batch = update.result()
                finally:
                    update.cancel()
                if batch is None:
                    await send({"end": True})
                    return
                gap = batch["tick"] - len(batch["frames"]) - tick
                tick = batch["tick"]
                await send({"result": dict(batch, gap=gap)})
        finally:
            disconnect.cancel()
            c.listeners.discard(queue)

    async def handle(self, reader, writer, http):
        async def send(msg):
            writer.write(encode(msg) + b"\n" if http else frame(msg))
            await asyncio.wait_for(writer.drain(), 10)

        if self.closing or len(self.writers) >= 32:
            writer.close()
            return
        self.writers.add(writer)
        try:
            try:
                token, req = await asyncio.wait_for(request(reader, http), 10)
                if not isinstance(token, str):
                    raise ValueError("missing token")
                write = secrets.compare_digest(token, self.token)
                if not write and not (self.observer and secrets.compare_digest(token, self.observer)):
                    raise ValueError("invalid token")
            except (KeyError, ValueError, TypeError, RecursionError, asyncio.LimitOverrunError):
                if http:
                    writer.write(b"HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n")
                else:
                    await send({"error": "request rejected"})
                return
            if http:
                writer.write(b"HTTP/1.1 200 OK\r\nConnection: close\r\nCache-Control: no-store\r\n"
                             b"Content-Type: application/x-ndjson\r\nX-Accel-Buffering: no\r\n\r\n")
            try:
                if req.get("action") == "watch":
                    await self.watch(reader, send)
                else:
                    result = await asyncio.wait_for(self.circuit.request(req, write), 20)
                    await send({"result": result})
            except (KeyError, ValueError, TypeError, RecursionError):
                await send({"error": "invalid request or solver rejected input"})
        except (OSError, asyncio.IncompleteReadError, asyncio.TimeoutError):
            pass
        finally:
            self.writers.discard(writer)
            writer.close()


async def serve(args):
    primary = Solver(args.binary, args.project, args.allow_part)
    peer = Solver(args.binary, args.peer, args.allow_peer) if args.peer else None
    async with AsyncExitStack() as stack:
        record = None
        if args.record:
            record = stack.enter_context(open(args.record, "x", encoding="utf-8",
                                              opener=lambda p, flags: os.open(p, flags, 0o600)))
        gateway = Gateway(Circuit(primary, peer, record), os.getenv("VEP_TOKEN"), os.getenv("VEP_READ_TOKEN"))
        for solver in (primary, peer):
            if solver:
                stack.push_async_callback(solver.close)
                await asyncio.wait_for(solver.open(), 20)
        endpoints = []
        if args.unix:
            path = Path(args.unix).absolute()
            if os.path.lexists(path):
                raise ValueError("socket path already exists")
            server = await asyncio.start_unix_server(lambda r, w: gateway.handle(r, w, False), path)
            path.chmod(0o600)
            stack.callback(path.unlink, missing_ok=True)
            await stack.enter_async_context(server)
            endpoints.append("unix://" + str(path))
        if args.tcp is not None:
            server = await asyncio.start_server(lambda r, w: gateway.handle(r, w, False),
                                                "127.0.0.1", args.tcp)
            await stack.enter_async_context(server)
            endpoints.append(f"tcp://127.0.0.1:{server.sockets[0].getsockname()[1]}")
        if args.http is not None:
            tls = None
            if args.cert:
                tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                tls.load_cert_chain(args.cert, args.key)
            server = await asyncio.start_server(lambda r, w: gateway.handle(r, w, True),
                                                args.host, args.http, ssl=tls)
            await stack.enter_async_context(server)
            scheme = "https" if tls else "http"
            endpoints.append(f"{scheme}://{args.host}:{server.sockets[0].getsockname()[1]}")
        stack.push_async_callback(gateway.shutdown)
        done = asyncio.Event()
        if os.name != "nt":
            for sig in (signal.SIGINT, signal.SIGTERM):
                asyncio.get_running_loop().add_signal_handler(sig, done.set)
        print(json.dumps(endpoints), flush=True)
        if not args.attach:
            await done.wait()
            return
        # An operator may disconnect from the desktop while no commands
        # are in flight. A passive subscriber still needs its end marker.
        while not done.is_set():
            try:
                await asyncio.wait_for(done.wait(), 1)
            except asyncio.TimeoutError:
                if gateway.circuit.listeners:
                    await asyncio.wait_for(gateway.circuit.request({"action": "status"}, False), 20)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", required=True)
    primary = parser.add_mutually_exclusive_group(required=True)
    primary.add_argument("--project")
    primary.add_argument("--attach", action="store_true")
    parser.add_argument("--peer")
    parser.add_argument("--allow-part", action="append", type=int)
    parser.add_argument("--allow-peer", action="append", type=int)
    parser.add_argument("--record")
    parser.add_argument("--unix")
    parser.add_argument("--tcp", type=int)
    parser.add_argument("--http", type=int)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--cert")
    parser.add_argument("--key")
    args = parser.parse_args()
    if not args.unix and args.tcp is None and args.http is None:
        parser.error("select at least one of --unix PATH, --tcp PORT or --http PORT")
    if bool(args.cert) != bool(args.key) or (args.host != "127.0.0.1" and not args.cert):
        parser.error("use --cert and --key together, required for non-local HTTP")
    try:
        asyncio.run(serve(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
