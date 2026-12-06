#!/usr/bin/env python3
"""G2/G3 gate probe: drive the real product over MCP and check resource and
bundle behaviour end to end on an isolated store.

Run with the integration binary:
    python3 -B tests/harness/gate_resources_probe.py <binary> <scratch-dir>
Exit 0 only when every assertion holds; the JSON report is written next to the
scratch directory as gate-report.json.
"""
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from mcp_stdio_client import McpError, McpStdioClient  # noqa: E402


def main(binary, root):
    root = pathlib.Path(root)
    root.mkdir(parents=True, exist_ok=True)
    report = {"scope": "G2/G3 resource and bundle gate", "checks": [], "status": "running"}
    failures = []

    def check(name, condition, detail=""):
        report["checks"].append({"name": name, "ok": bool(condition), "detail": detail})
        if not condition:
            failures.append(name + (": " + detail if detail else ""))

    client = McpStdioClient(binary, root, request_timeout=30, total_timeout=180)
    try:
        client.__enter__()
        listing = client.request("tools/list")
        names = {tool["name"] for tool in listing["tools"]}
        check("frozen legacy tools", {"list_parts", "export_part_model", "get_design"} <= names)
        check("resource tools", {"library_list", "library_export", "library_validate"} <= names)
        check("bundle tools", {"catalog_bundle_build", "assembly_bundle_capture"} <= names)

        # G2: a builtin template is listed and exports exact bytes without unpacking.
        templates = client.call_tool("library_list", {"kind": "template"})
        check("template list", not templates["isError"], templates["text"][:160])
        rows = (templates["json"] or {}).get("items") or (templates["json"] or {}).get("resources") or []
        check("four builtin templates", len(rows) >= 4, json.dumps(rows)[:200])
        builtin = next((row for row in rows if row.get("ref", {}).get("id") == "half-plus"), None)
        check("half-plus builtin present", builtin is not None, json.dumps(rows)[:200])
        if builtin:
            exported = client.call_tool("library_export", {"ref": builtin["ref"]})
            check("builtin export succeeds", not exported["isError"], exported["text"][:200])
            payload = exported["json"] or {}
            check("export carries exact bytes or artifact",
                  bool(payload.get("bytes") or payload.get("content") or payload.get("artifact")),
                  json.dumps(sorted(payload))[:200])
            exact = payload.get("content") or payload.get("bytes") or ""
            validated = client.call_tool("library_validate", {"source": {"inline": exact}})
            check("exported bytes validate", not validated["isError"], validated["text"][:200])

        # G3: catalog bundle tools exist and reject an unresolved member cleanly.
        built = client.call_tool("catalog_bundle_build", {"members": [{"kind": "template", "id": "missing_ref"}]})
        check("catalog build rejects unresolved member", built["isError"], built["text"][:200])

        # G3: assembly capture refuses an empty selection without touching the document.
        before = client.call_tool("get_design", {})
        captured = client.call_tool("assembly_bundle_capture", {"selection": {"parts": []}})
        check("empty capture is a domain rejection", captured["isError"], captured["text"][:200])
        after = client.call_tool("get_design", {})
        check("rejection leaves the document unchanged",
              (before["json"] or {}).get("parts") == (after["json"] or {}).get("parts"))
        report["status"] = "ok" if not failures else "failed"
    except McpError as error:
        report.update(status="failed", error=f"{error.code}: {error}")
        failures.append(report["error"])
    finally:
        report["exit_code"] = client.close()
        report["failures"] = failures
        (root / "gate-report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n",
                                              encoding="utf-8")
        print(json.dumps({"status": report["status"], "checks": len(report["checks"]),
                          "failures": failures}, ensure_ascii=False, indent=2))
    return 0 if report["status"] == "ok" else 1


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: gate_resources_probe.py <binary> <scratch-dir>")
    raise SystemExit(main(sys.argv[1], sys.argv[2]))
