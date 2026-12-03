#!/usr/bin/env python3
"""Exercise ordinary MCP validation with a synthetic design; never attach."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def isolated_env(root):
    env = dict(os.environ, LC_ALL="C.UTF-8", TZ="UTC", SDL_VIDEO_DRIVER="dummy", DE_NO_LIVE="1")
    for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR"):
        path = root / key.lower()
        path.mkdir(mode=0o700)
        env[key] = str(path)
    return env


def main(executable, root):
    requests = []

    def rpc(method, **fields):
        requests.append({"jsonrpc": "2.0", "id": len(requests) + 1, "method": method, **fields})
        return len(requests) - 1

    def tool(tool_name, **args):
        return rpc("tools/call", params={"name": tool_name, "arguments": args})

    init = rpc("initialize", params={"protocolVersion": "2025-06-18"})
    listing = rpc("tools/list")
    new = tool("new_design", title="Synthetic T03 circuit", notes="Keep across rejections")
    board = tool("add_part", type="breadboard", label="FixtureBoard", properties={"size": "half+"})
    resistor = tool("add_part", type="resistor", label="FixtureR", properties={"resistance": "220"})
    led = tool("add_part", type="led", label="FixtureLED")
    placement = {"part": "FixtureR", "pin": "pin0", "breadboard": "FixtureBoard"}
    exact = tool("place_on_breadboard", **placement, hole="f6", rotation=0)
    alias = tool("place_on_breadboard", **placement, hole="G10", rotation=90)
    wire = {"from_part": 2, "from_pin": 1, "to_part": "FixtureLED", "to_pin": "anode"}
    connected = tool("connect", **wire, views=["schematic"])
    moved = tool("move_part", part=2, view="schematic", x=-110, rotation=270)
    updated = tool("set_part_properties", part=2, properties={"resistance": 330}, hidden_in=["pcb"])
    before = tool("get_design")

    negative = []

    def reject(req, message):
        negative.append((req, message, tool("get_design")))

    for hole in ("f0", "NoSuchHole", "-1"):
        reject(tool("place_on_breadboard", **placement, hole=hole, rotation=180), "has no hole")
    reject(tool("place_on_breadboard", **placement, hole=-1), "argument 'hole'")
    reject(tool("place_on_breadboard", **placement, hole="f6", rotation=360), "rotation must be")
    for rotation in (-90, 45, 90.5, 360):
        reject(tool("move_part", part=2, view="schematic", x=850, rotation=rotation), "rotation must be")
    reject(tool("move_part", part=2, view="schematic", x=850, rotation="90"), "argument 'rotation'")
    reject(tool("move_part", part=2, x=850), "missing required argument 'view'")
    reject(tool("move_part", part=2, view="schematic", x=10_000_001), "coordinate out of range")
    reject(tool("move_part", part=2, view="schematic", x=10_000_000), "part geometry out of range")
    reject(tool("add_part", type="resistor", y=-10_000_001), "coordinate out of range")
    reject(tool("remove_part", part=-1), "no part")
    reject(tool("remove_part", part=2.5), "argument 'part'")
    reject(tool("remove_wire", wire=-1), "no wire")
    reject(tool("remove_wire", wire=4.5), "argument 'wire'")
    reject(tool("connect", **{**wire, "from_pin": -1}), "pin index must be")
    reject(tool("connect", **wire, views=["schematic", "not-a-view"]), "unknown view")
    reject(tool("connect", **wire, views="schematic"), "argument 'views'")
    reject(tool("connect", **wire, views=[]), "no requested view supports both parts")
    reject(tool("load_example", name=-1), "no such example")
    reject(tool("load_example", name="0 typo"), "no such example")
    reject(tool("load_example", name=0.5), "argument 'name'")
    reject(tool("new_design", title=[]), "argument 'title'")
    for args in (None, [], "not an object"):
        reject(rpc("tools/call", params={"name": "new_design", "arguments": args}), "arguments must be an object")
    reject(rpc("tools/call", params=[]), "params must be an object")
    reject(rpc("tools/call", params={"name": 1}), "tool name must be")
    reject(tool("unknown_test_tool"), "unknown tool")
    reject(tool("set_part_properties", part=2, properties={"resistance": 470, "code": "test"},
                label="Wrong label", hidden_in=["breadboard", "not-a-view"], locked=True), "unknown view")
    bad_path = root / "nonexistent-parent" / "design.dez"
    reject(tool("open_design", path=str(bad_path)), "cannot read")
    reject(tool("save_design", path=str(bad_path)), "cannot write")
    reject(tool("autoroute"), "add a PCB board first")

    examples = rpc("tools/call", params={"name": "load_example"})  # omitted arguments are valid
    after_list = tool("get_design")
    path = root / "fixture.dez"
    saved = tool("save_design", path=str(path))
    reopened = tool("open_design", path=str(path))
    ping = rpc("ping")

    tool("new_design", title="Cursor control")
    cursor_control_first = tool("add_part", type="resistor")
    cursor_control_second = tool("add_part", type="led")
    tool("new_design", title="Cursor after rejected placement")
    cursor_trial_first = tool("add_part", type="resistor")
    # The origin is in range, but the second part's transformed bounds are not.
    rejected_candidate = tool("add_part", type="led", x=10_000_000)
    cursor_trial_second = tool("add_part", type="led")
    result = subprocess.run(
        [executable, "--mcp", "--standalone"], env=isolated_env(root), cwd=root,
        input="".join(json.dumps(msg) + "\n" for msg in requests),
        capture_output=True, text=True, timeout=40,
    )
    assert result.returncode == 0, (result.returncode, result.stderr)
    replies = [json.loads(line) for line in result.stdout.splitlines()]
    assert len(replies) == len(requests), (len(replies), len(requests), result.stderr)
    assert [r["id"] for r in replies] == [r["id"] for r in requests]
    assert all(r["jsonrpc"] == "2.0" for r in replies)

    def ok(idx):
        response = replies[idx]["result"]
        assert response["isError"] is False, (requests[idx], response)
        return json.loads(response["content"][0]["text"])

    assert replies[init]["result"]["protocolVersion"] == "2025-06-18"
    assert "move_part" in {t["name"] for t in replies[listing]["result"]["tools"]}
    assert ok(new)["ok"] and ok(board)["label"] == "FixtureBoard"
    assert ok(resistor)["id"] == 2 and ok(led)["label"] == "FixtureLED"
    assert ok(exact)["pins"]["pin0"]["hole"] == "f6"
    assert ok(alias)["pins"]["pin0"]["hole"] == "g10"
    assert "FixtureR.pin0" in ok(connected)["connected"]
    assert ok(moved)["position"]["schematic"]["rotation"] == 270
    assert ok(updated)["properties"]["resistance"] == "330"
    unchanged = ok(before)
    assert unchanged["standalone"] is True and len(unchanged["wires"]) == 1
    for idx, message, snapshot in negative:
        response = replies[idx]["result"]
        assert response["isError"] is True and message in response["content"][0]["text"], (requests[idx], response)
        assert ok(snapshot) == unchanged, ("design changed on rejection", requests[idx])
    assert ok(examples)["examples"] and ok(after_list) == unchanged
    assert ok(saved)["saved"] == str(path) and path.is_file()
    saved_doc = json.loads(path.read_text())
    assert saved_doc["title"] == unchanged["title"] and saved_doc["nextId"] == 5
    assert len(saved_doc["wires"]) == 1 and saved_doc["uid"]
    reopened_doc = ok(reopened)
    assert reopened_doc.pop("path") == str(path) and reopened_doc == unchanged
    assert replies[ping]["result"] == {}
    rejected = replies[rejected_candidate]["result"]
    assert rejected["isError"] and "part geometry out of range" in rejected["content"][0]["text"], rejected
    assert ok(cursor_control_first) == ok(cursor_trial_first)
    assert ok(cursor_control_second) == ok(cursor_trial_second), "rejected placement changed the next cursor or object ID"
    print(f"PASS: {len(negative)} unchanged rejections plus cursor preservation; {len(replies)} standalone RPC responses")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="pv-t03-") as temp:
        main(str(Path(sys.argv[1]).resolve(strict=True)), Path(temp))
