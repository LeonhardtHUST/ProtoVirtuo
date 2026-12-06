# `tests/gui` — repo-owned real X11 input suite (G4/A19)

This is the committed interaction layer that A19/G4 was missing: a
dependency-free Python suite that drives the **real** `designElectronics`
binary as an **ordinary GUI session** on an isolated Xvfb display and tests it
through **genuine X11 input and capture**:

- every click is an **XTEST event injected by `xdotool`** into the real X
  window — the X server delivers it exactly like a user's mouse;
- every keystroke is an **XTEST key event injected by `xdotool`** into the
  focused X window: the suite presses `Ctrl+Z` / `Ctrl+Shift+Z` / `Ctrl+A` and
  types into the anchor field for real (chords are injected with an explicit
  120 ms gap — at `xdotool`'s default 12 ms the SDL3/X11 modifier state is still
  stale, so `ctrl+z` would arrive as a bare `z`; measured against this product,
  see the keyboard table and step 5 below);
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

It also drives real **keyboard** input (scenario 7: typed anchor, `Ctrl+A`,
`Ctrl+Z`, `Ctrl+Shift+Z`), which is the interaction layer the earlier revision
did not have.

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
| `PV_TEST_ONLY` | comma-separated scenario names, e.g. `s5-assembly-capture-insert` or `s7-two-inserts-undo` |

Exit codes: `0` = every selected scenario PASS, `1` = at least one FAIL,
`2` = no FAIL but at least one BLOCKED (environment/capability gap, or a
requested behaviour the real session does not exhibit — the check then carries
the exact observed lines). The suite never turns a BLOCKED scenario into a
pass.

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
scratch directory, plus at least one PNG per scenario under
`<scratch>/<scenario>/out/` (scenario 7 writes four state frames).

## Verified environment (this run)

