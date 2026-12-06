# `tests/gui` — repo-owned real X11 input suite (G4/A19)

This is the committed interaction layer that A19/G4 was missing: a
dependency-free Python suite that drives the **real** `designElectronics`
binary as an **ordinary GUI session** on an isolated Xvfb display and tests it
through **genuine X11 input and capture**:

- every click is an **XTEST event injected by `xdotool`** into the real X
  window — the X server delivers it exactly like a user's mouse;
- every screenshot is a **real X11 capture of the window** (`import -window`,
  with `xwd` + ImageMagick `convert` as the fallback);
- the binary is started **without** `--screenshot`, `--events`, `--sheet` or
  `--size`, so nothing is dispatched inside the process and no product hook is
  involved.

The previous revision of this suite used the shipped `--events` entry point,
which constructs a local `SDL_Event` and calls the production handler directly;
that input never crossed the X server. That path has been removed: the suite no
longer uses `--events` or `--screenshot` at all (see the review rework note at
the end).

It keeps the T13 evidence run's proven coordinate layout
(`.agents/build/t13-evidence/run.sh`, pre-final `98db574`, outside the repo) but
re-verified every step on the current binary, and it adds the independent
state + image assertions T13 did not have.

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

External test toolchain (checked in preflight and recorded in `report.json`):

- `Xvfb` (virtual X server);
- `xdotool` (**XTEST** input; required — there is no fallback, a host without it
  reports BLOCKED);
- one of `import` (ImageMagick) or `xwd` + `convert` (X11 capture);
- `xdpyinfo` (readiness probe for the virtual display).

Python itself is standard library only; no third-party package is imported.

Each run writes `report.json` (binary SHA-256, the full external toolchain,
per-scenario isolated environment, display, every `xdotool` command with its
exit code/output, every capture command, window id, teardown signals, ordered
assertions, PNG structure/pixel stats, log tail) and `results.txt` into the
scratch directory, plus one PNG per scenario under
`<scratch>/<scenario>/out/`.

## Verified environment (this run)

