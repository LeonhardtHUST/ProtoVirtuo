# `tests/gui` — repo-owned real-GUI interaction suite (G4/A19)

This is the committed interaction layer that A19/G4 was missing: a
dependency-free Python suite that drives the **real** `designElectronics`
binary through **real X11 pointer events** on an **isolated Xvfb display**, and
asserts both a user-visible log/state line **and** a fresh non-trivial PNG for
every scenario.

It is derived from the T13 evidence run (`98db574`,
`.agents/build/t13-evidence/run.sh`, outside the repo) but is not a copy of it:
the coordinates were re-verified on the current binary, the fixtures are
repo-owned, and every scenario now has an independent state + image assertion
which the T13 driver did not have.

Ownership/lease: `tests/gui/**` and `tests/fixtures/gui/**` only. No product
source, CMake, docs, workflows or other worktrees are touched.

## Run it

```bash
# from the repository root or this worktree root
PV_TEST_BINARY=/path/to/designElectronics bash tests/gui/run.sh
```

Optional environment variables:

| Variable | Meaning |
| --- | --- |
| `PV_TEST_BINARY` | the native binary under test (required) |
| `PV_TEST_OUT` | scratch/evidence directory (default: a new `/tmp/pv-gui-suite-*`) |
| `PV_TEST_ONLY` | comma-separated scenario names, e.g. `s5-assembly-capture-insert` |

Exit codes: `0` = every selected scenario PASS, `1` = at least one FAIL,
`2` = no FAIL but at least one BLOCKED (environment/capability gap). The suite
never turns a BLOCKED scenario into a pass.

Each run writes `report.json` (binary SHA-256, per-scenario argv, isolated
environment, displays, exit codes, teardown signals, ordered assertions, PNG
structure/pixel stats, log tails) and `results.txt` into the scratch directory,
plus one PNG per scenario under `<scratch>/<scenario>/out/`.

## Verified environment (this run)

