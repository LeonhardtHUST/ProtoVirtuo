#!/usr/bin/env python3
"""End-to-end CLI test for the Fritzing importer.

Builds a synthetic .fzpz, imports it as a new part, then applies its look to a
resistor in a copy of an example design and checks the saved project:

    python3 tests/fritzing/import_cli_test.py <binary> <source-dir>
"""
import json
import os
import subprocess
import sys
import tempfile
import zipfile

exe = os.path.abspath(sys.argv[1])
root = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else ".")
scratch = tempfile.mkdtemp(prefix="pv-fritzing-import-")
env = dict(os.environ, HOME=scratch, XDG_DATA_HOME=scratch + "/d", XDG_CONFIG_HOME=scratch + "/c",
           XDG_CACHE_HOME=scratch + "/k", PV_DATA_DIR=scratch + "/p", DE_LIVE_DIR=scratch + "/i",
           SDL_VIDEO_DRIVER="dummy")

fzp = """<?xml version="1.0" encoding="UTF-8"?>
<module moduleId="test.artwork" fritzingVersion="1.0.0">
  <title>Test Artwork Resistor</title>
  <author>Test Author</author>
  <label>R</label>
  <description>Artwork used by the CLI test</description>
  <views><breadboardView><layers image="breadboard/test.svg"/></breadboardView></views>
  <connectors>
    <connector id="c0" name="Pin 0"><views><breadboardView><p svgId="conn0" layer="breadboard"/></breadboardView></views></connector>
    <connector id="c1" name="Pin 1"><views><breadboardView><p svgId="conn1" layer="breadboard"/></breadboardView></views></connector>
  </connectors>
</module>
"""
svg = """<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="80" viewBox="0 0 200 80">
  <rect x="10" y="10" width="180" height="60" rx="12" fill="#2e7d32" stroke="#1b5e20" stroke-width="3"/>
  <rect id="conn0" x="0" y="30" width="20" height="20" fill="#cfcfcf"/>
  <rect id="conn1" x="180" y="30" width="20" height="20" fill="#cfcfcf"/>
</svg>
"""
fzpz = os.path.join(scratch, "test.fzpz")
with zipfile.ZipFile(fzpz, "w", zipfile.ZIP_STORED) as z:
    z.writestr("part.fzp", fzp)
    z.writestr("svg.breadboard.test.svg", svg)

# A second fixture whose fill needs a hole (two subpaths): the converter must
# triangulate it into MESH, which in turn makes a .dezpart model version 3.
mesh_svg = """<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="200" height="80" viewBox="0 0 200 80">
  <path d="M10 10 L190 10 L190 70 L10 70 Z M60 30 L140 30 L140 50 L60 50 Z" fill="#2e7d32" fill-rule="evenodd"/>
  <rect id="conn0" x="0" y="30" width="20" height="20" fill="#cfcfcf"/>
  <rect id="conn1" x="180" y="30" width="20" height="20" fill="#cfcfcf"/>
</svg>
"""
mesh_fzpz = os.path.join(scratch, "mesh.fzpz")
with zipfile.ZipFile(mesh_fzpz, "w", zipfile.ZIP_STORED) as z:
    z.writestr("part.fzp", fzp.replace("test.artwork", "test.mesh"))
    z.writestr("svg.breadboard.test.svg", mesh_svg)

fails = []


def check(ok, msg):
    print(("  [ ok ] " if ok else "  [FAIL] ") + msg)
    if not ok:
        fails.append(msg)


def run(*args):
    return subprocess.run([exe, "--import-fritzing", fzpz, *args], capture_output=True, text=True, env=env, timeout=120)


# 1. import as a new part
new_dez = os.path.join(scratch, "new-part.dez")
r = run("--out", new_dez)
check(r.returncode == 0 and os.path.isfile(new_dez), "import as a new part writes a .dez: " + r.stderr.strip()[:200])
if os.path.isfile(new_dez):
    d = json.load(open(new_dez))
    types = [r["document"]["part"]["type"] for r in d["resources"]]
    check(any(t.startswith("fz_") for t in types), "the new part is a document resource (" + ", ".join(types) + ")")
    check(d["version"] == 4, "a new part without a look stays project version 4")

# 2. apply the artwork to a resistor in an example design
example = os.path.join(root, "examples", "LED_with_battery.dez")
look_dez = os.path.join(scratch, "look.dez")
r = run("--in", example, "--as-look", "--select", "R1", "--out", look_dez)
check(r.returncode == 0 and os.path.isfile(look_dez), "look application writes a .dez: " + r.stderr.strip()[:200])
if os.path.isfile(look_dez):
    d = json.load(open(look_dez))
    kinds = [r["document"]["variant"].get("kind", "resolved") for r in d["resources"]]
    check("derived" in kinds, "the closure carries a derived resource (" + ", ".join(kinds) + ")")
    check(d["version"] == 5, "a design with a look is written as project version 5")
    derived = [r for r in d["resources"] if r["document"]["variant"].get("kind") == "derived"]
    base_ref = derived[0]["document"]["variant"]["base"]
    check(any(r["id"] == base_ref["id"] and r["content_hash"] == base_ref["content_hash"] for r in d["resources"]),
          "the base definition is saved beside the look")
    r1 = next(p for p in d["parts"] if p["label"] == "R1")
    check(r1["definition"]["id"] == derived[0]["id"], "R1 is bound to the derived definition")

# 3. install the imported part in the user library
parts_dir = os.path.join(scratch, "parts")
os.makedirs(parts_dir, exist_ok=True)
env_parts = dict(env, DE_PARTS_DIR=parts_dir)
r = subprocess.run([exe, "--import-fritzing", fzpz, "--install", "--out", os.path.join(scratch, "installed.dez")],
                   capture_output=True, text=True, env=env_parts, timeout=120)
check(r.returncode == 0 and "installed" in r.stdout, "install writes a library model: " + r.stderr.strip()[:200])
models = [f for f in os.listdir(parts_dir) if f.endswith(".dezpart")]
check(bool(models), "a .dezpart model appears in the parts directory (" + ", ".join(models) + ")")
if models:
    model = json.load(open(os.path.join(parts_dir, models[0])))
    check(model.get("version") == 2, "a plain artwork model is .dezpart version 2")

# 4. MESH artwork makes the model version 3 so older builds reject it
r = subprocess.run([exe, "--import-fritzing", mesh_fzpz, "--install", "--out", os.path.join(scratch, "mesh.dez")],
                   capture_output=True, text=True, env=env_parts, timeout=120)
check(r.returncode == 0, "mesh artwork imports and installs: " + r.stderr.strip()[:200])
mesh_models = [f for f in os.listdir(parts_dir) if f.endswith(".dezpart")]
versions = {}
for name in mesh_models:
    m = json.load(open(os.path.join(parts_dir, name)))
    versions[name] = m.get("version")
check(3 in versions.values(), "MESH artwork is written as .dezpart version 3 (" + str(versions) + ")")

# 5. an unknown selection is refused
r = run("--in", example, "--as-look", "--select", "NOPE9", "--out", os.path.join(scratch, "nope.dez"))
check(r.returncode != 0 and "no part matched" in r.stderr, "an unmatched --select fails with a clear message")

print()
if fails:
    print(f"FAIL: {len(fails)} assertion(s) failed")
    sys.exit(1)
print("PASS: Fritzing CLI import (new part, look, version 5, base row, selection error)")
