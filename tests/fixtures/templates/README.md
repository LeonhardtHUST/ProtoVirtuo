# T08 checkpoint and handoff

Scope: four standalone v1 assets and a proposed builtin manifest; no shared build or runtime files changed. Manifest legacy keys mirror the built-in `breadboard` size options in `src/partlib.cpp`; it is data for a trusted compiled-in mapping, not a mechanism to accept aliases from imported files.

From the worktree root, on Linux, with a private temporary build directory:

```sh
build=$(mktemp -d /tmp/pv-t08-build.XXXXXXXX)
c++ -std=c++17 -O1 -pthread -Isrc tests/fixtures/templates/checkpoint.cpp src/json.cpp src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp -o "$build/checkpoint"
python3 tests/fixtures/templates/checkpoint.py "$build/checkpoint"
```

Result: PASS: mini 170, half-plus 396, full-plus 834, HUST 2800, total 4200 ordered IDs and anchor-relative BB coordinates; buses equal in order. The harness uses production ResourceService preview and normalizeTemplate, then compares the pinned normalized projection to frozen T00 fixtures. It does not test other view geometry, rendering, export, import, or store integration.

Integration request: shared owner should embed the listed files with the existing cmake embedding mechanism, validate each through the production resource normalizer, install as immutable builtins, and implement the fixed mapping in trusted code. Preserve the existing HUST default in `src/app.cpp`; adjust normalized board placement by the transformed original anchor when converting legacy layouts. Do not trust external manifest aliases.

## Isolated store roundtrip

```sh
c++ -std=c++17 -O1 -pthread -Isrc tests/fixtures/templates/store_roundtrip.cpp src/json.cpp src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp src/storage/library_store.cpp -o "$build/store-roundtrip"
base=$(mktemp -d /tmp/pv-t08-store.XXXXXXXX)
for name in mini half-plus full-plus hust-eic-lesson; do
  "$build/store-roundtrip" "resources/templates/$name.pvtemplate" "$base/$name-a" "$base/$name-b" || exit $?
done
```

PASS for all four: production strict preview and commit into first private store, close/reopen, obtain canonical descriptor bytes, preview and commit those bytes in a second private store, close/reopen, compare full exact refs and canonical projections. Full projection equality includes pin order, positions and buses. This exercises a canonical-byte export surrogate, not a product export command; no such export endpoint was identified. Temporary directories are deliberately retained, not destructively cleaned.

HUST source is `src/partlib.cpp` makeHustBreadboard: four tiles, 60 columns, j–f and e–a field rows; 50-hole u/l rails use 15/20/15 buses; rendered column labels are every fifth column starting 1, row letters at both ends and tile labels T1–T4. The frozen asset preserves these graphics and IDs. A distinct machine-readable regions/display_addresses schema and exact region boundary semantics are not established by that source, so no such metadata is asserted or invented. Product export and GUI default behavior remain integration acceptance work.