| Item | Value |
| --- | --- |
| Host | WSL2, kernel `6.18.58.1-microsoft-standard-WSL2` |
| OS | Ubuntu 24.04.5 LTS (Noble Numbat) |
| Python | 3.12.3 (stdlib only; no third-party packages) |
| Display path | real Xvfb `1600x1000x24` at 96 DPI, app window `1280x800`, `SDL_VIDEO_DRIVER=x11`, `SDL_RENDER_DRIVER=software` |
| Binary | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` |
| Binary SHA-256 | `72134a069f4f6fb340e7bcc7ef70b3d1f6c447501a89576e363b7db973a0d9f8` |
| Tree | branch `work/pv-g4`, commit `4208aae` |

## Isolation model

Every scenario gets a **fresh Xvfb display**, a **fresh data tree**, and one
bounded process group:

- per-run roots: `HOME`, `XDG_DATA_HOME`, `XDG_CONFIG_HOME`, `XDG_CACHE_HOME`,
  `XDG_STATE_HOME`, `XDG_RUNTIME_DIR`, `TMPDIR`, `PV_DATA_DIR`,
  `DE_HISTORY_DIR`, `DE_PARTS_DIR`, `DE_LIVE_DIR` (all under the scenario dir,
  mode `0700`). `HOME` is isolated deliberately: this suite is not the general
  native lifecycle harness, and no developer settings/library may leak into a
  capture;
- a clean environment allowlist (no inherited `DISPLAY`, `SDL_*`, `PV_*`,
  session bus), `LC_ALL=C.UTF-8`, `TZ=UTC`, `DE_NO_LIVE=1`;
- `SDL_VIDEO_DRIVER=x11`, `SDL_RENDER_DRIVER=software`,
  `SDL_AUDIO_DRIVER=dummy`;
- display numbers start at `:140` and are **unique per scenario** (`:140` …
  `:145` in a full run). The display is probed with `xdpyinfo`, not by looking
  for `/tmp/.X11-unix/X<n>`: on this host the server only/also creates the
  abstract socket, so the filesystem socket is not a reliable readiness signal.
  A stale lock from a hard-killed earlier run fails fast and the next number is
  tried;
- the app is started with `start_new_session=True`; teardown is a bounded
  `SIGTERM` (3 s grace) → `SIGKILL` (3 s grace) on exactly that process group,
  with a `/proc` member scan proving no member is left. The Xvfb group is torn
  down the same way;
- each scenario has a hard deadline (`40 s + frames × 0.1 + 15 s`); a timeout
  fails the scenario instead of hanging the suite.

No product hooks were added. The suite only uses the shipped entry points:
`--sheet settings`, `--size`, `--frames`, `--events "frame:d:x:y,frame:u:x:y"`,
`--select` and a positional `.dez`/JSON document.

## Scenarios and exact event coordinates

All coordinates are window points for `--size 1280x800` at 96 DPI with the
default font size (UI scale `s = 1`). Every `d`/`u` pair is a real left-button
press/release at that point. The coordinate set is the T13 set re-verified on
the current binary; the UI did not shift. The only adaptation is the import-file
row: T13's data root held several import sources, so its clicks were on rows
1/2/4; each of this suite's scenarios copies exactly one fixture, so the row is
always index 0 at y = 530 (all other coordinates are unchanged).

| # | Scenario | Frames | Events (exact) | User-visible assertion | PNG |
| --- | --- | --- | --- | --- | --- |
| 1 | `s1-resources-four-kinds` | 60 | `4:d:640:151,4:u:640:151` open Resources page; `6/8` kind→component; `10/12` kind→catalog; `14/16` kind→assembly; `18/20` kind→template; `22:d:250:218,22:u:250:218` select first builtin row | `session ready=1 builtins=4`, then `kind=component rows=0`, `kind=catalog rows=0`, `kind=assembly rows=0`, `kind=template rows=4`, then `select ref=template:full-plus@…` | `s1-resources-four-kinds.png` |
| 2 | `s2-invalid-import` | 40 | `4:d:640:151,4:u:640:151`, `6:d:250:530,6:u:250:530` (invalid.pvbundle, row 0) | `import file=invalid.pvbundle`, `preview file=invalid.pvbundle ok=0 code=CLOSURE_REQUIRED pointer=/resources` | `s2-invalid-import.png` |
| 3 | `s3-conflict-copy-as-new` | 300 | `4:d:640:151,4:u:640:151`; `6:d:250:530,6:u:250:530` (conflict-mini.pvtemplate); `8:d:700:339,8:u:700:339` “Copy as new”; `12:d:835:337,12:u:835:337` commit | `preview … ok=0 code=RESOURCE_CONFLICT pointer=/choices/0`, `conflict decision ref=template:mini@… decision=Copy as new`, `preview … ok=1 … choices=1 conflicts=0 rejects=0`, `commit done state=committed phase=succeeded dirty=0` | `s3-conflict-copy-as-new.png` |
| 4 | `s4-catalog-bundle` | 260 | `4:d:640:151,4:u:640:151`; `6:d:250:530,6:u:250:530` (catalog-gui.pvbundle); `8:d:835:337,8:u:835:337` commit; `130:d:1040:312,130:u:1040:312` Check removal | `preview … ok=1`, `commit done state=committed`, `removal plan ref=catalog:gui-demo-catalog…`, `removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0` | `s4-catalog-bundle.png` |
| 5 | `s5-assembly-capture-insert` | 70 | `4:d:640:151,4:u:640:151`; `6:d:429:112,6:u:429:112` Assembly tab; `8:d:268:344,8:u:268:344` Capture; `10:d:526:344,10:u:526:344` Save capture; `12:d:462:546,12:u:462:546` Use selection (anchor X=5000); `14:d:247:649,14:u:247:649` Preview insert; `16:d:486:649,16:u:486:649` Apply insert | `capture ok=1 parts=1`, `capture save path=…/imports/assembly-…`, `insert apply=0 ok=1 … partition=1`, `insert apply=1 ok=1 … applied=1 undo=1 revision=0->1 partition=1`, `doc: 2 parts, 0 wires, 0 selected, undo=1`; saved bundle re-read from disk and validated as `protovirtuo-bundle` v1 `kind=assembly` | `s5-assembly-capture-insert.png` |
| 6 | `s6-occupied-hole-rejected` | 70 | same as #5 but `12:d:613:548,12:u:613:548` Use origin (anchor X=0) | `insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard`, `insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED … revision=0->0 partition=0` (and no `applied=1`), `doc: 1 parts, 0 wires, 1 selected, undo=0` | `s6-occupied-hole-rejected.png` |

Every scenario additionally asserts, independently of the interaction lines:

- the binary exited `0` inside its deadline and its process group was torn down;
- the log contains `gui_render: video=x11 renderer=software`, i.e. a real
  X11 window with the software renderer;
- the log contains the exact capture receipt `saved <png path>`;
- the PNG exists, has a valid signature/IHDR/IDAT/IEND and chunk CRCs, is
  `1280x800` RGB/RGBA 8-bit non-interlaced, and decodes to a non-trivial frame
  (≥ 64 distinct sampled colours, < 95 % near-black pixels). The PNG decoder is
  a small stdlib un-filter implementation; no image library is used.

## Fixtures (`tests/fixtures/gui/`)

All fixtures are synthetic and derived from repo-owned sources; they contain no
user data, tokens or absolute user paths. `make_fixtures.py` regenerates them
and `--check` verifies the committed bytes; `tests/gui/run.py` additionally
re-derives each provenance on every run (a drift between a fixture and its
source fails the scenario).

| Fixture | Bytes | Provenance |
| --- | --- | --- |
| `invalid.pvbundle` | 60 | marker/version/kind only (`protovirtuo-bundle` v1 `kind: catalog`) with no closure rows → `CLOSURE_REQUIRED /resources` |
| `conflict-mini.pvtemplate` | 33 175 | `resources/templates/mini.pvtemplate` with **only** `/meta/name` changed (`Mini Breadboard` → `Conflicting Mini`), so the logical id `mini` is already installed with a different content hash → `RESOURCE_CONFLICT /choices/0`; “Copy as new” then produces a ready plan |
| `catalog-gui.pvbundle` | 1 734 | a one-member catalog (`meta.id = gui-demo-catalog`) built from the exact `component` row of `docs/contracts/examples/project.v4.json` (`demo_resistor_1k@920360dc…`), with that row's canonical descriptor in the closure |
| `project-offset.v4.json` | 5 516 | **`docs/contracts/examples/project.v4.json` with every per-view placement shifted by `[+5000, 0]` mil** (uid, title, resources and all other fields identical). See below for why. |

### Why `project-offset.v4.json` instead of the example file directly

The docs example places its only part at `[0,0]`. The assembly capture stores
the part at its absolute document position and the insert transform is
`world = anchor + (bundle pose − bundle origin)` with origins `[0,0]`; the
default host anchor is also `[0,0]`. Inserting a capture of that part at the
default anchor therefore puts it back on its **own** host pins, which the
assembly builder correctly rejects with `ASSEMBLY_HOST_HOLE_OCCUPIED`.

The suite therefore keeps the T13 approach: the same document with the part
offset, so “Use selection” (anchor `X=5000`) exercises a non-colliding insert
(scenario 5), while “Use origin” (anchor `X=0`) exercises the occupied-hole
rejection (scenario 6) on that same fixture. The provenance check in `run.py`
recomputes the offset from the docs file every run, so the fixture cannot drift
from the contract example. Scenario 6 is the evidence that inserting at the
literal example's origin is refused, not silently accepted.

## Recorded results

Two consecutive full runs on the final code, both `SUMMARY PASS=6 FAIL=0
BLOCKED=0` with exit code 0 (runs A and B below), plus a third confirmation
run of the committed tree (`7d0e03a`, `SUMMARY PASS=6 FAIL=0 BLOCKED=0`, exit 0,
scratch `/tmp/pv-gui-run10`).

Run A — documented default command:
`PV_TEST_BINARY=…/pv-integration/designElectronics bash tests/gui/run.sh`
(scratch `/tmp/pv-gui-suite-c_tuc1i6`):

```
PASS s1-resources-four-kinds: 60 frames, PNG 82999 bytes
PASS s2-invalid-import: 40 frames, PNG 68372 bytes
PASS s3-conflict-copy-as-new: 300 frames, PNG 82895 bytes
PASS s4-catalog-bundle: 260 frames, PNG 81647 bytes
PASS s5-assembly-capture-insert: 70 frames, PNG 70583 bytes
PASS s6-occupied-hole-rejected: 70 frames, PNG 69870 bytes
SUMMARY PASS=6 FAIL=0 BLOCKED=0
```

Run B — `PV_TEST_OUT=/tmp/pv-gui-run9 …`:

```
PASS s1-resources-four-kinds: 60 frames, PNG 82788 bytes
PASS s2-invalid-import: 40 frames, PNG 68355 bytes
PASS s3-conflict-copy-as-new: 300 frames, PNG 83107 bytes
PASS s4-catalog-bundle: 260 frames, PNG 81598 bytes
PASS s5-assembly-capture-insert: 70 frames, PNG 70625 bytes
PASS s6-occupied-hole-rejected: 70 frames, PNG 69879 bytes
SUMMARY PASS=6 FAIL=0 BLOCKED=0
```

Per-scenario detail (run A, from `report.json`):

| Scenario | Display | Duration | Exit | Teardown | PNG | Sampled colours | Dark |
| --- | --- | --- | --- | --- | --- | --- | --- |
| s1 | `:140` | 6.85 s | 0 | SIGTERM, no members left | 82 999 B | 352 | 0.0 |
| s2 | `:141` | 5.42 s | 0 | SIGTERM, no members left | 68 372 B | 379 | 0.0 |
| s3 | `:142` | 16.91 s | 0 | SIGTERM, no members left | 82 895 B | 392 | 0.0 |
| s4 | `:143` | 15.69 s | 0 | SIGTERM, no members left | 81 647 B | 411 | 0.0 |
| s5 | `:144` | 6.68 s | 0 | SIGTERM, no members left | 70 583 B | 371 | 0.0 |
| s6 | `:145` | 7.52 s | 0 | SIGTERM, no members left | 69 870 B | 373 | 0.0 |

The screenshots show exactly the asserted state: the Resources page with the
four-kind selector, the four builtin templates and the `full-plus` descriptor
preview (s1); the typed `CLOSURE_REQUIRED /resources` rejection with a disabled
commit (s2); the installed catalog at revision 1 with “Removal is not available:
UNINSTALL_REQUIRES_STORE_REMOVAL” (s4); the Assembly page with
“Inserted 1 objects at revision 1.” and anchor X=5000 (s5); and “Insert
rejected: ASSEMBLY_HOST_HOLE_OCCUPIED” with anchor X=0 (s6).

## BLOCKED and known gaps

No scenario is BLOCKED in this environment. The runner has an explicit
`BlockedEnvironment` path (no Xvfb, no usable display, missing binary) that
reports `BLOCKED <scenario>: <exact gap>` and exits `2`; it is never converted
to a pass.

Known limits, recorded instead of hidden:

- The suite drives the shipped **screenshot mode**, which is a `scratchSession`:
  it renders and exits by itself and exposes no ready/quit adapter. Clean-quit
  evidence and live MCP target-binding remain the T14C `live_session.py` layer;
  this suite does not claim them.
- Coordinates are version-bound to the fixed viewport/DPI/scale specified above.
  A layout change must be re-probed; a miss shows up as a missing log line, not
  as a false pass.
- Only pointer/keyboard-code events are used (no text input), so the scenario
  set does not type into the bundle-id/anchor fields; anchors come from the
  “Use selection” / “Use origin” buttons.
- Linux/WSL2 only (Xvfb + X11). macOS/Windows/Web interaction layers are not
  covered here.
- The bundle identity defaults (`t13-assembly`) are product defaults and are not
  asserted; assertions only use the stable prefixes (`/imports/assembly-`,
  `ref=assembly:`).
