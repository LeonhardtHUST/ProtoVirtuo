# T05 native storage runner

Run from the T05 worktree, using the integration owner's existing local SDL prefix and the read-only T04 checkout (the test target itself does not link SDL):

```sh
R=/root/Projects/GitHub/designElectronics/.agents
cmake -S tests/storage -B "$R/build/pv-t05/storage" \
  -DCMAKE_PREFIX_PATH="$R/build/pv-sdl-3.4.20-ttf-3.2.2/prefix" \
  -DPV_RESOURCE_TREE="$R/worktrees/pv-t04-buildprep"
cmake --build "$R/build/pv-t05/storage" -j2
ctest --test-dir "$R/build/pv-t05/storage" -V
```

Fixtures are read-only; every writable test path is in a private, exclusively created temporary directory. The runner does not start SDL, open production preferences, or access the network. The process tests cover `fork`, abrupt `_exit` with no writer cleanup, and a same-locator race across processes. This is not power-loss evidence. The eight failpoints are simulations around native file operations; a file blocking the blob directory exercises a real OS error. The template fixture supplies a fake domain callback, not the T07 production normalizer.

## Integration and limits

- Register the storage sources and tests in the lead-owned CMake targets after merging T04. Bootstrap `openAppStorage` once using the SDL prefs directory and `AppEnvironment::capture()`. Feed its frozen paths to existing consumers; remove implicit legacy scans on explicit test-root starts. Keep the current config/autosave/history/live defaults separate from the transactional library. The pending/effective data-root selections use a separate staged `data-root.v1.json` settings file.
- Use the registry and `LibraryVersion` from `LibraryStore::read` for T04 preview. Admission can query the durable locator before pinning; `commitImport` repeats replay lookup under lock before CAS, plan, and source checks. A missing optional commit receipt denotes malformed admission, not a wire receipt. A missing optional query result denotes binding/IO failure, not an absent locator. A successful no-op publishes only receipt metadata in a new storage generation.
- Supply identical stable domain-validation policy at prepare and reopen, including the production template normalizer and trusted builtin/legacy mapping. The target validates the candidate's stored projections through T04 before staging. Provide the exact validated builtin snapshots, including any builtin catalog dependencies, on every reopen. Builtins are not expanded into the user tree. No automatic builtin version remapping is provided.
- `setPendingDataRoot` is restart-required. The `PendingCutover` callback must resolve migration conflicts or explicitly approve the selected policy, then return the stamp of the exact reviewed target view. Bootstrap rechecks the entire stamp (including receipt-only generations) and holds the target lock through atomic settings publication. Omitted paths from an explicit legacy file selection are not silently treated as migrated.
- The native store assumes a private local directory, a filesystem that implements its sync/atomic replacement semantics, and cooperating writers using its stable lock. A live handle rejects an accidentally replaced directory object; the index is bound to the canonical root path. These checks do not protect against a privileged or same-user actor rewriting the tree, racing path lookups, replacing lock files, or restoring previous bytes at the same path while offline. Copy/import creates a new store identity and does not copy receipts. Offline relocation/recovery and orphan garbage collection are not implemented.
- Windows lock/flush/write-through paths require native validation; Win32 has no general unprivileged directory `fsync` equivalent. Durable Web/WASM storage needs a separate backend. Shared application UI/bridge wiring is outside this storage-only runner.
