#!/usr/bin/env python3
"""Sample real community Fritzing parts and report how the importer handles them.

This is a network test, so it is not part of ctest. It reads the fritzing-parts
repository (CC BY-SA 3.0) through a partial git clone, builds a .fzpz per part in
a temp dir (fixtures are not committed), runs `--import-fritzing` and writes
report.md next to this script.

    git clone --depth 1 --filter=blob:none --no-checkout \
        https://github.com/fritzing/fritzing-parts.git /tmp/fzp-parts
    python3 tests/fritzing/real/fetch_and_report.py \
        --parts /tmp/fzp-parts --binary build/designElectronics
"""
import argparse
import json
import os
import re
import subprocess
import time
import tempfile
import zipfile
from pathlib import Path

PARTS = [
    ("core/SMD_resistor_0805.fzp", "SMD resistor 0805 (core)"),
    ("core/555timer.fzp", "555 timer DIP-8 (core)"),
    ("core/lcd-GDM1602K.fzp", "1602 character LCD (core)"),
    ("core/Arduino Nano3(fix).fzp", "Arduino Nano board (core)"),
    ("contrib/AM2302_Humidity_and_Temperature_Sensor__cafbd7d627e73316b9803d750df13435_50.fzp",
     "AM2302 sensor module (contrib)"),
    ("core/seeed_grove_oled_128x96.fzp", "Grove OLED 128x96 (core)"),
    ("core/TE_RELAY.fzp", "TE relay (core)"),
    ("core/potentiometer_dial_switch_5.fzp", "Potentiometer with switch (core)"),
]


def git_show(repo, path, attempts=3):
    # A partial clone fetches blobs on demand; a loaded proxy can drop one, so retry.
    for attempt in range(attempts):
        out = subprocess.run(["git", "-C", repo, "show", f"HEAD:{path}"], capture_output=True, timeout=180)
        if out.returncode == 0:
            return out.stdout
        if attempt + 1 < attempts:
            time.sleep(1.5)
    return None


def breadboard_image(fzp_text):
    # Only the breadboardView's layers matter; schematic/icon/pcb have their own.
    view = re.search(r"<breadboardView>(.*?)</breadboardView>", fzp_text, re.S)
    if not view:
        return None
    m = re.search(r"""<layers[^>]*image=["']([^"']+)["']""", view.group(1))
    if not m:
        return None
    return m.group(1).replace("\\", "/")


def find_svg(repo, part_path, image):
    name = image.rsplit("/", 1)[-1]
    candidates = [f"svg/core/breadboard/{name}", f"svg/contrib/breadboard/{name}"]
    for cand in candidates:
        data = git_show(repo, cand)
        if data:
            return cand, data
    return None, None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--parts", required=True, help="path to a fritzing-parts clone")
    ap.add_argument("--binary", required=True, help="designElectronics binary")
    ap.add_argument("--out", default=str(Path(__file__).with_name("report.md")))
    args = ap.parse_args()

    scratch = tempfile.mkdtemp(prefix="pv-fz-real-")
    env = dict(os.environ, HOME=scratch, XDG_DATA_HOME=scratch + "/d", XDG_CONFIG_HOME=scratch + "/c",
               XDG_CACHE_HOME=scratch + "/k", PV_DATA_DIR=scratch + "/p", DE_LIVE_DIR=scratch + "/i",
               SDL_VIDEO_DRIVER="dummy")
    rows = []
    for path, label in PARTS:
        fzp = git_show(args.parts, path)
        if not fzp:
            rows.append((label, path, "MISSING", "fzp not found", "", ""))
            continue
        image = breadboard_image(fzp.decode("utf-8", "replace"))
        svg_path, svg = (None, None)
        if image:
            svg_path, svg = find_svg(args.parts, path, image)
        if not svg:
            rows.append((label, path, "MISSING", f"breadboard svg for {image!r} not found", "", ""))
            continue
        name = os.path.basename(path).replace(".fzp", "")
        fzpz = os.path.join(scratch, name + ".fzpz")
        with zipfile.ZipFile(fzpz, "w", zipfile.ZIP_STORED) as z:
            z.writestr("part.fzp", fzp)
            z.writestr("svg.breadboard." + os.path.basename(image), svg)
        dez = os.path.join(scratch, name + ".dez")
        r = subprocess.run([args.binary, "--import-fritzing", fzpz, "--out", dez],
                           capture_output=True, text=True, env=env, timeout=180)
        warnings = [line[len("warning: "):] for line in r.stderr.splitlines() if line.startswith("warning: ")]
        status = "PASS" if r.returncode == 0 and os.path.isfile(dez) else "FAIL"
        detail = r.stderr.strip().replace("\n", " ")[:300]
        size = ""
        if os.path.isfile(dez):
            d = json.load(open(dez))
            part = d["resources"][0]["document"]["part"]
            graphics = part.get("graphics", {})
            prims = sum(len(v) for v in graphics.values())
            meshes = sum(1 for v in graphics.values() for prim in v if prim.get("k") == "mesh")
            size = (f"{os.path.getsize(dez) // 1024} KiB, {len(part.get('pins', []))} pins, "
                    f"{prims} prims ({meshes} mesh), version {d.get('version')}")
        rows.append((label, path, status, detail, "; ".join(warnings)[:400], size))

    passed = sum(1 for r in rows if r[2] == "PASS")
    lines = ["# 真实社区 Fritzing 零件抽样", "",
             "来源：[fritzing/fritzing-parts](https://github.com/fritzing/fritzing-parts)（CC BY-SA 3.0，"
             "仅用于验证，不入库）。脚本：`fetch_and_report.py`（联网，不在 ctest 中）。", "",
             f"结果：**{passed}/{len(rows)} PASS**（`--import-fritzing` 作为新零件）", "",
             "| 零件 | 源路径 | 结果 | 错误/说明 | 解析 warning | 产物 |",
             "|---|---|---|---|---|---|"]
    for label, path, status, detail, warnings, size in rows:
        lines.append(f"| {label} | `{path}` | {status} | {detail or '—'} | {warnings or '—'} | {size or '—'} |")
    lines += ["", "## 说明", "",
              "- fixture 不提交：fritzing-parts 为 CC BY-SA，测试通过脚本按需拉取；需要离线复现时在本地保留临时 `.fzpz`。",
              "- 失败/警告按上面的「错误/说明」「解析 warning」两列记录，后续修解析器时以此为准。"]
    Path(args.out).write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0 if passed == len(rows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
