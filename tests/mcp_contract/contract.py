#!/usr/bin/env python3
"""T14A MCP protocol/schema contract test (black box, stdio, no network).

Checks, against a locally built binary:
  * protocol negotiation (2025-06-18 only, never echoes an unsupported version)
  * layered errors: -32700 / -32600 / -32601 / -32602 vs isError + domain issues
  * one ToolSpec table: 23 frozen names, clean descriptors, runtime schema
  * structuredContent equals the successful text JSON and matches outputSchema
  * every rejection leaves the design unchanged

Usage:
    python3 tests/mcp_contract/contract.py build/designElectronics
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PROTOCOL = "2025-06-18"

TOOLS = [
    "list_parts", "get_part_info", "list_part_models", "get_part_model", "import_part_model",
    "export_part_model", "delete_part_model", "new_design", "open_design", "load_example",
    "save_design", "get_design", "add_part", "set_part_properties", "move_part",
    "place_on_breadboard", "remove_part", "connect", "remove_wire", "simulate", "autoroute",
    "run_drc", "export",
    # Ported from upstream (6dd6f19, 6dc6582, e768690): watch signals over time, see
    # the view, and check living specs.
    "measure", "look", "add_spec", "remove_spec", "check_specs",
    "tidy_wires",
    # T14B appends the resource/bundle/transaction surface after the frozen set.
    "library_list", "library_get", "library_validate", "library_plan_import",
    "library_commit_import", "library_export", "library_remove",
    "get_library_settings", "set_library_settings",
    "catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
    "catalog_bundle_export", "catalog_bundle_uninstall_plan",
    "assembly_bundle_capture", "assembly_bundle_insert",
    "undo_transaction", "redo_transaction", "analyze_placement",
    "get_wire", "set_wire_style",
    "bench_status", "set_project_mode", "attach_probe", "control_scope", "read_scope", "vep",
]

# Frozen successful text JSON shape: every successful payload may use only these
# top-level fields. Adding a field to a legacy tool would fail this oracle.
SHAPES = {
    "list_parts": {"parts", "categories", "note"},
    "get_part_info": {"type", "title", "category", "description", "datasheet", "tags", "silkscreen",
                      "custom", "simulation", "properties", "propertyDefinitions", "pins"},
    "list_part_models": {"models", "count"},
    "get_part_model": {"format", "version", "meta", "part", "block"},
    "import_part_model": {"ok", "type", "name", "pins", "file", "warnings", "hint"},
    "export_part_model": {"format", "version", "meta", "part", "block", "ok", "path", "type"},
    "delete_part_model": {"ok", "removed"},
    "new_design": {"ok", "hint"},
    "open_design": {"title", "standalone", "note", "notes", "path", "parts", "wires", "nets", "routing"},
    "load_example": {"examples", "title", "standalone", "note", "notes", "path", "parts", "wires", "nets", "routing"},
    "save_design": {"saved", "version", "changes"},
    "get_design": {"title", "standalone", "note", "notes", "path", "parts", "wires", "nets", "routing"},
    "add_part": {"id", "label", "type", "title", "properties", "position", "code", "hiddenIn", "locked",
                 "pins", "note"},
    "set_part_properties": {"id", "label", "type", "title", "properties", "position", "code", "hiddenIn",
                            "locked"},
    "move_part": {"id", "label", "type", "title", "properties", "position", "code", "hiddenIn", "locked"},
    "place_on_breadboard": {"part", "pins", "warnings"},
    "remove_part": {"removed"},
    "connect": {"connected", "net"},
    "remove_wire": {"removed"},
    "tidy_wires": {"tidied", "wires_in_view", "note"},
    "simulate": {"status", "simulatedSeconds", "ledBrightness", "displays", "meters", "activity",
                 "damaged", "warnings", "netVoltages", "serialOutput", "programs"},
    "autoroute": {"routed", "failed", "message"},
    "run_drc": {"issues", "ok"},
    "export": {"saved", "message", "content"},
    "measure": {"watched_seconds", "signals", "damaged", "warnings"},
    "look": {"view", "image", "bytes"},
    "add_spec": {"added", "specs"},
    "remove_spec": {"removed", "specs"},
    "check_specs": {"summary", "specs", "note"},
}

READ_ONLY = {"list_parts", "get_part_info", "list_part_models", "get_part_model", "get_design",
             "simulate", "run_drc", "measure", "look", "check_specs", "bench_status", "read_scope", "get_wire",
             # T14B read-only surface: queries, validation/preview/planning and
             # export; none of these writes the store or the document.
             "library_list", "library_get", "library_validate", "library_plan_import",
             "get_library_settings", "catalog_bundle_build", "catalog_bundle_analyze",
             "catalog_bundle_uninstall_plan", "assembly_bundle_capture", "analyze_placement"}


def isolated_env(root, strict):
    root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, LC_ALL="C.UTF-8", TZ="UTC", SDL_VIDEO_DRIVER="dummy", DE_NO_LIVE="1")
    for key in ("PV_DATA_DIR", "PV_DOCUMENT_OPERATIONS_DIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR"):
        path = root / key.lower()
        path.mkdir(mode=0o700, exist_ok=True)
        env[key] = str(path)
    env["PV_MCP_PROTOCOL_ERRORS"] = "strict" if strict else "legacy"
    return env


class Harness:
    def __init__(self, executable, root, strict=False):
        self.executable = executable
        self.root = root
        self.strict = strict
        self.messages = []
        self.next_id = 1

    def send(self, message):
        self.messages.append(message if isinstance(message, str) else json.dumps(message))

    def rpc(self, method, params=None):
        message = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            message["params"] = params
        self.send(message)
        return message["id"]

    def tool(self, name, arguments=None):
        params = {"name": name}
        if arguments is not None:
            params["arguments"] = arguments
        return self.rpc("tools/call", params)

    def run(self):
        env = isolated_env(self.root, self.strict)
        payload = "".join(line + "\n" for line in self.messages)
        result = subprocess.run([self.executable, "--mcp", "--standalone"], env=env, cwd=self.root,
                                input=payload, capture_output=True, text=True, timeout=90)
        assert result.returncode == 0, (result.returncode, result.stderr)
        replies = [json.loads(line) for line in result.stdout.splitlines()]
        # Every request that carries an id must get exactly one id-matched reply, in order.
        expected = []
        for line in self.messages:
            if isinstance(line, str):
                try:
                    message = json.loads(line)
                except ValueError:
                    continue  # malformed JSON never gets an id-matched reply
            else:
                message = line
            if isinstance(message, dict) and "id" in message:
                expected.append(message["id"])
        assert [reply.get("id") for reply in replies if reply.get("id") is not None] == expected, (expected, replies)
        return {reply["id"]: reply for reply in replies}, replies


# ---------------------------------------------------------------------------
# Independent JSON schema subset checker (the oracle for outputSchema).
# ---------------------------------------------------------------------------
def schema_errors(schema, value, path=""):
    errors = []
    types = schema.get("type")
    if types is not None:
        allowed = [types] if isinstance(types, str) else types
        matches = False
        for candidate in allowed:
            if candidate == "object" and isinstance(value, dict):
                matches = True
            elif candidate == "array" and isinstance(value, list):
                matches = True
            elif candidate == "string" and isinstance(value, str):
                matches = True
            elif candidate == "boolean" and isinstance(value, bool):
                matches = True
            elif candidate == "number" and isinstance(value, (int, float)) and not isinstance(value, bool):
                matches = True
            elif candidate == "integer" and isinstance(value, int) and not isinstance(value, bool):
                matches = True
            elif candidate == "null" and value is None:
                matches = True
        if not matches:
            return [f"{path or '/'}: expected {allowed}, got {type(value).__name__}"]
    if "enum" in schema and value not in schema["enum"]:
        errors.append(f"{path or '/'}: not one of {schema['enum']}")
    if isinstance(value, dict):
        properties = schema.get("properties", {})
        for key in schema.get("required", []):
            if key not in value:
                errors.append(f"{path}/{key}: missing required output field")
        additional = schema.get("additionalProperties")
        for key, item in value.items():
            if key in properties:
                errors.extend(schema_errors(properties[key], item, f"{path}/{key}"))
            elif additional is False:
                errors.append(f"{path}/{key}: undeclared output field")
    if isinstance(value, list) and "items" in schema:
        for index, item in enumerate(value):
            errors.extend(schema_errors(schema["items"], item, f"{path}/{index}"))
    return errors


def tool_payload(reply):
    result = reply["result"]
    assert result["isError"] is False, reply
    assert result["content"][0]["type"] == "text", reply
    text = result["content"][0]["text"]
    return json.loads(text)


def expect_success(harness, reply):
    payload = tool_payload(reply)
    return payload


def main(executable):
    WORKSPACE = Path(tempfile.mkdtemp(prefix="pv-t14a-contract-"))
    failures = []

    def fail(message):
        failures.append(message)
        print(f"FAIL: {message}")

    def expect(condition, message):
        if not condition:
            fail(message)

    # ---- 1. negotiation: only the implemented revision is advertised ----
    for requested in ("2026-07-28", "2024-11-05", None):
        h = Harness(executable, WORKSPACE / f"neg-{requested or 'absent'}")
        params = {} if requested is None else {"protocolVersion": requested,
                                               "clientInfo": {"name": "contract", "version": "1"}}
        init = h.rpc("initialize", params)
        replies, _ = h.run()
        result = replies[init]["result"]
        expect(result["protocolVersion"] == PROTOCOL,
               f"initialize must answer {PROTOCOL}, not {requested}: {result['protocolVersion']}")
        expect(set(result["capabilities"]) == {"tools", "prompts"}, f"only implemented capabilities: {result['capabilities']}")
        expect(result["capabilities"]["tools"].get("listChanged") is False, "tools.listChanged must be false")
        expect(result["serverInfo"]["name"] and result["serverInfo"]["version"], "serverInfo present")

    # ---- 2. descriptor table: 23 frozen names, clean descriptors ----
    h = Harness(executable, WORKSPACE / "catalog")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    listing = h.rpc("tools/list")
    replies, _ = h.run()
    tools = replies[listing]["result"]["tools"]
    names = [tool["name"] for tool in tools]
    expect(names == TOOLS, f"tool names/order changed: {names}")
    serialized = json.dumps(tools)
    for banned in ("traits", "effects", "handler", "kDocumentWrite", "kNoEffects", "legacy_compat"):
        expect(banned not in serialized, f"descriptor leaks internal metadata '{banned}'")
    for tool in tools:
        expect(set(tool) == {"name", "description", "inputSchema", "outputSchema", "annotations"},
               f"{tool['name']}: unexpected descriptor keys {sorted(tool)}")
        schema = tool["inputSchema"]
        expect(schema.get("type") == "object", f"{tool['name']}: inputSchema must be an object schema")
        expect(schema.get("additionalProperties") is False,
               f"{tool['name']}: inputSchema must reject unknown arguments")
        for key in schema.get("required", []):
            expect(key in schema.get("properties", {}),
                   f"{tool['name']}: required argument {key} missing from properties")
        expect(tool["outputSchema"].get("type") == "object", f"{tool['name']}: outputSchema must be an object")
        annotations = tool["annotations"]
        expect(set(annotations) == {"readOnlyHint", "destructiveHint", "idempotentHint", "openWorldHint"},
               f"{tool['name']}: unexpected annotations {sorted(annotations)}")
        expect(annotations["readOnlyHint"] is (tool["name"] in READ_ONLY),
               f"{tool['name']}: readOnlyHint does not match its declared effects")
        expect(annotations["destructiveHint"] is (tool["name"] not in READ_ONLY),
               f"{tool['name']}: possible replacement or overwrite must be visible")
        expect(annotations["openWorldHint"] is False, f"{tool['name']}: openWorldHint must be false")
    output_schemas = {tool["name"]: tool["outputSchema"] for tool in tools}

    # ---- 3. a working flow: successful payload shape + structuredContent + outputSchema ----
    h = Harness(executable, WORKSPACE / "flow")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    steps = [
        ("new_design", {"title": "Contract flow"}),
        ("add_part", {"type": "breadboard", "properties": {"size": "half+"}}),
        ("add_part", {"type": "resistor", "properties": {"resistance": "220"}}),
        ("add_part", {"type": "led", "properties": {"color": "Red"}}),
        ("place_on_breadboard", {"part": "R1", "pin": "pin0", "breadboard": "BB1", "hole": "f6"}),
        ("connect", {"from_part": "R1", "from_pin": "pin1", "to_part": "LED1", "to_pin": "anode",
                     "views": ["schematic"]}),
        ("move_part", {"part": "R1", "view": "schematic", "x": -110, "rotation": 270}),
        ("set_part_properties", {"part": "R1", "properties": {"resistance": 330}}),
        ("simulate", {"seconds": 0.05}),
        ("list_parts", {"query": "led"}),
        ("get_design", {}),
        ("export", {"format": "bom"}),
        ("load_example", {}),
    ]
    ids = [(name, h.tool(name, arguments)) for name, arguments in steps]
    replies, _ = h.run()
    for name, message_id in ids:
        reply = replies[message_id]
        expect(reply["result"]["isError"] is False, f"{name} failed: {reply}")
        text = reply["result"]["content"][0]["text"]
        payload = json.loads(text)
        expect(set(payload) <= SHAPES[name], f"{name}: new top-level fields {set(payload) - SHAPES[name]}")
        structured = reply["result"].get("structuredContent")
        expect(structured == payload, f"{name}: structuredContent must equal the text JSON")
        errors = schema_errors(output_schemas[name], structured)
        expect(not errors, f"{name}: structuredContent violates outputSchema: {errors}")
    design_id = next(message_id for name, message_id in ids if name == "get_design")
    design = json.loads(replies[design_id]["result"]["content"][0]["text"])
    expect(design["title"] == "Contract flow" and len(design["parts"]) == 3 and len(design["wires"]) == 1,
           f"the flow built the expected design: {design.get('title')}")

    # ---- 3b. a repeated save with no change must not checkpoint or record a version ----
    h = Harness(executable, WORKSPACE / "save")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    h.tool("new_design", {"title": "Save flow"})
    h.tool("add_part", {"type": "resistor"})
    first_save = h.tool("save_design", {"path": str(WORKSPACE / "save" / "noop.dez")})
    second_save = h.tool("save_design", {"path": str(WORKSPACE / "save" / "noop.dez")})
    replies, _ = h.run()
    first = tool_payload(replies[first_save])
    second = tool_payload(replies[second_save])
    expect(replies[first_save]["result"]["isError"] is False, f"first save failed: {replies[first_save]}")
    expect(replies[second_save]["result"]["isError"] is False, f"second save failed: {replies[second_save]}")
    expect(first.get("saved"), "the first save reports its path")
    expect("version" not in second and "changes" not in second,
           f"an unchanged save must not record a new version: {second}")

    # ---- 3c. schematic aliases cannot change or merge physical conductors ----
    blink = Path(__file__).resolve().parents[2] / "benchmarks/protovirtuo/fixtures/projects/arduino-blink.dez"
    h = Harness(executable, WORKSPACE / "net-alias")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    opened = h.tool("open_design", {"path": str(blink)})
    matched = h.tool("simulate")
    # The same breadboard conductor now joins differently named schematic symbols.
    rename = h.tool("set_part_properties", {"part": "GND2", "properties": {"net": "RETURN"}})
    conflict = h.tool("simulate")
    restore = h.tool("set_part_properties", {"part": "GND2", "properties": {"net": "GND"}})
    # Disconnect the LED return from the physical rail, keeping the schematic intact.
    disconnected = h.tool("remove_wire", {"wire": 10})
    split = h.tool("simulate")
    replies, _ = h.run()
    for step in (opened, rename, restore, disconnected):
        tool_payload(replies[step])
    matched_v, conflict_v, split_v = [tool_payload(replies[step])["netVoltages"]
                                     for step in (matched, conflict, split)]
    expect(matched_v.get("GND") == 0 and 0 in conflict_v.values(),
           f"matching symbol needs a zero-volt alias and a physical key: {matched_v}")
    expect("GND" not in conflict_v and "RETURN" not in conflict_v and
           matched_v == {**conflict_v, "GND": 0},
           f"conflicting symbols must preserve only physical readings: {conflict_v}")
    expect("GND" not in split_v, f"split return must not claim a shared voltage: {split_v}")

    # Wire the two halves of a row via a single SYB-500 rail segment. Both
    # results must reflect the final net, even if the second pair merges nets.
    h = Harness(executable, WORKSPACE / "wiring")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    h.tool("new_design")
    h.tool("add_part", {"type": "breadboard", "properties": {"size": "SYB-500"}})
    pairs = [["BB1.1u1", "BB1.1j8"], ["BB1.1a8", "BB1.1u15"]]
    payload = {"wires": pairs, "color": "#11bb99"}
    batch = h.tool("connect", payload)
    before_tidy = h.tool("get_design")
    tidy = h.tool("tidy_wires")
    after_tidy = h.tool("get_design")
    output = WORKSPACE / "wiring" / "result.pvt"
    saved = h.tool("save_design", {"path": str(output)})
    replies, _ = h.run()
    for tool, index in [("connect", batch), ("tidy_wires", tidy)]:
        value = tool_payload(replies[index])
        expect(value == replies[index]["result"].get("structuredContent"),
               f"{tool}: text and structured results differ")
        expect(not schema_errors(output_schemas[tool], value), f"{tool}: result violates output schema")
    results = tool_payload(replies[batch])["connected"]
    expect(len(results) == 2 and results[0].startswith("BB1.1u1") and results[1].startswith("BB1.1a8") and
           results[0].rsplit("(", 1)[1] == results[1].rsplit("(", 1)[1], f"ordered final nets: {results}")
    expect(tool_payload(replies[tidy]) == {"tidied": 2, "wires_in_view": 2}, "both jumpers routed")
    expect(tool_payload(replies[before_tidy]) == tool_payload(replies[after_tidy]),
           "tidying must preserve wire ids, endpoints and nets")
    tool_payload(replies[saved])
    project = json.loads(output.read_text())
    wires = project["wires"]
    expect(len(wires) == 2 and all(w["view"] == "breadboard" and w["color"].lower() == "#11bb99" and
                                   w.get("tidy") and len(w["points"]) >= 3 for w in wires),
           f"saved jumpers have bends, colour and physical view: {wires}")

    # Reopen the same board with one hand-placed bend and one straight lead.
    # Check the stored routes because get_design only reports the endpoints.
    for wire in wires:
        wire.pop("tidy", None)
        wire["points"] = [wire["points"][0], wire["points"][-1]]
    wires[0]["points"].insert(1, [700, 800])
    manual = output.with_name("manual.pvt")
    manual.write_text(json.dumps(project))
    h = Harness(executable, WORKSPACE / "manual")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    opened = h.tool("open_design", {"path": str(manual)})
    protected = manual.with_name("protected.pvt")
    replaced = manual.with_name("replaced.pvt")
    default = h.tool("tidy_wires")
    saved = h.tool("save_design", {"path": str(protected)})
    forced = h.tool("tidy_wires", {"include_manual": True})
    resaved = h.tool("save_design", {"path": str(replaced)})
    replies, _ = h.run()
    for result in (opened, saved, resaved):
        tool_payload(replies[result])
    expect(tool_payload(replies[default])["tidied"] == 1, "default routing skips hand bends")
    expect(tool_payload(replies[forced])["tidied"] == 2, "opt-in routes both wires")
    first, second = json.loads(protected.read_text())["wires"]
    expect(first == wires[0], "tidying should preserve the manual bend")
    expect(second.get("tidy") and len(second["points"]) >= 3, "straight jumper must be routed")
    first = json.loads(replaced.read_text())["wires"][0]
    expect(first.get("tidy") and first["points"] != wires[0]["points"], "explicit opt-in replaces bends")

    # ---- 4. domain failures: isError with structured issues, state unchanged ----
    h = Harness(executable, WORKSPACE / "domain")
    h.rpc("initialize", {"protocolVersion": PROTOCOL})
    h.tool("new_design", {"title": "Domain"})
    h.tool("add_part", {"type": "breadboard"})
    h.tool("add_part", {"type": "resistor"})
    baseline = h.tool("get_design", {})
    failures_to_check = [
        (h.tool("move_part", {"part": "R1", "view": "schematic", "x": 10, "rotation": 45}),
         "INVALID_ROTATION", "rotation must be"),
        (h.tool("remove_part", {"part": 99}), "PART_NOT_FOUND", "no part 99"),
        (h.tool("get_design", {"bogus": 1}), "INVALID_ARGUMENTS", "unknown argument 'bogus'"),
        (h.tool("move_part", {"part": 2.5, "view": "schematic"}), "INVALID_ARGUMENTS", "argument 'part'"),
        (h.tool("move_part", {"part": "R1"}), "INVALID_ARGUMENTS", "missing required argument"),
        (h.tool("place_on_breadboard", {"part": "R1", "pin": "pin0", "breadboard": "BB1", "hole": "zzz"}),
         "PIN_NOT_FOUND", "has no hole"),
        (h.tool("load_example", {"name": -1}), "DOMAIN_REJECTED", "no such example"),
        (h.tool("list_part_models", {"scope": "bogus"}), "INVALID_ARGUMENTS", "expected one of"),
        (h.tool("connect", {"from_part": "R1", "from_pin": "pin0", "to_part": "R1", "to_pin": "pin1",
                            "views": ["schematic", "schematic"]}), "INVALID_ARGUMENTS", "duplicate item"),
        (h.tool("connect", {"wires": [["R1.pin0", "BB1.f1"], ["R1.pin1", "BB1.invalid"]]}),
         "PIN_NOT_FOUND", "wires[1][1]"),
        (h.tool("connect", {"wires": [["R1.pin0", "BB1.f1"], ["Unknown.pin1", "BB1.f2"]]}),
         "PART_NOT_FOUND", "wires[1][0]"),
        (h.tool("connect", {"wires": [["R1.pin0", "missing-dot"]]}), "INVALID_ENDPOINT", "part.pin"),
        (h.tool("connect", {"wires": []}), "INVALID_ARGUMENTS", "number of items"),
        (h.tool("connect", {"wires": [["R1.pin0"]]}), "INVALID_ARGUMENTS", "wires[0]"),
        (h.tool("connect", {"wires": [["R1.pin0", 0]]}), "INVALID_ARGUMENTS", "wires[0][1]"),
        (h.tool("connect", {"wires": [["R1.pin0", "BB1.f1"]] * 257}), "INVALID_ARGUMENTS", "number of items"),
        (h.tool("connect", {"wires": [["R1.pin0", "BB1.f1"]], "from_pin": "pin0"}),
         "INVALID_ARGUMENTS", "from_pin"),
        (h.tool("connect", {"from_part": "R1"}), "INVALID_ARGUMENTS", "missing required argument"),
        (h.tool("tidy_wires", {"view": "invalid"}), "UNKNOWN_VIEW", "unknown view"),
    ]
    exclusive = h.tool("import_part_model", {"block": "[EXCLUSIVE]\ntitle = X\n", "path": "x.dezpart"})
    after = h.tool("get_design", {})
    replies, _ = h.run()
    for message_id, code, needle in failures_to_check:
        reply = replies[message_id]
        text = reply["result"]["content"][0]["text"]
        expect(reply["result"]["isError"] is True, f"domain failure must be isError: {reply}")
        expect(text.startswith("Error: "), "domain failure keeps the legacy text prefix")
        expect(needle in text, f"domain failure message lost {needle!r}: {text}")
        issues = reply["result"].get("structuredContent", {}).get("issues")
        expect(isinstance(issues, list) and issues and issues[0]["code"] == code,
               f"domain failure must carry issue {code}: {reply}")
        expect(issues[0]["severity"] == "error" and "pointer" in issues[0] and issues[0]["message"],
               "domain issue carries severity/pointer/message")
        if needle.startswith("wires[1]["):
            expect(issues[0]["pointer"] == "/wires/1/" + needle[-2],
                   f"batch endpoint error must identify the failing part or pin: {issues}")
        expect(issues[0]["code"] != "COMMAND_EXCEPTION",
               f"a typed domain failure must not be flattened into COMMAND_EXCEPTION: {reply}")
    expect(replies[exclusive]["result"]["isError"] and
           replies[exclusive]["result"]["structuredContent"]["issues"][0]["code"] == "EXCLUSIVE_SOURCE",
           f"multiple import sources must be rejected: {replies[exclusive]}")
    expect(tool_payload(replies[baseline]) == tool_payload(replies[after]),
           "every rejected domain call left the design unchanged")

    # ---- 5. protocol errors: envelope/parse/method vs legacy tool errors ----
    h = Harness(executable, WORKSPACE / "protocol")
    h.send("{")
    h.send('"a scalar is not a request"')
    h.send({"jsonrpc": "1.0", "id": 101, "method": "ping"})
    h.send({"jsonrpc": "2.0", "id": 102})
    h.send({"jsonrpc": "2.0", "id": 103, "method": 7})
    h.send({"jsonrpc": "2.0", "id": 104, "method": "nope/method"})
    h.send({"jsonrpc": "2.0", "id": 105, "method": "initialize", "params": {"protocolVersion": 42}})
    h.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
    init = h.rpc("initialize", {"protocolVersion": PROTOCOL})
    unknown_tool = h.tool("unknown_tool", {})
    bad_params = h.rpc("tools/call", [])
    bad_args = h.tool("new_design", [])
    ping = h.rpc("ping")
    replies, raw_replies = h.run()
    expect(raw_replies[0]["error"]["code"] == -32700, f"malformed JSON must be -32700: {raw_replies[0]}")
    expect(raw_replies[0]["id"] is None, "a parse error replies with a null id")
    expect(raw_replies[1]["error"]["code"] == -32600, f"non-object request must be -32600: {raw_replies[1]}")
    expect(replies[101]["error"]["code"] == -32600, f"wrong jsonrpc version must be -32600: {replies[101]}")
    expect(replies[102]["error"]["code"] == -32600, f"missing method must be -32600: {replies[102]}")
    expect(replies[103]["error"]["code"] == -32600, f"non-string method must be -32600: {replies[103]}")
    expect(replies[104]["error"]["code"] == -32601, f"unknown method must be -32601: {replies[104]}")
    expect(replies[105]["error"]["code"] == -32602, f"invalid initialize params must be -32602: {replies[105]}")
    expect(sum(1 for reply in raw_replies if reply.get("id") is None) == 2,
           "only the malformed and non-object messages answer with a null id")
    expect(len(raw_replies) == 12, f"a valid notification must not get a response: {len(raw_replies)}")
    expect(replies[init]["result"]["protocolVersion"] == PROTOCOL, "initialize succeeded")
    # The frozen legacy channel keeps tool-level wording (T03 regression).
    expect(replies[unknown_tool]["result"]["isError"] and
           "unknown tool" in replies[unknown_tool]["result"]["content"][0]["text"],
           "legacy mode keeps an unknown tool as isError")
    expect(replies[bad_params]["result"]["isError"] and
           "params must be an object" in replies[bad_params]["result"]["content"][0]["text"],
           "legacy mode keeps invalid tools/call params as isError")
    expect(replies[bad_args]["result"]["isError"] and
           "arguments must be an object" in replies[bad_args]["result"]["content"][0]["text"],
           "legacy mode keeps non-object arguments as isError")
    expect(replies[ping]["result"] == {}, "ping still answers an empty result")

    # ---- 6. strict protocol mode: -32602 with an argument locator ----
    h = Harness(executable, WORKSPACE / "strict", strict=True)
    init = h.rpc("initialize", {"protocolVersion": PROTOCOL})
    unknown_tool = h.tool("unknown_tool", {})
    ill_typed = h.tool("move_part", {"part": 2.5, "view": "schematic"})
    missing = h.tool("move_part", {"view": "schematic"})
    unknown_arg = h.tool("get_design", {"bogus": 1})
    bad_params = h.rpc("tools/call", [])
    replies, _ = h.run()
    for message_id, pointer in ((unknown_tool, None), (ill_typed, "/part"), (missing, "/part"),
                                (unknown_arg, "/bogus")):
        reply = replies[message_id]
        expect("error" in reply and reply["error"]["code"] == -32602,
               f"strict mode must answer -32602: {reply}")
        expect("result" not in reply, "protocol errors never masquerade as tool results")
        if pointer is not None:
            expect(reply["error"].get("data", {}).get("pointer") == pointer,
                   f"strict -32602 must locate the argument {pointer}: {reply}")
    expect(replies[bad_params]["error"]["code"] == -32602, f"strict params error must be -32602: {replies[bad_params]}")

    if failures:
        print(f"FAIL: {len(failures)} contract assertion(s) failed")
        return 1
    print(f"PASS: negotiation, {len(TOOLS)} clean tool specs, schema enforcement, structured results, "
          "layered errors, strict -32602 mode")
    return 0


if __name__ == "__main__":
    os.environ.pop("PV_MCP_CATALOG", None)  # Exercise the default full contract.
    sys.exit(main(str(Path(sys.argv[1]).resolve(strict=True))))
