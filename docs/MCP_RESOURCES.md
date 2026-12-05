# MCP resource, bundle, settings and transaction tools (T14B)

This page documents the MCP surface added on top of the existing four domains. It
is the reference for the nineteen tools in `src/mcp/mcp_resource_tools.h` and
`src/mcp/mcp_bundle_tools.h`; the executable contract (names, JSON Schemas,
`structuredContent`, effect traits) lives in the single ToolSpec table
`src/mcp/mcp_schemas.h`.

The twenty-three tools of the 0.9.0 line are unchanged: their names, order,
descriptor shape and successful text JSON are frozen, and the T14A contract
still pins them. The new tools are appended after them.

## 1. What each tool is

Every entry point is an adapter. There is no second resource parser, validator,
planner or commit path:

| Domain work | Owner |
| --- | --- |
| strict JSON profile, validation report, `DefinitionRef` identity | T04 `resource_validation.*`, `resource_service.*` |
| durable data root, index generation, receipt journal, cross-process lock | T05 `storage/library_store.*`, `storage/app_paths.*` |
| catalog manifest, conflict policy, install/export/uninstall planning | T11 `resources/catalog_bundle.*` |
| assembly closure capture, ports, insertion, one-transaction commit | T12 `resources/assembly_bundle.*`, `commands/assembly_commands.*` |
| typed document commands, receipt ledger, target binding, undo | T14A `commands/command_service.h`, T14C `document_session.h` |

Tool traits come from the same table: `kNoEffects` for pure readers,
`kLibraryWrite` for index commits, `kFilesystemWrite` for artifacts and
settings, `kDocumentWrite` for document transactions. `tools/list` annotations
(`readOnlyHint`, `destructiveHint`, `idempotentHint`, `openWorldHint`) are derived
from them; the traits themselves never appear in a descriptor.

### Library and template/component surface

| Tool | Purpose | Traits |
| --- | --- | --- |
| `library_list` | list installed templates, components and both bundle kinds with exact refs, origin, palette-active flag and size; stable paged | read-only |
| `library_get` | exact-ref read: summary plus `metadata`, `variant`, `electrical`, `assembly`, paged `resources` closure, or the complete `descriptor` (`full: true`) | read-only |
| `library_validate` | validate one external source (inline bytes or path) with the import validator; returns input and normalized digests, exact ref and closure; installs nothing | read-only |
| `library_plan_import` | T04 preflight: plan id, exact ref, closure, choices, unresolved conflicts with the exact inspected refs | read-only |
| `library_commit_import` | one authoritative library index commit bound to the plan and library revision; durable receipt and locator; replay-safe | library write |
| `library_export` | deterministic canonical bytes for an installed ref or a validated source, inline or as a file artifact | filesystem write |
| `library_remove` | retention analysis and refusal: builtin, bundle-owned, palette-active, document-held; reports the T11 uninstall limitation instead of writing | library write (no write is performed) |
| `get_library_settings` | data-root identity, revision, pending data root, installed board templates with their palette-default flag, capabilities | read-only |
| `set_library_settings` | select the palette-default template (a normal library transaction with a receipt) and/or request a data-root change (pending until restart) | library + filesystem write |

The template/component surface is this library surface: `library_get` reads one
exact ref, `library_validate`/`library_plan_import`/`library_commit_import`
import it, `library_export` exports it, and `set_library_settings` selects the
default template variant. A template and a component differ only in `kind`.

### Catalog bundle

| Tool | Purpose | Traits |
| --- | --- | --- |
| `catalog_bundle_build` | self-contained manifest from exact member refs; all-or-nothing, byte-deterministic | read-only |
| `catalog_bundle_analyze` | T04 plan plus the exact-ref conflict analysis: closure, reused/additions, conflicts, per-row action, copy-as-new suggestions | read-only |
| `catalog_bundle_install` | atomic install of the analyzed plan through the library index commit; receipt/locator; stale revision and unresolved conflicts are refused | library write |
| `catalog_bundle_export` | the exact installed bytes after proving every closure row still resolves and the bytes revalidate to the same ref | filesystem write |
| `catalog_bundle_uninstall_plan` | retention-safe removal set: shared, document-held, palette-active, standalone and builtin refs are retained with their reason; plan only | read-only |

### Assembly bundle

