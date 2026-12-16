# T08 checkpoint and handoff

Scope: four standalone v1 assets and a proposed builtin manifest; no shared build or runtime files changed. Manifest legacy keys mirror the built-in `breadboard` size options in `src/partlib.cpp`; it is data for a trusted compiled-in mapping, not a mechanism to accept aliases from imported files.

From the worktree root, on Linux, with a private temporary build directory:

```sh
build=$(mktemp -d /tmp/pv-t08-build.XXXXXXXX)
c++ -std=c++17 -O1 -pthread -Isrc tests/fixtures/templates/checkpoint.cpp src/json.cpp src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp -o "$build/checkpoint"
python3 tests/fixtures/templates/checkpoint.py "$build/checkpoint"
```

The three compact boards preserve their T00 coordinates and IDs. The [SYB-500](../../../docs/SYB-500.md) test checks all 2,800 tile holes against the T00 carrier IDs and buses with new vertical coordinates. It also checks the top buses and the four isolated clamps. Together the four assets have 4,304 pins.

## Isolated store roundtrip

```sh
c++ -std=c++17 -O1 -pthread -Isrc tests/fixtures/templates/store_roundtrip.cpp src/json.cpp src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp src/storage/library_store.cpp -o "$build/store-roundtrip"
base=$(mktemp -d /tmp/pv-t08-store.XXXXXXXX)
for name in mini half-plus full-plus syb-500; do
  "$build/store-roundtrip" "resources/templates/$name.pvtemplate" "$base/$name-a" "$base/$name-b" || exit $?
done
```

The store test imports the template into a private store, reopens it and imports the canonical bytes into a second store. It compares the two exact references and canonical projections.
