"""Black-box gateway test. Usage: python3 -B sdk/vep/test_vep.py /path/to/ProtoVirtuo"""
import asyncio
from contextlib import asynccontextmanager
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from vep import Client, frame, packet
from vep.gateway import Gateway
from vep.solver import Circuit, Solver
from vep.projects import make_project


@asynccontextmanager
async def gateway(root, exe, project, *extra):
    env = dict(os.environ, PYTHONPATH=str(Path(__file__).resolve().parents[1]),
               VEP_TOKEN=secrets.token_hex(24), VEP_READ_TOKEN=secrets.token_hex(24))
    p = await asyncio.create_subprocess_exec(
        sys.executable, "-B", "-m", "vep.gateway", "--binary", exe,
        "--project", str(root / f"{project}.pvt"), *map(str, extra),
        stdout=asyncio.subprocess.PIPE, cwd=root, env=env)
    try:
        endpoints = json.loads(await asyncio.wait_for(p.stdout.readline(), 30))
        yield endpoints, env["VEP_TOKEN"], env["VEP_READ_TOKEN"]
    finally:
        if p.returncode is None:
            if os.name == "nt":
                p.terminate()
            else:
                p.send_signal(signal.SIGINT)
        try:
            await asyncio.wait_for(p.wait(), 10)
        except asyncio.TimeoutError:
            p.kill()
            await p.wait()
            raise
        if os.name != "nt":
            assert p.returncode == 0, p.returncode


async def reject(awaitable):
    try:
        await awaitable
    except ValueError:
        return
    raise AssertionError("expected rejection")


def near(value, target, tol=1e-6):
    assert abs(value - target) <= tol, (value, target)


def reference(root):
    # Sample mid-window, away from discontinuities in the ideal delayed step.
    if not shutil.which("ngspice"):
        print("NOT_RUN independent reference (ngspice unavailable)")
        return None
    path = root / "reference.cir"
    path.write_text("""Matched transmission line
V1 src 0 PULSE(0 5 0 1n 1n 100u 200u)
Rsrc src a 50
T1 a 0 b 0 Z0=50 TD=10u
Rload b 0 50
.tran 0.05u 31u
.control
run
wrdata line.dat v(a) v(b) i(V1)
quit
.endc
.end
""", encoding="ascii")
    subprocess.run(["ngspice", "-n", "-b", path.name], cwd=root, check=True,
                   timeout=20, capture_output=True)
    readings = [list(map(float, row.split())) for row in (root / "line.dat").read_text().splitlines()]
    return [min(readings, key=lambda r: abs(r[0] - (tick + .5) * 1e-6)) for tick in range(30)]


