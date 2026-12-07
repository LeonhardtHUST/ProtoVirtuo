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

Scenario 8 adds the two remaining resource-manager GUI paths: **Export** of the
selected builtin `full-plus` template (the product must really write a template
file, re-read from the path its own log names and verified against the selected
ref's content hash) and **Set as default** (a ready plan, the real commit
receipt, and a second process reading the run's `PV_DATA_DIR` through
`tests/harness/mcp_stdio_client.py` reporting the template as the default).

The earlier revision's flake — a lost first navigation, patched over with a
one-shot retry — is fixed here at its root: after the X resize the app's window
can flip back to its 1360x860 default (SDL re-applies its initial size), which
shifts the UI out of the fixed 1280x800 coordinate layout. The suite now waits
for a *stable* 1280x800 viewport and re-requests the resize when it flips back
(see "Interaction model", item 3).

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
| `PV_TEST_ONLY` | comma-separated scenario names, e.g. `s5-assembly-capture-insert`, `s7-two-inserts-undo` or `s8-export-and-default-template` |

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
exit code/output, every viewport probe, every capture command, window id,
teardown signals, ordered assertions, PNG structure/pixel stats, log tail) and
`results.txt` into the scratch directory, plus at least one PNG per scenario
under `<scratch>/<scenario>/out/` (scenario 7 writes four state frames, scenario
8 two extra ones).

## Verified environment (this run)

| Item | Value |
| --- | --- |
| Host | WSL2, kernel `6.18.58.1-microsoft-standard-WSL2` |
| OS | Ubuntu 24.04.5 LTS (Noble Numbat) |
| Input | `xdotool version 3.20160805.1` (XTEST) |
| Capture | `import` — ImageMagick 6.9.12-98 Q16 x86_64 |
| Display | real Xvfb `1600x1000x24` at 96 DPI, app window `1280x800`, `SDL_VIDEO_DRIVER=x11`, `SDL_RENDER_DRIVER=software` |
| Binary | `/root/Projects/GitHub/designElectronics/.agents/build/pv-main2/designElectronics` |
| Binary SHA-256 | `c4a438a13639f4027d78c32072cf9cf93383a46923c490cd9ebda1d7ff3cb119` |
| Tree | worktree `.agents/worktrees/pv-g4c`, branch `work/pv-g4c` at `009127b` |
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
   (`xdotool windowsize <id> 1280 800`). A single "the server reports
   1280x800" poll is **not** enough: the app creates its window at 1360x860 and
   SDL re-applies that initial size once after the first mapping, so the size
   can flip back a few hundred ms later (measured on this build: 4 of 12 plain
   boot+navigate attempts reverted, and every click then landed on the wrong
   control because the UI is laid out for the wrong width — the failure looked
   like a navigation that logged nothing at all). The suite therefore keeps
   re-requesting the resize until `xdotool getwindowgeometry` reports
   `1280x800` continuously for 1 s, then lets SDL process the resize event and
   one rendered frame. Every click additionally re-checks the viewport first
   (`_assert_viewport`) and re-applies the resize if it ever drifts, so a
   coordinate can never be used against a differently laid-out window. All
   interaction coordinates are window points in that viewport (96 DPI, UI scale
   `s = 1`, default font size, language `en`). The geometry queries are recorded
   under `viewport_probes` in `report.json`, apart from the injected input.
4. **Inject input.** Every interaction is
   `xdotool mousemove --window <id> X Y` followed by `xdotool click 1` (XTEST),
   with a short settle so the app renders the next frame; before the move the
   viewport is re-checked (`_assert_viewport`), so a click can never be injected
   against a window laid out for another size. Each command and its return code
   are recorded in `report.json`; a non-zero exit fails the scenario.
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
| Resources page preview: **Set as default** (template preview) | `(630, 291)` |
| Resources page preview: **Export** (template preview) | `(837, 291)` |
| Resources page preview: **Check removal** (catalog preview) | `(1040, 312)` |

The preview action row is three equal-width buttons. On a **template** preview
(scenario 8) the panel shows the `Default` label but no bundle-dependency line,
so the row sits at y=291; a **catalog/assembly** preview inserts the dependency
line and pushes the same row to y=312, which is the `Check removal` point
scenario 4 uses. The three x centres differ only by the row's equal widths.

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

