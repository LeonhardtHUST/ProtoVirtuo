# T10 — shared conductive graph and assembly-boundary analysis

`src/connectivity_graph.h` is the single extraction of "what is electrically
joined" in a document. It is **header-only** because T10's file lease excludes
`CMakeLists.txt`; the established T06 pattern (`src/document_resources.h`) is the
same. `Connectivity::build()` in `src/doc.cpp` now consumes this graph instead of
running its own spatial/union-find pass, so the production partition and the graph
used by export, assembly boundary analysis and diagnostics cannot drift.

## What the graph provides

- **Nodes with the historical numbering** — parts in document order (pins in pin
  order), then wires in document order. `pinNode`, `wireNode`, `partNodes`-style
  spans are exposed; `Connectivity` copies them, so every net id and `viewGroup`
  value keeps its old meaning.
- **Edges with an explicit reason** (`ConductiveEdgeReason`), following the frozen
  plan vocabulary (`specs/GEOMETRY.md` §5):
  `internal_bus`, `pin_contact`, `wire_attachment`, `free_end_contact`,
  `endpoint_junction`, `scoped_named_net`. Each edge carries its view (-1 = global
  named-net join) and the paint-contact bits that mirror
  `Connectivity::pinConnectedInView`.
- **Canonical roots and components** — the union-find rule is the historical
  "smaller index wins", so roots are order-independent. `globalRoots()`,
  `viewRoots(v)`, `touchedMarks(v)`, `componentOf`, `sameComponent`.
- **Local named-net keys** — `NamedNetKey {scope, folded name, spelling,
  explicitLabel}` and `namedNetKeysOfPin`. Native keys are `(local scope id,
  ASCII-folded name)`; legacy rulesets use the unscoped global namespace, and
  0.8.7 matches names verbatim (see below).
- **Stable pure-wire identity** — `ConductorIdentity` with
  `key = "wire:<lowest wire id>"` (or `"pin:<part>:<stable pin id>"` for components
  that contain a pin), plus `pureWireComponents()`. Legacy `wireNet()` returns -1
  for every pure-wire conductor; that does **not** mean one shared net, and the
  graph keeps the conductors distinct with stable keys.
- **T-junction diagnostics** — `diagnostics()` reports
  `LEGACY_VISUAL_TEE` / `NATIVE_VISUAL_TEE` (endpoint resting on another wire's
  interior), `*_VISUAL_ENDPOINT_GAP`, `JUNCTION_UNBOUND`,
  `JUNCTION_UNDERUSED`, `JUNCTION_LAYER_MISMATCH`, each with view, wire ids, end,
  contact point, `conductive` and a repair preview (`repair` points). Diagnostics
  never change topology; repairs stay explicit.
- **Junction records** — `junctions()` exposes bound wire ends; `tee()` marks a
  junction joining three or more wire ends (a materialized T).

Diagnostics are opt-in: `Connectivity::build()` extracts with
`diagnostics = false` to keep every per-edit rebuild cheap. Consumers that need
findings (export preview, assembly boundary analysis, tests) call
`pv::extractConductiveGraph(doc, semantics)` with the default rules.

## Semantics reproduced

| Ruleset | Named nets | Wire endpoint rules |
| --- | --- | --- |
| `Native` (v4) | `(scope, folded name)`; symbols and labels share a key | free ends only, 3 mil; explicit pin/junction bindings; PCB layers |
| `Legacy090` | global namespace, folded names; labels participate | free ends only, 3 mil; no junctions |
| `Legacy087` | verbatim names; labels ignored | **all** ends (even attached) join other ends within 3 mil; no junctions |

The 0.8.7 rules are transcribed from `33b41b0 src/doc.cpp:774-855`; the loader's
migration oracle (`Document::fromJson`, `Document::exportLegacyV3`) still compares
the legacy and native partitions and is the gate that keeps this honest.

A wire endpoint resting on the **interior** of another wire is a legacy visual T:
the canvas paints it as joined (`App::wireEndConnected` / `WireGrid::touches`, paint
tolerance `wireJoinTolerance`: PCB 4, schematic 6, breadboard 10 mil) but the old
reader and every current ruleset do not join it. The extractor emits a diagnostic
and never an edge.

## Running the regression

```bash
PV_TEST_SDL_PREFIX=/absolute/path/to/existing/sdl/prefix bash tests/connectivity/run.sh
```

The runner builds standalone with ≤2 workers, keeps `HOME` and every data/history/
parts/live path inside a fresh `mktemp` root, uses no network, and passes the
source root to the test. Expected tail:

```
checks=8913 failures=0 not_run=3
PASS pv_connectivity_test
```

`NOT_RUN` entries are historical baseline projects whose embedded resistor/LED
artwork is an *ambiguous legacy override*: the T06 decoder rejects them by design
(`AMBIGUOUS_LEGACY_OVERRIDE`), and the test asserts that rejection instead of
working around it. The v1 project is additionally reduced to its verifiable
breadboard variant (same filter as the T06 probe) to obtain a real 396-pin /
64-bus legacy fixture.

## Evidence from the wider suite

- `ctest` in a product build: 9/9 tests pass (`pv_contract_types`,
  `pv_resource_unit`, `pv_resource_classic_adapter`, `pv_template`,
  `pv_placement`, `pv_builtin_templates`, `pv_storage`, `pv_contract_examples`,
  `pv_mcp_standalone_regression`).
- `tests/document_v4/run.sh` (exact 0.8.7 reader from `33b41b0`, native v4 codec,
  v3 export gate): all PASS lines, `exit 0` after the refactor.

## Integration handoff (not edited here)

- **electrical (sim/export):** `src/export.cpp` and `src/sim.cpp` should take
  conductor identity from `pv::ConductiveGraph` (`ConductorIdentity::key`,
  `pureWireComponents()`, `namedNetKeysOfPin`) instead of treating `wireNet() == -1`
  as a net. Scoped SPICE export can group by `(scope, folded name)`; legacy pure
  wires must be numbered by stable wire key. This is a request, not a change made
  in this lease.
- **UI/canvas (T13/T15 owner):** creation-time T handling belongs in
  `src/canvas.cpp`/`src/app.cpp` (not leased): split the hosting segment at the
  shared point and materialize a junction, then bind both wire ends; draw the
  "connected" dot from the graph, not from `WireGrid::touches`, and replace
  `App::wireJoinTol` with `pv::visualWireJoinTolerance` so paint and physics have one
  tolerance. Show the diagnostics as a preview before any repair.
- **document owner:** surface `diagnostics()` for legacy imports in the
  `ValidationReport`/import preview (with `/wires/<id>` pointers), and add a
  `Document` accessor if the GUI should query the graph without re-extracting.
- **CMake/CI (lead):** register `tests/connectivity/run.sh` in CI; no product
  source list change is required for the header-only module.

## Known limits / unsupported

- Junction layer mismatch is only reachable in memory: the v4 loader already
  rejects a bound wire whose layer is not declared by the junction. The graph
  reports it and keeps the historical in-memory union, so a diagnostic never
  silently changes the partition.
- No automatic repair: visual T findings carry coordinates but nothing is split or
  joined without an explicit edit. Blanket topology changes stay out of scope.
- Legacy rulesets expose only the unscoped global named-net key (that is the old
  behavior, not a missing feature).
- Diagnostics are not yet wired to the GUI or to import reports (handoff above).