| Item | Value |
| --- | --- |
| Host | WSL2, kernel `6.18.58.1-microsoft-standard-WSL2` |
| OS | Ubuntu 24.04.5 LTS (Noble Numbat) |
| Input | `xdotool version 3.20160805.1` (XTEST) |
| Capture | `import` — ImageMagick 6.9.12-98 Q16 x86_64 |
| Display | real Xvfb `1600x1000x24` at 96 DPI, app window `1280x800`, `SDL_VIDEO_DRIVER=x11`, `SDL_RENDER_DRIVER=software` |
| Binary | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` |
| Binary SHA-256 | `72134a069f4f6fb340e7bcc7ef70b3d1f6c447501a89576e363b7db973a0d9f8` |
| Tree | branch `work/pv-g4` |

## Interaction model (all real, across the X server)

1. **Launch as an ordinary GUI.** The argv is just
   `designElectronics <document.document-json>` — no screenshot/event/sheet/size
   flags. The app logs `Library startup complete` and opens a normal design
   window.
2. **Find the real window** with `xdotool search --sync --onlyvisible --name
   designElectronics`.
3. **Resize for the fixed evidence viewport.** `--size` only applies to the
   app's screenshot mode, so the suite performs a real X resize
   (`xdotool windowsize <id> 1280 800`), polls `xdotool getwindowgeometry` until
   the server reports `1280x800`, then lets SDL process the resize. All
   interaction coordinates are window points in that viewport (96 DPI, UI scale
   `s = 1`, default font size, language `en`).
4. **Inject input.** Every interaction is
   `xdotool mousemove --window <id> X Y` followed by `xdotool click 1` (XTEST),
   with a short settle so the app renders the next frame. Each command and its
   return code are recorded in `report.json`; a non-zero exit fails the scenario.
5. **Observe through the app's own report lines.** The app writes the
   `[resource-manager] …` lines to stdout and flushes them; the suite waits for
   the exact line each action must produce (bounded timeout, ordered), and fails
   if the line never appears or the process exits early.
6. **Capture with X11.** `import -window <id> <png>` (or `xwd` + `convert`), then
   the stdlib PNG decoder checks signature/IHDR/IDAT/IEND and chunk CRCs, the
   `1280x800` size, and that the decoded pixels are a non-trivial frame
   (≥ 64 distinct sampled colours, < 95 % near-black).
7. **Bounded teardown.** The app and its Xvfb display each run in their own
   session/process group: `SIGTERM` (3 s grace) → `SIGKILL` (3 s grace), with a
   `/proc` scan proving no member of either group is left. A dirty document
   raises the app's unsaved-changes dialog on quit, so a scenario that edited
   the document (`s5`) is expected to escalate to `SIGKILL`; the group is still
   proven empty.

No product hooks, no synthetic `SDL_Event`, no in-process dispatch.

## Coordinates and clicks (window points at 1280x800)

Navigation shared by every scenario:

| Action | Point |
| --- | --- |
| Top bar **View** menu | `(199, 25)` |
| View menu → **Settings…** (last item) | `(276, 511)` |
| Settings sheet → **Resources & assemblies…** | `(640, 151)` |
| Canvas centre (fitted example part) → selects the part | `(475, 390)` |

Scenario-specific:

| Action | Point |
| --- | --- |
| Kind combo (Templates/Components/Catalogs/Assemblies) | `(250, 154)` |
| Kind options (rows 0–3: templates, components, catalogs, assemblies) | `(210, 195)`, `(210, 229)`, `(210, 263)`, `(210, 297)` |
| First resource row (builtin template preview) | `(250, 218)` |
| First import-file row | `(250, 530)` |
| Conflict decision **Copy as new** | `(700, 339)` |
| **Commit import** | `(835, 337)` |
| **Check removal** | `(1040, 312)` |
| Assembly page tab | `(429, 112)` |
| **Capture and preview support** | `(268, 344)` |
| **Save capture as import file** | `(526, 344)` |
| **Use selection** (anchor X=5000) | `(462, 546)` |
| **Use origin** (anchor X=0) | `(613, 548)` |
| **Preview insert** | `(247, 649)` |
| **Apply insert** | `(486, 649)` |

The canvas click works because the app fits the loaded document to the viewport:
the example part ends up centred in the canvas, so `(475, 390)` lands on its
body. The suite verifies the selection implicitly — a missed click produces
`ASSEMBLY_SELECTION_EMPTY` and the scenario fails on the missing
`capture ok=1 parts=1` line, never a false pass.

## Scenarios

All six are driven with XTEST clicks (counts from the recorded run) and each
asserts an ordered set of user-visible `[resource-manager]` lines plus a fresh
non-trivial window PNG.

| # | Scenario | XTEST clicks | User-visible assertion | PNG |
| --- | --- | --- | --- | --- |
| 1 | `s1-resources-four-kinds` | 26 | `session ready=1 builtins=4`, then `kind=component rows=0`, `kind=catalog rows=0`, `kind=assembly rows=0`, `kind=template rows=4`, then `select ref=template:full-plus@…` | `s1-resources-four-kinds.png` |
| 2 | `s2-invalid-import` | 10 | `files=1`, `import file=invalid.pvbundle`, `preview … ok=0 code=CLOSURE_REQUIRED pointer=/resources` | `s2-invalid-import.png` |
| 3 | `s3-conflict-copy-as-new` | 14 | conflict `preview … ok=0 code=RESOURCE_CONFLICT pointer=/choices/0` → `conflict decision … decision=Copy as new` → `preview … ok=1 … choices=1 conflicts=0 rejects=0` → `commit done state=committed phase=succeeded dirty=0` | `s3-conflict-copy-as-new.png` |
| 4 | `s4-catalog-bundle` | 14 | catalog `preview … ok=1` → `commit done state=committed` → `removal plan ref=catalog:gui-demo-catalog…` → `removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0` | `s4-catalog-bundle.png` |
| 5 | `s5-assembly-capture-insert` | 22 | canvas click selects the part → `capture ok=1 parts=1` → `capture save path=…/imports/assembly-…` → `insert apply=0 ok=1 … partition=1` → `insert apply=1 ok=1 … applied=1 undo=1 revision=0->1 partition=1`; saved bundle is re-read from disk and validated as `protovirtuo-bundle` v1 `kind=assembly` | `s5-assembly-capture-insert.png` |
| 6 | `s6-occupied-hole-rejected` | 22 | canvas click selects the part → capture/save → `insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard` → `insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED … revision=0->0 partition=0` (and no `applied=1`) | `s6-occupied-hole-rejected.png` |

The scenarios cover resource-management interaction, a failure path, a conflict
decision, both bundle kinds, and both the accepted and rejected assembly
insertions through the real UI.

## Fixtures (`tests/fixtures/gui/`)

All fixtures are synthetic and derived from repo-owned sources; they contain no
user data, tokens or absolute user paths. `make_fixtures.py` regenerates them
and `--check` verifies the committed bytes; `tests/gui/run.py` additionally
re-derives each provenance on every run (a drift between a fixture and its
source fails the scenario).

| Fixture | Bytes | Provenance |
| --- | --- | --- |
| `invalid.pvbundle` | 60 | marker/version/kind only (`protovirtuo-bundle` v1 `kind: catalog`) with no closure rows → `CLOSURE_REQUIRED /resources` |
| `conflict-mini.pvtemplate` | 33 175 | `resources/templates/mini.pvtemplate` with **only** `/meta/name` changed, so logical id `mini` is already installed with a different content hash → `RESOURCE_CONFLICT /choices/0`; “Copy as new” produces the ready plan |
| `catalog-gui.pvbundle` | 1 734 | one-member catalog (`meta.id = gui-demo-catalog`) built from the exact `component` row of `docs/contracts/examples/project.v4.json` (`demo_resistor_1k@920360dc…`) |
| `project-offset.v4.json` | 5 516 | **`docs/contracts/examples/project.v4.json` with every per-view placement shifted by `[+5000, 0]` mil** (uid, title, resources and every other field identical) — see below |

### Why `project-offset.v4.json` instead of the example file directly

The docs example places its only part at `[0,0]`. The assembly capture stores
the part at its absolute document position and the insert transform is
`world = anchor + (bundle pose − bundle origin)` with origins `[0,0]`; the
default host anchor is also `[0,0]`. Inserting a capture of that part at the
default anchor therefore puts it back on its **own** host pins, which the
assembly builder correctly rejects with `ASSEMBLY_HOST_HOLE_OCCUPIED`.

The suite keeps the T13 approach: the same document with the part offset, so
“Use selection” (anchor `X=5000`) exercises a non-colliding insert (scenario 5),
while “Use origin” (anchor `X=0`) exercises the occupied-hole rejection
(scenario 6) on that same fixture. The provenance check in `run.py` recomputes
the offset from the docs file every run, so the fixture cannot drift from the
contract example. Scenario 6 is the evidence that inserting at the literal
example's origin is refused, not silently accepted.

## Recorded results

Every full run after the resize hardening passed `SUMMARY PASS=6 FAIL=0
BLOCKED=0` with exit code 0. The last two — the ones on the exact committed
code — are quoted below (scratch `/tmp/pv-xtest-9` and `/tmp/pv-xtest-10`).
Earlier passes on the same XTEST implementation: `/tmp/pv-xtest-3`,
`/tmp/pv-xtest-4`, `/tmp/pv-xtest-5`, `/tmp/pv-xtest-6`, `/tmp/pv-xtest-7`,
`/tmp/pv-xtest-8` (one earlier `/tmp/pv-xtest-2` run hit a window-resize race
that is now polled; the fix is why the runs below are stable).

Run A — `/tmp/pv-xtest-9`:

```
PASS s1-resources-four-kinds: 26 XTEST commands, PNG 94775 bytes
PASS s2-invalid-import: 10 XTEST commands, PNG 76710 bytes
PASS s3-conflict-copy-as-new: 14 XTEST commands, PNG 94587 bytes
PASS s4-catalog-bundle: 14 XTEST commands, PNG 92304 bytes
PASS s5-assembly-capture-insert: 22 XTEST commands, PNG 77714 bytes
PASS s6-occupied-hole-rejected: 22 XTEST commands, PNG 75918 bytes
SUMMARY PASS=6 FAIL=0 BLOCKED=0
```

Run B — `/tmp/pv-xtest-10`:

```
PASS s1-resources-four-kinds: 26 XTEST commands, PNG 95019 bytes
PASS s2-invalid-import: 10 XTEST commands, PNG 77389 bytes
PASS s3-conflict-copy-as-new: 14 XTEST commands, PNG 94691 bytes
PASS s4-catalog-bundle: 14 XTEST commands, PNG 92045 bytes
PASS s5-assembly-capture-insert: 22 XTEST commands, PNG 77907 bytes
PASS s6-occupied-hole-rejected: 22 XTEST commands, PNG 75931 bytes
SUMMARY PASS=6 FAIL=0 BLOCKED=0
```

Per-scenario detail (run A, from `report.json`):

| Scenario | Display | Wall | Window | XTEST cmds | Capture | PNG | Sampled colours | Teardown |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| s1 | `:140` | 11.91 s | 1280x800 | 26 | import | 94 775 B | 360 | SIGTERM, group empty |
| s2 | `:141` | 7.31 s | 1280x800 | 10 | import | 76 710 B | 384 | SIGTERM, group empty |
| s3 | `:142` | 9.20 s | 1280x800 | 14 | import | 94 587 B | 399 | SIGTERM, group empty |
| s4 | `:143` | 9.07 s | 1280x800 | 14 | import | 92 304 B | 415 | SIGTERM, group empty |
| s5 | `:144` | 11.30 s | 1280x800 | 22 | import | 77 714 B | 377 | SIGTERM+SIGKILL (unsaved-changes dialog), group empty |
| s6 | `:145` | 10.87 s | 1280x800 | 22 | import | 75 918 B | 371 | SIGTERM, group empty |

Each `report.json` records the full command line of every `xdotool` call with
its exit code (26/10/14/14/22/22 commands), the `import` command, the window id,
and the merged app log tail the ordered assertions were checked against.

The captured windows show exactly the asserted state: the Resources page with
the four-kind selector and the `full-plus` descriptor preview (s1); the typed
`CLOSURE_REQUIRED /resources` rejection with a disabled commit (s2); the
“Saved to the library at revision 1.” + removal blocker
`UNINSTALL_REQUIRES_STORE_REMOVAL` (s4); “Inserted 1 objects at revision 1.”
with anchor X=5000 (s5); and “Insert rejected: ASSEMBLY_HOST_HOLE_OCCUPIED”
with anchor X=0 (s6).

The BLOCKED path is exercised too: `PV_TEST_BINARY=/nonexistent/designElectronics
bash tests/gui/run.sh` prints `BLOCKED preflight: binary not found …` and exits
`2`; a host without `xdotool` reports the exact missing input/capture tool
instead of falling back to in-process events.

## BLOCKED and known gaps

No scenario is BLOCKED in this environment.

- The app is a normal GUI session, so it is quit with signals. A dirty document
  raises the unsaved-changes dialog, therefore scenario 5 escalates
  `SIGTERM → SIGKILL`; this is the same clean-quit gap recorded by T14C. The
  process group is still proven empty and nothing outside the scenario is
  touched.
- Only pointer input is used (plus the `key` XTEST helper for future cases); the
  suite does not type into the bundle-id or anchor fields — anchors come from
  the “Use selection” / “Use origin” buttons.
- Coordinates are version-bound to the fixed viewport/DPI/scale, the default
  `en` UI language and the current menu labels. A layout change must be
  re-probed; a miss shows up as a missing log line, not as a false pass.
- Linux/WSL2 only (Xvfb + X11 + XTEST). macOS/Windows/Web interaction layers are
  not covered here.
- The catalog removal “retained” reason differs between run modes
  (`referenced_by_document` in this document-bearing GUI session vs
  `active_selection` in the app's screenshot scratch session); the assertions
  only pin the stable `UNINSTALL_REQUIRES_STORE_REMOVAL performed=0` code.
- The bundle identity defaults (`t13-assembly`) are product defaults and are not
  asserted; assertions only use the stable prefixes (`/imports/assembly-`,
  `ref=assembly:`).

## Review rework note

An earlier revision of this suite drove the app through the shipped `--events`
entry point. That entry point builds a local `SDL_Event` and calls
`App::event()` directly (`src/main.cpp`, `src/app.cpp`), so the clicks never
crossed the X server; calling it "real X11 pointer events" was wrong. This
revision removes that path completely: `--screenshot`, `--events`, `--sheet` and
`--size` are not used, input is XTEST through `xdotool`, and screenshots are
real X11 window captures. The README and the module docstring state that
explicitly.
