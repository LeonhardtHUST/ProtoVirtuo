#!/usr/bin/env python3
"""Record the T18 benchmark tool-call transcripts with the shipped binary.

Each transcript is *recorded*, never hand-written: for every scenario step this
script resolves the templated arguments, sends the real ``tools/call`` request to
``designElectronics --mcp --standalone`` through the bounded stdio client, and
writes the line only after a response returned. Dynamic values stay as
``${sN.json.…}`` templates so a replay re-binds them against a fresh process; the
``observed`` block carries the recorder's evidence (response hash, error flag).

    PV_TEST_BINARY=/path/to/designElectronics \
        python3 -B benchmarks/protovirtuo/tools/record_transcripts.py
    python3 -B benchmarks/protovirtuo/tools/record_transcripts.py --task P01-blink-simulate-save

Run order: ``tools/make_fixtures.py`` first (fixtures are frozen inputs), then this
script. The runner is the independent consumer; it never records.
"""

import argparse
import json
import os
import pathlib
import shutil
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
BENCH = HERE.parent
REPO = BENCH.parent.parent
sys.path.insert(0, str(BENCH))
sys.path.insert(0, str(REPO / "tests" / "harness"))

import runner  # noqa: E402  (shared templating, normalization and hashing)

LED = "$path:fixtures/components/led.dezpart"
LED_ALT = "$path:fixtures/components/led-alt.dezpart"
RESISTOR = "$path:fixtures/components/resistor.dezpart"
BLINK = "$path:fixtures/projects/blink-on-breadboard.dez"
BUNDLE = "$file:fixtures/bundles/blink-unit.pvbundle"

FREE_VIEWS = {
    "breadboard": {"anchor": [1000, 2500]},
    "schematic": {"anchor": [4000, 4000]},
    "pcb": {"anchor": [4000, 4000]},
}
OCCUPIED_VIEWS = {"breadboard": {"anchor": [1000, 0]}}


def step(tool, arguments):
    return {"name": tool, "arguments": arguments}