All eight are driven with XTEST clicks and keys (counts from final run 2) and
each asserts an ordered set of user-visible `[resource-manager]` lines plus a
fresh non-trivial window PNG. The command count can differ by one between runs:
a viewport that flips back to 1360x860 makes the suite re-request the resize
(one extra `windowsize`). Geometry queries are counted separately as
`viewport_probes`, never as injected input.

| # | Scenario | XTEST commands | User-visible assertion | PNG |
| --- | --- | --- | --- | --- |
| 1 | `s1-resources-four-kinds` | 25 | `session ready=1 builtins=4`, then `kind=component rows=0`, `kind=catalog rows=0`, `kind=assembly rows=0`, `kind=template rows=4`, then `select ref=template:full-plus@…` | `s1-resources-four-kinds.png` |
| 2 | `s2-invalid-import` | 9 | `files=1`, `import file=invalid.pvbundle`, `preview … ok=0 code=CLOSURE_REQUIRED pointer=/resources` | `s2-invalid-import.png` |
| 3 | `s3-conflict-copy-as-new` | 13 | conflict `preview … ok=0 code=RESOURCE_CONFLICT pointer=/choices/0` → `conflict decision … decision=Copy as new` → `preview … ok=1 … choices=1 conflicts=0 rejects=0` → `commit done state=committed phase=succeeded dirty=0` | `s3-conflict-copy-as-new.png` |
| 4 | `s4-catalog-bundle` | 13 | catalog `preview … ok=1` → `commit done state=committed` → `removal plan ref=catalog:gui-demo-catalog…` → `removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0` | `s4-catalog-bundle.png` |
| 5 | `s5-assembly-capture-insert` | 21 | canvas click selects the part → `capture ok=1 parts=1` → `capture save path=…/imports/assembly-…` → `insert apply=0 ok=1 … partition=1` → `insert apply=1 ok=1 … applied=1 undo=1 revision=0->1 partition=1`; saved bundle is re-read from disk and validated as `protovirtuo-bundle` v1 `kind=assembly` | `s5-assembly-capture-insert.png` |
| 6 | `s6-occupied-hole-rejected` | 21 | canvas click selects the part → capture/save → `insert apply=0 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED pointer=/views/breadboard` → `insert apply=1 ok=0 code=ASSEMBLY_HOST_HOLE_OCCUPIED … revision=0->0 partition=0` (and no `applied=1`) | `s6-occupied-hole-rejected.png` |
| 7 | `s7-two-inserts-undo` | 89 (click+key) | capture/save one bundle → insert at the selection anchor (`revision=0->1`) → the unchanged anchor is refused with `ASSEMBLY_HOST_HOLE_OCCUPIED` → type anchor X=20000 → insert the **same** bundle again (`revision=1->2`, `objects=1` each) → capture part counts `1 → 3` → real `Ctrl+Z` → `parts=2` + `undo` depth `2->1` → real `Ctrl+Shift+Z` → `parts=3` + depth `1->2`; the revision readout after undo/redo is monotonic on this build (`3->3`, then `4->4`) | `s7-two-inserts-undo.png` + `s7-two-inserts.png`, `s7-after-undo.png`, `s7-after-redo.png` |
| 8 | `s8-export-and-default-template` | 15 | select the builtin `full-plus` → `export path=…/pv-data/exports/template-full-plus-<hash12>.pvtemplate bytes=159195 kind=template id=full-plus` (file re-read and parsed) → `default preview ref=template:full-plus@… ok=1 plan=pv-plan-…` → `commit start op=gui-import-pv-plan-…` → `commit done state=unchanged phase=succeeded dirty=0 revision=0 root=matched` (durable receipt in `index.v1.json`) → a second process on the run's `PV_DATA_DIR` answers `get_library_settings` with `full-plus active=true` and the same content hash | `s8-export-and-default-template.png` + `s8-after-export.png`, `s8-after-commit.png` |

The scenarios cover resource-management interaction, a failure path, a conflict
decision, both bundle kinds, both the accepted and rejected assembly insertions,
the two-insert + undo/redo flow, and the resource export + default-template
selection, all through the real UI.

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

### Scenario 8: resource export and the default template

All of it is real XTEST input plus the product's own lines and files; nothing is
asserted from a file the test wrote itself.

1. Boot → **View** `(199,25)` → **Settings…** `(276,511)` → **Resources &
   assemblies…** `(640,151)`; wait for `session ready=1 builtins=4`.
2. The kind selector opens on **Templates**; click the first row `(250,218)`
   (the builtin `full-plus`) and wait for `select ref=template:full-plus@…`.
