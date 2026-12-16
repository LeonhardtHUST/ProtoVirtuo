"""Exercise model-visible discovery via the real stdio wire, without a provider."""
import json
import re
import sys
import tempfile
from pathlib import Path
from unittest.mock import patch

from contract import Harness, PROTOCOL, TOOLS, schema_errors

ROOT = Path(__file__).resolve().parents[2]
BLINK = ROOT / "benchmarks/protovirtuo/fixtures/projects/arduino-blink.dez"


def check_prompts(exe, root):
    h = Harness(exe, root)
    init = h.rpc("initialize", {"protocolVersion": PROTOCOL})
    listing = h.rpc("prompts/list")
    tools = h.rpc("tools/list")
    sources = {f.parent.name: f.read_text(encoding="utf-8") for f in (ROOT / "skills").glob("*/SKILL.md")}
    prompts = {name: h.rpc("prompts/get", {"name": name}) for name in sources}
    task = "LED1 的频率是多少？"
    specific = h.rpc("prompts/get", {"name": "circuit-simulation", "arguments": {"task": task}})
    bad = [h.rpc("prompts/get", args) for args in
           ({"name": "unknown"}, {"name": "protovirtuo", "arguments": {"task": 1}},
            {"name": "protovirtuo", "arguments": {"bogus": "x"}})]
    bad.append(h.rpc("prompts/list", {"cursor": 9}))
    replies, _ = h.run()
    init = replies[init]["result"]
    assert init["capabilities"]["prompts"] == {"listChanged": False}
    assert all(name in init["instructions"] for name in ("get_design", "measure", "check_specs", "library_plan_import"))
    listed = replies[listing]["result"]["prompts"]
    assert len(listed) == len(sources) == 8
    assert {p["name"] for p in listed} == set(sources)
    catalog = {t["name"]: t for t in replies[tools]["result"]["tools"]}
    assert list(catalog) == TOOLS
    # Some clients expose only tool descriptions, skipping instructions and prompts.
    for entry, related in (("simulate", "measure"), ("get_design", "check_specs"),
                           ("place_on_breadboard", "analyze_placement"), ("autoroute", "run_drc")):
        assert related in catalog[entry]["description"], (entry, related)
    schemas = {name: t["inputSchema"] for name, t in catalog.items()}
    examples = 0
    for p in listed:
        name = p["name"]
        header, body = sources[name].split("\n---\n", 1)
        assert "description: " + p["description"] in header
        assert p["arguments"][0]["name"] == "task" and not p["arguments"][0]["required"]
        result = replies[prompts[name]]["result"]
        assert result["messages"] == [{"role": "user", "content": {"type": "text", "text": body.strip()}}]
        for tool, args in re.findall(r"`(\w+) (\{[^`]*\})`", body):
            if tool == "bench_status" and tool not in schemas:
                continue  # Optional bench extension, identified as such in the skill.
            if tool == "check_specs" and "tolerances" in args and "tolerances" not in schemas[tool]["properties"]:
                continue
            errors = schema_errors(schemas[tool], json.loads(args))
            assert not errors, (name, tool, errors)
            examples += 1
    assert examples >= len(listed)
    assert replies[specific]["result"]["messages"][0]["content"]["text"].endswith(task)
    assert all(replies[key]["error"]["code"] == -32602 for key in bad)
    print(f"PASS: {len(listed)} packaged workflows, {examples} examples, optional task, invalid parameters")
    return schemas


def check_hints(exe, root, enabled, schemas):
    h = Harness(exe, root)
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    expected = []

    def step(tool, args, next_tool=None, error=None):
        expected.append((h.tool(tool, args), tool, next_tool, error))

    step("new_design", {"title": "Fixture"})
    step("get_design", {}, "list_parts")
    step("get_design", {})
    step("list_parts", {"query": "led"}, "get_part_info")
    step("list_parts", {"query": "nonexistent-part-q98765"}, "library_list")
    step("add_part", {"type": "led"}, "analyze_placement")
    step("add_part", {"type": "resistor"})
    capture = {"selection": {"parts": [2]}, "bundle": {"id": "demo_assembly", "name": "Slice", "version": "1.0.0"},
               "support": {"policy": "include_required"}}
    step("assembly_bundle_capture", capture, "include_bundle")
    step("assembly_bundle_capture", {**capture, "include_bundle": True}, "assembly_bundle_insert")
    step("remove_part", {"part": 99999}, "get_design", "PART_NOT_FOUND")
    step("remove_part", {"part": 99999}, None, "PART_NOT_FOUND")
    step("add_part", {"type": "pcb_board"}, "run_drc")
    step("add_part", {"type": "breadboard", "properties": {"size": "half+"}})
    candidate = {"part": 2, "board": 4, "pin": "pin0"}
    step("analyze_placement", {**candidate, "hole": "bad"}, "analyze_placement")
    step("analyze_placement", {**candidate, "hole": "f6"}, "place_on_breadboard")
    step("open_design", {"path": str(BLINK)}, "measure")
    step("simulate", {}, "measure")
    step("simulate", {})
    step("measure", {"signals": ["LED1"], "seconds": 4})
    step("add_spec", {"signal": "LED1", "check": "frequency", "min": 0.1})
    step("get_design", {}, "check_specs")
    if "tolerances" in schemas["check_specs"]["properties"]:
        step("check_specs", {}, "tolerances")
    if "control_scope" in schemas:
        step("add_part", {"type": "tbs1052b", "label": "Scope1"}, "control_scope")
        step("control_scope", {"part": "Scope1", "action": "run", "seconds": 0.01}, "read_scope")
        step("read_scope", {"part": "Scope1", "limit": 0})
    step("new_design", {"title": "Replacement"})
    step("get_design", {}, "list_parts")
    doc = json.loads((ROOT / "docs/contracts/examples/catalog.v1.json").read_text())["resources"][0]["document"]
    source = {"source": {"inline": json.dumps(doc)}}
    step("library_validate", source, "library_plan_import")
    step("library_plan_import", source, "library_commit_import")
    with patch.dict("os.environ", {"PV_MCP_HINTS": str(int(enabled))}):
        replies, _ = h.run()
    tips = []
    for key, tool, next_tool, error in expected:
        result = replies[key]["result"]
        blocks = result["content"]
        assert result["isError"] == bool(error), (tool, blocks[0]["text"][:200])
        value = result["structuredContent"]
        if error:
            assert value["issues"][0]["code"] == error
        else:
            assert json.loads(blocks[0]["text"]) == value
        if enabled and next_tool:
            assert len(blocks) == 2 and blocks[1]["type"] == "text", (tool, next_tool, blocks[1:])
            tip = blocks[1]["text"]
            assert next_tool in tip and len(tip) <= 200, (tool, tip)
            tips.append(tip)
        else:
            assert len(blocks) == 1, (tool, blocks[1:])
    print(f"PASS: {len(expected)} workflow steps, hints={enabled}, {len(tips)} tips, {sum(map(len,tips))} characters")


if __name__ == "__main__":
    binary = str(Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix="pv-discovery-") as workspace:
        schemas = check_prompts(binary, Path(workspace) / "prompts")
        for enabled in (True, False):
            check_hints(binary, Path(workspace) / str(enabled), enabled, schemas)