| Tool | Purpose | Traits |
| --- | --- | --- |
| `assembly_bundle_capture` | capture a selection into a self-contained bundle: conductive closure, required supports previewed explicitly, boundary cuts reported as ports, content-stable capture digest | read-only |
| `assembly_bundle_insert` | preview by default (exact IDs, port bindings, host contacts, conductor partition); `apply: true` commits exactly one document transaction with per-view anchor/rotation/flip and explicit port bindings | document write |

### Settings, placement and transactions

| Tool | Purpose | Traits |
| --- | --- | --- |
| `analyze_placement` | pure breadboard placement preview for one document part on one board: per-pin hole/bus contacts, seating, ambiguity, occupancy, shorts | read-only |
| `undo_transaction` | undo exactly one named transaction, targeting its receipt locator; refuses when the document moved (`UNDO_CONFLICT`) | document write |
| `redo_transaction` | redo the transaction previously undone by `undo_transaction`; refuses after an intervening edit (`REDO_CONFLICT`) | document write |

## 2. Exact references

A reference is exactly `{kind,id,content_hash,variant}` with `kind` one of
`template`, `component`, `catalog_bundle`, `assembly_bundle`, a logical `id`,
`variant` (always required, `"default"` when the descriptor has none) and a
64-character lowercase SHA-256. Display names, human versions and origins are
never selectors. `library_list` returns references; pass them back verbatim.

An installed ref always resolves to the installed immutable bytes, and
`library_export` of those bytes rehashes to `content_hash`. Gets and exports are
therefore reproducible: the same ref always yields the same bytes.

## 3. Transporting descriptors

Descriptors are canonical (RFC 8785) documents. They can contain geometry that
came from the float model, e.g. `125.19999694824219`. The product's JSON **text**
writer emits six significant digits, so a descriptor object copied out of a text
payload and sent back can lose precision and stop reproducing its own
`content_hash`.

Use the exact bytes wherever a descriptor travels:

* `assembly_bundle_capture` returns `bundle_content` (the exact canonical bytes)
  next to the inspection-only `document`;
* `assembly_bundle_insert` accepts `bundle_content` (preferred) or `bundle`. A
  precision-lost object is diagnosed with `CLOSURE_REF_MISMATCH` and a hint
  naming `bundle_content`, never silently accepted;
* `library_export` returns `content` (the exact bytes) which can be fed back to
  `library_validate`, `library_plan_import` or `catalog_bundle_analyze` as
  `source.inline`;
* `catalog_bundle_build` returns `content` with `include_content: true`.

`library_get`'s `descriptor`/`metadata`/... sections are the inspection view.

Bundle sources are validated with the same resolved-legacy switch trusted storage
uses on reopen, because a bundle's closure rows are document projections (this is
how a captured assembly bundle or a catalog built from document parts is
installable). An author-supplied component or template stays on the strict
validator and may never claim the reserved legacy namespace, and a bundle root
can never contain a nested bundle.

## 4. Pagination and issue pages

`library_list` and the `resources` section of `library_get` page with `limit`
(default 50, maximum 200) and an opaque `next_cursor`.

* A cursor binds the tool, the normalized filters, the exact library
  `revision`/`generation` and the row `total` it was computed from.
* Walking every page visits each row exactly once and equals one unbounded
  listing (the regression asserts both).
* If the library changed between two pages the next page fails with
  `STALE_CURSOR` instead of skipping or repeating rows. Restart the listing.
* A forged or foreign cursor fails with `INVALID_CURSOR`.

Diagnostics are bounded the same way: every `issues` object reports `ok`,
`error_count`, `total_issues` and at most 20 rows plus `next_cursor` when
truncated (the shared T12 renderer).

## 5. Receipts, replay and conflicts

Library writes carry a caller-owned `operation_id`. The locator is the contract's
`{scope:{domain:"library",data_root_id}, operation_id}` pair. The receipt has
`receipt_version: 1`, `locator`, `request_digest`, `state`, `changed`,
`before_revision`, `after_revision` and the typed result.

* Repeating a commit with the same plan id and operation id replays the recorded
  receipt (`replayed: true`, `state` unchanged). It never installs twice.
* That replay also works from a **new process** on the same data root: when the
  plan cache no longer holds the plan id, the durable receipt is looked up with
  the caller's `expected_library_revision` before plan expiry is reported, so a
  lost response is never mistaken for a failed or expired request.
* The same operation id with different arguments fails with
  `OPERATION_ID_REUSED`.
