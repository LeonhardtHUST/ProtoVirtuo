"""Offline MCP size checks. Optionally compare o200k_base counts with a prior build."""
import argparse
import json
import os
from pathlib import Path
import tempfile
from unittest.mock import patch

from contract import Harness, PROTOCOL
from discovery import BLINK


def compact(value):
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def sample(exe, root, mode, baseline=False):
    h = Harness(str(Path(exe).resolve()), root)
    init = h.rpc("initialize", {"protocolVersion": PROTOCOL})
    listing = h.rpc("tools/list")
    calls = [h.tool("open_design", {"path": str(BLINK)}), h.tool("get_design"),
             h.tool("simulate"), h.tool("measure", {"signals": ["LED1"], "seconds": 4})]
    if not baseline:
        calls.append(h.tool("get_design", {"summary": True}))
    with patch.dict(os.environ, {"PV_MCP_HINTS": "1"}):
        if mode is None:
            os.environ.pop("PV_MCP_CATALOG", None)
        else:
            os.environ["PV_MCP_CATALOG"] = mode
        replies, _ = h.run()
    catalog = replies[listing]["result"]["tools"]
    blocks, values = [], []
    for key in calls:
        result = replies[key]["result"]
        assert not result.get("isError"), result
        texts = [b["text"] for b in result["content"]]
        assert json.loads(texts[0]) == result["structuredContent"]
        assert baseline or "\n" not in texts[0]
        blocks.append(texts)
        values.append(result["structuredContent"])
    metrics = {"catalog": [compact(catalog)], "instructions": [replies[init]["result"]["instructions"]],
               "workflow": [text for group in blocks[:4] for text in group], "design": blocks[1]}
    if not baseline:
        full, brief = values[1], values[-1]
        assert brief["summary"] == {k: len(full.get(k, [])) for k in ("wires", "specs")}
        assert brief["parts"] == [{k: p[k] for k in ("id", "label", "type")} for p in full["parts"]]
        assert all(brief[k] == full[k] for k in ("title", "path", "standalone"))
        assert not set(brief).intersection(("notes", "wires", "nets", "specs", "routing"))
        metrics["summary"] = blocks[-1]
    return catalog, values, metrics


def bench_sample(exe, root, baseline=False):
    h = Harness(str(Path(exe).resolve()), root)
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    h.tool("load_example", {"name": "SDS824X HD"})
    calls = {"status": h.tool("bench_status", {})}
    if not baseline:
        calls["brief"] = h.tool("bench_status", {"detail": "summary"})
    scope = {"part": "OSC1"}
    h.tool("control_scope", dict(scope, action="run", seconds=.005))
    fft = dict(scope, limit=64, analysis="FFT")
    calls["trace"] = h.tool("read_scope", scope)
    calls["readings"] = h.tool("read_scope", dict(scope, limit=0))
    calls["fft"] = h.tool("read_scope", fft)
    if not baseline:
        calls["channel"] = h.tool("read_scope", dict(scope, source="CH1", payload="source"))
        calls["analysis"] = h.tool("read_scope", dict(fft, payload="analysis"))
    replies, _ = h.run()
    metrics, values = {}, {}
    for label, key in calls.items():
        result = replies[key]["result"]
        assert not result.get("isError"), result
        metrics[label] = [b["text"] for b in result["content"]]
        values[label] = result["structuredContent"]
        assert json.loads(metrics[label][0]) == values[label]
    assert values["trace"]["total"] > 0
    if not baseline:
        assert values["analysis"]["analysis"] == values["fft"]["analysis"]
        assert values["channel"]["channels"] == {"CH1": values["trace"]["channels"]["CH1"]}
        assert values["channel"]["x"] == values["trace"]["x"]
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe")
    parser.add_argument("--baseline")
    parser.add_argument("--tokens", action="store_true", help="requires tiktoken and cached o200k_base")
    args = parser.parse_args()
    units = "bytes"
    encode = str.encode
    if args.tokens:
        import tiktoken
        encode = tiktoken.get_encoding("o200k_base").encode_ordinary
        units = "o200k_base"

    def report(label, metrics):
        sizes = {k: sum(len(encode(s)) for s in group) for k, group in metrics.items()}
        print(label, units, sizes)
        return sizes

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        if args.baseline:
            old, _, metrics = sample(args.baseline, root / "old", None, True)
            report("baseline", metrics)
            report("bench baseline", bench_sample(args.baseline, root / "bench-old", True))
        bench = report("bench", bench_sample(args.exe, root / "bench"))
        assert bench["brief"] < .5 * bench["status"]
        assert bench["channel"] < (.7 if args.tokens else .8) * bench["trace"]
        assert bench["analysis"] < .5 * bench["fft"]
        full, values, metrics = sample(args.exe, root / "default", None)
        if args.baseline:
            assert [t["name"] for t in old] == [t["name"] for t in full]
        sizes = report(f"default ({len(full)} tools)", metrics)
        lean, results, metrics = sample(args.exe, root / "lean", "inputs")
        assert results == values
        assert all("outputSchema" in tool for tool in full)
        assert lean == [{k: v for k, v in t.items() if k != "outputSchema"} for t in full]
        assert sample(args.exe, root / "unknown", "unknown")[0] == full
        assert report("inputs", metrics)["catalog"] < 0.65 * sizes["catalog"]
        assert sizes["summary"] < 0.5 * sizes["design"]


if __name__ == "__main__":
    main()
