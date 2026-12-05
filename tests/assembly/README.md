# T12 assembly capture and insertion regression

Standalone domain test for `src/resources/assembly_bundle.*` and
`src/commands/assembly_commands.*`. It compiles the production document model,
the shared T10 conductive graph, the document command service (header-only) and
the assembly capture/insertion/command modules from the checked-out source tree,
so every assertion exercises the real code (the same "no product CMake lease"
pattern as `tests/connectivity` and `tests/electrical`).

## Run

```sh
PV_TEST_SDL_PREFIX=<SDL3 + SDL3_ttf prefix> bash tests/assembly/run.sh
```

The runner builds in a fresh temporary directory with at most two workers and
isolated XDG/data/history/parts/live roots. It runs two executables and prints
`PASS pv_assembly_test` / `PASS pv_assembly_insert_test` only when every check
passed.

## Covered — `assembly_capture_tests.cpp` (checkpoint A)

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
  duplicate local IDs, stripped image payloads and invalid display groups;
* the read-only command layer returns the same structured result for GUI/MCP,
  including the support preview on rejection.

## Covered — `assembly_insert_tests.cpp` (checkpoint B)

* one `insertAssembly` call is exactly one T14A `CommandService` commit: one
  revision bump, one undo step (`restoreSnapshot` returns byte-identical state);
* a rejected insertion leaves the document bytes and revision untouched
  (occupied hole, wrong bundle identity, bad port target, partition mismatch);
* full ID remap for parts/wires/junctions/notes/annotations/groups/ports, one
  new assembly instance owning them, exact definition snapshots, and a clean
  save/reopen (T06 serialize);
* fresh local net scopes per insertion: two insertions of the same bundle never
  short by name, and both keep the bundle's captured conductor partition
  (global and per-view signatures compared between insertions);
* per-view anchor/rotation/flip transforms preserve the assembly's rigid layout
  and the per-view conductor grouping; a template that forbids the requested
  rotation is refused instead of written;
* the breadboard view snaps onto the host's 100 mil lattice, lands exactly on
  host sockets, reports the required support contacts, and refuses an occupied
  hole or an accidental short through a host breadboard bus;
* an explicit port binding to a host pin (pin port) or host pin (wire-end port)
  connects after insertion through the real conductive graph and survives
  save/reopen; a wrong host target is a structured rejection;
* a pure-wire boundary port remains a usable document port and is removed with
  its target in the same transaction;
* groups remap to fresh document group IDs and dissolve without changing ports,
  scopes or conduction;
* a partial copy (re-capturing a subset of an inserted assembly) keeps
  references and gets fresh bundle-local scopes;
* the GUI/MCP JSON front door (`runAssemblyInsert`) returns one structured
  result for preview and apply; preview never modifies the document and predicts
  the IDs the apply then commits.

## CTest registration

The product `CMakeLists.txt` is outside this task's write lease; the
`pv_assembly` CTest entry (integration) invokes `tests/assembly/run.sh`, which
now runs both executables.