* A plan prepared against another library revision fails with
  `STALE_LIBRARY_BINDING`; an unknown or expired plan fails with `PLAN_EXPIRED`.
* `catalog_bundle_install` is the canonical `library_commit_import` commit for a
  catalog plan, with the T11 conflict policy applied at preview time.

Conflicts are explicit. A same-id/different-hash import is not ready and reports
each conflict with the exact installed and incoming refs. Resolve it by passing a
`resolutions` row (`keep_existing`, `install_inactive`, `set_active`,
`copy_as_new`, `reject`). A row that omits `active_before` binds the currently
inspected active ref; T04 still refuses the plan when that value changed, so a
decision can never silently replace a newer selection.

## 6. Removing a resource

`library_remove` never writes. It refuses, with a stable code, when the exact ref
is a builtin (`LIBRARY_RESOURCE_PROTECTED`), owned by an installed bundle
(`LIBRARY_RESOURCE_SHARED`, with the owners), held by a document snapshot
(`LIBRARY_RESOURCE_IN_USE_BY_DOCUMENT`) or the palette default
(`LIBRARY_RESOURCE_ACTIVE`).

Everything else reports
`UNINSTALL_REQUIRES_STORE_REMOVAL`: the T05 index commit publishes additions and
selection changes only, so a durable package removal needs a store-side removal
commit that publishes one generation atomically. The tool returns the
retention-safe removal set and that limitation instead of editing the index or
deleting blobs behind the store. `catalog_bundle_uninstall_plan` returns the plan
without even attempting the commit.

## 7. Undo and redo

`undo_transaction`/`redo_transaction` target one document transaction by its
receipt locator `{scope:{domain:"document",instance_id,document_uid,epoch},operation_id}`.

* The first undo uses the T14C receipt-targeted undo entry point
  (`DocumentOperationSession::undoTargeted`), so the receipt must still be the
  current stack boundary. A GUI edit in between refuses with `UNDO_CONFLICT`
  rather than overwriting newer work.
* The restore itself is a normal document transaction
  (`Document::restoreSnapshot`): the revision stays monotonic and the GUI hooks
  (`before`/`after`) run exactly once, so the app checkpoint/undo stack agrees.
* `redo_transaction` requires the document to still sit at the revision the undo
  published; any later edit refuses with `REDO_CONFLICT`. After a redo the
  transaction can be undone again (the journal keeps the exact before/after
  snapshots).
* Both tools accept their own `operation_id`; repeating the same undo/redo
  request replays its result (`replayed: true`).
* Scope: a standalone MCP server has no GUI undo stack, so only transactions
  executed through this session's adapter can be undone here. The GUI undo/redo
  stack belongs to the app (T13); the live bridge keeps using
  `operations/undo` for it.

Insertion is one transaction: `assembly_bundle_insert` with `apply: true` stages
the T12 pure builder inside a single `CommandService` commit, so one call is one
revision bump, one checkpoint and one undo step. The insertion itself cannot nest
`insertAssembly()` (that function commits its own revision), so the adapter
reuses T12's parser and pure builder under the outer transaction instead.

Retries of a document transaction must resend the same transport target. The
preview result reports the target it was computed against (`target`), so a client
can bind its apply call and any retry to the same `(instance, document_uid, epoch,
revision)`; `applyEditOperations` then replays the recorded receipt instead of
editing twice.

## 8. Settings

`get_library_settings` reports the durable data-root identity, the library
revision/generation, the pending data root, the installed board templates with
their `active` flag, `palette_defaults` (the active ref per logical id) and the
capabilities of this session.

`set_library_settings`:

* `default_template_ref` selects the palette default among the variants of that
  template logical id. It is a normal library transaction: T04 plans an explicit
  `SetActive` choice over the exact installed bytes, T05 publishes one index
  generation and the result carries a durable receipt. Selecting the active ref
  again is a recorded `unchanged` no-op.
* `pending_data_root` asks for a data-root change. It is persisted as pending with
  `restart_required: true`; the running process keeps its root. An explicit
  `PV_DATA_DIR` override makes this unavailable
  (`DATA_ROOT_SETTINGS_UNAVAILABLE`) instead of pretending.

## 9. Stable failure codes

