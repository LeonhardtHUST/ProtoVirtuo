#!/usr/bin/env python3
"""Build and run the T14A in-process command-service test.

Links the test against the application's existing build objects (Ninja or Unix Makefiles
with CMAKE_EXPORT_COMPILE_COMMANDS=ON), without opening SDL or a network socket:

    python3 -B tests/mcp_contract/run.py build

The black-box protocol test is separate:
    python3 -B tests/mcp_contract/contract.py build/ProtoVirtuo
"""
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from contract import isolated_env


def main(build):
    test = Path(__file__).with_name("command_service_test.cpp").resolve()
    compile_db = json.loads((build / "compile_commands.json").read_text())
    entry = next(e for e in compile_db if Path(e["file"]).name == "mcp.cpp")
    if (build / "build.ninja").is_file():
        commands = subprocess.check_output(["ninja", "-t", "commands", "ProtoVirtuo"], cwd=build, text=True)
        # CMake surrounds the Ninja link command with setup and asset copies.
        link = next(shlex.split(cmd) for cmd in commands.splitlines()[-1].split(" && ")
                    if "src/main.cpp.o" in cmd and "-o ProtoVirtuo" in cmd)
    else:
        link = shlex.split((build / "CMakeFiles/ProtoVirtuo.dir/link.txt").read_text())
    with tempfile.TemporaryDirectory(prefix="pv-t14a-contract-") as temp:
        root = Path(temp)
        env = isolated_env(root / "data", strict=False)
        obj, exe = root / "command_service_test.o", root / "command_service_test"
        compile_cmd = shlex.split(entry["command"])
        compile_cmd[compile_cmd.index("-o") + 1] = str(obj)
        compile_cmd[compile_cmd.index("-c") + 1] = str(test)
        subprocess.run(compile_cmd, cwd=entry["directory"], env=env, check=True, timeout=180)
        main_obj = next(arg for arg in link if arg.endswith("/src/main.cpp.o"))
        link[link.index(main_obj)] = str(obj)
        link[link.index("-o") + 1] = str(exe)
        subprocess.run(link, cwd=build, env=env, check=True, timeout=180)
        result = subprocess.run([exe], cwd=root, env=env, capture_output=True, text=True, timeout=120)
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
        return result.returncode


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
