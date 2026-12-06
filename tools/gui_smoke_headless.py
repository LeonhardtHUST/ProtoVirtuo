#!/usr/bin/env python3
"""Bounded SDL3/Xvfb rendering smoke checks; interaction/visual review is separate."""
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zlib


class RunCancelled(Exception):
    pass


def png_probe(path):
    """Check PNG structure and decoded scanline size, without judging UI content."""
    if not path.is_file() or not 32 <= path.stat().st_size <= 32 * 1024 * 1024:
        raise ValueError("missing, empty or oversized PNG")
    raw = path.read_bytes()
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("invalid PNG signature")
    pos, chunks, compressed, info = 8, [], bytearray(), None
    while pos < len(raw):
        if len(raw) - pos < 12:
            raise ValueError("truncated PNG chunk")
        size = struct.unpack(">I", raw[pos:pos + 4])[0]
        kind = raw[pos + 4:pos + 8]
        end = pos + 12 + size
        if end > len(raw):
            raise ValueError("PNG chunk exceeds file")
        body = raw[pos + 8:pos + 8 + size]
        crc = struct.unpack(">I", raw[pos + 8 + size:end])[0]
        if zlib.crc32(kind + body) & 0xffffffff != crc:
            raise ValueError("PNG chunk CRC mismatch")
        chunks.append(kind)
        if kind == b"IHDR":
            if info is not None or size != 13 or len(chunks) != 1:
                raise ValueError("invalid IHDR")
            info = struct.unpack(">IIBBBBB", body)
        elif kind == b"IDAT":
            compressed.extend(body)
        pos = end
        if kind == b"IEND":
            if size or pos != len(raw):
                raise ValueError("invalid IEND or trailing data")
            break
    if not info or not compressed or chunks[-1] != b"IEND":
        raise ValueError("incomplete PNG")
    width, height, depth, color, compression, filtering, interlace = info
    if (width, height) != (1280, 800):
        raise ValueError(f"unexpected image size {width}x{height}")
    # SDL screenshots use non-interlaced 8-bit pixels; flag a changed encoding explicitly.
    if depth != 8 or color not in (0, 2, 3, 4, 6) or compression or filtering or interlace:
        raise ValueError("unsupported screenshot PNG encoding; inspect before changing gate")
    if color == 3 and b"PLTE" not in chunks:
        raise ValueError("indexed PNG lacks palette")
    stride = width * {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color] + 1
    expected = height * stride
    decoder = zlib.decompressobj()
    decoded = decoder.decompress(bytes(compressed), expected + 1)
    if not decoder.eof or decoder.unused_data or decoder.unconsumed_tail or len(decoded) != expected:
        raise ValueError("incomplete or oversized PNG scanline stream")
    if any(decoded[row * stride] > 4 for row in range(height)):
        raise ValueError("invalid PNG scanline filter")
    return {"width": width, "height": height, "png_structure_and_stream": "passed"}