# Scenario steps, in order. ``s1``.. are assigned by position.
SCENARIOS = {
    "P01-blink-simulate-save": [
        step("open_design", {"path": "$path:fixtures/projects/arduino-blink.dez"}),
        step("get_design", None),
        step("simulate", {}),
        step("save_design", {"path": "$run:P01-blink.dez", "message": "T18 no-model replay"}),
        step("open_design", {"path": "${s4.json.saved}"}),
        step("get_design", None),
    ],
    "P02-legacy-named-net-migration": [
        step("open_design", {"path": "$path:fixtures/projects/legacy-named-net.dez"}),
        step("get_design", None),
        step("save_design", {"path": "$run:P02-legacy.dez", "message": "T18 legacy migration"}),
        step("open_design", {"path": "${s3.json.saved}"}),
        step("get_design", None),
    ],
    "P03-library-import-receipt": [
        step("library_validate", {"source": {"path": LED}}),
        step("get_library_settings", {}),
        step("library_plan_import", {
            "source": {"path": LED},
            "expected_library_revision": "${s2.json.library.revision}",
        }),
        step("library_commit_import", {
            "plan_id": "${s3.json.plan_id}",
            "operation_id": "op-p03-import",
            "expected_library_revision": "${s2.json.library.revision}",
        }),
        step("library_commit_import", {
            "plan_id": "${s3.json.plan_id}",
            "operation_id": "op-p03-import",
            "expected_library_revision": "${s2.json.library.revision}",
        }),
        step("library_list", {"kind": "component"}),
    ],
    "P04-stale-operation-retry": [
        step("library_validate", {"source": {"path": LED}}),
        step("library_plan_import", {
            "source": {"path": LED},
            "expected_library_revision": 0,
        }),
        step("library_commit_import", {
            "plan_id": "${s2.json.plan_id}",
            "operation_id": "op-p04-main",
            "expected_library_revision": 0,
        }),
        step("library_plan_import", {
            "source": {"path": RESISTOR},
            "expected_library_revision": "${s3.json.receipt.after_revision}",
        }),
        step("library_commit_import", {
            "plan_id": "${s4.json.plan_id}",
            "operation_id": "op-p04-main",
            "expected_library_revision": "${s3.json.receipt.after_revision}",
        }),
        step("library_list", {"kind": "component"}),
        step("library_commit_import", {
            "plan_id": "${s2.json.plan_id}",
            "operation_id": "op-p04-main",
            "expected_library_revision": 0,
        }),
        step("library_list", {"kind": "component"}),
    ],
    "P05-assembly-capture-insert-undo": [
        step("open_design", {"path": BLINK}),
        step("get_design", None),
        step("assembly_bundle_capture", {
            "selection": {"parts": [2, 3]},
            "bundle": {"id": "blink-unit", "name": "Blink unit", "version": "1.0.0"},
            "include_bundle": True,
        }),
        step("assembly_bundle_insert", {
            "bundle_content": "${s3.json.bundle_content}",
            "views": FREE_VIEWS,
            "preview": True,
        }),
        step("assembly_bundle_insert", {
            "bundle_content": "${s3.json.bundle_content}",
            "views": FREE_VIEWS,
            "apply": True,
            "operation_id": "op-p05-insert",
        }),
        step("get_design", None),
        step("undo_transaction", {
            "locator": "${s5.json.receipt.locator}",
            "operation_id": "op-p05-undo",
        }),
        step("get_design", None),
        step("redo_transaction", {
            "locator": "${s5.json.receipt.locator}",
            "operation_id": "op-p05-redo",
        }),
        step("get_design", None),
    ],
    "P06-bundle-insert-occupied-hole": [
        step("open_design", {"path": BLINK}),
        step("get_design", None),
        step("assembly_bundle_insert", {
            "bundle_content": BUNDLE,
            "views": OCCUPIED_VIEWS,
            "preview": True,
        }),
        step("assembly_bundle_insert", {
            "bundle_content": BUNDLE,
            "views": OCCUPIED_VIEWS,
            "apply": True,
            "operation_id": "op-p06-insert",
        }),
        step("assembly_bundle_insert", {
            "bundle_content": BUNDLE,
            "views": OCCUPIED_VIEWS,
            "preview": True,
        }),
        step("get_design", None),
    ],
    "P07-catalog-deterministic-install": [
        step("library_validate", {"source": {"path": LED}}),
        step("library_plan_import", {"source": {"path": LED}, "expected_library_revision": 0}),
        step("library_commit_import", {
            "plan_id": "${s2.json.plan_id}",
            "operation_id": "op-p07-led",
            "expected_library_revision": 0,
        }),
        step("library_plan_import", {
            "source": {"path": RESISTOR},
            "expected_library_revision": "${s3.json.receipt.after_revision}",
        }),
        step("library_commit_import", {
            "plan_id": "${s4.json.plan_id}",
            "operation_id": "op-p07-resistor",
            "expected_library_revision": "${s3.json.receipt.after_revision}",
        }),
        step("catalog_bundle_build", {
            "id": "starter-kit",
            "name": "Starter kit",
            "version": "1.0.0",
            "members": ["${s3.json.ref}", "${s5.json.ref}"],
            "include_document": True,
            "include_content": True,
        }),
        step("catalog_bundle_build", {
            "id": "starter-kit",
            "name": "Starter kit",
            "version": "1.0.0",
            "members": ["${s3.json.ref}", "${s5.json.ref}"],
        }),
        step("catalog_bundle_analyze", {
            "source": {"inline": "${s6.json.content}"},
            "expected_library_revision": "${s5.json.receipt.after_revision}",
        }),
        step("catalog_bundle_install", {
            "plan_id": "${s8.json.plan_id}",
            "operation_id": "op-p07-catalog",
            "expected_library_revision": "${s5.json.receipt.after_revision}",
        }),
        step("catalog_bundle_export", {"ref": "${s6.json.ref}"}),
    ],
    "D01-rejected-insert-speculative-ids": [
        step("open_design", {"path": BLINK}),
        step("assembly_bundle_insert", {
            "bundle_content": BUNDLE,
            "views": OCCUPIED_VIEWS,
            "preview": True,
        }),
        step("get_design", None),
    ],
    "D02-durable-uninstall": [
        step("library_validate", {"source": {"path": LED}}),
        step("library_plan_import", {"source": {"path": LED}, "expected_library_revision": 0}),
        step("library_commit_import", {
            "plan_id": "${s2.json.plan_id}",
            "operation_id": "op-d02-led",
            "expected_library_revision": 0,
        }),
        step("library_validate", {"source": {"path": LED_ALT}}),
        step("library_plan_import", {
            "source": {"path": LED_ALT},
            "expected_library_revision": "${s3.json.receipt.after_revision}",
            "resolutions": [{
                "ref": "${s4.json.ref}",
                "decision": "install_inactive",
                "active_before": "${s3.json.ref}",
            }],
        }),
        step("library_commit_import", {
            "plan_id": "${s5.json.plan_id}",
            "operation_id": "op-d02-led-alt",
            "expected_library_revision": "${s3.json.receipt.after_revision}",
        }),
        step("library_list", {"kind": "component"}),
        step("library_remove", {
            "ref": "${s4.json.ref}",
            "operation_id": "op-d02-remove-alt",
            "expected_library_revision": "${s6.json.receipt.after_revision}",
        }),
        step("library_list", {"kind": "component"}),
    ],
}