| Code | Meaning |
| --- | --- |
| `EXCLUSIVE_SOURCE` | more than one (or no) bounded source was given |
| `INVALID_DEFINITION_REF` / `UNRESOLVED_DEFINITION_REF` | malformed reference / no installed definition |
| `INVALID_CURSOR` / `STALE_CURSOR` | forged cursor / cursor from another library state |
| `STALE_LIBRARY_BINDING` | the plan or request was prepared on another library revision |
| `PLAN_EXPIRED` | no prepared plan with that id in this session |
| `OPERATION_ID_REUSED` | same operation id, different request |
| `LIBRARY_RESOURCE_PROTECTED` / `_SHARED` / `_IN_USE_BY_DOCUMENT` / `_ACTIVE` | retention refusal |
| `UNINSTALL_REQUIRES_STORE_REMOVAL` | no store-side removal commit exists (T11 limitation) |
| `DATA_ROOT_SETTINGS_UNAVAILABLE` | an override session cannot persist the data root |
| `STALE_DOCUMENT` | the bound document target moved |
| `UNDO_UNAVAILABLE` / `UNDO_CONFLICT` / `REDO_CONFLICT` | no snapshot / nothing to undo / moved document |
| `ASSEMBLY_HOST_HOLE_OCCUPIED`, `ASSEMBLY_HOST_CONTACT_UNPLANNED`, `CLOSURE_REF_MISMATCH` | assembly domain rejections (T12 codes) |
| `INVALID_ARGUMENTS`, `INVALID_OPERATION_LOCATOR`, `INVALID_ROTATION`, `PART_NOT_FOUND`, `NOT_A_BREADBOARD` | adapter-level rejections |

A domain failure is a successful `tools/call` envelope with `isError: true`, one
structured issue (`code`, `severity`, `pointer`, `message`) and the legacy
`Error: ` text prefix. Protocol failures keep their JSON-RPC codes (`-32700`,
`-32600`, `-32601`, `-32602`), and runtime argument validation is the same table
the descriptors come from.

## 10. Coverage matrix

| Feature | MCP entry |
| --- | --- |
| browse the library (templates, components, both bundles) | `library_list` |
| read one exact resource incl. closure/pins/electrical | `library_get` |
| validate an external file before importing | `library_validate` |
| preview an import with conflicts | `library_plan_import` |
| install atomically, replay-safe | `library_commit_import` |
| export a resource/definition deterministically | `library_export` |
| remove a resource (with retention rules) | `library_remove` |
| read/write library settings and the default template | `get_library_settings`, `set_library_settings` |
| catalog: author, preview, install, export, uninstall plan | `catalog_bundle_build`, `catalog_bundle_analyze`, `catalog_bundle_install`, `catalog_bundle_export`, `catalog_bundle_uninstall_plan` |
| assembly: capture with support/port preview | `assembly_bundle_capture` |
| assembly: preview/insert with anchors and port bindings, one undo | `assembly_bundle_insert`, `undo_transaction`, `redo_transaction` |
| placement analysis (holes, buses, shorts) before moving | `analyze_placement` |

## 11. Known limitations and hand-offs

1. **T14A oracle name list.** `tests/mcp_contract/contract.py` pins exactly the
   twenty-three frozen names, so it must be extended by its owner (harness/T14A
   lease) with the nineteen appended names and their read-only set. The T14B
   regression already runs that extended oracle and proves every other T14A
   assertion still passes; see `tests/mcp_resource_cases/README.md`.
2. **Descriptor text precision.** `Json::dump` writes non-integers with `%.6g`,
   so a descriptor that carries float-derived geometry is not transportable as a
   *text object*. The new adapters accept and emit exact canonical bytes; a
   product-wide fix belongs to the JSON writer/`json.*` owner. MCP payloads are
   text, so this also affects any future tool that returns a raw descriptor for
   round-tripping.
3. **GUI wiring is T13.** These tools are the domain entry points; the settings
   page, template palette, import/conflict dialogs and the assembly insert UI must
   call the same services, not re-implement them. The app-side undo stack stays
   the GUI's; the tools use the receipt-targeted entry point when the boundary
   matches.
4. **Build registration.** The adapter headers are header-only on purpose (like
   `document_session.h`): `CMakeLists.txt` is lead-owned. No new translation unit
   is needed to build them.
5. **Web/mobile hosts** do not build the transactional library, so the library,
   catalog and settings entries are compiled out of that `tools/list`; assembly
   capture/insertion, undo/redo and placement analysis remain available.
