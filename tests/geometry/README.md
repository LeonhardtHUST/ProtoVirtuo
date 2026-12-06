# T07 geometry: domain tests and integration handoff

## Offline tests (from the T07 worktree)

```sh
build=$(mktemp -d "$PWD/.pv-t07-build.XXXXXXXX")
timeout 120 c++ -std=c++17 -O1 -Wall -Wextra -Werror -pthread -Isrc \
  tests/geometry/template_model.cpp src/json.cpp \
  src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp \
  -o "$build/template-test"
timeout 30 "$build/template-test" docs/contracts/examples/template-normalization.json tests/baseline/templates
timeout 120 c++ -std=c++17 -O1 -Wall -Wextra -Werror -Isrc \
  tests/geometry/placement.cpp src/geometry/placement.cpp src/json.cpp -o "$build/placement-test"
timeout 30 "$build/placement-test" tests/baseline/templates
```

The first test sends the original byte string from the frozen T01 vector through
`ResourceService::preview` with the **production** normalizer and checks both
hashes and the complete canonical projection. It runs the four synthetic T00
exports through the resource validator, checks all 4,200 sockets and their bus
order, and rejects the last socket displaced 50 mil on each board. The second
test uses the frozen geometry with an independent rotation/mirror matrix:
33,600 socket position/contact/bus checks. It separately tests exact-15-mil
and just-outside contact, the (14,14) MCP regression, and strict/relaxed policy,
ambiguity, occupancy and bus shorts. These tests never launch the app or read or
write the resource store. Product save/reopen, renderer and actual GUI/MCP
plugging are integration tests, not covered by either binary.

## Product wiring for the lead and owners

- **Build:** add `src/resources/template_model.cpp` and `src/geometry/placement.cpp`
  to the product sources. Register the two standalone tests with the commands
  above (use absolute fixture paths and a 30s CTest timeout). No new dependency.
- **T04/T05/T06/T08:** set `options.normalizeTemplate = pv::normalizeTemplate`
  everywhere templates can be decoded, including strict preview, closure rows,
  validated built-ins and stored snapshots. Do not normalize again at commit.
  The callback relies on T04's raw PartDef validator before it runs. The
  validated projection is idempotent; consume its exact definition. Legacy
  input must use the trusted board mapping; before normalization capture the
  old BB anchor `a` and for every declared view use `x.pos += x.dir(a)` with
  its own mirror/rotation. Do not move attached world wire endpoints (verify the
  partition and endpoint positions). `part.isolated_pins` is the v1 spelling
  used here for explicit isolated socket IDs; all four baseline boards are
  fully bus-assigned and do not need this field. `grid.rotations` is a nonempty
  set of supported quarter-turn degrees and `grid.mirror` a boolean; enforce
  those allowances at **board** transform creation from the exact definition.
- **MCP/UI:** resolve stable IDs (including legacy tool alias resolution where
  appropriate), validate raw types/angles, pass exact definitions and other
  physical BB pins from the bound snapshot to `analyzePlacement`, then reuse
  that exact transform after epoch/revision recheck. Paginate the ordered rows
  at the service boundary. Preserve the old MCP success envelope via an adapter,
  with explicit legacy-vs-new strict/occupancy behavior reviewed before wiring.
  The report does not change the document, gate a library commit or solve the
  global graph; shorts are local target-board conductors, not a short through
  external wires/devices. Empty `requiredPins` lets a wireable-only part opt out
  of seating requirements (actual overlaps are still reported). Compatibility
  capability metadata and component grid validation remain the component
  adapter's job; PCB pad coordinates are not BB lattice coordinates.
- **Net/renderer:** use `pv::pinContacts` as the narrow phase for inter-part
  contact in `src/doc.cpp` and return-path analysis. Keep the spatial index and
  edge-eligibility rules separate: views/layers, same-part exclusion, explicit
  attachment handling and free wire-end rules must not be inferred from the
  point predicate. In `src/canvas.cpp`, use it for board dragging carrying
  plugged parts; let hole overlays use the resulting graph and actual
  `pinPos`, not a grid lookup or screen-space picking radius. Distinguish
  physical seating from a hole electrically touched by a wire endpoint.
- **Routing:** derive candidate sockets and world positions from the actual
  placed board and shared contact eligibility. `src/bbrouter.cpp` currently
  projects onto a world-origin 50-mil search grid. For a single board choose a
  search origin from its transformed anchor and use phase-relative cell
  conversion; preserve real endpoint positions and connection attachments.
  Multi-board routes with different phases need an explicit boundary/fallback
  policy; do not silently round sockets, bridge gaps or invent holes. Keep
  schematic/PCB routing policies separate.
- **Validation/acceptance remaining at integration:** run real Xvfb x11/software
  capture and contact/drag UI events on isolated roots; exercise the actual
  MCP handler, reload and attached wires for each transform, and verify native
  layer/topology behavior before and after migrating a legacy fixture.

Unsupported here: non-100-mil template pitch, non-quarter-turn rotations,
non-BB placement analysis, nonfinite/out-of-range world geometry, external-file
legacy aliases, inferred coordinates in arbitrary metadata, parameterized
layouts and automatic routing across grid phases. The normalizer preserves
unknown metadata without assuming its shape or using it at runtime. The
placement API can report ambiguous inputs (e.g. close legacy sockets), but
never chooses one implicitly or permits an occupied socket in the new policy.
