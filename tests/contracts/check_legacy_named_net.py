#!/usr/bin/env python3
"""Check the 0.9.0/0.8.7 GND oracle with the exact native baselines from T00.

This proves that dropping the v4 labels is not a faithful v3 downgrade. It does
not exercise a ProtoVirtuo v4 reader or choose how a future exporter handles it.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


FIXTURE = Path(__file__).with_name("legacy-v4-global-net.dez")
PAIR = {"R1.pin0", "GND1.gnd"}


def run(binary, source, case):
    env = dict(os.environ, DE_NO_LIVE="1")
    for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR", "PV_DATA_DIR"):
        path = case / key.lower()
        path.mkdir(parents=True, mode=0o700)
        env[key] = str(path)
    calls = [{"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": tool, "arguments": args}}
             for i, tool, args in ((1, "open_design", {"path": str(source)}), (2, "get_design", {}))]
    finished = subprocess.run([binary, "--mcp", "--standalone"], cwd=case, env=env,
                              input="".join(json.dumps(r) + "\n" for r in calls),
                              capture_output=True, text=True, timeout=25, check=True)
    replies = {r["id"]: r["result"] for r in map(json.loads, finished.stdout.splitlines())}
    if set(replies) != {1, 2} or any(reply["isError"] for reply in replies.values()):
        raise ValueError(f"legacy stdio readback failed: {replies}")
    return json.loads(replies[2]["content"][0]["text"])


def connected_on_ground(design):
    return any(set(n["pins"]) == PAIR and n["net"].casefold() == "gnd" for n in design["nets"])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("native_090", type=Path, help="exact T00 0.9.0 baseline binary")
    p.add_argument("native_087", type=Path, help="exact T00 0.8.7 baseline binary")
    args = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="pv-legacy-gnd-") as temp:
        root = Path(temp)
        older = root / "v3-labels-dropped.dez"
        candidate = json.loads(FIXTURE.read_text(encoding="utf-8"))
        candidate["version"] = 3
        del candidate["netLabels"]
        older.write_text(json.dumps(candidate, ensure_ascii=False), encoding="utf-8")
        before = run(args.native_090.resolve(strict=True), FIXTURE.resolve(), root / "v4")
        after = run(args.native_087.resolve(strict=True), older, root / "v3")
        if (not all(d["standalone"] and not d["wires"] for d in (before, after)) or
                before["parts"] != after["parts"] or not connected_on_ground(before) or
                any(PAIR <= set(n["pins"]) for n in after["nets"])):
            raise ValueError("legacy readback did not expose the exact unwired GND counterexample")
    print("PASS: 0.9.0 v4 joins R1.pin0 and GND1.gnd; 0.8.7 v3 with labels dropped does not")


if __name__ == "__main__":
    main()
