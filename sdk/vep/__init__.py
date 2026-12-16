"""Asynchronous VEP client. Python 3.10+, no third-party dependencies."""
import asyncio
import json
import ssl
import struct
from urllib.parse import urlsplit


MAX_FRAME = 1 << 20


def encode(data):
    payload = json.dumps(data, allow_nan=False, separators=(",", ":")).encode()
    if len(payload) > MAX_FRAME:
        raise ValueError("frame too large")
    return payload


def frame(data):
    payload = encode(data)
    return struct.pack("!I", len(payload)) + payload


async def packet(reader):
    size, = struct.unpack("!I", await reader.readexactly(4))
    if size > MAX_FRAME:
        raise ValueError("frame too large")
    return await reader.readexactly(size)


class Client:
    def __init__(self, address, token, *, cafile=None, timeout=30):
        self.url = urlsplit(address)
        self.http = self.url.scheme in ("http", "https")
        if self.url.scheme not in ("unix", "tcp", "http", "https"):
            raise ValueError("use unix://, tcp://, http:// or https://")
        if self.url.scheme in ("http", "tcp") and self.url.hostname != "127.0.0.1":
            raise ValueError("remote connections require HTTPS")
        if not token.isascii() or not token.isprintable():
            raise ValueError("invalid token")
        self.token, self.timeout = token, timeout
        self.tls = ssl.create_default_context(cafile=cafile) if self.url.scheme == "https" else None

    async def _responses(self, req):
        if self.url.scheme == "unix":
            reader, writer = await asyncio.open_unix_connection(self.url.path)
        else:
            reader, writer = await asyncio.open_connection(
                self.url.hostname, self.url.port, ssl=self.tls, limit=MAX_FRAME)
        try:
            if self.http:
                headers = (f"Host: {self.url.netloc}\r\nAuthorization: Bearer {self.token}\r\n"
                           "Connection: close\r\n")
                if req["action"] == "watch":
                    writer.write(f"GET /vep/1/samples HTTP/1.1\r\n{headers}\r\n".encode())
                else:
                    payload = encode(req)
                    writer.write((f"POST /vep/1 HTTP/1.1\r\n{headers}Content-Type: application/json\r\n"
                                  f"Content-Length: {len(payload)}\r\n\r\n").encode() + payload)
                head = await reader.readuntil(b"\r\n\r\n")
                if not head.startswith(b"HTTP/1.1 200 "):
                    raise ValueError("HTTP request rejected")
            else:
                writer.write(frame(dict(version=1, token=self.token, request=req)))
            await writer.drain()
            while True:
                payload = await reader.readline() if self.http else await packet(reader)
                if not payload:
                    raise ConnectionError("stream closed without a stop")
                message = json.loads(payload)
                if "error" in message:
                    raise ValueError(message["error"])
                if message.get("end"):
                    return
                yield message["result"]
        finally:
            writer.close()
            await writer.wait_closed()

    async def call(self, action, **params):
        stream = self._responses(dict(action=action, **params))
        try:
            return await asyncio.wait_for(anext(stream), self.timeout)
        finally:
            await stream.aclose()

    async def samples(self):
        """Yield a ready marker followed by committed batches. Inspect 'gap' on overflow."""
        stream = self._responses({"action": "watch"})
        try:
            yield await asyncio.wait_for(anext(stream), self.timeout)
            async for batch in stream:
                yield batch
        finally:
            await stream.aclose()

    async def replay(self, path):
        """Apply a captured session to fresh projects. Fail on the first divergent window."""
        epoch = None
        try:
            with open(path, encoding="utf-8") as recording:
                for line in recording:
                    req, expected = json.loads(line)
                    if req["action"] == "start":
                        if epoch:
                            await self.call("stop", epoch=epoch)
                        actual = await self.call(**req)
                        epoch = actual["epoch"]
                    elif req["action"] == "step" and epoch:
                        actual = await self.call(**dict(req, epoch=epoch))
                    else:
                        raise ValueError("invalid recording")
                    expected["epoch"] = epoch
                    for sample in expected.get("frames", []):
                        sample["epoch"] = epoch
                    if actual != expected:
                        raise ValueError(f"replay diverged at tick {actual['tick']}")
            if not epoch:
                raise ValueError("empty recording")
            return actual["tick"]
        finally:
            if epoch:
                await self.call("stop", epoch=epoch)
