#!/usr/bin/env python3
"""Build and run the T14C operation-recovery test against a native build.

Links the test against the application's own build objects (a Unix Makefiles
build with CMAKE_EXPORT_COMPILE_COMMANDS=ON), exactly like the T14A in-process
runner, without opening SDL or a network socket:

    python3 -B tests/operation_recovery/run.py build-t14c

The live GUI + bridge evidence is separate:
    python3 -B tests/operation_recovery/live_session.py build-t14c/designElectronics
"""
import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


def isolated_env(root):
    """Per-run XDG/data roots. The caller's HOME is kept (repository rule)."""
    root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env.update({"LC_ALL": "C.UTF-8", "TZ": "UTC", "SDL_VIDEO_DRIVER": "dummy"})
    for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR", "DE_HISTORY_DIR",
                "DE_PARTS_DIR", "DE_LIVE_DIR"):
        path = root / key.lower()
        path.mkdir(mode=0o700, exist_ok=True)
        env[key] = str(path)
    for key in ("PV_DATA_DIR", "PV_DOCUMENT_OPERATIONS_DIR", "DE_NO_LIVE"):
        env.pop(key, None)
    return env


def main(build):
    test = Path(__file__).with_name("recovery_test.cpp").resolve()
    compile_db = json.loads((build / "compile_commands.json").read_text())
    entry = next(e for e in compile_db if Path(e["file"]).name == "mcp.cpp")
    link = shlex.split((build / "CMakeFiles/designElectronics.dir/link.txt").read_text())
    with tempfile.TemporaryDirectory(prefix="pv-t14c-recovery-") as temp:
        root = Path(temp)
        env = isolated_env(root / "data")
        obj, exe = root / "recovery_test.o", root / "recovery_test"
        compile_cmd = shlex.split(entry["command"])
        compile_cmd[compile_cmd.index("-o") + 1] = str(obj)
        compile_cmd[compile_cmd.index("-c") + 1] = str(test)
        subprocess.run(compile_cmd, cwd=entry["directory"], env=env, check=True, timeout=300)
        main_obj = next(arg for arg in link if arg.endswith("/src/main.cpp.o"))
        link[link.index(main_obj)] = str(obj)
        link[link.index("-o") + 1] = str(exe)
        subprocess.run(link, cwd=build, env=env, check=True, timeout=300)
        result = subprocess.run([exe], cwd=root, env=env, capture_output=True, text=True, timeout=300)
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