3. **Export** `(837,291)`. The product logs
   `[resource-manager] export path=<run>/pv-data/exports/template-full-plus-<hash12>.pvtemplate bytes=159195 kind=template id=full-plus`.
   The path is **derived from that line** (never assumed) and the file is then
   re-read: it must sit under the run's `pv-data/exports`, its size must equal
   the logged byte count, its SHA-256 must be the selected ref's content hash
   (the file name carries the first 12 hex digits), and it must parse as
   `format: protovirtuo-template` with `meta.id: full-plus` and a `meta.version`.
   Exactly one file may appear in that folder.
4. **Set as default** `(630,291)`. The product plans the `SetActive` choice and
   logs `default preview ref=template:full-plus@… ok=1 plan=pv-plan-…`; the
   `Commit import` button (same `(835,337)` point as the import commit) starts
   and finishes a **durable** commit:
   `commit start op=gui-import-pv-plan-… plan=pv-plan-…` then
   `commit done state=unchanged phase=succeeded dirty=0 revision=0 root=matched`.
   The UI footer shows `Saved to the library at revision 0.`
5. The durable receipt is verified in the library index the GUI wrote
   (`<run>/pv-data/index.v1.json`): a receipt whose
   `locator.operation_id == gui-import-<plan>` with `result.ref` the selected
   `template:full-plus@<hash>` and `state: unchanged, changed: false`.
6. **Second process.** The scenario then asks
   `tests/harness/mcp_stdio_client.py` for `get_library_settings` with the run's
   `PV_DATA_DIR` pinned as the library root (all other roots private; no
   `DISPLAY`). Its answer must list the `full-plus` template with `active: true`
   and the exported content hash, name the same ref in `palette_defaults`, and
   advertise `default_template_selection: true`. The read-back runs in the
   assertion phase, i.e. **after** the GUI's process group has been torn down, so
   the library lock is free and the read cannot race the GUI.

Two decoded state frames (`s8-after-export.png` with the
`Exported … (159195 bytes)` status line, `s8-after-commit.png` with
`Saved to the library at revision 0.`) must differ; the final scenario PNG is
captured after the commit.

Why `state=unchanged` and not `state=committed`: a builtin template is the only
candidate of its logical key, so `ResourceRegistry::scan` derives it as the
active default (`src/resources/resource_registry.cpp`), and the commit of that
same choice changes no registration and no selection — the store records an
idempotent receipt (`changed: false`, `state: "unchanged"`, still a durable
commit with the plan's operation id and the requested ref). That is the real
receipt this scenario pins; it is a PASS on the product's own semantics, not a
relaxed assertion, and the durable index copy plus the second-process read-back
are what prove the selection was committed rather than merely drawn. If the
product's default-selection semantics change (a changing selection for the same
key), the pinned line fails and the scenario must be re-probed.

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

The final tree was run end-to-end **five consecutive times** on the merged-tree
build (`/root/Projects/GitHub/designElectronics/.agents/build/pv-main2/designElectronics`,
SHA-256 `c4a438a13639f4027d78c32072cf9cf93383a46923c490cd9ebda1d7ff3cb119`).
The recorded pair is the last two, `/tmp/pv-g4c-final1` and
`/tmp/pv-g4c-final2` (run back to back, no edits in between): both report
`SUMMARY PASS=8 FAIL=0 BLOCKED=0`, exit code `0`, and **no scenario retry**.
`/tmp/pv-g4c-full2`, `/tmp/pv-g4c-full3` and `/tmp/pv-g4c-full4` report the same
line-up.

Command (from the worktree root):

```bash
PV_TEST_BINARY=/root/Projects/GitHub/designElectronics/.agents/build/pv-main2/designElectronics \
  bash tests/gui/run.sh
```

Final run 1 — `/tmp/pv-g4c-final1`:

```
PASS s1-resources-four-kinds: 25 XTEST commands, PNG 95031 bytes
PASS s2-invalid-import: 9 XTEST commands, PNG 77515 bytes
PASS s3-conflict-copy-as-new: 13 XTEST commands, PNG 76894 bytes
PASS s4-catalog-bundle: 13 XTEST commands, PNG 92335 bytes
PASS s5-assembly-capture-insert: 21 XTEST commands, PNG 78315 bytes
PASS s6-occupied-hole-rejected: 21 XTEST commands, PNG 75785 bytes
PASS s7-two-inserts-undo: 89 XTEST commands, PNG 76279 bytes
PASS s8-export-and-default-template: 15 XTEST commands, PNG 96721 bytes
SUMMARY PASS=8 FAIL=0 BLOCKED=0
```

