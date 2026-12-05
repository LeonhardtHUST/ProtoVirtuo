# T11 catalog bundle runner

Catalog bundles are the distribution unit described in `FORMATS_AND_BUNDLES.md`
§4 and `docs/contracts/v1.md`. `src/resources/catalog_bundle.*` is the
catalog-specific layer over T04's `validateResource`/`ImportPlan` and T05's
`LibraryStore`; it owns no parser, no resource validator and no commit path.

## Run

Private runner until the integration owner registers the module and its test in
the repository's shared `CMakeLists.txt` (the pattern used by `tests/storage`):

```sh
# from the T11 worktree; no SDL link, no network, isolated XDG/temp root
bash tests/catalog_bundle/run.sh
```

or directly:

```sh
R=/root/Projects/GitHub/designElectronics/.agents
cmake -S tests/catalog_bundle -B "$R/build/pv-t11-catalog" -DCMAKE_BUILD_TYPE=Release
cmake --build "$R/build/pv-t11-catalog" -j2
ctest --test-dir "$R/build/pv-t11-catalog" --output-on-failure
"$R/build/pv-t11-catalog/pv_catalog_bundle_test" docs/contracts/examples
```

Every writable path is a private directory created by the test; the runner does
not touch user data, the GUI, the live bridge or the network. `run.sh` uses at
most two build workers and one fresh temporary root.

## What is covered

| Guarantee | Where |
| --- | --- |
| Self-contained manifest: exact member refs, inline closure rows, deterministic bytes, revalidated through T04 | `buildCatalogManifest`, `manifest()` |
| All-or-nothing: one invalid/unresolved/nested/duplicate member yields no bundle bytes and no store change | `manifest()`, `badMember()` |
| Conflict decisions come from T04's `ImportPlan` with exact incoming/installed/active refs; no default overwrite, no last-writer-wins | `analyzeCatalogImport`, `twoHashes()`, `builtinConflict()` |
| Same id/different hash coexistence by `DefinitionRef`; explicit keep/replace/inactive/copy decisions | `twoHashes()` |
| Atomic install through `LibraryStore::commitImport` (`library_commit_import` locator) with durable receipt/replay/no-op | `installExportRestart()` |
| Restart reopens the same exact refs, active choices, ownership and receipt | `installExportRestart()`, `twoHashes()`, `builtinConflict()` |
| Interrupted publication leaves the old complete generation visible; a clean retry completes the same plan | `interruptedInstall()` |
| Deterministic export: installed bytes, exact rows, byte-identical re-export, no rewrite | `installExportRestart()`, `twoHashes()` |
| Uninstall retention: shared deps, document snapshots, active selections, standalone and builtin entries are never queued for removal | `uninstall()` |

## Integration requests

1. **CMake wiring (lead-owned).** Add `src/resources/catalog_bundle.cpp` to
   `DE_SOURCES` (the store-facing APIs are compiled out unless
   `PV_NATIVE_STORAGE` is defined, so the web build still links) and register a
   test target equivalent to `tests/catalog_bundle/CMakeLists.txt` with
   `PV_NATIVE_STORAGE=1` and the `docs/contracts/examples` fixtures directory.
2. **T05: durable uninstall commit.** `LibraryStore` currently publishes
   additions and selection changes only; there is no commit that drops a package
   registration. `commitCatalogUninstall` therefore verifies the plan against the
   live store and returns `UNINSTALL_REQUIRES_STORE_REMOVAL` with **zero writes**
   instead of deleting blobs or rewriting the index behind the store. Proposed
   minimal API (same lock, CAS, replay, digest and one-generation publication
   rules as `commitImport`):

   ```cpp
   struct RemovalBatch {
       std::vector<DefinitionRef> refs;              // package + unshared closure
       std::vector<LogicalResource> clearSelections; // palettes pointing at refs
   };
   std::optional<OperationReceipt> LibraryStore::commitRemoval(
       const OperationRequest&, const RemovalBatch&, ResourceIssues&) const;
   ```

   It must refuse a ref that is still referenced by another registered bundle or
   is an active selection, must keep immutable blobs (orphan GC stays out of
   scope), and must never resurrect a removed registration during recovery. The
   T11 retention planner already computes exactly that removal set.
3. **GUI/MCP (ui, mcp-adapters).** Both present `CatalogImportAnalysis`
   (`ready`, `conflicts`, `entries`, `reused`, `additions`) and
   `CatalogPlanEntry`/`CatalogConflict`; neither should call T04 directly. The
   commit is the canonical `library_commit_import` command with
   `arguments: {}` and an explicit `operationId`, so a retry reuses the recorded
   receipt.
4. **Document refs for uninstall (document owner, T06).** `planCatalogUninstall`
   takes the exact refs held by open document snapshots. Until T06 exposes that
   list, a caller must pass every exact ref it knows a live document holds;
   sharing between installed packages is always detected from the index.

## Limits

- Catalog `protovirtuo-bundle` v1 only; nested bundles are rejected rather than
  flattened (that belongs to the assembly format).
- Template members need the production `ResourceValidationOptions`
  (`normalizeTemplate`, trusted legacy table) when building or exporting, the
  same options resource imports use. The runner only exercises component members.
- The planner requires an exact installed ref for every row; it never substitutes
  a logically equivalent or active candidate.
- Uninstall planning is complete, but durable removal waits on the T05 commit
  above; until then the retention-safe removal set is reported and nothing is
  deleted.
- Windows durability and concurrent multi-process removal are untested; the
  store's own limits apply.