def record_task(task_id, exe, exe_sha, prereg_sha):
    scenario = SCENARIOS[task_id]
    scratch = tempfile.mkdtemp(prefix=f"pv-record-{task_id}-")
    lines = [{
        "kind": "transcript_meta",
        "schema_version": 1,
        "task": task_id,
        "binary_sha256": exe_sha,
        "preregistration_sha256": prereg_sha,
        "protocol_version": runner.PROTOCOL_VERSION,
        "recorder": "benchmarks/protovirtuo/tools/record_transcripts.py",
        "recorded_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
    }]
    mcp = runner._load_client_module()
    client = mcp.McpStdioClient(exe, scratch,
                                request_timeout=30.0, total_timeout=180.0,
                                protocol_version=runner.PROTOCOL_VERSION)
    results = {}
    try:
        with client:
            for index, params in enumerate(scenario, 1):
                step_id = f"s{index}"
                resolved = runner.resolve_value(params, results, BENCH, pathlib.Path(scratch))
                response = runner.call_tool(client, resolved, 30.0)
                results[step_id] = response
                observed = {
                    "isError": response["isError"],
                    "response_sha256": runner.digest(response),
                    "json_root": sorted(response["json"].keys())[:24]
                    if isinstance(response["json"], dict) else
                    (f"array[{len(response['json'])}]" if isinstance(response["json"], list) else None),
                    "text_head": response["text"][:120].replace("\n", " "),
                }
                lines.append({
                    "step": step_id,
                    "method": "tools/call",
                    "params": params,
                    "observed": observed,
                })
    finally:
        client.close()
        shutil.rmtree(scratch, ignore_errors=True)
    return lines


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", default=os.environ.get("PV_TEST_BINARY"))
    parser.add_argument("--task", action="append", default=[],
                        help="record only this task id (repeatable)")
    parser.add_argument("--out-dir", default=str(BENCH / "transcripts"))
    args = parser.parse_args(argv)
    if not args.exe:
        parser.error("no binary; pass --exe or set PV_TEST_BINARY")
    exe = pathlib.Path(args.exe).resolve(strict=True)
    exe_sha = runner.file_digest(exe)
    prereg_sha = runner.file_digest(BENCH / "PREREGISTRATION.md")
    out_dir = pathlib.Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    selected = args.task or sorted(SCENARIOS)
    unknown = set(selected) - set(SCENARIOS)
    if unknown:
        parser.error(f"unknown task(s): {sorted(unknown)}")
    for task_id in selected:
        lines = record_task(task_id, str(exe), exe_sha, prereg_sha)
        target = out_dir / f"{task_id}.jsonl"
        target.write_text("".join(json.dumps(line, ensure_ascii=False) + "\n" for line in lines),
                          encoding="utf-8")
        print(f"recorded {target.name}: {len(lines) - 1} step(s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