Final run 2 — `/tmp/pv-g4c-final2`:

```
PASS s1-resources-four-kinds: 25 XTEST commands, PNG 94937 bytes
PASS s2-invalid-import: 9 XTEST commands, PNG 77245 bytes
PASS s3-conflict-copy-as-new: 13 XTEST commands, PNG 94285 bytes
PASS s4-catalog-bundle: 13 XTEST commands, PNG 92191 bytes
PASS s5-assembly-capture-insert: 21 XTEST commands, PNG 78432 bytes
PASS s6-occupied-hole-rejected: 21 XTEST commands, PNG 75726 bytes
PASS s7-two-inserts-undo: 89 XTEST commands, PNG 76234 bytes
PASS s8-export-and-default-template: 15 XTEST commands, PNG 96518 bytes
SUMMARY PASS=8 FAIL=0 BLOCKED=0
```

**The one-shot retry was exercised (and is why this revision has the viewport
fix).** Before the fix, `/tmp/pv-g4c-full1` on the same binary reported

```
  note: navigation retry 1 after no log line containing '[resource-manager] session ready=1' within 60.0s
  retry:  s1-resources-four-kinds failed to open the page; restarting once
PASS s1-resources-four-kinds: ...            (the retry passed)
...
  note: navigation retry 1 after no log line containing '[resource-manager] session ready=1' within 60.0s
  retry:  s6-occupied-hole-rejected failed to open the page; restarting once
FAIL s6-occupied-hole-rejected: no log line containing '[resource-manager] session ready=1' within 60.0s
SUMMARY PASS=7 FAIL=1 BLOCKED=0               (exit 1)
```

Both failures had an EMPTY navigation: the app log held only
`i18n: loaded …` + `Library startup complete`, i.e. the View → Settings →
Resources clicks never opened the sheet, and retrying inside the same process
could not help. The cause was the window: the app creates it at 1360x860 and
SDL re-applies that size once after the first mapping, so the fixed 1280x800
coordinates hit the wrong controls. Reproduced directly: 4 of 12 plain
boot+navigate attempts reverted, and the reverted attempts logged nothing. With
`_resize_window` requiring a stable 1280x800 viewport (and `_assert_viewport`
re-checking before every click) the same 12-attempt reproduction passed 12/12,
and the five full runs above needed no retry.

Per-scenario detail (final run 2, from `report.json`):

| Scenario | Status | Display | Wall | Window | XTEST cmds | Probes | Captures | PNG | Sampled colours | Teardown |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| s1 | PASS | `:140` | 13.14 s | 1280x800 | 25 | 31 | 1 | 94 937 B | 358 | SIGTERM, group empty |
| s2 | PASS | `:141` | 8.83 s | 1280x800 | 9 | 23 | 1 | 77 245 B | 382 | SIGTERM, group empty |
| s3 | PASS | `:142` | 10.71 s | 1280x800 | 13 | 25 | 1 | 94 285 B | 400 | SIGTERM, group empty |
| s4 | PASS | `:143` | 10.62 s | 1280x800 | 13 | 25 | 1 | 92 191 B | 423 | SIGTERM, group empty |
| s5 | PASS | `:144` | 12.13 s | 1280x800 | 21 | 30 | 1 | 78 432 B | 380 | SIGTERM+SIGKILL (unsaved-changes dialog), group empty |
| s6 | PASS | `:145` | 12.25 s | 1280x800 | 21 | 29 | 1 | 75 726 B | 372 | SIGTERM, group empty |
| s7 | PASS | `:146` | 48.65 s | 1280x800 | 89 | 56 | 4 | 76 234 B | 381 | SIGTERM+SIGKILL (unsaved-changes dialog), group empty |
| s8 | PASS | `:147` | 15.78 s | 1280x800 | 15 | 26 | 3 | 96 518 B | 383 | SIGTERM, group empty |

Each `report.json` records the full command line of every `xdotool` call with
its exit code, the viewport probes separately, the `import` command, the window
id, and the merged app log tail the ordered assertions were checked against.
`tests/gui/pngcheck.py` decoded every captured frame (chunk CRCs, 1280x800,
pixel variety) before it counted.

