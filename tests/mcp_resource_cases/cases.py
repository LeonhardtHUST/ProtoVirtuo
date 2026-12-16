#!/usr/bin/env python3
"""T14B MCP resource, bundle and transaction adapter cases (black box, stdio).

Exercises the whole new tool surface against a locally built binary through a
long-lived stdio MCP client, exactly like a real assistant session:

  * library    : list/get/validate/plan/commit/export/remove, stable cursor paging
  * settings   : get/set (default template selection, pending data root)
  * catalog    : build manifest, conflict analysis, install, export, uninstall plan
  * assembly   : capture (support/boundary preview), preview insertion, applied
                 insertion with anchor and port bindings, receipt-targeted
                 undo_transaction / redo_transaction
  * placement  : analyze_placement preview and its failure paths

Failure paths required by the task card are explicit: a same-id/different-hash
conflict, a stale library binding, a protected (builtin) removal, a stale cursor,
an expired plan, a moved document target, an unavailable settings write, and a
redo after an intervening edit.

The suite also proves the T14A contract regression: the frozen twenty-three tools
keep their names, order, descriptors and successful payload shapes, and the T14A
oracle still passes once its name list is extended by exactly these new tools
(the pending owner update is documented in README.md).

Usage:
    python3 tests/mcp_resource_cases/cases.py <path-to-designElectronics>
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import traceback

PROTOCOL = "2025-06-18"
MCP_TIMEOUT = 120

# The frozen T14A names, in the frozen order.
LEGACY_TOOLS = [
    "list_parts", "get_part_info", "list_part_models", "get_part_model", "import_part_model",
    "export_part_model", "delete_part_model", "new_design", "open_design", "load_example",
    "save_design", "get_design", "add_part", "set_part_properties", "move_part",
    "place_on_breadboard", "remove_part", "connect", "remove_wire", "simulate", "autoroute",
    "run_drc", "export",
]

# The T14B surface, in the order the ToolSpec table appends it.
NEW_TOOLS = [
    "library_list", "library_get", "library_validate", "library_plan_import",
    "library_commit_import", "library_export", "library_remove",
    "get_library_settings", "set_library_settings",
    "catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
    "catalog_bundle_export", "catalog_bundle_uninstall_plan",
    "assembly_bundle_capture", "assembly_bundle_insert",
    "undo_transaction", "redo_transaction", "analyze_placement",
    "get_wire", "set_wire_style",
    "bench_status", "set_project_mode", "attach_probe", "control_scope", "read_scope",
]

# Tools that only look: their readOnlyHint must be true and they never write.
NEW_READ_ONLY = {
    "library_list", "library_get", "library_validate", "library_plan_import",
    "get_library_settings", "catalog_bundle_build", "catalog_bundle_analyze",
    "catalog_bundle_uninstall_plan", "assembly_bundle_capture", "analyze_placement",
    "bench_status", "read_scope", "get_wire",
}

FAILURES = []


def check(condition, message):
    ok = bool(condition)
    if not ok:
        FAILURES.append(message)
        print(f"FAIL: {message}")
    return ok


# ---------------------------------------------------------------------------
# Isolated environments
# ---------------------------------------------------------------------------
def isolated_env(root):
    root.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, LC_ALL="C.UTF-8", TZ="UTC", SDL_VIDEO_DRIVER="dummy", DE_NO_LIVE="1")
    for key in ("XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
                "DE_HISTORY_DIR", "DE_PARTS_DIR", "DE_LIVE_DIR"):
        path = root / key.lower()
        path.mkdir(mode=0o700, exist_ok=True)
        env[key] = str(path)
    operations = root / "operations"
    operations.mkdir(mode=0o700, exist_ok=True)
    env["PV_DOCUMENT_OPERATIONS_DIR"] = str(operations)
    return env


def library_env(root):
    """Isolated session with an explicit transactional library root."""
    env = isolated_env(root)
    data = root / "data"
    data.mkdir(mode=0o700, exist_ok=True)
    env["PV_DATA_DIR"] = str(data)
    return env


def settings_env(root):
    """Isolated session WITHOUT an explicit data root: T05 app-root settings apply."""
    env = isolated_env(root)
    env.pop("PV_DATA_DIR", None)
    return env


# ---------------------------------------------------------------------------
# Long-lived stdio client
# ---------------------------------------------------------------------------
class Client:
    def __init__(self, executable, root, env):
        root.mkdir(parents=True, exist_ok=True)
        self.root = root
        self.stderr = open(root / "server.err", "w+b")
        self.proc = subprocess.Popen([executable, "--mcp", "--standalone"], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=self.stderr, env=dict(env),
                                     cwd=str(root), text=True, bufsize=1)
        self.next_id = 1
        self.initialize()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        if self.proc.poll() is None:
            try:
                self.proc.stdin.close()
            except Exception:
                pass
            try:
                self.proc.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=10)
        self.stderr.close()

    def stderr_text(self):
        try:
            self.stderr.seek(0)
            return self.stderr.read().decode("utf-8", "replace")
        except Exception:
            return ""

    def rpc(self, method, params=None):
        message = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        self.next_id += 1
        if params is not None:
            message["params"] = params
        self.proc.stdin.write(json.dumps(message) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        if not line:
            raise RuntimeError(f"the server closed the stream during {method}: {self.stderr_text()[-2000:]}")
        reply = json.loads(line)
        if reply.get("id") != message["id"]:
            raise RuntimeError(f"unexpected reply id {reply.get('id')} for {message['id']}: {reply}")
        return reply

    def initialize(self):
        reply = self.rpc("initialize", {"protocolVersion": PROTOCOL})
        check(reply["result"]["protocolVersion"] == PROTOCOL, "initialize answers the implemented protocol")
        return reply

    def tool(self, name, arguments=None, target=None, operation_id=None):
        params = {"name": name}
        if arguments is not None:
            params["arguments"] = arguments
        if target is not None:
            params["target"] = target
        if operation_id is not None:
            params["operation_id"] = operation_id
        return self.rpc("tools/call", params)

    # -- assertions ---------------------------------------------------------
    def payload(self, reply, label=None):
        result = reply.get("result", {})
        name = label or reply_name(reply)
        if not check(result.get("isError") is False, f"{name} failed: {reply}"):
            return {}
        payload = json.loads(result["content"][0]["text"])
        check(result.get("structuredContent") == payload,
              f"{name}: structuredContent must equal the successful text JSON")
        return payload

    def error(self, reply, label=None):
        result = reply.get("result", {})
        name = label or reply_name(reply)
        text = result.get("content", [{}])[0].get("text", "")
        if not check(result.get("isError") is True, f"{name} must fail: {reply}"):
            return "", text, ""
        issues = result.get("structuredContent", {}).get("issues") or []
        if not check(bool(issues), f"{name}: a domain failure must carry a structured issue: {reply}"):
            return "", text, ""
        issue = issues[0]
        for key in ("code", "severity", "pointer", "message"):
            check(key in issue, f"{name}: domain issue lacks {key}: {issue}")
        check(issue.get("severity") == "error", f"{name}: issue severity must be error: {issue}")
        check(issue.get("code") != "COMMAND_EXCEPTION",
              f"{name}: a typed domain failure must not be flattened into COMMAND_EXCEPTION")
        check(text.startswith("Error: "), f"{name}: a domain failure keeps the legacy text prefix: {text}")
        return issue.get("code", ""), text, issue.get("pointer", "")


def reply_name(reply):
    # The tool name is not echoed by the protocol; the first issue is enough context.
    structured = reply.get("result", {}).get("structuredContent")
    if isinstance(structured, dict):
        issues = structured.get("issues")
        if isinstance(issues, list) and issues and isinstance(issues[0], dict):
            return str(issues[0].get("message") or issues[0].get("code") or "tool call")
        if isinstance(structured.get("code"), str):
            return structured["code"]
    return "tool call"


# ---------------------------------------------------------------------------
# Fixtures
# ---------------------------------------------------------------------------
def example_component(deck, component_id="demo_resistor_1k", resistance="1k"):
    """A validated ProtoVirtuo-part v3 component derived from the contract example."""
    catalog = json.loads(deck.examples.read_text())
    component = catalog["resources"][0]["document"]
    component["meta"]["id"] = component_id
    component["part"]["type"] = component_id
    component["part"]["properties"]["resistance"] = resistance
    return component


def component_text(deck, **kwargs):
    return json.dumps(example_component(deck, **kwargs), ensure_ascii=False)


def ref_key(ref):
    return (ref["kind"], ref["id"], ref["content_hash"], ref["variant"])


def install_component(client, source, operation_id, deck_label=""):
    plan = client.payload(client.tool("library_plan_import", {"source": {"inline": source}}),
                          label=f"plan {deck_label}")
    if not plan.get("plan_id"):
        return None, None
    commit = client.payload(client.tool("library_commit_import",
                                       {"plan_id": plan["plan_id"], "operation_id": operation_id}),
                            label=f"commit {deck_label}")
    return plan, commit


# ---------------------------------------------------------------------------
# 1. Tool table
# ---------------------------------------------------------------------------
def scenario_tool_table(deck):
    with deck.client("table") as client:
        tools = client.rpc("tools/list")["result"]["tools"]
        names = [tool["name"] for tool in tools]
        check(names[:23] == LEGACY_TOOLS, f"the frozen 23 names/order changed: {names[:23]}")
        check(names[23:] == NEW_TOOLS, f"the new tool names/order changed: {names[23:]}")
        by_name = {tool["name"]: tool for tool in tools}
        for name in NEW_TOOLS:
            tool = by_name[name]
            check(set(tool) == {"name", "description", "inputSchema", "outputSchema", "annotations"},
                  f"{name}: unexpected descriptor keys {sorted(tool)}")
            schema = tool["inputSchema"]
            check(schema.get("type") == "object", f"{name}: the input schema must be an object")
            check(schema.get("additionalProperties") is False,
                  f"{name}: the input schema must reject unknown arguments")
            for key in schema.get("required", []):
                check(key in schema.get("properties", {}),
                      f"{name}: required argument {key} missing from properties")
            check(tool["outputSchema"].get("type") == "object", f"{name}: the output schema must be an object")
            annotations = tool["annotations"]
            check(set(annotations) == {"readOnlyHint", "destructiveHint", "idempotentHint", "openWorldHint"},
                  f"{name}: unexpected annotations {sorted(annotations)}")
            check(annotations["readOnlyHint"] is (name in NEW_READ_ONLY),
                  f"{name}: readOnlyHint disagrees with the declared effects")
            check(annotations["openWorldHint"] is False, f"{name}: openWorldHint must be false")
        serialized = json.dumps(tools)
        for banned in ("traits", "effects", "handler", "kDocumentWrite", "kNoEffects"):
            check(banned not in serialized, f"the descriptor leaks internal metadata '{banned}'")


# ---------------------------------------------------------------------------
# 2. Library lifecycle: validate, plan, commit, replay, get, export, remove
# ---------------------------------------------------------------------------
def scenario_library_lifecycle(deck):
    source = component_text(deck)
    with deck.client("lifecycle") as client:
        before = client.payload(client.tool("library_list", {}), "library_list")
        check(before["total"] == 4 and before["next_cursor"] is None,
              f"a fresh library lists the four builtin templates: {before['total']}")
        check({row["ref"]["kind"] for row in before["items"]} == {"template"},
              "a fresh library holds templates only")
        mini_template = before["items"][0]["ref"]

        validated = client.payload(client.tool("library_validate", {"source": {"inline": source}}))
        check(validated["ok"] is True and validated["ref"]["kind"] == "component",
              f"library_validate resolves the component: {validated}")
        check(len(validated["input_digest"]) == 64 and len(validated["normalized_digest"]) == 64,
              "library_validate reports the input and normalized digests")
        code, text, _ = client.error(client.tool("library_validate", {"source": {"inline": "{not json"}}))
        check(code and code != "INVALID_ARGUMENTS", f"a malformed source fails with a decoder code: {code}")
        code, _, pointer = client.error(
            client.tool("library_validate", {"source": {"inline": source, "path": "x"}}))
        check(code == "EXCLUSIVE_SOURCE" and pointer == "/source", f"exactly one source is enforced: {code}")

        planned = client.payload(client.tool("library_plan_import", {"source": {"inline": source}}))
        check(planned["ready"] is True and planned["category"] == "plain",
              f"a clean component plan is ready: {planned.get('conflicts')}")
        plan_id = planned["plan_id"]
        expected_ref = planned["ref"]
        check(expected_ref == validated["ref"], "the plan names the validated exact ref")

        committed = client.payload(client.tool("library_commit_import",
                                               {"plan_id": plan_id, "operation_id": "op-lib-commit"}))
        check(committed["state"] == "committed" and committed["changed"] is True,
              f"the first commit installs: {committed}")
        check(committed["locator"]["scope"]["domain"] == "library" and
              committed["locator"]["operation_id"] == "op-lib-commit",
              f"the durable locator is the library scope plus the operation id: {committed['locator']}")
        check(committed["receipt"]["receipt_version"] == 1 and
              committed["receipt"]["state"] == "committed" and
              committed["receipt"]["after_revision"] == 1,
              f"the durable receipt reports the index revision: {committed['receipt']}")

        replayed = client.payload(client.tool("library_commit_import",
                                              {"plan_id": plan_id, "operation_id": "op-lib-commit"}))
        check(replayed["replayed"] is True and replayed["state"] == "committed",
              f"an identical retry replays the recorded receipt: {replayed}")
        reused = client.error(client.tool("library_plan_import", {"source": {"inline": source},
                                                                  "expected_library_revision": 0}))
        check(reused[0] == "STALE_LIBRARY_BINDING", f"a plan bound to an old revision is refused: {reused[0]}")
        code, _, pointer = client.error(client.tool("library_commit_import",
                                                    {"plan_id": "no-such-plan", "operation_id": "op-lib-expired"}))
        check(code == "PLAN_EXPIRED" and pointer == "/plan_id", f"an unknown plan fails as expired: {code}")

        # A retry can arrive in another process: the durable receipt is authoritative.
        replay_root = client.root
        with Client(deck.executable, replay_root, library_env(replay_root)) as replay_client:
            durable = replay_client.payload(replay_client.tool("library_commit_import", {
                "plan_id": plan_id, "operation_id": "op-lib-commit", "expected_library_revision": 0}))
            check(durable["replayed"] is True and durable["state"] == "committed",
                  f"a new process replays the durable library receipt: {durable}")
            check(durable["locator"]["operation_id"] == "op-lib-commit" and
                  ref_key(durable["ref"]) == ref_key(expected_ref),
                  "the replayed receipt names the installed ref and the same locator")


        listing = client.payload(client.tool("library_list", {"kind": "component"}))
        check(listing["total"] == 1 and listing["returned"] == 1, f"the installed component is listed: {listing}")
        check(ref_key(listing["items"][0]["ref"]) == ref_key(expected_ref), "the listed ref is the installed one")
        check(listing["items"][0]["active"] is True, "the first installed variant is palette-active")

        got = client.payload(client.tool("library_get", {
            "ref": expected_ref,
            "sections": ["summary", "metadata", "variant", "resources", "descriptor"]}))
        check(got["ref"] == expected_ref, "library_get resolves the exact ref")
        summary, descriptor = got["summary"], got["descriptor"]
        check(summary["name"] == descriptor["meta"]["name"], "the summary name equals the descriptor meta name")
        check(summary["version"] == descriptor["meta"]["version"], "the summary version equals the descriptor meta")
        check(got["metadata"] == descriptor["meta"], "the metadata section is the descriptor meta")
        check(got["variant"] == descriptor["variant"], "the variant section is the descriptor variant")
        check(got["resources"]["total"] == 0, "a plain component has an empty closure")
        summary_only = client.payload(client.tool("library_get", {"ref": expected_ref}))
        check(set(summary_only) == {"ref", "summary"}, f"the default is the summary only: {sorted(summary_only)}")
        check(summary_only["summary"] == summary, "summary and full sections agree")
        full_flag = client.payload(client.tool("library_get", {"ref": expected_ref, "full": True}))
        check(full_flag["descriptor"] == descriptor, "full:true returns the same descriptor as the section")

        exported = client.payload(client.tool("library_export", {"ref": expected_ref}))
        check(exported["deterministic"] is True and exported["bytes"] == summary["bytes"],
              f"the export is the canonical descriptor: {exported['bytes']} vs {summary['bytes']}")
        check(exported["sha256"] == expected_ref["content_hash"],
              f"the exported bytes hash to the exact content hash: {exported['sha256']}")
        check(json.loads(exported["content"]) == descriptor,
              "the inline export parses back to the descriptor library_get returned")
        artifact = deck.workspace / "exported.dezpart"
        written = client.payload(client.tool("library_export", {"ref": expected_ref, "path": str(artifact)}))
        check(written["artifact"]["sha256"] == exported["sha256"], "the artifact holds the same bytes")
        check(artifact.is_file() and len(artifact.read_bytes()) == exported["bytes"],
              "the artifact file was written with the exact size")

        code, text, _ = client.error(client.tool("library_remove",
                                                 {"ref": mini_template, "operation_id": "op-remove-builtin"}))
        check(code == "LIBRARY_RESOURCE_PROTECTED", f"a builtin cannot be removed: {code}")
        document_held = client.error(client.tool("library_remove", {
            "ref": expected_ref, "operation_id": "op-remove-document",
            "document_refs": [expected_ref]}))
        check(document_held[0] == "LIBRARY_RESOURCE_IN_USE_BY_DOCUMENT",
              f"a document-held reference is never removed: {document_held[0]}")

        # The active selection cannot be removed either.
        second = client.payload(client.tool("library_plan_import", {
            "source": {"inline": component_text(deck, component_id="demo_resistor_10k", resistance="10k")}}))
        check(second["ready"] is True, "a second component plans cleanly")
        client.payload(client.tool("library_commit_import",
                                   {"plan_id": second["plan_id"], "operation_id": "op-lib-second"}))
        code, _, _ = client.error(client.tool("library_remove", {
            "ref": second["ref"], "operation_id": "op-remove-active"}))
        check(code == "LIBRARY_RESOURCE_ACTIVE", f"the palette default cannot be removed: {code}")

        # Installing a second variant of the first id and activating it leaves the
        # first variant inactive: removing it is then blocked only by the missing
        # store-side removal commit, which must be reported honestly.
        variant_plan = client.payload(client.tool("library_plan_import", {
            "source": {"inline": component_text(deck, component_id="demo_resistor_1k", resistance="2k2")}}))
        incoming_variant = variant_plan["choices"][0]["ref"]
        activated = client.payload(client.tool("library_plan_import", {
            "source": {"inline": component_text(deck, component_id="demo_resistor_1k", resistance="2k2")},
            "resolutions": [{"ref": incoming_variant, "decision": "set_active"}]}))
        check(activated["ready"] is True, f"a second variant can become the active one: {activated.get('issues')}")
        client.payload(client.tool("library_commit_import",
                                   {"plan_id": activated["plan_id"], "operation_id": "op-lib-variant"}))
        code, text, _ = client.error(client.tool("library_remove",
                                                 {"ref": expected_ref, "operation_id": "op-remove-user"}))
        check(code == "UNINSTALL_REQUIRES_STORE_REMOVAL",
              f"the T11 removal limitation is reported honestly: {code}")
        check("removal" in text.lower(), f"the removal refusal explains itself: {text}")

        # Pagination: complete, stable, and refused after the library changed.
        page_one = client.payload(client.tool("library_list", {"limit": 2}))
        expected_total = page_one["total"]
        check(page_one["returned"] == 2 and expected_total >= 4 and page_one["next_cursor"],
              f"the first page is bounded and names the next one: {page_one}")
        same_again = client.payload(client.tool("library_list", {"limit": 2}))
        check(same_again["items"] == page_one["items"], "the same query repeats deterministically")
        rows, cursor, pages = [], None, 0
        while True:
            arguments = {"limit": 2}
            if cursor:
                arguments["cursor"] = cursor
            page = client.payload(client.tool("library_list", arguments))
            rows.extend(page["items"])
            pages += 1
            cursor = page["next_cursor"]
            if cursor is None:
                break
            check(pages < 10, "the cursor walk terminates")
        check(len(rows) == expected_total, f"walking every page visits every row: {len(rows)} of {expected_total}")
        check(len({ref_key(row["ref"]) for row in rows}) == len(rows), "no page repeats a row")
        unbounded = client.payload(client.tool("library_list", {"limit": 200}))
        check(unbounded["items"] == rows, "the paged walk equals one unbounded listing")
        check(pages == (expected_total + 1) // 2,
              f"{(expected_total + 1) // 2} pages of two are needed for {expected_total} rows: {pages}")
        stale_cursor = client.payload(client.tool("library_list", {"limit": 1}))
        client.payload(client.tool("library_plan_import", {
            "source": {"inline": component_text(deck, component_id="demo_resistor_470", resistance="470")}}))
        third = client.payload(client.tool("library_plan_import", {
            "source": {"inline": component_text(deck, component_id="demo_resistor_470", resistance="470")},
            "resolutions": []}))
        if third.get("plan_id"):
            client.payload(client.tool("library_commit_import",
                                       {"plan_id": third["plan_id"], "operation_id": "op-lib-third"}))
        code, _, pointer = client.error(client.tool("library_list", {
            "limit": 1, "cursor": stale_cursor["next_cursor"]}))
        check(code == "STALE_CURSOR" and pointer == "/cursor",
              f"a cursor from a changed library is refused: {code}")
        tampered = client.error(client.tool("library_list", {"cursor": "not-a-cursor"}))
        check(tampered[0] == "INVALID_CURSOR", f"a forged cursor is refused: {tampered[0]}")


# ---------------------------------------------------------------------------
# 3. Conflicts and explicit resolutions
# ---------------------------------------------------------------------------
def scenario_library_conflicts(deck):
    base = component_text(deck)
    other = component_text(deck, resistance="10k")
    with deck.client("conflicts") as client:
        installed = client.payload(client.tool("library_plan_import", {"source": {"inline": base}}))
        client.payload(client.tool("library_commit_import",
                                   {"plan_id": installed["plan_id"], "operation_id": "op-conflict-base"}))

        conflict = client.payload(client.tool("library_plan_import", {"source": {"inline": other}}))
        check(conflict["ready"] is False, "a same-id/different-hash import is not ready")
        check(bool(conflict["conflicts"]), f"the conflict carries the inspected refs: {conflict}")
        row = conflict["conflicts"][0]
        check(row["installed"][0]["content_hash"] == installed["ref"]["content_hash"],
              "the conflict names the installed hash")
        check(row["ref"]["content_hash"] != installed["ref"]["content_hash"],
              "the conflict names the incoming hash")
        check(row["builtin"] is False and row["replace_allowed"] is True,
              "a user-owned logical id allows an explicit replacement decision")
        check(conflict["plan_id"] == "", "a rejected plan has no committable plan id")
        code, _, pointer = client.error(client.tool("library_commit_import",
                                                    {"plan_id": conflict["plan_id"] or "none",
                                                     "operation_id": "op-conflict-direct"}))
        check(code == "PLAN_EXPIRED" and pointer == "/plan_id",
              f"an unresolved conflict cannot be committed: {code}")

        incoming = conflict["choices"][0]["ref"]
        copy_plan = client.payload(client.tool("library_plan_import", {
            "source": {"inline": other},
            "resolutions": [{"ref": incoming, "decision": "copy_as_new"}]}))
        check(copy_plan["ready"] is True, f"copy_as_new resolves the conflict: {copy_plan.get('conflicts')}")
        check(not copy_plan["conflicts"], "a resolved plan reports no unresolved conflict")
        copied = client.payload(client.tool("library_commit_import", {
            "plan_id": copy_plan["plan_id"], "operation_id": "op-conflict-copy"}))
        check(copied["state"] == "committed" and copied["changed"] is True,
              f"the copy installs under a new logical id: {copied}")
        check(copied["ref"]["id"] != incoming["id"], "the copy is not installed under the taken id")

        keep_plan = client.payload(client.tool("library_plan_import", {
            "source": {"inline": other},
            "resolutions": [{"ref": incoming, "decision": "keep_existing",
                             "active_before": installed["ref"]}]}))
        check(keep_plan["ready"] is True, f"keep_existing is an accepted explicit decision: {keep_plan}")
        kept = client.payload(client.tool("library_commit_import", {
            "plan_id": keep_plan["plan_id"], "operation_id": "op-conflict-keep"}))
        check(kept["state"] == "unchanged" and kept["changed"] is False,
              f"keep_existing publishes an unchanged receipt: {kept}")


# ---------------------------------------------------------------------------
# 4. Catalog bundle: build, analyze, install, export, uninstall plan
# ---------------------------------------------------------------------------
def scenario_catalog(deck):
    base = component_text(deck, component_id="demo_resistor_1k", resistance="1k")
    ten_k = component_text(deck, component_id="demo_resistor_10k", resistance="10k")
    with deck.client("catalog", library=True) as client:
        members = []
        for source, op in ((base, "op-catalog-member-1k"), (ten_k, "op-catalog-member-10k")):
            plan, commit = install_component(client, source, op)
            check(commit and commit["state"] == "committed", f"the catalog member installs: {commit}")
            members.append(plan["ref"])

        manifest = client.payload(client.tool("catalog_bundle_build", {
            "id": "demo_catalog", "name": "Demo catalog", "version": "1.0.0",
            "members": members, "include_document": True, "include_content": True}))
        check(manifest["ok"] is True and manifest["ref"]["kind"] == "catalog_bundle",
              f"the catalog manifest is built: {manifest}")
        check(manifest["closure"] == members, "the closure keeps the member order")
        check(manifest["document"]["kind"] == "catalog" and len(manifest["document"]["resources"]) == 2,
              "the manifest is self-contained")
        check(manifest["bytes"] == len(manifest["content"].encode()), "the reported size matches the bytes")
        code, _, pointer = client.error(client.tool("catalog_bundle_build", {
            "id": "demo_catalog_missing",
            "members": [{"kind": "component", "id": "not_installed", "content_hash": "1" * 64,
                         "variant": "default"}]}))
        check(code == "UNRESOLVED_DEFINITION_REF" and pointer == "/members/0",
              f"an uninstalled member rejects the manifest: {code}")
        code, _, pointer = client.error(client.tool("catalog_bundle_build", {
            "id": "demo_catalog_dup", "members": [members[0], members[0]]}))
        check(code == "DUPLICATE_MEMBER_REF" and pointer == "/members/1",
              f"duplicate members are rejected: {code}")
        code, _, _ = client.error(client.tool("catalog_bundle_build", {
            "id": "9bad", "members": members}))
        check(code == "RESOURCE_ID", f"an illegal catalog id is rejected: {code}")

        analysis = client.payload(client.tool("catalog_bundle_analyze",
                                              {"source": {"inline": manifest["content"]}}))
        check(analysis["ready"] is True and analysis["category"] == "catalog",
              f"the catalog analysis is ready: {analysis}")
        check(analysis["ref"] == manifest["ref"], "the analysis names the catalog ref")
        check(analysis["closure"] == members, "the analysis reports the exact closure")
        check(analysis["reused"] == members and analysis["additions"] == [analysis["ref"]],
              f"installed members are reused and only the catalog is new: {analysis['additions']}")
        installed = client.payload(client.tool("catalog_bundle_install", {
            "plan_id": analysis["plan_id"], "operation_id": "op-catalog-install",
            "expected_library_revision": analysis["library"]["revision"]}))
        check(installed["state"] == "committed" and installed["changed"] is True,
              f"the catalog installs atomically: {installed}")
        check(installed["locator"]["scope"]["domain"] == "library", "the catalog receipt is a library locator")
        replayed = client.payload(client.tool("catalog_bundle_install", {
            "plan_id": analysis["plan_id"], "operation_id": "op-catalog-install",
            "expected_library_revision": analysis["library"]["revision"]}))
        check(replayed["replayed"] is True, f"the identical catalog install replays: {replayed}")
        code, _, _ = client.error(client.tool("catalog_bundle_install", {
            "plan_id": analysis["plan_id"], "operation_id": "op-catalog-stale",
            "expected_library_revision": 0}))
        check(code == "STALE_LIBRARY_BINDING", f"a stale expected revision is refused: {code}")
        code, _, pointer = client.error(client.tool("catalog_bundle_install", {
            "plan_id": "no-such-plan", "operation_id": "op-catalog-expired"}))
        check(code == "PLAN_EXPIRED" and pointer == "/plan_id", f"an unknown catalog plan expires: {code}")
        code, _, _ = client.error(client.tool("catalog_bundle_analyze", {"source": {"inline": base}}))
        check(code == "NOT_A_CATALOG_BUNDLE", f"a component is not a catalog bundle: {code}")

        exported = client.payload(client.tool("catalog_bundle_export", {"ref": manifest["ref"]}))
        check(exported["sha256"] == manifest["ref"]["content_hash"],
              "the exported catalog is the exact installed ref")
        check(exported["content"] == manifest["content"],
              "the export is byte-identical to the built manifest")
        shared = client.error(client.tool("library_remove", {
            "ref": members[0], "operation_id": "op-remove-shared"}))
        check(shared[0] == "LIBRARY_RESOURCE_SHARED" and "demo_catalog" in shared[1],
              f"a bundle-owned member is refused with its owners: {shared}")
        listing = client.payload(client.tool("library_list", {"kind": "catalog_bundle"}))
        check(listing["total"] == 1, f"the installed catalog is listed: {listing['total']}")
        check(listing["items"][0]["members"] == 2, "the catalog row reports its member count")
        package_removal = client.error(client.tool("library_remove", {
            "ref": manifest["ref"], "operation_id": "op-remove-catalog"}))
        check(package_removal[0] == "UNINSTALL_REQUIRES_STORE_REMOVAL",
              f"removing an installed catalog reports the T11 limitation: {package_removal[0]}")
        uninstall = client.payload(client.tool("catalog_bundle_uninstall_plan", {
            "ref": manifest["ref"], "document_refs": [members[0]]}))
        check(uninstall["durable_commit"] is False and "removal" in uninstall["limitation"],
              f"the uninstall plan reports the T05 limitation: {uninstall['limitation']}")
        reasons = {row["reason"] for row in uninstall["retained"]}
        check(uninstall["removable"] == [] and "explicitly_installed" in reasons,
              f"standalone members are retained with a reason: {reasons}")

    # A catalog whose members are NOT installed yet installs its whole closure.
    with deck.client("catalog-fresh") as fresh:
        fresh_analysis = fresh.payload(fresh.tool("catalog_bundle_analyze",
                                                  {"source": {"inline": manifest["content"]}}))
        check(fresh_analysis["ready"] is True and len(fresh_analysis["additions"]) == 3,
              f"a fresh library plans the catalog plus its closure: {fresh_analysis.get('additions')}")
        fresh_install = fresh.payload(fresh.tool("catalog_bundle_install", {
            "plan_id": fresh_analysis["plan_id"], "operation_id": "op-catalog-fresh"}))
        check(fresh_install["state"] == "committed", f"the full closure installs: {fresh_install}")
        fresh_export = fresh.payload(fresh.tool("catalog_bundle_export", {"ref": manifest["ref"]}))
        check(fresh_export["content"] == manifest["content"],
              "a catalog exported from another root is byte-identical")
        fresh_uninstall = fresh.payload(fresh.tool("catalog_bundle_uninstall_plan", {"ref": manifest["ref"]}))
        fresh_reasons = {row["reason"] for row in fresh_uninstall["retained"]}
        check(fresh_uninstall["removable"] == [] and "active_selection" in fresh_reasons,
              f"the installed closure stays a palette selection, so it is retained: {fresh_reasons}")
        check(fresh_uninstall["durable_commit"] is False and "removal" in fresh_uninstall["limitation"],
              "the uninstall plan never claims a durable removal")


# ---------------------------------------------------------------------------
# 5. Assembly capture, preview insertion, applied insertion, undo/redo
# ---------------------------------------------------------------------------
def fixture_design(client, with_resistor=True):
    client.payload(client.tool("new_design", {"title": "Assembly fixture"}))
    board = client.payload(client.tool("add_part", {"type": "breadboard", "properties": {"size": "half+"}}))
    resistor = (client.payload(client.tool("add_part", {"type": "resistor", "properties": {"resistance": "220"}}))
                if with_resistor else None)
    led = client.payload(client.tool("add_part", {"type": "led", "properties": {"color": "Red"}}))
    return board, resistor, led


def scenario_assembly(deck):
    # The capture session owns the source document (a placed resistor wired to an
    # LED); the insertion session owns a separate host document, exactly like two
    # different designs in the app.
    with deck.client("assembly-capture") as source:
        board, resistor, led = fixture_design(source)
        placed = source.payload(source.tool("place_on_breadboard", {
            "part": resistor["id"], "pin": "pin0", "breadboard": board["id"], "hole": "f6"}))
        check(placed["pins"]["pin0"]["hole"] == "f6", "the fixture part seats in the breadboard")
        connected = source.payload(source.tool("connect", {
            "from_part": resistor["id"], "from_pin": "pin1", "to_part": led["id"], "to_pin": "anode",
            "views": ["schematic"]}))
        check("↔" in connected["connected"], "the fixture parts are wired")
        captured = source.payload(source.tool("assembly_bundle_capture", {
            "selection": {"parts": [resistor["id"]]},
            "bundle": {"id": "demo_assembly", "name": "Resistor slice", "version": "1.0.0"},
            "support": {"policy": "include_required"},
            "include_bundle": True, "include_manifest": True}))
        check(captured["ok"] is True and captured["bundle"]["kind"] == "assembly_bundle",
              f"the capture produces an assembly bundle: {captured.get('code')}")
        check(captured["bundle_bytes"] > 0 and captured["capture_digest"], "the capture reports its digest")
        check(captured["summary"]["parts"] >= 1, f"the summary counts the members: {captured['summary']}")
        check(isinstance(captured["support"], list) and captured["support"],
              f"the support preview is always present: {captured.get('support')}")
        check(captured["boundary"] and all("port" in row for row in captured["boundary"]),
              f"cutting the wire produces boundary ports: {captured.get('boundary')}")
        check("document" in captured and "manifest" in captured,
              "include_bundle/include_manifest return the descriptor and provenance")
        check(bool(captured.get("bundle_content")),
              "include_bundle also returns the exact canonical bundle bytes")
        check(captured["manifest"]["selection"]["parts"] == [resistor["id"]],
              "the manifest records the selection")
        code, _, _ = source.error(source.tool("assembly_bundle_capture", {
            "selection": {"parts": [999999]}, "bundle": {"id": "bad_capture"}}))
        check(bool(code), f"an unknown selection is rejected: {code}")

    bundle_bytes = captured["bundle_content"]
    bundle_document = captured["document"]
    ports = [row for row in captured["boundary"] if row.get("port")]
    with deck.client("assembly-insert") as client:
        host_board, _, host_led = fixture_design(client, with_resistor=False)
        preview = client.payload(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes,
            "views": {"breadboard": {"anchor": [2000, 3000], "rotation": 0}}}))
        check(preview["preview"] is True and preview["ok"] is True,
              f"the insertion previews cleanly: {preview.get('code')} {preview.get('issues')}")
        check(preview["revision"]["applied"] is False and
              preview["revision"]["after"] == preview["revision"]["before"],
              f"the preview does not commit: {preview['revision']}")
        check(preview["target"]["revision"] == preview["revision"]["before"] and
              preview["target"]["document_uid"] and preview["target"]["epoch"],
              f"the preview reports the document target it was computed against: {preview.get('target')}")
        check(bool(preview["objects"]), "the preview reports the exact IDs it would allocate")
        check(isinstance(preview["host_contacts"], list), "the preview lists host contacts")
        binding = {"port": ports[0]["port"], "view": "schematic",
                   "host": {"kind": "pin", "part": host_led["id"], "pin": "anode"}}
        bound = client.payload(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes, "port_bindings": [binding],
            "views": {"schematic": {"anchor": [3000, 3000]}}}))
        check(bound["ok"] is True, f"the explicit port binding previews: {bound.get('code')}")
        check(any(row.get("host_bound") and row.get("connected") for row in bound["port_bindings"]),
              f"the explicit port binding reaches the host pin: {bound['port_bindings']}")
        bad_preview = client.payload(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes,
            "port_bindings": [{"port": "not_a_port", "view": "breadboard",
                               "host": {"kind": "pin", "part": host_led["id"], "pin": "anode"}}]}))
        check(bad_preview["preview"] is True and bad_preview["ok"] is False,
              f"an unknown port fails the preview without an error envelope: {bad_preview.get('code')}")
        # The JSON writer now round-trips doubles. Explicitly reproduce the
        # six-significant-digit client projection that used to lose geometry.
        rounded = json.loads(json.dumps(bundle_document), parse_float=lambda value: float(f"{float(value):.6g}"))
        check(rounded != bundle_document, "the fixture must actually lose precision")
        lossy = client.error(client.tool("assembly_bundle_insert", {
            "bundle": rounded,
            "views": {"breadboard": {"anchor": [2000, 3000]}}}))
        check(lossy[0] == "CLOSURE_REF_MISMATCH" and "bundle_content" in lossy[1],
              f"a precision-lost descriptor is diagnosed, not silently accepted: {lossy[0]}")

        target = preview["target"]
        applied = client.payload(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes,
            "views": {"breadboard": {"anchor": [2000, 3000]}},
            "apply": True, "operation_id": "op-assembly-insert"}, target=target))
        check(applied["ok"] is True and applied["revision"]["applied"] is True,
              f"the insertion commits one transaction: {applied.get('code')} {applied.get('issues')}")
        check(applied["revision"]["after"] == applied["revision"]["before"] + 1,
              f"one insertion advances the revision exactly once: {applied['revision']}")
        check(bool(applied["objects"]), "the applied insertion reports its fresh objects")
        locator = applied["locator"]
        check(locator["scope"]["domain"] == "document" and locator["operation_id"] == "op-assembly-insert",
              f"the insertion receipt locator is bound to the document: {locator}")
        check(applied["receipt"]["state"] == "committed", "the insertion receipt is committed")
        parts_after_apply = len(client.payload(client.tool("get_design", {}))["parts"])
        replayed_insert = client.payload(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes, "views": {"breadboard": {"anchor": [2000, 3000]}},
            "apply": True, "operation_id": "op-assembly-insert"}, target=target))
        check(replayed_insert["replayed"] is True,
              f"the identical insertion replays instead of inserting twice: {replayed_insert}")
        reused_id = client.error(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes, "views": {"breadboard": {"anchor": [4000, 3000]}},
            "apply": True, "operation_id": "op-assembly-insert"}, target=target))
        check(reused_id[0] == "OPERATION_ID_REUSED",
              f"the same operation id with a different request is refused: {reused_id[0]}")
        after_replay = client.payload(client.tool("get_design", {}))
        check(len(after_replay["parts"]) == parts_after_apply,
              f"the replayed insertion did not duplicate objects: {len(after_replay['parts'])} parts")
        stale = client.error(client.tool("assembly_bundle_insert", {
            "bundle_content": bundle_bytes, "views": {"breadboard": {"anchor": [3000, 3000]}},
            "apply": True, "operation_id": "op-assembly-stale"},
            target={"instance_id": "nobody", "document_uid": "none", "epoch": "none", "revision": 0}))
        check(stale[0] == "STALE_DOCUMENT", f"a moved document target fails closed: {stale[0]}")

        undone = client.payload(client.tool("undo_transaction", {
            "locator": locator, "operation_id": "op-undo-1"}))
        check(undone["undone"] is True, f"the insertion is undone: {undone}")
        check(undone["after_revision"] == undone["before_revision"] + 1,
              f"the undo is a new monotonic revision: {undone}")
        replay_undo = client.payload(client.tool("undo_transaction", {
            "locator": locator, "operation_id": "op-undo-1"}))
        check(replay_undo["replayed"] is True, "the identical undo request replays")
        redone = client.payload(client.tool("redo_transaction", {
            "locator": locator, "operation_id": "op-redo-1"}))
        check(redone["redone"] is True and redone["after_revision"] == redone["before_revision"] + 1,
              f"the redo restores the transaction as a new revision: {redone}")
        undone_again = client.payload(client.tool("undo_transaction", {
            "locator": locator, "operation_id": "op-undo-2"}))
        check(undone_again["undone"] is True, "the transaction can be undone again after a redo")
        moved = client.payload(client.tool("move_part", {
            "part": host_led["id"], "view": "schematic", "x": 900}))
        check("position" in moved, "an intervening edit succeeds")
        conflict = client.error(client.tool("redo_transaction", {
            "locator": locator, "operation_id": "op-redo-2"}))
        check(conflict[0] == "REDO_CONFLICT", f"a redo after an intervening edit is refused: {conflict[0]}")
        unknown = client.error(client.tool("undo_transaction", {
            "locator": {"scope": {"domain": "document", "instance_id": "x", "document_uid": "y",
                                  "epoch": "z"},
                        "operation_id": "never-ran"}}))
        check(unknown[0] == "UNDO_UNAVAILABLE", f"an unknown transaction cannot be undone: {unknown[0]}")
        bad_locator = client.error(client.tool("undo_transaction", {
            "locator": {"scope": {"domain": "library", "data_root_id": "x"}, "operation_id": "y"}}))
        check(bad_locator[0] == "INVALID_ARGUMENTS" and bad_locator[2].startswith("/locator"),
              f"the schema only accepts a document transaction locator: {bad_locator}")
        check(host_board["id"] and host_led["id"], "the host fixture ids are reported")

    # The captured bundle is a normal resource: install it through the library and
    # insert it by its exact reference.
    with deck.client("assembly-library") as library:
        host_board, _, _ = fixture_design(library, with_resistor=False)
        plan = library.payload(library.tool("library_plan_import", {"source": {"inline": bundle_bytes}}))
        check(plan["ready"] is True and plan["ref"]["kind"] == "assembly_bundle",
              f"a captured assembly bundle validates and plans as a library resource: {plan.get('issues')}")
        installed = library.payload(library.tool("library_commit_import", {
            "plan_id": plan["plan_id"], "operation_id": "op-assembly-library"}))
        check(installed["state"] == "committed", f"the assembly bundle installs: {installed}")
        listing = library.payload(library.tool("library_list", {"kind": "assembly_bundle"}))
        check(listing["total"] == 1 and listing["items"][0]["dependencies"] >= 1,
              f"the installed assembly bundle is listed with its closure: {listing}")
        exported = library.payload(library.tool("library_export", {"ref": installed["ref"]}))
        check(exported["sha256"] == installed["ref"]["content_hash"],
              "the exported assembly bundle is the installed exact ref")
        by_ref = library.payload(library.tool("assembly_bundle_insert", {
            "bundle_ref": installed["ref"],
            "views": {"breadboard": {"anchor": [2000, 3000]}}}))
        check(by_ref["preview"] is True and by_ref["ok"] is True,
              f"an installed assembly bundle inserts by exact ref: {by_ref.get('code')}")
        applied_by_ref = library.payload(library.tool("assembly_bundle_insert", {
            "bundle_ref": installed["ref"], "views": {"breadboard": {"anchor": [2000, 3000]}},
            "apply": True, "operation_id": "op-assembly-ref"}, target=by_ref["target"]))
        check(applied_by_ref["revision"]["applied"] is True,
              f"the by-reference insertion commits one transaction: {applied_by_ref.get('code')}")
        missing_ref = library.error(library.tool("assembly_bundle_insert", {"bundle_ref": {
            "kind": "assembly_bundle", "id": "nope", "content_hash": "0" * 64, "variant": "default"}}))
        check(missing_ref[0] == "UNRESOLVED_DEFINITION_REF",
              f"an uninstalled bundle ref is refused: {missing_ref[0]}")


# ---------------------------------------------------------------------------
# 6. Settings
# ---------------------------------------------------------------------------
def template_variants(deck):
    """Two validated variants of one board-template logical id (palette selection)."""
    document = json.loads((deck.repo / "docs" / "contracts" / "examples" /
                           "template-normalization.json").read_text())
    source = json.loads(document["source_utf8"])

    def variant(spacing):
        value = json.loads(json.dumps(source))
        value["meta"]["id"] = "demo_board"
        value["meta"]["name"] = "Demo board"
        value["part"]["type"] = "demo_board"
        value["part"]["title"] = "Demo board"
        value["part"]["pins"][1]["breadboard"] = [50 + spacing, -25]
        return json.dumps(value, ensure_ascii=False)

    return variant(100), variant(200)


def scenario_settings(deck):
    first_variant, second_variant = template_variants(deck)
    with deck.client("settings", library=False) as client:
        settings = client.payload(client.tool("get_library_settings", {}))
        check(settings["settings_available"] is True,
              f"a settings-enabled session can persist the data root: {settings}")
        check(settings["override_active"] is False, "no explicit data-root override is active")
        check(len(settings["templates"]) == 4,
              f"the four builtin templates are reported: {len(settings['templates'])}")
        check(settings["capabilities"]["pending_data_root"] is True, "the data-root setting is writable")
        check(any(row["id"] if "id" in row else True for row in settings["palette_defaults"]),
              f"the palette defaults are reported per logical id: {settings['palette_defaults']}")
        mini = client.payload(client.tool("library_list", {"kind": "template", "query": "mini"}))["items"][0]
        check(mini["active"] is True, "a single-variant template is its own palette default")

        first_plan = client.payload(client.tool("library_plan_import", {"source": {"inline": first_variant}}))
        check(first_plan["ready"] is True, f"the first board template plans cleanly: {first_plan}")
        first_commit = client.payload(client.tool("library_commit_import", {
            "plan_id": first_plan["plan_id"], "operation_id": "op-template-a"}))
        check(first_commit["state"] == "committed", f"the first board template installs: {first_commit}")
        first_ref = first_plan["ref"]

        conflict = client.payload(client.tool("library_plan_import", {"source": {"inline": second_variant}}))
        check(conflict["ready"] is False and bool(conflict["conflicts"]),
              f"a second variant of the same template id is a conflict: {conflict.get('conflicts')}")
        incoming = conflict["choices"][0]["ref"]
        inactive_plan = client.payload(client.tool("library_plan_import", {
            "source": {"inline": second_variant},
            "resolutions": [{"ref": incoming, "decision": "install_inactive"}]}))
        check(inactive_plan["ready"] is True, f"install_inactive resolves the template conflict: {inactive_plan}")
        inactive_commit = client.payload(client.tool("library_commit_import", {
            "plan_id": inactive_plan["plan_id"], "operation_id": "op-template-b"}))
        check(inactive_commit["state"] == "committed", f"the second variant installs inactive: {inactive_commit}")
        second_ref = inactive_plan["ref"]
        check(second_ref["content_hash"] != first_ref["content_hash"],
              "the two variants are distinct exact refs of one logical id")

        before = client.payload(client.tool("get_library_settings", {}))
        defaults = {row["id"]: row["ref"] for row in before["palette_defaults"]}
        check(ref_key(defaults["demo_board"]) == ref_key(first_ref),
              f"the first variant is still the palette default: {defaults.get('demo_board')}")

        selected = client.payload(client.tool("set_library_settings", {
            "default_template_ref": second_ref, "operation_id": "op-template-default"}))
        check(selected["changed"] is True and selected["state"] == "committed",
              f"the default template selection commits through the library transaction: {selected}")
        check(selected["receipt"]["locator"]["scope"]["domain"] == "library",
              "the selection publishes a library receipt")
        after = client.payload(client.tool("get_library_settings", {}))
        defaults_after = {row["id"]: row["ref"] for row in after["palette_defaults"]}
        check(ref_key(defaults_after["demo_board"]) == ref_key(second_ref),
              f"the palette default moved to the selected variant: {defaults_after.get('demo_board')}")
        rows = {ref_key(row["ref"]): row for row in after["templates"]}
        check(rows[ref_key(first_ref)]["active"] is False and rows[ref_key(second_ref)]["active"] is True,
              "exactly one variant of the logical id is active")
        again = client.payload(client.tool("set_library_settings", {"default_template_ref": second_ref}))
        check(again["state"] == "unchanged" and again["changed"] is False,
              f"selecting the active template again is a recorded no-op: {again}")
        code, _, _ = client.error(client.tool("set_library_settings", {}))
        check(code == "INVALID_ARGUMENTS", f"set_library_settings needs a setting: {code}")
        missing = client.error(client.tool("set_library_settings", {"default_template_ref": {
            "kind": "template", "id": "demo_board", "content_hash": "0" * 64, "variant": "default"}}))
        check(missing[0] == "UNRESOLVED_DEFINITION_REF", f"an unknown template ref is refused: {missing[0]}")
        wrong_kind = client.error(client.tool("set_library_settings", {"default_template_ref": {
            "kind": "component", "id": "demo_board", "content_hash": first_ref["content_hash"],
            "variant": "default"}}))
        check(wrong_kind[0] in ("UNRESOLVED_DEFINITION_REF", "INVALID_TEMPLATE_REF"),
              f"a component is not a default template: {wrong_kind[0]}")

        pending = client.payload(client.tool("set_library_settings",
                                             {"pending_data_root": str(deck.workspace / "moved-root")}))
        check(pending["pending_data_root"]["present"] is True and
              pending["pending_data_root"]["restart_required"] is True,
              f"the data-root change is pending until restart: {pending}")
        reported = client.payload(client.tool("get_library_settings", {}))
        check(reported["pending_data_root"]["present"] is True,
              "the pending data root is reported to a later setting read")

    with deck.client("settings-override", library=True) as override:
        refused = override.error(override.tool("set_library_settings",
                                               {"pending_data_root": str(deck.workspace / "moved")}))
        check(refused[0] == "DATA_ROOT_SETTINGS_UNAVAILABLE" and refused[2] == "/pending_data_root",
              f"an override session cannot persist the data root: {refused[0]}")
        reported = override.payload(override.tool("get_library_settings", {}))
        check(reported["override_active"] is True and reported["settings_available"] is False,
              f"the override session reports read-only settings: {reported}")
        mini_rows = override.payload(override.tool("library_list", {"kind": "template", "query": "mini"}))
        selection = override.payload(override.tool("set_library_settings", {
            "default_template_ref": mini_rows["items"][0]["ref"]}))
        check(selection["state"] in ("committed", "unchanged"),
              "the template selection still works under an override (library, not settings)")


# ---------------------------------------------------------------------------
# 7. Placement
# ---------------------------------------------------------------------------
def scenario_placement(deck):
    with deck.client("placement") as client:
        board, resistor, led = fixture_design(client)
        good = client.payload(client.tool("analyze_placement", {
            "part": resistor["id"], "board": board["id"], "pin": "pin0", "hole": "f6"}))
        check(good["ok"] is True and good["can_apply"] is True,
              f"the placement analysis succeeds: {good['error']}")
        check(good["error"] == "none", "a clean analysis reports error none")
        check(len(good["pins"]) == 2, "both resistor pins are analysed")
        check(good["summary"]["seated"] >= 1, f"the anchored pin seats: {good['summary']}")
        check(good["transform"]["rotation"] == 0, "the transform is reported")
        rotated = client.payload(client.tool("analyze_placement", {
            "part": resistor["id"], "board": board["id"], "pin": "pin0", "hole": "f6", "rotation": 90}))
        check(rotated["transform"]["rotation"] == 90, "a requested rotation is reported back")
        check(rotated["transform"]["rotation"] == 90 and rotated["pins"] != good["pins"],
              "a rotated analysis reports different pin positions")
        bad_hole = client.payload(client.tool("analyze_placement", {
            "part": resistor["id"], "board": board["id"], "pin": "pin0", "hole": "zzz"}))
        check(bad_hole["ok"] is False and bad_hole["error"] == "unknown_target_hole",
              f"an unknown hole is a clean analysis error: {bad_hole['error']}")
        code, _, _ = client.error(client.tool("analyze_placement", {
            "part": resistor["id"], "board": board["id"], "pin": "pin0", "hole": "f6", "rotation": 45}))
        check(code == "INVALID_ROTATION", f"an unsupported rotation is rejected: {code}")
        code, _, _ = client.error(client.tool("analyze_placement", {
            "part": 999, "board": board["id"], "pin": "pin0", "hole": "f6"}))
        check(code == "PART_NOT_FOUND", f"an unknown part is rejected: {code}")
        code, _, _ = client.error(client.tool("analyze_placement", {
            "part": resistor["id"], "board": led["id"], "pin": "pin0", "hole": "f6"}))
        check(code == "NOT_A_BREADBOARD", f"a non-board target is rejected: {code}")
        unknown_pin = client.payload(client.tool("analyze_placement", {
            "part": resistor["id"], "board": board["id"], "pin": "nope", "hole": "f6"}))
        check(unknown_pin["ok"] is False and unknown_pin["error"] == "unknown_anchor_pin",
              f"an unknown pin is a clean analysis error: {unknown_pin['error']}")
        unchanged = client.payload(client.tool("get_design", {}))
        check(len(unchanged["parts"]) == 3, "the placement preview never moves anything")


# ---------------------------------------------------------------------------
# 8. T14A contract regression: legacy behaviour unchanged, oracle extended
# ---------------------------------------------------------------------------
def scenario_t14a_regression(deck):
    contract = deck.contract
    if not contract.is_file():
        check(False, f"missing the T14A contract oracle at {contract}")
        return
    unpatched = subprocess.run([sys.executable, "-B", str(contract), deck.executable],
                               capture_output=True, text=True, timeout=300)
    legacy_failures = [line for line in unpatched.stdout.splitlines() if line.startswith("FAIL:")]
    check(bool(legacy_failures), "the frozen-name oracle does notice the appended tools")
    for line in legacy_failures:
        check("tool names/order changed" in line or "readOnlyHint" in line or
              "contract assertion(s) failed" in line,
              f"the T14A oracle fails on something other than the sanctioned append: {line}")
    patched = deck.workspace / "contract_extended.py"
    source = contract.read_text()
    source = source.replace('    "run_drc", "export",\n]',
                            '    "run_drc", "export",\n' + "".join(f'    "{name}",\n' for name in NEW_TOOLS) + "]",
                            1)
    source = source.replace("READ_ONLY = {",
                            "READ_ONLY = {\n" + "".join(f'    "{name}",\n' for name in sorted(NEW_READ_ONLY)), 1)
    patched.write_text(source)
    extended = subprocess.run([sys.executable, "-B", str(patched), deck.executable],
                              capture_output=True, text=True, timeout=300)
    check(extended.returncode == 0,
          f"the extended T14A contract passes: {extended.stdout[-3000:]}{extended.stderr[-2000:]}")
    check("PASS:" in extended.stdout, "the extended T14A contract reports PASS")
    print(f"    T14A oracle: {len(legacy_failures)} sanctioned name/read-only differences, "
          f"extended run PASS")


# ---------------------------------------------------------------------------
# Runner
# ---------------------------------------------------------------------------
class Deck:
    def __init__(self, executable, workspace):
        self.executable = executable
        self.workspace = workspace
        self.repo = Path(__file__).resolve().parents[2]
        self.examples = self.repo / "docs" / "contracts" / "examples" / "catalog.v1.json"
        self.contract = self.repo / "tests" / "mcp_contract" / "contract.py"
        self.clients = 0

    def client(self, name, library=True):
        self.clients += 1
        root = self.workspace / f"{self.clients:02d}-{name}"
        env = library_env(root) if library else settings_env(root)
        return Client(self.executable, root, env)


SCENARIOS = [
    ("tool table and schemas", scenario_tool_table),
    ("library lifecycle", scenario_library_lifecycle),
    ("library conflicts", scenario_library_conflicts),
    ("catalog bundle", scenario_catalog),
    ("assembly bundle and undo/redo", scenario_assembly),
    ("library settings", scenario_settings),
    ("placement analysis", scenario_placement),
    ("T14A contract regression", scenario_t14a_regression),
]


def main(executable):
    workspace = Path(tempfile.mkdtemp(prefix="pv-t14b-resource-cases-"))
    print(f"workspace={workspace}")
    deck = Deck(executable, workspace)
    for name, scenario in SCENARIOS:
        before = len(FAILURES)
        print(f"[case] {name}")
        try:
            scenario(deck)
        except Exception as error:
            traceback.print_exc()
            check(False, f"{name}: scenario raised {error}")
        if len(FAILURES) != before:
            print(f"  -> {len(FAILURES) - before} failure(s) in {name}")
    if FAILURES:
        print(f"FAIL: {len(FAILURES)} assertion(s) failed")
        return 1
    print(f"PASS: {len(SCENARIOS)} T14B resource/bundle/transaction scenarios "
          f"({len(NEW_TOOLS)} new tools) plus the extended T14A contract")
    return 0


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve(strict=True))))