async def pair(root, exe, ids, peer, reflection):
    oracle = reference(root) if peer == "load" else None
    energy = 0.
    history = [0.] * 10
    capture = root / (peer + ".ndjson")
    args = ["--peer", root / f"{peer}.pvt", "--tcp", 0, "--http", 0, "--record", capture]
    if os.name != "nt":
        args.extend(["--unix", root / "wire.sock"])
    async with gateway(root, exe, "source", *args) as (addresses, token, reader_token):
        http = Client(addresses[-1], token)
        driver = Client(addresses[0], token)
        reader = Client(addresses[-2], reader_token)
        await reject(Client(addresses[-1], "invalid").call("list"))
        await reject(reader.call("start"))
        ports = await driver.call("list")
        assert ports["ports"][0]["part"] == ids["source"]
        assert ports["peer_ports"][0]["part"] == ids[peer]
        config = dict(bindings=[dict(part=ids["source"], mode="line", resistance_ohm=50)],
                      step_s=1e-6, peer_part=ids[peer], delay_ticks=10)
        session = await http.call("start", **config)
        await reject(driver.call("start", **config))
        epoch = session["epoch"]
        stream = reader.samples()
        assert (await anext(stream))["ready"]
        await reject(reader.call("stop", epoch=epoch))
        await reject(driver.call("step", epoch="old", tick=0))
        await reject(driver.call("step", epoch=epoch, tick=1))
        await reject(driver.call("step", epoch=epoch, tick=0, rows=[[]] * 11))
        await driver.call("pause", epoch=epoch)
        await reject(driver.call("step", epoch=epoch, tick=0))
        await http.call("resume", epoch=epoch)
        for tick in (0, 10, 20):
            batch = await driver.call("step", epoch=epoch, tick=tick, rows=[[]] * 10)
            assert batch == await http.call("step", epoch=epoch, tick=tick, rows=[[]] * 10)
            await reject(driver.call("step", epoch=epoch, tick=tick))
            assert await anext(stream) == dict(batch, gap=0)
            for offset, f in enumerate(batch["frames"]):
                assert f["tick"] == tick + offset + 1
                near(f["time_s"], f["tick"] * 1e-6, 1e-12)
                a, b = f["samples"][0], f["peer_samples"][0]
                if oracle:
                    t, va, _, vb, _, current = oracle[tick + offset]
                    near(t, (tick + offset + .5) * 1e-6, 5e-8)
                    near(a["v_V"], va)
                    near(b["v_V"], vb)
                    near(a["i_A"], -current, 1e-9)
                energy += 1e-6 * (a["v_V"] * a["i_A"] + b["v_V"] * b["i_A"])
                history.pop(0)
                history.append(1e-6 * (a["b_V"]**2 + b["b_V"]**2) / 200)
                near(energy, sum(history), 1e-16)
                near(a["b_V"], 5)
                near(a["v_V"], 2.5 * (1 + (reflection if tick >= 20 else 0)))
                near(b["v_V"], 2.5 * (1 + reflection) if tick >= 10 else 0)
                near(b["i_A"], -.05 * (1 - reflection) if tick >= 10 else 0, 1e-9)
        await http.call("stop", epoch=epoch)
        assert await anext(stream, None) is None
        assert not (await reader.call("status"))["epoch"]
        assert token not in capture.read_text() and reader_token not in capture.read_text()
        assert str(root) not in capture.read_text()
    async with gateway(root, exe, "source", "--peer", root / f"{peer}.pvt", "--http", 0) as (uris, token, _):
        assert await Client(uris[0], token).replay(capture) == 30
    if oracle:
        print("PASS ngspice matched-line waveform, 30 windows")
    print(f"PASS {peer} reflection, delay, retries, roles, pause, observer stream and replay")


async def modes(root, exe, ids):
    for kind, mode in [("load", "source"), ("source", "observe"), ("twoport", "twoport")]:
        async with gateway(root, exe, kind, "--http", 0) as (uris, token, read):
            driver = Client(uris[0], token)
            part = ids[kind]
            binding = dict(part=part, mode=mode)
            inputs = []
            if mode == "source":
                binding["resistance_ohm"] = 50
                inputs.append(dict(part=part, e_V=5))
            elif mode == "twoport":
                inputs.append(dict(part=part, y_S=[.02, -.02, -.02, .02]))
            session = await driver.call("start", bindings=[binding], step_s=1e-6)
            stream = Client(uris[0], read).samples()
            assert (await anext(stream))["ready"]
            await driver.call("step", tick=0, epoch=session["epoch"], rows=[inputs])
            row = (await anext(stream))["frames"][0]["samples"][0]
            if mode == "source":
                near(row["v_V"], 2.5)
                near(row["i_A"], -.05, 1e-9)
            elif mode == "twoport":
                near(row["v_V"], 10 / 3)
                near(row["v2_V"], 5 / 3)
                near(row["i2_A"], -1 / 30, 1e-9)
            else:
                near(row["v_V"], 5)
                assert "i_A" not in row
            await reject(driver.call("step", tick=1, epoch=session["epoch"],
                                     rows=[[dict(part=part, e_V=1e10)]]))
            assert (await driver.call("status"))["epoch"] is None
            assert await anext(stream, None) is None
    async with gateway(root, exe, "load", "--allow-part", 123456, "--tcp", 0) as (uris, token, _):
        c = Client(uris[0], token)
        assert not (await c.call("list"))["ports"]
        await reject(c.call("start", bindings=[dict(part=ids["load"], mode="observe")], step_s=1e-6))
    print("PASS source, observation, passive two-port, HTTP streaming, port permissions and abort")


