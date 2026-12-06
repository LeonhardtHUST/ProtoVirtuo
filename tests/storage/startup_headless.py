#!/usr/bin/env python3
"""WSL2/Linux Xvfb smoke for the actual editable desktop storage bootstrap."""
import argparse
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "harness" / "gui"))
from native_lifecycle import NativeRun


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def probe(binary, out, revision):
    xvfb = shutil.which("xvfb-run")
    env = shutil.which("env")
    check(xvfb and env, "xvfb-run and env are required")
    for mode in ("default", "override", "pending", "invalid", "screenshot"):
        run = NativeRun(out / mode, revision=revision)
        prefs = run.root / "data" / "designElectronics" / "designElectronics"
        legacy = prefs / "parts" / "legacy-startup-sentinel.dezpart"
        legacy.parent.mkdir(parents=True)
        legacy.write_text("not a part", encoding="utf-8")
        requested = run.root / "pv-data"
        default_index = prefs / "data" / "index.v1.json"
        settings = prefs / "data-root.v1.json"
        autosave = prefs / "autosave.dez"
        old_autosave = b'{"autosaveDirty":true,"sentinel":"do not overwrite"}'
        autosave.write_bytes(old_autosave)
        pending = run.root / "unreviewed-root"
        if mode == "pending":
            settings.write_text(json.dumps({"version": 1, "effective_data_root": None,
                                            "pending_data_root": str(pending)}), encoding="utf-8")
            before_settings = settings.read_bytes()
        env_args = [env, "-u", "DE_PARTS_DIR"]
        if mode in ("default", "pending"):
            env_args += ["-u", "PV_DATA_DIR"]
        elif mode == "invalid":
            env_args += ["PV_DATA_DIR=relative-override"]
        png = run.artifacts / "screen.png"
        flags = ["--screenshot", png, "--frames", "12"] if mode == "screenshot" else []
        command = [*env_args, xvfb, "-a", "-e", run.artifacts / "xvfb.log", "-s",
                   "-screen 0 1600x1000x24 -dpi 96 -nolisten tcp", binary, "--lang", "en", *flags]
        def logs():
            return "\n".join((run.artifacts / name).read_text(errors="replace")
                             for name in ("stdout.log", "stderr.log"))

        with run.launch(command, kill_timeout=5) as child:
            if mode in ("screenshot", "invalid"):
                code = child.wait_exit(timeout=35)
                check((code == 0) == (mode == "screenshot"), f"{mode}: unexpected exit {code}")
            else:
                child.wait_ready("desktop app initialization",
                                 lambda: "Library startup complete" in logs(),
                                 timeout=35)
        check(run.report["cleanup_status"] == "verified_no_live_members", f"{mode}: teardown not verified")
        output = logs()
        if mode in ("default", "pending", "override"):
            index_path = requested / "index.v1.json" if mode == "override" else default_index
            index = json.loads(index_path.read_text(encoding="utf-8"))
            check(isinstance(index["data_root_id"], str) and index["data_root_id"], f"{mode}: missing root identity")
            check((legacy.name in output) == (mode != "override"), f"{mode}: wrong legacy scan")
        if mode == "pending":
            check("PENDING_DATA_ROOT_REVIEW_REQUIRED" in output, "pending: no rejection diagnostic")
            check(settings.read_bytes() == before_settings and not pending.exists(), "pending: cutover changed state")
        if mode in ("override", "invalid", "screenshot"):
            check(not default_index.exists() and not settings.exists(), f"{mode}: wrote default library files")
        if mode in ("invalid", "screenshot"):
            check(not list(requested.iterdir()), f"{mode}: wrote override library files")
            check(legacy.name not in output, f"{mode}: scanned the implicit legacy directory")
        if mode == "invalid":
            check("DATA_ROOT_NOT_ABSOLUTE" in output and not (run.work / "relative-override").exists(),
                  "invalid: missing rejection or a relative store was created")
        if mode == "screenshot":
            check(png.read_bytes().startswith(b"\x89PNG\r\n\x1a\n") and "saved " + str(png) in output,
                  "screenshot: missing PNG and success receipt")
        check(legacy.read_text(encoding="utf-8") == "not a part", f"{mode}: legacy fixture changed")
        check(autosave.read_bytes() == old_autosave, f"{mode}: autosave changed")
        print(f"PASS {mode}: {run.artifacts}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--revision", required=True)
    args = parser.parse_args()
    probe(args.binary.resolve(strict=True), args.output.resolve(), args.revision)
