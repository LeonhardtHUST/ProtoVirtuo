# T14B MCP resource cases

Black-box regression for the T14B MCP surface: templates, components, both
bundle kinds, library settings, placement analysis and receipt-targeted
undo/redo. Everything is exercised through a real stdio MCP server (JSON-RPC over
one line per message), exactly like an assistant client.

## Run

```bash
# Against an already built binary (desktop target; the suite needs the
# transactional library backend).
tests/mcp_resource_cases/run.sh .agents/build/pv-t14b/designElectronics

# or directly
python3 -B tests/mcp_resource_cases/cases.py .agents/build/pv-t14b/designElectronics
```

The runner prints `PASS: …` and exits 0, or lists every failed assertion and
exits 1. It is not registered in `CMakeLists.txt` (lead-owned shared entry); the
task card runs it directly, and the T14A contract entry stays where it is.

Isolation: one process per scenario, a fresh `XDG_*`/`HOME` tree per process and
an explicit `PV_DATA_DIR` library root, plus `PV_DOCUMENT_OPERATIONS_DIR` for the
document receipt ledger. No user data, no network, no GUI, no display.

## Coverage

| Scenario | What it proves |
| --- | --- |
| tool table and schemas | the frozen 23 names/order are untouched, the 19 new tools are appended, every descriptor has a real input/output schema, `readOnlyHint` matches the declared effects and no internal trait leaks into the descriptor |
| library lifecycle | validate (good/bad/exclusive source), plan, commit, receipt/locator, identical retry replay, expired plan, exact-ref get with summary/descriptor correspondence, deterministic export inline and as an artifact, protected/document-held/active removals, the honest `UNINSTALL_REQUIRES_STORE_REMOVAL` limitation, complete cursor paging, `STALE_CURSOR`, forged `INVALID_CURSOR` |
| library conflicts | a same-id/different-hash import is not ready and names the inspected refs; an unresolved plan cannot be committed; `copy_as_new` installs a new logical id; `keep_existing` publishes an `unchanged` receipt |
| catalog bundle | manifest from exact members (duplicate/unresolved/illegal id rejected), analyze with reused vs additions, atomic install with replay, stale revision and expired plan refusals, byte-identical export, retention plan (standalone members and palette selections retained), a fresh root installing the whole closure, bundle-owned member refused as shared |
| assembly bundle and undo/redo | capture with support preview, boundary ports and exact canonical bytes, insertion preview with per-view anchor and a real port binding to a host pin, preview rejection for an unknown port, a precision-lost descriptor diagnosed (not silently accepted), applied insertion as one revision step, replayed retry, `OPERATION_ID_REUSED`, `STALE_DOCUMENT` for a moved target, undo → replay → redo → undo → edit → `REDO_CONFLICT`, unknown transaction `UNDO_UNAVAILABLE`, schema-level locator rejection |
| library settings | capabilities and template listing, default-template variant selection through a library transaction with a receipt, no-op when unchanged, invalid request, unknown ref, pending data root with `restart_required`, `DATA_ROOT_SETTINGS_UNAVAILABLE` under an explicit override |
| placement analysis | seatable pin report, rotation, clip-free transform, unknown hole as a clean analysis error, `INVALID_ROTATION`, `PART_NOT_FOUND`, non-board target, and that nothing moves |
| T14A contract regression | the unmodified `tests/mcp_contract/contract.py` disagrees only about the appended names and their read-only flags, and a copy extended with exactly those names passes every T14A assertion |

## T14A oracle update (owner action)

`tests/mcp_contract/contract.py` pins the tool list:

```python
expect(names == TOOLS, ...)
```

T14B appends nineteen names, so that owner-maintained oracle needs the appended
names (in table order) and their read-only set:

```python
# after "export" in TOOLS:
"library_list", "library_get", "library_validate", "library_plan_import",
"library_commit_import", "library_export", "library_remove",
"get_library_settings", "set_library_settings",
"catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
"catalog_bundle_export", "catalog_bundle_uninstall_plan",
"assembly_bundle_capture", "assembly_bundle_insert",
"undo_transaction", "redo_transaction", "analyze_placement",

# READ_ONLY additions:
"library_list", "library_get", "library_validate", "library_plan_import",
"get_library_settings", "catalog_bundle_build", "catalog_bundle_analyze",
"catalog_bundle_uninstall_plan", "assembly_bundle_capture", "analyze_placement",
```

`tests/mcp_resource_cases/cases.py` performs exactly that patch in a scratch copy
and requires the extended oracle to pass, so the legacy behaviour is continuously
verified without editing the frozen file.