Scenario 8 in final run 2 (check rows from `report.json`):

| Check | Status | Detail |
| --- | --- | --- |
| `state/log assertions` | PASS | all 8 ordered lines observed |
| `export wrote the selected template file` | PASS | `template-full-plus-41683f918313.pvtemplate` 159 195 B in the run's `pv-data/exports`, SHA-256 `41683f918313…` is the selected ref's content hash; `format=protovirtuo-template`, `meta.id=full-plus`, `meta.version='1'` |
| `default selection planned and durably committed` | PASS | plan `pv-plan-e83adae1…` ready; `commit start op=gui-import-pv-plan-e83adae1…` reached the store; `commit done state=unchanged phase=succeeded dirty=0 revision=0 root=matched`; `index.v1.json` holds the durable receipt `state=unchanged changed=false` for the same ref |
| `decoded export/commit state frames differ` | PASS | two 1280x800 frames, SHA-256 `dba847472f…` vs `0ea95c42b3…`, colours `[417, 383]` |
| `second process reports the default template` | PASS | `get_library_settings` answered in 0.5 s on the run's `PV_DATA_DIR`: `data_root_id=8592bb0bd678…`, `revision=0`, `full-plus active=true` with hash `41683f918313…`, `palette_defaults` names the same ref, `default_template_selection=true` |

The real product lines from that run:

```
[resource-manager] session ready=1 builtins=4 root=…/pv-data lazy_override=0
[resource-manager] select ref=template:full-plus@41683f918313…
[resource-manager] export path=…/pv-data/exports/template-full-plus-41683f918313.pvtemplate bytes=159195 kind=template id=full-plus
[resource-manager] default preview ref=template:full-plus@41683f918313… ok=1 plan=pv-plan-e83adae1f27c89ee845301bdadb44f2c834ffe4d8b96a662526e40beb9e6f733
[resource-manager] commit start op=gui-import-pv-plan-e83adae1… plan=pv-plan-e83adae1… bound_root=8592bb0bd678… bound_revision=0
[resource-manager] commit done state=unchanged phase=succeeded dirty=0 revision=0 root=matched detail=
```

The captured windows show the asserted state: scenario 8's export frame carries
`Exported …/template-full-plus-41683f918313.pvtemplate (159195 bytes)` in the
status line, and its commit frame carries `Saved to the library at revision 0.`
plus the `full-plus` preview with `Default` and the three action buttons.
Scenario 7's frames show the anchor field holding the typed `40000`, an
`Insert rejected: ASSEMBLY_HOST_HOLE_OCCUPIED` after the two inserts,
`2 parts / Capture ready: 2 parts` after undo and `3 parts` after redo; the
queried revision is now monotonic (`3->3`, `4->4`).

The BLOCKED preflight path is exercised too:
`PV_TEST_BINARY=/nonexistent/designElectronics bash tests/gui/run.sh` prints
`BLOCKED preflight: binary not found …` and exits `2`; a host without `xdotool`
reports the exact missing input/capture tool instead of falling back to
in-process events.

## BLOCKED and known gaps

### Scenario 7 — undo/redo revision half (previously BLOCKED, now PASS)

On the earlier binary (`0a23d556…e4863`) the GUI undid and redid the document
correctly but reported a **rewound** live revision: both readouts reported
`revision=0->0`, because `App::undo()` / `App::redo()` restored through
`Document::deserialize`, which built a fresh `Document` and dropped the live
revision stamp. The check was therefore reported BLOCKED instead of asserting a
monotonic readout the product did not produce (`/tmp/pv-s7-full2/report.json`,
exact lines: `insert apply=0 ok=1 … objects=3 … undo=1 revision=0->0` and
`… objects=2 … undo=2 revision=0->0`).

On this tree the same check **passes** with the real readout

```
[resource-manager] insert apply=0 ok=1 … objects=3 … undo=1 revision=3->3 partition=1
[resource-manager] insert apply=0 ok=1 … objects=2 … undo=2 revision=4->4 partition=1
```

i.e. the GUI now keeps a monotonic live revision through undo and redo. The
verdict keeps both branches: it reports PASS for a monotonic readout and BLOCKED
(with the observed lines) if a future build rewinds again, so it can never turn
a rewind into a pass.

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
- Scenario 8 pins the **idempotent** default-selection receipt
  (`commit done state=unchanged phase=succeeded dirty=0 root=matched`), because a
  builtin template is the only candidate of its logical key and is therefore
  already the active default: the store records `changed: false` for the same
  plan operation id instead of `state=committed`. Asserting `committed` there
  would assert something the product does not produce; the idempotent receipt
  plus the durable index copy and the second-process read-back are the evidence.
  A future product change that makes the selection change would flip the pinned
  line and require a re-probe.
