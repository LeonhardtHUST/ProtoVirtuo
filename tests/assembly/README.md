# T12 assembly capture regression (checkpoint A)

Standalone domain test for `src/resources/assembly_bundle.*` and
`src/commands/assembly_commands.*`. It compiles the production document model,
the shared T10 conductive graph and the assembly capture/command modules from the
checked-out source tree, so every assertion exercises the real code (the same
"no product CMake lease" pattern as `tests/connectivity` and `tests/electrical`).

## Run

```sh
PV_TEST_SDL_PREFIX=<SDL3 + SDL3_ttf prefix> bash tests/assembly/run.sh
```

The runner builds in a fresh temporary directory with at most two workers and
isolated XDG/data/history/parts/live roots. It prints `PASS pv_assembly_test`
only when every check passed.

## Covered

* implicit breadboard-bus closure and the required-support preview (a required
  support is included or the capture is rejected with `ASSEMBLY_SUPPORT_REQUIRED`);
* a part that is merely touched by the selection is previewed as a
  `physical_support` and is not pulled in;
* wire-chain completion through explicit junctions;
* scoped named nets never pull a foreign part in; the cut is reported as a
  named-net boundary and the bundle keeps the name in a fresh bundle-local scope
  (two insertions cannot short through CLK/GND);
* a pure-wire selection is representable with `wire_end` boundary ports and no
  parts/definitions at all;
* a source/candidate conductor partition mismatch is a structured rejection;
* rejection leaves the source document byte-identical and publishes no bundle;
* the canonical bundle, content hash and capture manifest digest are
  deterministic across repeated captures;
* the assembly bundle domain validator rejects dangling wire/port references,
  duplicate local IDs and stripped image payloads;
* the read-only command layer returns the same structured result for GUI/MCP,
  including the support preview on rejection.

## Not covered here (checkpoint B)

Insertion, ID remap, fresh scopes on insert, per-view host transforms, host
contact preview, and the single undo/redo step are not implemented yet.

## CTest registration

The product `CMakeLists.txt` is outside this task's write lease, so this test is
not registered with CTest yet. Integration needs one `add_executable` /
`add_test` pair using the source list in `CMakeLists.txt` here (or a
`tests/electrical`-style wrapper that passes `PV_TEST_SDL_PREFIX`).