async def tls(root, exe):
    if not shutil.which("openssl"):
        print("NOT_RUN HTTPS (openssl unavailable)")
        return
    key, cert = root / "key.pem", root / "cert.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
    async with gateway(root, exe, "load", "--http", 0, "--key", key, "--cert", cert) as (uris, token, read):
        driver = Client(uris[0], token, cafile=cert)
        part = (await driver.call("list"))["ports"][0]["part"]
        session = await driver.call("start", step_s=1e-6, bindings=[dict(part=part, mode="observe")])
        stream = Client(uris[0], read, cafile=cert).samples()
        assert (await anext(stream))["ready"]
        await driver.call("step", epoch=session["epoch"], tick=0)
        assert (await anext(stream))["tick"] == 1
        await driver.call("stop", epoch=session["epoch"])
        assert await anext(stream, None) is None
        # Leave an attached observer and active solver for gateway shutdown.
        await driver.call("start", step_s=1e-6, bindings=[dict(part=part, mode="observe")])
        stream = Client(uris[0], read, cafile=cert).samples()
        assert (await anext(stream))["ready"]
    await stream.aclose()
    print("PASS HTTPS stream with certificate verification")


async def slow_observer(root, exe, port):
    # Hold the consumer at its ready marker to exercise overflow deterministically.
    stream = asyncio.StreamReader()
    pending = frame({"tick": 1}) + frame({"tick": 2})
    for byte in pending:
        stream.feed_data(bytes([byte]))
    assert [json.loads(await packet(stream))["tick"] for _ in range(2)] == [1, 2]
    solver = Solver(exe, root / "load.pvt")
    c = Circuit(solver)
    gateway = Gateway(c, secrets.token_hex(24))
    ready, unblock, received = asyncio.Event(), asyncio.Event(), asyncio.Queue()

    async def send(msg):
        if msg.get("result", {}).get("ready"):
            ready.set()
            await unblock.wait()
        else:
            await received.put(msg)

    try:
        await solver.open()
        await c.start([dict(part=port, mode="observe")], 1e-6)
        watching = asyncio.create_task(gateway.watch(stream, send))
        await asyncio.wait_for(ready.wait(), 3)
        for tick in range(7):
            await c.request(dict(action="step", tick=tick, epoch=c.epoch), True)
        unblock.set()
        for tick in range(4, 8):
            event = (await asyncio.wait_for(received.get(), 3))["result"]
            assert event["tick"] == tick and event["gap"] == (3 if tick == 4 else 0)
        stream.feed_eof()
        await asyncio.wait_for(watching, 3)
        assert not c.listeners and c.tick == 7
        print("PASS split frames, bounded slow-reader gap and disconnect cleanup")
    finally:
        await solver.close()


async def run(root, exe):
    for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR", "PV_DATA_DIR",
                "PV_DOCUMENT_OPERATIONS_DIR", "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR"):
        (root / key).mkdir(mode=0o700)
        os.environ[key] = str(root / key)
    os.environ.update(DE_NO_LIVE="1", SDL_VIDEO_DRIVER="dummy")
    ids = {kind: await make_project(exe, root / f"{kind}.pvt", kind)
           for kind in ("source", "load", "twoport", "open", "short")}
    await pair(root, exe, ids, "load", 0)
    await pair(root, exe, ids, "open", (1e9 - 50) / (1e9 + 50))
    await pair(root, exe, ids, "short", -1)
    await modes(root, exe, ids)
    await slow_observer(root, exe, ids["load"])
    await tls(root, exe)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="vep-") as d:
        asyncio.run(asyncio.wait_for(run(Path(d), Path(sys.argv[1]).resolve()), 150))
