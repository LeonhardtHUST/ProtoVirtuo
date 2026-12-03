#!/usr/bin/env python3
"""Link the baseline probe against an already-built Unix Makefiles app (no source edits)."""
import argparse
import json
from pathlib import Path
import shlex
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('build', type=Path)
p.add_argument('output', type=Path)
p.add_argument('--legacy', action='store_true', help='compile against pre-netLabels 0.8.7 headers')
a = p.parse_args()
build, output = a.build.resolve(), a.output.resolve()
main, = (x for x in json.loads((build / 'compile_commands.json').read_text())
         if x['file'].endswith('/src/main.cpp'))
cwd = Path(main['directory'])
cmd = shlex.split(main['command'])
obj = (cwd / cmd[cmd.index('-o') + 1]).resolve()
new_obj = output.with_suffix('.o')
cmd[cmd.index('-o') + 1] = str(new_obj)
cmd[cmd.index(main['file'])] = str(Path(__file__).resolve().with_name('probe.cpp'))
if a.legacy:
    cmd.insert(1, '-DBASELINE_LEGACY')
subprocess.run(cmd, cwd=cwd, check=True)
cmd = shlex.split((build / 'CMakeFiles/designElectronics.dir/link.txt').read_text())
old_index, = (i for i, arg in enumerate(cmd) if arg.endswith('main.cpp.o') and (build / arg).resolve() == obj)
cmd[old_index] = str(new_obj)
cmd[cmd.index('-o') + 1] = str(output)
subprocess.run(cmd, cwd=build, check=True)