| Item | Value |
| --- | --- |
| Host | WSL2, kernel `6.18.58.1-microsoft-standard-WSL2` |
| OS | Ubuntu 24.04.5 LTS (Noble Numbat) |
| Input | `xdotool version 3.20160805.1` (XTEST) |
| Capture | `import` — ImageMagick 6.9.12-98 Q16 x86_64 |
| Display | real Xvfb `1600x1000x24` at 96 DPI, app window `1280x800`, `SDL_VIDEO_DRIVER=x11`, `SDL_RENDER_DRIVER=software` |
| Binary | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` |
| Binary SHA-256 | `0a23d5566504a75c98c6b6e6272060f3fd9a2b3128b23827c301cb9f0a0e4863` |
| Tree | branch `work/pv-g4b` |
| Python | 3.12.3, standard library only |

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
5. **Inject keyboard input.** Scenario 7 closes the sheet and sends real keys:
   `xdotool key --clearmodifiers --delay 120 ctrl+a`, `… ctrl+z`,
   `… ctrl+shift+z`, plus `xdotool key --delay 100 BackSpace …` and
   `xdotool type --clearmodifiers --delay 90 20000` for the anchor field. No
   `--window`: that form uses `XSendEvent`, which the product ignores, so it
   would not be a user's keystroke. The delay is required: a chord injected in
   one XTest batch reaches the app *without* its modifier (SDL3 reads the X11
   key state before it has caught up). That was measured with the product's own
   `Ctrl+S` — no file is written at the default 12 ms, the document is saved at
   120 ms — and with typing, where fast `xdotool type` drops characters. The
   suite keeps the injected command lines in `report.json`, so the transport is
   auditable.
6. **Observe through the app's own report lines.** The app writes the
   `[resource-manager] …` lines to stdout and flushes them; the suite waits for
   the exact line each action must produce (bounded timeout, ordered), and fails
   if the line never appears or the process exits early.
7. **Capture with X11.** `import -window <id> <png>` (or `xwd` + `convert`), then
   the stdlib PNG decoder checks signature/IHDR/IDAT/IEND and chunk CRCs, the
   `1280x800` size, and that the decoded pixels are a non-trivial frame
   (≥ 64 distinct sampled colours, < 95 % near-black). Scenario 7 captures three
   decoded state frames (after the two inserts, after undo, after redo) and
   asserts their SHA-256 values differ.
8. **Bounded teardown.** The app and its Xvfb display each run in their own
   session/process group: `SIGTERM` (3 s grace) → `SIGKILL` (3 s grace), with a
   `/proc` scan proving no member of either group is left. A dirty document
   raises the app's unsaved-changes dialog on quit, so a scenario that edited
   the document (`s5`, `s7`) is expected to escalate to `SIGKILL`; the group is
   still proven empty.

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
| Resources & assemblies sheet **Resources** tab | `(233, 112)` |
| Resources & assemblies sheet **Assemblies** tab | `(429, 112)` |
| **Capture and preview support** | `(268, 344)` |
| **Save capture as import file** | `(526, 344)` |
| Anchor **X (mil)** text field (same row as the anchor buttons) | `(193, 546)` |
| **Use selection** (anchor X=5000) | `(462, 546)` |
| **Use origin** (anchor X=0) | `(613, 548)` |
| **Preview insert** | `(247, 649)` |
| **Apply insert** | `(486, 649)` |

Keyboard (scenario 7; every command is XTEST into the focused window):

| Action | Command |
| --- | --- |
| Select all canvas parts | `xdotool key --clearmodifiers --delay 120 ctrl+a` |
| Undo (product default: `Ctrl+Z`, `src/keys.cpp`) | `xdotool key --clearmodifiers --delay 120 ctrl+z` |
| Redo (documented alias `⇧Z`, `src/app.cpp`; rebindable default `Ctrl+Y`) | `xdotool key --clearmodifiers --delay 120 ctrl+shift+z` |
| Clear the anchor field | `xdotool key --delay 100 BackSpace ×10` |
| Type the anchor value | `xdotool type --clearmodifiers --delay 90 20000` |
| Commit the field | `xdotool key Return` |
| Close the sheet (so shortcuts are handled) | `xdotool key --clearmodifiers --delay 120 Escape` |

The canvas click works because the app fits the loaded document to the viewport:
the example part ends up centred in the canvas, so `(475, 390)` lands on its
body. The suite verifies the selection implicitly — a missed click produces
`ASSEMBLY_SELECTION_EMPTY` and the scenario fails on the missing
`capture ok=1 parts=1` line, never a false pass.

## Scenarios

All seven are driven with XTEST clicks and keys (counts from the recorded run)
and each asserts an ordered set of user-visible `[resource-manager]` lines plus
a fresh non-trivial window PNG.

| # | Scenario | XTEST commands | User-visible assertion | PNG |
| --- | --- | --- | --- | --- |
| 1 | `s1-resources-four-kinds` | 26 | `session ready=1 builtins=4`, then `kind=component rows=0`, `kind=catalog rows=0`, `kind=assembly rows=0`, `kind=template rows=4`, then `select ref=template:full-plus@…` | `s1-resources-four-kinds.png` |
| 2 | `s2-invalid-import` | 10 | `files=1`, `import file=invalid.pvbundle`, `preview … ok=0 code=CLOSURE_REQUIRED pointer=/resources` | `s2-invalid-import.png` |
| 3 | `s3-conflict-copy-as-new` | 14 | conflict `preview … ok=0 code=RESOURCE_CONFLICT pointer=/choices/0` → `conflict decision … decision=Copy as new` → `preview … ok=1 … choices=1 conflicts=0 rejects=0` → `commit done state=committed phase=succeeded dirty=0` | `s3-conflict-copy-as-new.png` |
| 4 | `s4-catalog-bundle` | 14 | catalog `preview … ok=1` → `commit done state=committed` → `removal plan ref=catalog:gui-demo-catalog…` → `removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0` | `s4-catalog-bundle.png` |
| 5 | `s5-assembly-capture-insert` | 22 | canvas click selects the part → `capture ok=1 parts=1` → `capture save path=…/imports/assembly-…` → `insert apply=0 ok=1 … partition=1` → `insert apply=1 ok=1 … applied=1 undo=1 revision=0->1 partition=1`; saved bundle is re-read from disk and validated as `protovirtuo-bundle` v1 `kind=assembly` | `s5-assembly-capture-insert.png` |
| 6 | `s6-occupied-hole-rejected` | 22 | canvas click selects the part → capture/save → `insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard` → `insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED … revision=0->0 partition=0` (and no `applied=1`) | `s6-occupied-hole-rejected.png` |
| 7 | `s7-two-inserts-undo` | 90 (click+key) | capture/save one bundle → insert at the selection anchor (`revision=0->1`) → the unchanged anchor is refused with `ASSEMBLY_HOST_HOLE_OCCUPIED` → type anchor X=20000 → insert the **same** bundle again (`revision=1->2`, `objects=1` each) → capture part counts `1 → 3` → real `Ctrl+Z` → `parts=2` + `undo` depth `2->1` → real `Ctrl+Shift+Z` → `parts=3` + depth `1->2`; revision readout after undo/redo is `0->0` (see the BLOCKED item) | `s7-two-inserts-undo.png` + `s7-two-inserts.png`, `s7-after-undo.png`, `s7-after-redo.png` |

The scenarios cover resource-management interaction, a failure path, a conflict
decision, both bundle kinds, both the accepted and rejected assembly insertions,
and the two-insert + undo/redo flow, all through the real UI.

### Scenario 7: two inserts of one saved bundle, then undo/redo

This is the scenario that closes the two-insert + undo/redo gap. All of it is
real XTEST input; nothing is asserted from a file the test wrote itself.

1. Click the canvas part, open **Resources & assemblies**, capture and save the
   one-part assembly (`capture ok=1 parts=1`, `capture save path=…`).
2. **Insert #1** at the **Use selection** anchor (X=5000). The captured pose is
   X=5000 and the insert transform is `world = anchor + pose`, so it lands at
   X=10000: `insert apply=1 ok=1 … applied=1 undo=1 revision=0->1 partition=1`.
3. The selection is cleared and the anchor is still 5000, so the same anchor is
   now occupied by the copy: a preview is refused with
   `ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard`.
4. **Type the second anchor**: click the X field, clear it with BackSpace,
   `xdotool type … 20000`, Return. **Insert #2** uses the *same in-memory
   captured bundle* (nothing is re-captured) at X=20000 → world X=25000, so no
   occupied hole: `insert apply=1 ok=1 … applied=1 undo=2 revision=1->2 …`. A
   preview with the unchanged anchor is refused again, which shows the typed
   anchor really moved the target (the new copy owns those holes now).
5. **Document part count** (real `Ctrl+A` + capture, three counts in order):
   baseline `parts=1` → `parts=3` after the two one-object inserts → `parts=2`
   after undo → `parts=3` after redo. That is the “grows twice” assertion
   (`1 + 1 + 1`), observed through the product's own capture preview.
6. **Undo**: close the sheet (the sheet blocks shortcuts), real
   `xdotool key --clearmodifiers --delay 120 ctrl+z` on the canvas; the second
   insertion disappears (undo depth `2->1`, capture `parts=2`).
7. **Redo**: real `… ctrl+shift+z`; the parts return (depth `1->2`,
   `parts=3`).
8. Three decoded PNG state frames are captured and checked: after the two
   inserts (anchor field `40000`, `Insert rejected: …`), after undo (“2 parts”,
   `Capture ready: 2 parts`), after redo (“3 parts”, `Capture ready: 3 parts`).
   Their SHA-256 values must differ.

The install log this scenario reads is the GUI's `[resource-manager] insert …`
line; its `revision=before->after` field is the only place the GUI prints
`Document::liveRevision`, and `undo=<n>` is the undo-stack depth. The GUI insert
line does **not** print `host_nets_merged` (that field exists only in the MCP
command result, `src/commands/assembly_commands.cpp`), so the two-insert half
pins `objects` / `applied` / `partition` / `revision` / `undo` instead, and the
hole check is the product's own accepted/refused insert result. Adding
`host_nets_merged` to the GUI log would be a product change, outside this
suite's lease.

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

Five consecutive full runs on this tree (binary `0a23d556…e4863`:
`/tmp/pv-s7-full1` … `/tmp/pv-s7-full3`, then `/tmp/pv-s7-final1` and
`/tmp/pv-s7-final2` after the last wording-only edit) all report
`SUMMARY PASS=6 FAIL=0 BLOCKED=1` and exit code `2` — every scenario except the
undo/redo revision half passes, and that half is the BLOCKED item documented
below (never a fake pass). The earlier six-scenario runs on the previous binary
(`/tmp/pv-xtest-3` … `/tmp/pv-xtest-10`) all passed `PASS=6 FAIL=0 BLOCKED=0`
with exit code 0.

Run A — `/tmp/pv-s7-full1`:

```
PASS s1-resources-four-kinds: 26 XTEST commands, PNG 94853 bytes
PASS s2-invalid-import: 10 XTEST commands, PNG 77005 bytes
PASS s3-conflict-copy-as-new: 14 XTEST commands, PNG 94466 bytes
PASS s4-catalog-bundle: 14 XTEST commands, PNG 92490 bytes
PASS s5-assembly-capture-insert: 22 XTEST commands, PNG 78221 bytes
PASS s6-occupied-hole-rejected: 22 XTEST commands, PNG 75698 bytes
BLOCKED s7-two-inserts-undo: the GUI undoes and redoes the document, but not with a new monotonic revision: both readouts report revision=0->0 …
SUMMARY PASS=6 FAIL=0 BLOCKED=1
```

Run B — `/tmp/pv-s7-full2`:

```
PASS s1-resources-four-kinds: 26 XTEST commands, PNG 95195 bytes
PASS s2-invalid-import: 10 XTEST commands, PNG 77009 bytes
PASS s3-conflict-copy-as-new: 14 XTEST commands, PNG 76734 bytes
PASS s4-catalog-bundle: 14 XTEST commands, PNG 92359 bytes
PASS s5-assembly-capture-insert: 22 XTEST commands, PNG 77701 bytes
PASS s6-occupied-hole-rejected: 22 XTEST commands, PNG 75966 bytes
BLOCKED s7-two-inserts-undo: the GUI undoes and redoes the document, but not with a new monotonic revision: both readouts report revision=0->0 …
SUMMARY PASS=6 FAIL=0 BLOCKED=1
```

The last two runs (`/tmp/pv-s7-final1`, `/tmp/pv-s7-final2`) repeat the same
line-up (26/10/14/14/22/22/90 XTEST commands, same BLOCKED detail including the
`host_nets_merged` coverage note), exit code `2`.

Per-scenario detail (run B, from `report.json`):

| Scenario | Status | Display | Wall | Window | XTEST cmds | Captures | PNG | Sampled colours | Teardown |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| s1 | PASS | `:140` | 13.95 s | 1280x800 | 26 | 1 | 95 195 B | 358 | SIGTERM, group empty |
| s2 | PASS | `:141` | 9.57 s | 1280x800 | 10 | 1 | 77 009 B | 381 | SIGTERM, group empty |
| s3 | PASS | `:142` | 10.92 s | 1280x800 | 14 | 1 | 76 734 B | 382 | SIGTERM, group empty |
| s4 | PASS | `:143` | 12.01 s | 1280x800 | 14 | 1 | 92 359 B | 417 | SIGTERM, group empty |
| s5 | PASS | `:144` | 13.74 s | 1280x800 | 22 | 1 | 77 701 B | 377 | SIGTERM+SIGKILL (unsaved-changes dialog), group empty |
| s6 | PASS | `:145` | 14.06 s | 1280x800 | 22 | 1 | 75 966 B | 372 | SIGTERM, group empty |
| s7 | BLOCKED (two-insert half PASS) | `:146` | 52.26 s | 1280x800 | 90 | 4 | 76 374 B | 381 | SIGTERM+SIGKILL (unsaved-changes dialog), group empty |

Each `report.json` records the full command line of every `xdotool` call with
its exit code (26/10/14/14/22/22/90 commands), the `import` command, the window
id, and the merged app log tail the ordered assertions were checked against.

Scenario 7 in run B passed every content check and recorded these check rows
(from `report.json`; the last one is the BLOCKED verdict):

| Check | Status | Detail |
| --- | --- | --- |
| `two inserts of the saved bundle (revision 0->1->2)` | PASS | two applied inserts, `objects=1 applied=1 partition=1` each, revision `0->1` then `1->2`, no occupied hole |
| `document part count 1 -> 3 -> 2 -> 3` | PASS | real `Ctrl+A` + capture counts, in order |
| `undo/redo content removal and restore through XTEST` | PASS | `Ctrl+Z` popped the second insertion (undo depth `2->1`, parts `3->2`); `Ctrl+Shift+Z` restored it (depth `1->2`, parts `2->3`) |
| `decoded PNG state frames differ` | PASS | three 1280x800 frames, SHA-256 `b209429b56…`, `5908a4f23f…`, `10ee4dc1a0…`, colours `[373, 373, 376]` |
| `undo/redo keeps the live revision monotonic (not a rewind)` | BLOCKED | see below |

The captured windows show the asserted state: the Resources page with the
four-kind selector and the `full-plus` descriptor preview (s1); the typed
`CLOSURE_REQUIRED /resources` rejection with a disabled commit (s2); the
“Saved to the library at revision 1.” + removal blocker
`UNINSTALL_REQUIRES_STORE_REMOVAL` (s4); “Inserted 1 objects at revision 1.”
with anchor X=5000 (s5); and “Insert rejected: ASSEMBLY_HOST_HOLE_OCCUPIED”
with anchor X=0 (s6). Scenario 7's three frames show the anchor field holding
the typed `40000`, “Insert rejected: ASSEMBLY_HOST_HOLE_OCCUPIED” after the two
inserts, “2 parts / Capture ready: 2 parts” after undo, and “3 parts / Capture
ready: 3 parts” after redo.

The BLOCKED preflight path is exercised too:
`PV_TEST_BINARY=/nonexistent/designElectronics bash tests/gui/run.sh` prints
`BLOCKED preflight: binary not found …` and exits `2`; a host without `xdotool`
reports the exact missing input/capture tool instead of falling back to
in-process events.

## BLOCKED and known gaps

### Scenario 7 — undo/redo revision half (BLOCKED)

The GUI undo and redo work through XTEST and their content effect is asserted
(parts `3→2→3`, undo-stack depth `2→1→2`, decoded frames differ), but the
product does **not** report a new monotonic revision for them — it reports a
rewind. Exact observed lines (from `/tmp/pv-s7-full2/report.json`):

```
[resource-manager] insert apply=0 ok=1 code= pointer= objects=3 ports=0 applied=0 undo=1 revision=0->0 partition=1 message=
[resource-manager] insert apply=0 ok=1 code= pointer= objects=2 ports=0 applied=0 undo=2 revision=0->0 partition=1 message=
```

Before the undo the same preview readout is `revision=2->2`, so after undo and
redo `Document::liveRevision` is **0**, not 3/4. Cause: `App::undo()` /
`App::redo()` (`src/app.cpp`) restore through `Document::deserialize`, which
builds a fresh `Document` and drops the live revision stamp; the static
`restoreSnapshot` only bumps the legacy `revision` cache counter. The next
transaction therefore reports `revision=0->1`. `Document::restoreSnapshot`
(`src/doc.cpp`, the MCP path) keeps the stamp, but the GUI does not use it.

The scenario therefore leaves only this half BLOCKED: a PASS here would have to
assert a monotonic readout the product does not produce, and asserting the
rewind as a PASS would hide the requirement. The check reports `BLOCKED` with
the observed lines; the two-insert half, the part-count half and the
undo/redo *content* half are real PASS rows in the same result. If the GUI is
later fixed to restore through a revision-preserving commit, the verdict
asserts `revision>=3` after undo and a higher value after redo and turns the
scenario PASS automatically.

Known gaps (unchanged unless noted):

- The app is a normal GUI session, so it is quit with signals. A dirty document
  raises the unsaved-changes dialog, therefore scenarios 5 and 7 escalate
  `SIGTERM → SIGKILL`; this is the same clean-quit gap recorded by T14C. The
  process group is still proven empty and nothing outside the scenario is
  touched.
- The GUI insert log does not print `host_nets_merged` (it exists only in the
  MCP command result JSON), so the insertion assertions use
  `objects` / `applied` / `partition` / `revision` / `undo` from the real GUI
  log. Exposing `host_nets_merged` in the GUI log would be a product change.
- Undo/redo and select-all are only handled when no sheet blocks the shortcuts,
  so scenario 7 closes the sheet with a real `Escape` and reopens it with the
  normal View → Settings → Resources & assemblies clicks before every capture.
  The page keeps its state across reopen, so switching tabs is used as the
  observable that it is up again.
- The sheet does not carry keyboard focus to the canvas: clicks are always
  delivered by pointer position, while keys go to the focused window, which is
  the app window under the pointer (no window manager is running under Xvfb).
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
- Scenario 7 does not assert the numeric anchor value itself — the product does
  not log it. It asserts the behaviour instead: the stale anchor is refused with
  `ASSEMBLY_HOST_HOLE_OCCUPIED`, the typed anchor is accepted, and the copy then
  owns the typed target. The frames show the typed value in the field.

## Review rework note

An earlier revision of this suite drove the app through the shipped `--events`
entry point. That entry point builds a local `SDL_Event` and calls
`App::event()` directly (`src/main.cpp`, `src/app.cpp`), so the clicks never
crossed the X server; calling it "real X11 pointer events" was wrong. This
revision removes that path completely: `--screenshot`, `--events`, `--sheet` and
`--size` are not used, input is XTEST through `xdotool`, and screenshots are
real X11 window captures. The README and the module docstring state that
explicitly.

The keyboard helper had the same class of problem: the first version of
`GuiSession.key()` used `xdotool key --window <id>`, which is `XSendEvent`
(synthetic, not XTEST) and which this product ignores — the earlier README's
promise of a “`key` XTEST helper for future cases” was not true. Scenario 7
needed real undo/redo, so `key()` now injects real XTEST keys into the focused
window and the delay requirement (`--delay 120` for chords, `--delay 90` for
typing) is recorded as measured environment behaviour in the module docstring,
the interaction model and the BLOCKED/known-gaps section.