def stop_group(pid, sig):
    try:
        os.killpg(pid, sig)
    except ProcessLookupError:
        pass


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path)
    parser.add_argument("--out", type=Path, default=Path("artifacts/gui-headless"))
    parser.add_argument("--preflight", action="store_true")
    args = parser.parse_args()
    required = {name: shutil.which(name) for name in ("xvfb-run", "Xvfb", "xauth")}
    binary = args.binary.resolve() if args.binary else None
    missing = [name for name, value in required.items() if not value]
    if binary is not None and not (binary.is_file() and os.access(binary, os.X_OK)):
        missing.append("executable binary")
    environment = {
        "system": platform.system(), "kernel": platform.release(),
        "os_release": Path("/etc/os-release").read_text() if Path("/etc/os-release").is_file() else None,
        "wsl_kernel_hint": "microsoft" in platform.release().lower(),
        "tools": required, "binary": str(binary) if binary else None,
        "requested_video_driver": "x11", "requested_renderer": "software",
        "actual_video_driver": "not_reported", "actual_renderer": "not_reported",
    }
    if platform.system() != "Linux":
        missing.append("Linux execution environment")
    if args.preflight or missing or binary is None:
        status = "blocked" if missing or (binary is None and not args.preflight) else "preflight_passed"
        print(json.dumps({"status": status, "environment": environment, "missing": missing,
                          "application_gui_executed": False,
                          "note": "A normal run requires --binary; preflight does not test the GUI."},
                         ensure_ascii=False, indent=2))
        return 2 if status == "blocked" else 0

    args.out.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix="run-", dir=str(args.out.resolve())))
    cases = [
        ("breadboard-default", ["--view", "bb", "--lang", "en"]),
        ("schematic-example", ["--example", "0", "--view", "sch", "--lang", "en"]),
        ("pcb-example", ["--example", "0", "--view", "pcb", "--lang", "en"]),
        ("settings-zh", ["--sheet", "settings", "--view", "bb", "--lang", "zh-CN"]),
    ]
    report = {"scope": "rendering_smoke_only", "status": "running", "environment": environment,
              "ui_interaction": "not_run", "visual_content_review": "not_run", "cases": []}
    cancellation = {"signal": None}

    def request_cancel(signum, _frame):
        cancellation["signal"] = cancellation["signal"] or signum

    signal.signal(signal.SIGINT, request_cancel)
    signal.signal(signal.SIGTERM, request_cancel)

    def save_report():
        (run / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")

    save_report()
    for case_id, flags in cases:
        if cancellation["signal"]:
            break
        case = run / case_id
        case.mkdir()
        env = os.environ.copy()
        for key in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "SDL_VIDEODRIVER", "SDL_AUDIODRIVER"):
            env.pop(key, None)
        for key in tuple(env):
            if key.startswith("PV_") and key.endswith(("_DIR", "_ROOT", "_PATH")):
                env.pop(key)
        overrides = {"XDG_DATA_HOME": "data", "XDG_CONFIG_HOME": "config",
                          "XDG_CACHE_HOME": "cache", "XDG_RUNTIME_DIR": "runtime",
                          "DE_HISTORY_DIR": "history", "DE_PARTS_DIR": "parts",
                          "DE_LIVE_DIR": "live", "PV_DATA_DIR": "pv-data"}
        for key, name in overrides.items():
            target = case / name
            target.mkdir(mode=0o700)
            env[key] = str(target)
        env.update(SDL_VIDEO_DRIVER="x11", SDL_RENDER_DRIVER="software", SDL_AUDIO_DRIVER="dummy", DE_NO_LIVE="1")
        png = case / "screen.png"
        command = [required["xvfb-run"], "-a", "-e", str(case / "xvfb.log"), "-s",
                   "-screen 0 1600x1000x24 -dpi 96 -nolisten tcp", str(binary),
                   "--screenshot", str(png), "--size", "1280x800", "--font-size", "14",
                   "--frames", "12", *flags]
        result = {"id": case_id, "command": command, "deadline_seconds": 45, "status": "running",
                  "exit_code": None, "artifacts_dir": str(case), "data_root_assertion": "pending_T00",
                  "requested_path_overrides": {key: env[key] for key in overrides}}
        report["cases"].append(result)
        started = time.monotonic()
        proc = None
        try:
            with (case / "stdout.log").open("wb") as stdout, (case / "stderr.log").open("wb") as stderr:
                proc = subprocess.Popen(command, env=env, stdout=stdout, stderr=stderr, start_new_session=True)
                deadline = time.monotonic() + 45
                while True:
                    if cancellation["signal"]:
                        raise RunCancelled(f"received signal {cancellation['signal']}")
                    remaining = deadline - time.monotonic()
                    if remaining <= 0:
                        raise RuntimeError("45-second deadline exceeded")
                    try:
                        result["exit_code"] = proc.wait(timeout=min(0.25, remaining))
                        break
                    except subprocess.TimeoutExpired:
                        continue
            if result["exit_code"] != 0:
                raise RuntimeError(f"process exit {result['exit_code']}")
            output = (case / "stdout.log").read_text(errors="replace")
            errors = (case / "stderr.log").read_text(errors="replace")
            if re.search(r"TTF_Init failed|Font [^\r\n]*not found|using debug font", output + "\n" + errors):
                raise RuntimeError("font initialization/resource failure logged")
            result["font_error_log_check"] = "passed"
            if "FAILED " in output or "saved " + str(png) not in output:
                raise RuntimeError("screenshot success receipt missing or failure logged")
            result["image"] = png_probe(png)
            result["status"] = "render_smoke_passed"
        except RunCancelled as exc:
            result.update(status="cancelled", error=str(exc))
        except Exception as exc:
            result.update(status="failed", error=str(exc))
        finally:
            if proc is not None:
                stop_group(proc.pid, signal.SIGTERM)
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    pass
                stop_group(proc.pid, signal.SIGKILL)
                if proc.poll() is None:
                    proc.wait(timeout=3)
            result["duration_seconds"] = round(time.monotonic() - started, 3)
            save_report()
        print(f"{case_id}: {result['status']}", flush=True)
    passed = len(report["cases"]) == len(cases) and all(item["status"] == "render_smoke_passed" for item in report["cases"])
    report["status"] = "cancelled" if cancellation["signal"] else "render_smoke_passed" if passed else "failed"
    report["cancel_signal"] = cancellation["signal"]
    save_report()
    print("REPORT=" + str(run / "report.json"))
    return 128 + cancellation["signal"] if cancellation["signal"] else 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