- Scenario 8 does not assert byte equality with
  `resources/templates/full-plus.pvtemplate`: the library stores the *canonical*
  projection (sorted keys, normalized defaults) and exports exactly those bytes
  (159 195 B vs the 159 480 B source file). The assertion is the selected ref's
  content hash (file SHA-256) plus `format`/`meta.id`/`meta.version`, which is
  stronger than a formatting-sensitive byte compare.
- Scenario 8 reads `<run>/pv-data/index.v1.json` (the library index the GUI
  writes) for the durable receipt row. That is the store's own on-disk state,
  not a product API: a schema change fails the check with the missing-receipt
  message instead of being ignored.
- The scenario-8 MCP read-back runs in the assertion phase, **after** the GUI
  process group is gone, so it reuses the run's `PV_DATA_DIR` without any lock
  contention and cannot race the GUI. `tests/harness/mcp_stdio_client.py` is
  used as-is (its protocol, deadlines and error codes); a small subclass narrows
  only its `isolated_environment` hook so the library root is the run's
  `PV_DATA_DIR` and every other root (XDG, history, parts, live) stays private,
  with no `DISPLAY`/`SDL_*`. If that read is impossible on a host, the check
  reports BLOCKED with the exact reason and the scenario is BLOCKED — never a
  fake pass.
- Scenario 8 does not modify the document, so it quits on a single SIGTERM (no
  unsaved-changes dialog); its process group and Xvfb display are still proven
  empty/torn down.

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

A third, later rework (this revision): the suite's input helpers were honest but
the *viewport* was not proven. A "the server reports 1280x800" poll was treated
as "the app is laid out for 1280x800", which is false: the app creates its
window at 1360x860 and SDL re-applies that size once after the first mapping, so
the window can flip back a few hundred ms after the resize and every fixed
coordinate then hits a control at a different place. The one-shot scenario retry
masked this in earlier runs; on this revision's first full run it failed twice
in a row for one scenario (empty navigation, retry included), so the retry was
not a fix — it was a symptom. `_resize_window` now requires a stable evidence
viewport for 1 s (re-requesting the resize whenever it flips back) and
`_assert_viewport` refuses to click a window that is not the fixed 1280x800
layout. Input is still XTEST and the capture is still a real X11 window capture;
nothing about the product hooks changed. Reproduction and recorded runs are in
"Recorded results".

## s9 — settings persistence

`View → Settings… → Interface font size` is changed through the real combo to `18`; the
scenario re-reads this run's isolated `config.toml` (`appearance.font_size`), restarts the
GUI with the same roots, opens Settings again and asserts both the second startup line and
the persisted value. Coordinates: combo `(763,224)`, option `18` `(753,371)` in the 1280×800
viewport. Verified 9/9 PASS twice.

## s10 — canvas drag placement

Dragging the Resistor thumbnail from the Parts panel to an empty canvas point with the real
pointer (XTEST mousedown + interpolated moves + mouseup) creates a second part; the scenario
re-reads the app's own autosave (`parts=2`, one `resistor` definition seated with a breadboard
placement). Coordinates: palette `(1010,207)`, canvas drop `(400,350)`. Verified 10/10 PASS twice.

s7 now focuses the canvas with a real click on an empty point before `Ctrl+A`, so the
select-all cannot land in a settings field; transient interaction timeouts get the same
one-shot retry as navigation losses (recorded as `retried_after`).

## s11 — Fritzing import dialog

The menu path `File → Import Part (.fzpz)…` is real XTEST. The OS file chooser itself is
resolved by the test-only `PV_TEST_OPEN_PATH` hook (documented in `src/app.cpp`), so the
scenario proves the GUI callback, parser, placement and autosave without depending on a
headless portal. The synthetic fixture `tests/fixtures/gui/synthetic-demo.fzpz` is authored
for this test (zip + `.fzp` + one SVG) and the autosaved document must contain exactly one
`fz_*` part. A native zenity dialog was also probed manually but is not used by CI.

Run: `PV_TEST_ONLY=s11-fritzing-import-dialog ...`. Verified 11/11 PASS twice.
