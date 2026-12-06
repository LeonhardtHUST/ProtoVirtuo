#!/usr/bin/env python3
"""Generate the ProtoVirtuo benchmark fixtures with the shipped binary.

Every fixture is either a straight copy of a checked-in repository fixture or is
produced by the product itself through the documented MCP tools. This script is
run once; the resulting bytes are committed and then frozen. The benchmark never
regenerates fixtures while scoring.

    PV_TEST_BINARY=/path/to/designElectronics \
        python3 -B benchmarks/protovirtuo/tools/make_fixtures.py

The script is idempotent: it overwrites the generated files with identical bytes
(verified by running the recorder after it; see fixtures/README.md).
"""

import hashlib
import json
import pathlib
import shutil
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
BENCH = HERE.parent
REPO = BENCH.parent.parent


def sha256(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def main():
    sys.path.insert(0, str(REPO / "tests" / "harness"))
    from mcp_stdio_client import McpStdioClient  # noqa: E402

    import os

    candidate = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("PV_TEST_BINARY", "")
    if not candidate:
        raise SystemExit("usage: make_fixtures.py <designElectronics binary> "
                         "(or set PV_TEST_BINARY)")
    exe = pathlib.Path(candidate).resolve(strict=True)
    binary_sha = sha256(exe)

    projects = BENCH / "fixtures" / "projects"
    components = BENCH / "fixtures" / "components"
    bundles = BENCH / "fixtures" / "bundles"
    for directory in (projects, components, bundles):
        directory.mkdir(parents=True, exist_ok=True)

    # 1. The shipped example is a legacy `designElectronics` v1 file that the
    #    product deliberately refuses as an ambiguous legacy override; load the
    #    example through the documented loader and save the native v4 form.
    # 2. Checked-in synthetic legacy named-net fixture, copied byte-for-byte.
    shutil.copyfile(REPO / "tests" / "fixtures" / "acceptance" / "netlist" / "legacy-v4-named-net.dez",
                    projects / "legacy-named-net.dez")

    with tempfile.TemporaryDirectory(prefix="pv-fixtures-") as scratch:
        with McpStdioClient(exe, scratch) as client:
            example = client.call_tool("load_example", {"name": "Arduino LED on pin 13"})
            if example["isError"]:
                raise SystemExit(f"load_example failed: {example['text'][:400]}")
            saved_example = client.call_tool(
                "save_design",
                {"path": str(projects / "arduino-blink.dez"),
                 "message": "T18 benchmark fixture"})
            if saved_example["isError"]:
                raise SystemExit(f"save_design(example) failed: {saved_example['text'][:400]}")

            # 3. A small breadboard design captured from the product itself.
            client.call_tool("new_design")
            for part_type, label in (("breadboard", "BB1"), ("resistor", "R1"), ("led", "LED1")):
                client.call_tool("add_part", {"type": part_type, "label": label})
            client.call_tool("place_on_breadboard",
                             {"part": "R1", "pin": "pin0", "breadboard": "BB1", "hole": "e10"})
            client.call_tool("place_on_breadboard",
                             {"part": "LED1", "pin": "anode", "breadboard": "BB1", "hole": "e13"})
            client.call_tool("connect", {"from_part": "R1", "from_pin": "pin1",
                                         "to_part": "LED1", "to_pin": "anode"})
            saved = client.call_tool("save_design",
                                     {"path": str(projects / "blink-on-breadboard.dez"),
                                      "message": "T18 benchmark fixture"})
            if saved["isError"]:
                raise SystemExit(f"save_design failed: {saved['text'][:400]}")

            # 4. Component descriptors through the documented export tool.
            for part_type in ("led", "resistor"):
                model = client.call_tool("export_part_model", {"type": part_type})
                if model["isError"]:
                    raise SystemExit(f"export_part_model({part_type}) failed: {model['text'][:400]}")
                (components / f"{part_type}.dezpart").write_text(
                    json.dumps(model["json"], ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

            # 5. A second descriptor for the same logical id: a differing display
            #    name changes the content hash and forces the documented
            #    RESOURCE_CONFLICT / install_inactive path.
            alt = client.call_tool("export_part_model", {"type": "led"})["json"]
            alt["meta"]["name"] = "Red LED alt"
            (components / "led-alt.dezpart").write_text(
                json.dumps(alt, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")

            # 6. An assembly bundle captured from the generated project.
            reopened = client.call_tool("open_design",
                                        {"path": str(projects / "blink-on-breadboard.dez")})
            if reopened["isError"]:
                raise SystemExit(f"open_design failed: {reopened['text'][:400]}")
            design = client.call_tool("get_design")["json"]
            ids = {part["label"]: part["id"] for part in design["parts"]}
            capture = client.call_tool("assembly_bundle_capture", {
                "selection": {"parts": [ids["R1"], ids["LED1"]]},
                "bundle": {"id": "blink-unit", "name": "Blink unit", "version": "1.0.0"},
                "include_bundle": True,
            })
            if capture["isError"]:
                raise SystemExit(f"assembly_bundle_capture failed: {capture['text'][:400]}")
            content = capture["json"]["bundle_content"]
            (bundles / "blink-unit.pvbundle").write_bytes(content.encode("utf-8"))

    provenance = {
        "binary_sha256": binary_sha,
        "fixtures": {
            "projects/arduino-blink.dez":
                "load_example(name='Arduino LED on pin 13') + save_design (native ProtoVirtuo v4; "
                "the shipped examples/Arduino_LED_on_pin_13.dez itself is legacy v1 and is "
                "refused by design as AMBIGUOUS_LEGACY_OVERRIDE)",
            "projects/legacy-named-net.dez":
                "copy of tests/fixtures/acceptance/netlist/legacy-v4-named-net.dez",
            "projects/blink-on-breadboard.dez":
                "new_design + add_part x3 + place_on_breadboard x2 + connect + save_design",
            "components/led.dezpart": "export_part_model(type=led)",
            "components/resistor.dezpart": "export_part_model(type=resistor)",
            "components/led-alt.dezpart": "export_part_model(type=led) with meta.name changed",
            "bundles/blink-unit.pvbundle":
                "assembly_bundle_capture on blink-on-breadboard.dez (exact bundle_content)",
        },
        "sha256": {str(path.relative_to(BENCH)): sha256(path)
                   for path in sorted(BENCH.glob("fixtures/*/*"))},
    }
    (BENCH / "fixtures" / "provenance.json").write_text(
        json.dumps(provenance, ensure_ascii=False, indent=2, sort_keys=True) + "\n",
        encoding="utf-8")
    for name, digest in provenance["sha256"].items():
        print(f"{digest}  {name}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
