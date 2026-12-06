#!/usr/bin/env python3
"""Build the fake-hook unit against the existing Linux Unix Makefiles app build."""
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

from standalone import isolated_env


def main(build):
    test = Path(__file__).with_name("session_hooks.cpp").resolve()
    compile_db = json.loads((build / "compile_commands.json").read_text())
    entry = next(e for e in compile_db if Path(e["file"]).name == "mcp.cpp")
    link = shlex.split((build / "CMakeFiles/designElectronics.dir/link.txt").read_text())
    with tempfile.TemporaryDirectory(prefix="pv-t03-hooks-") as temp:
        root = Path(temp)
        env = isolated_env(root)
        obj, exe = root / "session_hooks.o", root / "session_hooks"
        compile_cmd = shlex.split(entry["command"])
        compile_cmd[compile_cmd.index("-o") + 1] = str(obj)
        compile_cmd[compile_cmd.index("-c") + 1] = str(test)
        subprocess.run(compile_cmd, cwd=entry["directory"], env=env, check=True, timeout=60)
        main_obj = next(arg for arg in link if arg.endswith("/src/main.cpp.o"))
        link[link.index(main_obj)] = str(obj)
        link[link.index("-o") + 1] = str(exe)
        subprocess.run(link, cwd=build, env=env, check=True, timeout=60)
        paths = []
        for title in ("First replacement", "Second replacement"):
            path = root / f"{title}.dez"
            path.write_text(json.dumps({"format": "designElectronics", "version": 3, "title": title,
                                        "parts": [], "wires": []}), encoding="utf-8")
            paths.append(path)
        return subprocess.run([exe, root / "missing" / "design.dez", *paths],
                              cwd=root, env=env, timeout=15).returncode


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve()))
