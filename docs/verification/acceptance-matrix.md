# ProtoVirtuo T17 final acceptance packet — A01–A19

This packet is T17's independent read of the evidence for the plan's A01–A19 items
([ACCEPTANCE.md](../../../../docs/ProtoVirtuo-work-plan-2026-12-03/ACCEPTANCE.md), outside this
repository). It records status, the command(s) behind each claim, the real result, the evidence
path and the precise remaining gap. **Gate completion is not claimed here**: G0–G6 stay as
recorded in the [execution status](../implementation/execution.md) ledger, and A-row `PASS`
below means "the acceptance sentence is met by the cited evidence on the stated platform", not
"the programme gate is closed".

| | |
| --- | --- |
| Worktree | `.agents/worktrees/pv-t17-final` |
| Branch / commit | `work/pv-t17-final`; product tree `66db154177442f177fc1f8b6c07a004505ae3dee`, this packet adds `dba8d32` plus wording corrections |
| Product binary under test | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics`, SHA-256 `493a249f5e989845e5fbc61c1ffee0b3a89de0850322edbb0190472c123d8697` (built from the merged `feat-protovirtuo` tree that contains `66db154`) |
| Host | WSL2, Ubuntu 24.04.5 LTS, kernel `6.18.58.1-microsoft-standard-WSL2`, x86-64 |
| Evidence roots | `.agents/evidence/protovirtuo/**` (this packet's own run: `t17-final-7K2mQ/`), plus the checked-in tree |
| Platform scope | WSL2 Linux native and Web/WASM (headless Chromium) only. No Windows, macOS, Android or iOS runner exists in this environment. |
| Status vocabulary | `PASS` = acceptance sentence met on the stated scope; `PARTIAL` = real evidence exists but a named sub-condition is unproven; `BLOCKED` = the operation cannot run for a concrete environmental reason; `NOT_RUN` = no acceptance testcase ran. |

## 0. What was executed for this packet (fresh, this session)

All of these ran in the worktree above with the merged binary. Exact environment and binary hash:
[environment.txt](../../../../evidence/protovirtuo/t17-final-7K2mQ/environment.txt). Full transcript of
the harness runs: [harness.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/harness.log).

| Command | Exit | Real result |
| --- | --- | --- |
| `PV_TEST_BINARY=…/pv-integration/designElectronics python3 -B -m unittest discover -s tests/harness -p 'test_*.py'` | 0 | `Ran 44 tests … OK` (27 oracle + 10 replay + 7 client; `PV_TEST_BINARY` enables the 4 oracle cross-checks plus the real-binary replay and client smokes, so nothing is skipped — without it 6 cases skip) |
| `PV_TEST_BINARY=… python3 -B -m unittest discover -s tests/harness -p 'test_netlist_oracle.py'` | 0 | `Ran 27 tests … OK`, including the 4 `RealBinaryCrosscheckTests` (saved project vs `get_design`/netlist, legacy v4 named-net migration, 0.8.7 case partition rejected as `LEGACY_CONNECTIVITY_UNREPRESENTABLE`, injected scoped named nets) |
| `PV_TEST_BINARY=… python3 -B -m unittest discover -s tests/harness -p 'test_mcp_replay.py'` | 0 | `Ran 10 tests … OK` (`lost_response`, `delay_timeout`, `kill_mid_request`, duplicate request/response id, wrong id, every shipped scenario, real-server replay) |
| `PV_TEST_BINARY=… python3 -B -m unittest discover -s tests/harness -p 'test_mcp_stdio_client.py'` | 0 | `Ran 7 tests … OK` (bounded calls, timeout, early exit, malformed line, failure report, real-binary `initialize`+`ping`) |
| `PYTHONPATH=tests/harness/gui python3 -B -m unittest discover -s tests/harness/gui -p 'test_*.py'` | 0 | `Ran 11 tests … OK` (readiness, zero-exit-before-ready, timeout + process-group reclaim, SIGINT at spawn/at cleanup, descendant/leader-exit cleanup, fail-closed membership, launch-failure logs) |
| `python3 -B tests/harness/gate_resources_probe.py <binary> <scratch>` | 0 | `{"status": "ok", "checks": 12, "failures": []}` incl. builtin `half-plus` export → `library_validate` of the exported bytes |
| `python3 tools/gui_smoke_headless.py --binary <binary> --out <dir>` | 0 | 4/4 `render_smoke_passed`; each case logs `gui_render: video=x11 renderer=software`, window 1280×800 on a 1600×1000×24 Xvfb screen at 96 DPI; PNGs 66 130–106 037 bytes |
| `python3 tools/i18n_check.py --strict` | 0 | `1768 English keys, 618 referenced in code, 2 pack(s) (3536 strings): 0 error(s), 0 warning(s)` |
| `XDG_*… designElectronics --selftest` (isolated roots) | 0 | 659 lines, ends `All tests passed.` |
| `designElectronics --spice-xcheck <out>.md` | 0 | Writes `Backend: error (libngspice not found …)`; all 13 circuits `skipped`. Exit 0 is **not** a cross-engine pass. |
| `PV_TEST_BINARY=<binary> bash tests/gui/run.sh` | 0 | **11/11 PASS, 0 FAIL, 0 BLOCKED (GUI undo fix, settings persistence, canvas drag placement, Fritzing import dialog)** — real XTEST input via `xdotool` and real X11 capture via `import`; each scenario asserts ordered log/state lines plus a decoded PNG ([run 1](../../../../evidence/protovirtuo/g4-fritzing-SgtW/gui-run1.log), [run 2](../../../../evidence/protovirtuo/g4-fritzing-SgtW/gui-run2.log), [report](../../../../evidence/protovirtuo/g4-fritzing-SgtW/report.json)) |

Evidence produced by earlier merged-tree runs was re-read from disk, not re-executed (the task
directs reuse of the produced evidence): merged CTest 14/14, electrical, catalog/assembly, T13 Xvfb
imports, T14C live session, T16 Web suite. Every relative link in this document was resolved on disk before
committing (108/108 reachable).

---

## 1. A01–A19 acceptance rows

| ID | Status | Command(s) (driver, as recorded) | Real result | Evidence | Precise remaining gap |
| --- | --- | --- | --- | --- | --- |
| **A01** | PARTIAL | Reviewed Actions-only Dependabot config and the dependency inventory; no updater process executed (review/`git show` only, argv not recorded) | `.github/dependabot.yml` matches the plan and [docs/DEPENDENCIES.md](../DEPENDENCIES.md) inventories all 8 distinct workflow action refs; no config rollout and no real updater run | [.github/dependabot.yml](../../.github/dependabot.yml), [docs/DEPENDENCIES.md](../DEPENDENCIES.md), [execution T02](../implementation/execution.md) | Updater parsing/branch/PR behaviour and CI reaction are unobserved. T19 owns the actual updater evidence; nothing may be turned on without separate authorization. |
| **A02** | NOT_RUN | — | No product/package/OS-entry/MCP naming migration integrated. Only the display-only rename slice (`43866a6`, `89138ec`) is in the tree | [docs/BRAND_RENAME.md](../BRAND_RENAME.md), [execution T15](../implementation/execution.md) | CMake/source/bundle-id, `serverInfo`/bridge identity, app-id migration, Pages/release URL migration all deferred to the authorized release step. |
| **A03** | PASS (WSL2) | Merged `ctest --output-on-failure -j1` in `.agents/build/pv-integration`; T08 ordered pin/coordinate/bus comparison and canonical-byte private-store reimport (T08 driver script; argv not stored in the logs) | Merged CTest 14/14 (incl. `pv_builtin_templates`, `pv_template`, `pv_placement`). `pv_builtin_templates` asserts 4 templates with exact pin counts 170/396/834/2800, `contentHash == sha256(canonicalBytes)` and the `HUST EIC Lesson` mapping. T08 compared 4 200 ordered pins/coordinates/buses (all PASS) and reimported all four templates byte-canonically. The merged differential re-checked the four legacy boards' world geometry, stable IDs and buses against the exact 0.8.7 reader (12 PASS, 1 expected BLOCKED) | [ctest.log](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log), [checkpoint.log](../../../../evidence/protovirtuo/t08-assets-Qo1wS6/checkpoint.log), [roundtrip.log](../../../../evidence/protovirtuo/t08-assets-Qo1wS6/roundtrip.log), [differential.log](../../../../evidence/protovirtuo/t10-merged-1796443890/differential.log) | Outline/外形 is proven only at canonical-byte level, not by comparing rendered geometry. The "classic HUST default" *selection* is not exercised through the GUI. No macOS/Windows run. |
| **A04** | PASS (WSL2) | `tests/resources` runner (GCC and Clang 18 + ASan/UBSan, standard and portable-float modes); merged CTest | `PASS: strict JSON, identity vectors, raw validation, compatibility, closure, registry and prepared batch` in the GCC log and in both sanitizer modes; merged `pv_resource_unit`, `pv_resource_classic_adapter`, `pv_template` pass | [resources.log](../../../../evidence/protovirtuo/t04-recheck-HlY5Bn/resources.log), [standard/run.log](../../../../evidence/protovirtuo/t04-clang-sanitize-0mcpjG/standard/run.log), [portable/run.log](../../../../evidence/protovirtuo/t04-clang-sanitize-0mcpjG/portable/run.log) | No MSVC/Windows or macOS run. Raw bad geometry/bus rejection is library-level plus the T13 GUI `CLOSURE_REQUIRED … pointer=/resources` localization; no dedicated GUI error-jump test. |
| **A05** | PARTIAL | `bash tests/electrical/run.sh` (merged CTest `pv_electrical`); `designElectronics --spice-xcheck <out>.md` | Electrical domain regression: `669 checks, 0 failure(s)` (authored simParams, fixed variants, per-island current/voltage, logic truth table, RC/MCU). Fresh `--spice-xcheck` on the merged binary writes `Backend: error (libngspice not found …)` and **skips all 13 circuits** | [electrical.log](../../../../evidence/protovirtuo/t09-fix2-1796489426/electrical.log), [regression in merged CTest](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log), [spice-xcheck-merged.md](../../../../evidence/protovirtuo/t17-final-7K2mQ/spice-xcheck-merged.md), [earlier 12 OK/1 WARN run on a libngspice host](../../../../evidence/protovirtuo/t03-https-qrp11N/spice-xcheck.md) | The electrical descriptor write helpers are not called by product code, and `applyElectricalDescriptor` ignores parameters/pin_roles ([execution T09](../implementation/execution.md)). Cross-engine SPICE agreement is **BLOCKED** here: this host has `/usr/bin/ngspice` but no `libngspice` shared library. |
| **A06** | PARTIAL | `python3 -B tests/harness/gate_resources_probe.py <binary> <scratch>` (fresh); T08 no-unpack and private-store reimport runs | Probe 12/12: four builtin templates listed, `half-plus` exported with exact bytes and those bytes revalidate; T08 shows zero unpack of builtin files at first startup on three roots and 4/4 canonical reimport | [gate-report.json](../../../../evidence/protovirtuo/t17-final-7K2mQ/gate-probe/gate-report.json), [no-unpack.log](../../../../evidence/protovirtuo/t08-buildprep-final-L3ysXE/no-unpack.log), [roundtrip.log](../../../../evidence/protovirtuo/t08-assets-Qo1wS6/roundtrip.log) | Export → install → *use* is not one end-to-end flow (export is validated inline; reimport compares bytes). No populated-root upgrade scenario. No GUI export command. No other platform. |
| **A07** | PARTIAL | `pv_storage` (native storage test); five real editable/scratch startup cases (startup-probe driver; argv not recorded in startup.log) | `pv_storage` passes durable replay, no-op generations, migration conflicts, eight injected filesystem failures plus a real error, source recheck, cross-process lock race and interruption/reopen. Five startup cases (`default`, `override`, `pending`, `invalid`, `screenshot`) all PASS. Merged `pv_storage` passes in CTest 14/14 | [ctest.log](../../../../evidence/protovirtuo/t05-native-YLyvkF/ctest.log), [startup.log](../../../../evidence/protovirtuo/t05-startup-probe-V8vsFF/startup.log), [merged CTest](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log) | No migration UI, no power-loss safety, no safe concurrent external replacement of the root, no Windows/WASM durability. |
| **A08** | PARTIAL | `bash tests/catalog_bundle/run.sh` (merged CTest `pv_catalog_bundle`); T13 Xvfb catalog import; fresh gate probe | Catalog runner: `PASS pv_catalog_bundle_test` (manifest closure, `ImportPlan` conflicts, index commit, deterministic export, uninstall retention, restart and interruption) and the merged CTest 14/14 stays green (the catalog runner itself reports `1/1` ctest plus standalone PASS). T13 pointer run: `preview … ok=1 choices=3` → `commit done state=committed revision=1 root=matched`. Probe: unresolved catalog member rejects the whole build | [run.log](../../../../evidence/protovirtuo/t11-fix4-1796492221/run.log), [catalog.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.log), [catalog.png](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.png), [gate-report.json](../../../../evidence/protovirtuo/t17-final-7K2mQ/gate-probe/gate-report.json) | Durable uninstall is refused, not performed: `removal review code=UNINSTALL_REQUIRES_STORE_REMOVAL performed=0`, because no store-side removal commit exists. "Uninstall does not break other packages/documents" is therefore proven only as a zero-write refusal. |
| **A09** | PARTIAL | `bash tests/assembly/run.sh` (merged CTest `pv_assembly`, both capture and insert binaries); T13 Xvfb assembly-bundle import | Capture: `199 checks, 0 failure(s)` — implicit bus closure with required support board, wire chain with real junction, pure-wire boundary ports, structured `ASSEMBLY_INSERT_PARTITION_MISMATCH`, read-only capture. T13: assembly bundle `preview ok=1 choices=2` → `commit done state=committed revision=2`. Merged `pv_assembly` passes | [run.log](../../../../evidence/protovirtuo/t12b-TuhaC1/run.log), [assembly_import.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/assembly_import.log), [assembly_import.png](../../../../evidence/protovirtuo/t13-import-fix-7L1E/assembly_import.png), [merged CTest](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log) | The plan's sample assembly is provisional and is not itself the acceptance vehicle; real-graph closure/buses/junctions/ports are proven on synthetic captures only. No two-instance/three-view acceptance case and no macOS/Windows run. |
| **A10** | PARTIAL | `bash tests/assembly/run.sh` (insert binary); T13 Xvfb insert scenario | Insert: `260 checks, 0 failure(s)` — one checkpoint/one undo/save-reopen, two insertions do not short, per-view rotation and flip, occupied host hole refused, exact lattice landing, explicit port binding connects, pure-wire boundary port, groups remap/ungroup, partial copy keeps scopes, GUI/MCP insertion command. T13 GUI: `insert apply=1 ok=1 applied=1 undo=1 revision=0->1` (pointer suite in `.agents/build/t13-evidence/`, outside the permitted evidence roots) | [run.log](../../../../evidence/protovirtuo/t12b-TuhaC1/run.log), [merged CTest](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log) | Two inserts + GUI undo/redo are now covered by the committed XTEST `s7-two-inserts-undo` scenario once the GUI undo fix (CAS restore, monotonic revision) is in the binary; two-instance local-net isolation is still domain-level only. T13's pointer suite is at pre-final `98db574` in `.agents/build/t13-evidence/` (outside the permitted evidence roots) and was never adopted into `tests/gui/**`. |
| **A11** | PARTIAL | T13 Xvfb pointer scenarios (`run.sh` in `.agents/build/t13-evidence/`: settings sheet → resource-manager entry → real pointer events) and the final import re-run (T13 driver; argv not recorded in `t13-import-fix-7L1E/`) | Final re-run on a fresh isolated store: catalog and assembly bundles preview→commit through the GUI, removal review shows the typed blocker; four static scenes pass on the merged tree (`breadboard-default`, `schematic-example`, `pcb-example`, `settings-zh`) | [catalog.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.log), [catalog.png](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.png), [assembly_import.png](../../../../evidence/protovirtuo/t13-import-fix-7L1E/assembly_import.png), [gui.log](../../../../evidence/protovirtuo/t13-merged-1796508435/gui.log) | Pointer scenarios/coordinates and log assertions are **not** adopted into `tests/gui/**`; no `--sheet resources` / `--sheet assemblies` presets; palette insertion wiring is a handoff; the 15-scenario pointer set lives only at pre-final `98db574`. |
| **A12** | PARTIAL | Merged CTest (`pv_mcp_contract`, `pv_mcp_standalone_regression`); fresh gate probe over stdio MCP; `python3 -B tests/operation_recovery/live_session.py <binary> --out <dir>` | Contract/standalone oracles green on the merged tree; probe 12/12 over real stdio (`tools/list` + resource/bundle calls); T14C live session: hello target binding, `get_design` is the live design, `add_part` commits, receipts query/replay, undo target refuses after a later change, save writes the artifact, restart keeps instance/document and starts a new epoch | [merged CTest](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log), [gate-report.json](../../../../evidence/protovirtuo/t17-final-7K2mQ/gate-probe/gate-report.json), [live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log) | "Same semantics on stdio and live" is proven for document operations only; the 19 resource/catalog/assembly tools are contract- or in-process-proven, not over a live GUI-attached bridge. App-side undo-stack integration is a handoff. No cross-platform live/Web bridge. |
| **A13** | PARTIAL | `tests/mcp_regression_cases` runner; replay suite; T14C live session | Rejections leave document and cursor unchanged (T03 regression). Replay of a committed request returns the recorded receipt and applies no second write; same key with different payload → `OPERATION_ID_REUSED`; stale bound target → `STALE_DOCUMENT`, failed attempt recorded as failed not committed. `mcp_replay.py` classifies `TIMEOUT`, `EARLY_EXIT`, duplicate/mismatched ids without hanging | [tests/mcp_regression_cases/README.md](../../tests/mcp_regression_cases/README.md), [live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log), [harness.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/harness.log) | Transport-level **lost response** is only exercised against the fake stdio server, not against the real product; T14C replays after a normally received response. No cross-platform retry evidence. |
| **A14** | PARTIAL | `live_session.py` on the merged binary (Xvfb + live MCP, restart) | `69 PASS / 0 FAIL / 2 BLOCKED` document/live assertions: discovery record names the PID, hello returns an explicit target, epoch changes on restart while document UID and instance id persist, live revision restarts at 0 in the new epoch, stale target fails closed, `save_design` produces a 92 568-byte artifact and an independent second server reopens all 7 parts | [live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log) | `DocumentSaveAdapter::publish` has **no production call site** (library-only; the GUI still sets `savedRevision` directly), so the save-path guarantee is unproven. Revision monotonicity under undo/redo is in-process only. No other platform. |
| **A15** | PARTIAL | Exact-0.8.7 differential runner (T06/T10); legacy GND oracle | Differential: 12 PASS + 1 expected BLOCKED. Covers safe semantic v3 reload, four legacy boards' stable IDs/world geometry/buses, new-marker rejection, document-only PCB substrate, gnd partition and v3 refusal gates. Oracle: 0.9.0 v4 joins `R1.pin0` with `GND1.gnd`; 0.8.7 v3 with labels dropped does not. Archived full v1 LED is refused by design at `/parts/2` (`AMBIGUOUS_LEGACY_OVERRIDE`) | [differential.log](../../../../evidence/protovirtuo/t10-merged-1796443890/differential.log), [oracle.log](../../../../evidence/protovirtuo/t01-legacy-gnd-7RaEyQ/oracle.log) | The archived v1 LED still refuses the ambiguous resistor artwork, and no product startup migration UI ran. v3 compatibility export is certified only for the conservative checked-in subset. No other platform. |
| **A16** | PASS (Web/WASM, headless Chromium) | `node tests/web_library/unit/loader_store_unit.mjs`; `node tests/web_library/run.mjs --build <dir> --evidence <dir>` (or `tests/web_library/run.sh`) | Unit 12/12 (fresh mount, seeded materialisation, `PERSISTENCE_DENIED`, corrupt snapshot refused, commit receipt, quota refusal writes nothing, reload restore, lost completion → `unknown`, single-writer CAS, digest fail-closed, durable root id across reload, receipt truthfulness). Browser 43/43: boot mounts the store, `.dezpart` installs through the real import path, flush receipt only claims saved after the IndexedDB commit, same-context reload restores generation/digest/root id, quota refuses with typed error and no write, IndexedDB blocked degrades honestly, Ctrl+S downloads a real `.dez` that reopens in a fresh page | [webrun.log 43/43](../../../../evidence/protovirtuo/t16-rootfix-aniY/webrun.log), [unit.log 12/12](../../../../evidence/protovirtuo/t16-rootfix-aniY/unit.log), [result.json (43 checks, 0 failed)](../../../../evidence/protovirtuo/t16-web/result.json), [screenshots](../../../../evidence/protovirtuo/t16-web/screenshots/01-boot.png) | Artifacts were built locally with Emscripten 7.0.3; the Pages workflow pins `setup-emsdk@v14` 5.0.7 and was **not** executed, so no PR/CI-built artifact has been tested. Chromium only (no Firefox/Safari), and headless Chrome cannot truly simulate private mode. |
| **A17** | PARTIAL | `ctest --output-on-failure -j1` (merged build); `--selftest`; `python3 tools/i18n_check.py --strict`; the four harness suites; T03-era native command set | Merged CTest 14/14 in 195.61 s. Fresh `--selftest` exits 0 with 659 lines ending `All tests passed.` Fresh strict i18n: 1 768 keys, 618 referenced, 0 errors/0 warnings. Fresh harness 27/10/7/11 all OK + gate probe 12/12. T03-era curl-enabled run: nine native commands exit 0, CTest 3/3 | [ctest.log](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log), [selftest.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/selftest.log), [i18n-strict.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/i18n-strict.log), [harness.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/harness.log), [exit-summary.log](../../../../evidence/protovirtuo/t03-https-qrp11N/exit-summary.log) | No CI run exists for this tree: the Linux Xvfb GUI + MCP-stdio gates are committed (`.github/workflows/build.yml`) and locally validated only. Cross-platform CI and `--spice-xcheck` (no libngspice here) remain open. |
| **A18** | PARTIAL | One authorized pilot sample: route `dsh-opencode-go/deepseek-v4.1-flash` (effort `high`) ran the preregistered product task **P01** once through MCP, 17/17 assertions PASS, 7 MCP calls, 0.799 s, no tool errors, `cost: unknown (no token metering)` ([transcript](../../../../benchmarks/protovirtuo/pilot-20261208/transcript.jsonl), [result](../../../../benchmarks/protovirtuo/pilot-20261208/result.json)) | `benchmarks/protovirtuo/PREREGISTRATION.md` | Deliberately **not** a full evaluation: one task, one run, dev split, not blind, held-out tasks and M1–M6 untouched; binary SHA differs from the preregistration pin and is flagged in the packet. Owner authorized ≤5% weekly quota; this pilot is far below it. |
| **A19** | PARTIAL | See §3 (layer-by-layer). Fresh: 4/4 headless render, lifecycle 11/11, T13 pointer imports, T14C live attach, T16 Web run | Headless render PASS on WSL2; real pointer interaction PASS with the committed XTEST suite (11/11, real `xdotool` input + `import` capture); domain assertions PASS for the merged suites; real GUI + live MCP PASS with 2 BLOCKED clean-quit cases; Web loader/browser PASS but not CI-built | [gui.log 4/4](../../../../evidence/protovirtuo/t17-final-7K2mQ/gui.log), [gui report.json](../../../../evidence/protovirtuo/t17-final-7K2mQ/gui/run-tvkfmi3p/report.json), [A19 layer detail](#3-a19-evidence-layers) | Layer-by-layer gaps in §3: no `tests/gui/**` suite, no GUI ready/quit adapter, no Web-in-CI, no other platform. |

---

## 2. Platform matrix

Columns are the six acceptance behaviours T17 must report separately. `PASS` = exercised in this
packet's or a recorded merged-tree run; `PARTIAL` = exercised with a named limitation; `BLOCKED` =
cannot be exercised in this environment (concrete reason given); `NOT_RUN` = no testcase exists.

| Platform | Build | Selftest | Domain suites | Headless render | Interaction | Live MCP / bridge |
| --- | --- | --- | --- | --- | --- | --- |
| **WSL2 Linux native** (Ubuntu 24.04.5, kernel `6.18.58.1-microsoft-standard-WSL2`, x86-64) | PASS — merged CMake build exit 0 ([build.log](../../../../evidence/protovirtuo/t16-merged-native-1796518752/build.log)) | PASS — 659-line `--selftest`, `All tests passed.` ([selftest.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/selftest.log)) | PASS — CTest 14/14 ([ctest.log](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log)); electrical 669 checks; harness 27/10/7/11 | PASS — 4/4 `render_smoke_passed`, real `x11` + `software`, 1280×800 on 1600×1000×24 Xvfb, PNG structure valid ([gui.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/gui.log)) | PASS — committed `tests/gui` suite: 11/11 scenarios through real XTEST input (`xdotool`) and real captures (`import`), covering resources four-kind preview, typed invalid import, conflict→copy-as-new→commit, catalog commit + removal refusal, capture→preview→apply, occupied-hole rejection, export/default-template, two-insert undo/redo, settings persistence, canvas drag placement and the Fritzing import dialog ([runs](../../../../evidence/protovirtuo/g4-fritzing-SgtW/gui-run1.log)) | PARTIAL — real ordinary GUI + live MCP attach PASS (69 PASS/0 FAIL/2 BLOCKED), clean GUI quit blocked by the unsaved-changes dialog ([live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log)) |
| **Linux CI** (GitHub Actions ubuntu, `.github/workflows/build.yml`) | BLOCKED — the workflow exists; its YAML parses and the GUI launch-lifecycle suite (11 tests) passes locally, but **no CI run for this tree has been executed or recorded** in this environment | BLOCKED — same; the `--selftest` step is defined, never observed on a runner | BLOCKED — CTest/harness steps are defined (`pv_*`, MCP stdio harness, i18n), never executed on a runner | BLOCKED — the Linux Xvfb gate (`gui_smoke_headless.py --preflight` + report assertions) is defined, never executed | BLOCKED — no runner | BLOCKED — no runner; only `--mcp --attach`-style tests exist locally |
| **Windows** (real host via WSL interop, published v1.0.0 asset) | PASS — the published `ProtoVirtuo.exe` runs on the Windows host ([binary hash](../../../../evidence/protovirtuo/windows-mcp100-z4U2/binary.sha256)) | PASS — `--selftest` exit 0 ([0.9-era log](../../../../evidence/protovirtuo/windows-host-Wmna/selftest.log)); v1.0 MCP reports `ProtoVirtuo 1.0.0` ([log](../../../../evidence/protovirtuo/windows-mcp100-z4U2/mcp.log)) | PASS (scoped) — MCP flow on Windows: new design + add resistor, `save_design` with an extension-less path writes `proj.pvt`, a legacy `.dez` opens (2 parts/2 nets), an explicit `.dez` save writes `legacy-save.dez` ([artifacts](../../../../evidence/protovirtuo/windows-mcp100-z4U2/proj.pvt)); CTest suites are not rebuilt for Windows | BLOCKED — no headless display path attempted on the host; A19 Windows rendering unverified | NOT_RUN — no Windows UI automation harness | NOT_RUN — live-attach on Windows not attempted |
| **macOS** | BLOCKED — **no macOS runner here**; `macos-15` CI step defined but never run | BLOCKED — same | BLOCKED — same | BLOCKED — no display path | BLOCKED — same | BLOCKED — same |
| **Web / WASM** (headless Chromium 158.0.8127.88, local Emscripten 7.0.3 artifacts) | PASS — `designElectronics.{js,wasm,data}` built (176 345 / 8 677 384 / 8 830 476 bytes, SHA-256 recorded) ([result.json with sizes and SHA-256](../../../../evidence/protovirtuo/t16-web/result.json); the earlier baseline artifact list is in [artifacts.txt](../../../../evidence/protovirtuo/web-build-yuSB/artifacts.txt)) | NOT_RUN — `--selftest` is not exposed as a Web acceptance case; the browser run asserts store/boot/import state instead | PASS — `tests/web_library` unit 12/12 and browser 43/43 | PASS — real headless page screenshots at 1× DPI (`01-boot.png` … `06-downloaded-reopened.png`, `07-ego-headless-boot.png`) ([screenshots](../../../../evidence/protovirtuo/t16-web/screenshots/01-boot.png)) | PARTIAL — import, quota-refused, persistence-denied, reload and Ctrl+S download are driven through the page; canvas/pointer editing of the document itself is not covered | BLOCKED — no Web live-bridge path exists or was verified; ego_browser is recorded as a supplementary capability only ([T16 README](../../tests/web_library/README.md)) |
| **Android / iOS** | BLOCKED — no device, emulator or mobile toolchain in this environment, and the plan itself defers mobile to real-device validation | BLOCKED — same | BLOCKED — same | BLOCKED — same | BLOCKED — same | BLOCKED — same |

Notes: (a) the plan requires that a Linux-only pass must not stand in for the other platforms
([ACCEPTANCE.md §4](../../../../docs/ProtoVirtuo-work-plan-2026-12-03/ACCEPTANCE.md)); this matrix
keeps them separate. (b) "No macOS/Windows runner here" is the concrete blocker for those rows, not
provider availability. (c) Web build/screenshot evidence is from the local Emscripten build; the
Pages workflow has not produced artifacts for this tree.

---

## 3. A19 evidence layers

A19 is the default headless-GUI gate. It passes only when the rendering, interaction, domain,
live-bridge and Web layers are each independently evidenced. They are kept separate here.

### 3.1 Headless render — PASS (WSL2), PARTIAL coverage

- **Proven (fresh, merged binary):** 4/4 cases `render_smoke_passed` — `breadboard-default`,
  `schematic-example`, `pcb-example`, `settings-zh`; each logs `gui_render: video=x11
  renderer=software`, exits 0, and writes a new valid PNG (66 130–106 037 bytes) at 1280×800 in a
  1600×1000×24 Xvfb screen at 96 DPI, with each case's exact argv recorded in the report.
  Evidence: [gui.log](../../../../evidence/protovirtuo/t17-final-7K2mQ/gui.log),
  [report.json](../../../../evidence/protovirtuo/t17-final-7K2mQ/gui/run-tvkfmi3p/report.json).
  The same four cases pass on the earlier merged tree
  ([gui.log](../../../../evidence/protovirtuo/t13-merged-1796508435/gui.log)).
- **Missing:** no golden-image comparison (the runner's scope is `rendering_smoke_only`, and it
  records `data_root_assertion: pending_T00`); no rendered-outline comparison against the frozen
  templates; no macOS/Windows/CI screenshots; `settings-zh` is a static sheet render, not an
  interaction.

### 3.2 Real pointer interaction — PARTIAL

- **Proven:** T13 drove the real binary through Xvfb from `--sheet settings` into the resource page
  with real pointer events and asserted user-visible state plus domain results: preview, conflict
  UI (`RESOURCE_CONFLICT /choices/0`), resolve→durable `commit done`, default-template plan, async
  progress, assembly capture/save, insert preview/apply (`undo=1 revision=0->1`), saved capture
  import, catalog import + removal review, components list, Chinese page, preview-only session.
  Final catalog/assembly bundle imports were re-run on a fresh isolated store: preview `choices=3`
  → `committed revision=1`; assembly → `committed revision=2`; removal
  `UNINSTALL_REQUIRES_STORE_REMOVAL performed=0`.
  Evidence: [catalog.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.log),
  [assembly_import.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/assembly_import.log),
  [catalog.png](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.png). The full
  15-scenario pointer suite, its coordinates and log assertions live in
  `.agents/build/t13-evidence/` (`SUMMARY.md`, `run.sh`, `logs/`, `out/`) — outside the permitted
  evidence roots, and at pre-final commit `98db574`.
- **Missing:** two-insert + undo pointer coverage and clean GUI quit (the new suite kills the unsaved-dialog session); adoption into the CI runner is committed but the CI run itself is still BLOCKED (no runner in this environment).
  interaction suite could be run); committed, versioned click/keyboard sequences; `--sheet resources` and
  `--sheet assemblies` presets; a real-pointer two-insert + undo/redo case; interaction under
  cancel/timeout; pointer coverage on any other platform.

### 3.3 Domain assertions — PASS for the merged suites, PARTIAL for A09/A10

- **Proven:** merged CTest 14/14 ([ctest.log](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log));
  electrical `669 checks, 0 failure(s)`
  ([electrical.log](../../../../evidence/protovirtuo/t09-fix2-1796489426/electrical.log)); assembly
  capture 199 + insert 260 checks, 0 failures
  ([run.log](../../../../evidence/protovirtuo/t12b-TuhaC1/run.log)); connectivity oracle 8 913
  checks/0 failures/3 not-run fixtures
  ([connectivity.log](../../../../evidence/protovirtuo/t10-verify-jWGchd/connectivity.log)); the
  independent netlist oracle's 4 real-binary cross-checks pass in this session.
- **Missing:** an acceptance case for two distinct assembly instances with local-net isolation in
  three views; `--spice-xcheck` (blocked: no `libngspice` here); the electrical descriptor write
  path is still unused by product code.

### 3.4 Real GUI + live MCP attach — PASS with 2 BLOCKED teardown cases

- **Proven:** an ordinary (non-screenshot) Xvfb GUI session published a live record naming its own
  PID; hello returned an explicit target; discovery and handshake agree; `get_design` returned the
  live design; `add_part` committed once; the receipt is queryable and a replay applied no second
  write; a different payload under the same key was refused (`OPERATION_ID_REUSED`); a stale bound
  target failed closed (`STALE_DOCUMENT`); `save_design` wrote a 92 568-byte artifact that a second
  server reopened with the same 7 parts; restart kept the instance id and document UID, started a
  new epoch and reset revision to 0; screenshots prove a rendered 1280×800 frame, not a blank
  window. Totals: **69 PASS, 0 FAIL, 2 BLOCKED**
  ([live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log)).
- **Missing per layer:** the 2 BLOCKED cases are clean GUI quit — the unsaved-changes dialog cannot
  be dismissed without a GUI ready/quit adapter, which the [contract](../contracts/v1.md) §GUI
  explicitly defers to T17 and does not yet exist; the process group was reclaimed instead. Also
  missing: resource/catalog/assembly tools over a live attached bridge; a cross-platform/Web live
  bridge; one merged-tree run transiently failed hello with `not authorised` and passed on rerun
  (token/record race to watch).

### 3.5 Web loader / browser — PASS (headless Chromium), BLOCKED in CI

- **Proven:** the loader mounts the durable store before `callMain`, the read-only embed viewer
  mounts no store and renders frames, a `.dezpart` installs through the real import path, the flush
  receipt only claims `saved` after the IndexedDB commit, the same-context reload restores
  generation/digest/root id, quota refusal is a typed failure with no write, a lost completion stays
  `unknown`, IndexedDB denial degrades to `PERSISTENCE_DENIED` while the app still starts, and
  Ctrl+S downloads a `.dez` that reopens with the same parts. 43/43 browser checks and 12/12 unit
  checks ([webrun.log](../../../../evidence/protovirtuo/t16-rootfix-aniY/webrun.log),
  [unit.log](../../../../evidence/protovirtuo/t16-rootfix-aniY/unit.log),
  [result.json](../../../../evidence/protovirtuo/t16-web/result.json)).
- **Missing per layer:** no CI/PR-built artifacts (local Emscripten 7.0.3 vs Pages `setup-emsdk`
  5.0.7, which never ran); no Firefox/Safari; private mode cannot be truly simulated in headless
  Chrome; no Web live bridge; the ego_browser pass is supplementary only (one boot screenshot,
  [07-ego-headless-boot.png](../../../../evidence/protovirtuo/t16-web/screenshots/07-ego-headless-boot.png)),
  because it cannot give the repo a checked-in, dependency-free runner.

---

## 4. Known product defects to owners (recorded review findings only)

1. **Durable library uninstall needs a store removal API.** The product refuses with a typed
   `UNINSTALL_REQUIRES_STORE_REMOVAL` and makes zero writes
   ([catalog.log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.log), lines `removal plan …` / `removal review …`); no
   store-side `commitRemoval` exists (no symbol in `src/**`). Recorded in
   [execution T11](../implementation/execution.md) and
   [MCP_RESOURCES.md](../../docs/MCP_RESOURCES.md). Owner: T05 storage / T11 consumer.
   Call sites: [src/ui/resource_manager.h:1109](../../src/ui/resource_manager.h#L1109),
   [src/mcp/mcp_resource_tools.h:1405](../../src/mcp/mcp_resource_tools.h#L1405).
2. **App undo-stack integration for assembly insert is a handoff.** Undo is evidenced only at
   `Document::restoreSnapshot`; the App-side checkpoint/MCP registration is not wired, and
   `DocumentSaveAdapter::publish` has no production call site (the GUI still sets `savedRevision`
   directly → A14 gap). Recorded in [execution T12/T14C](../implementation/execution.md);
   see [src/agent.cpp:397](../../src/agent.cpp#L397), [src/app.cpp:268](../../src/app.cpp#L268).
3. **T10 visual-T / junction materialization and tolerance notes.** UI T-split/junction
   materialization remains with the canvas owner; diagnostics are not PCB-layer-scoped; sim/export
   adoption is a handoff. Legacy visual-only T junctions must not become conductive silently, while
   new T branches must be split into two wires at a shared junction; tolerance is 0.01 mil for
   serialization only, with the 100 mil lattice and 15 mil contact rule kept separate and the
   `dx=dy=14` counterexample preserved. Recorded in
   [execution T10](../implementation/execution.md),
   [src/connectivity_graph.h:144](../../src/connectivity_graph.h#L144),
   [src/connectivity_graph.h:769](../../src/connectivity_graph.h#L769); plan-side notes:
   `specs/GEOMETRY.md:19/46/66`.
4. **Electrical descriptor write path is unused / SPICE cross-check blocked.** Reviewed T09 limit:
   the write helpers are never called by product code and `applyElectricalDescriptor` ignores
   parameters/pin_roles ([src/resources/electrical_model.h:1140](../../src/resources/electrical_model.h#L1140),
   [src/partmodels.cpp:626](../../src/partmodels.cpp#L626)); on this host `--spice-xcheck` reports
   `Backend: error (libngspice not found)` and skips all 13 circuits
   ([spice-xcheck-merged.md](../../../../evidence/protovirtuo/t17-final-7K2mQ/spice-xcheck-merged.md)).
   Owner: T09 electrical / build env.
5. **T13 service-pointer reset in `bind()`.** The recorded T13 handoff: `bind()` should also reset
   the trusted/plan service pointers, otherwise a stale producing service can be reused after a
   rebind ([execution T13](../implementation/execution.md),
   [src/ui/resource_manager.h:244](../../src/ui/resource_manager.h#L244),
   [src/ui/resource_manager.h:843](../../src/ui/resource_manager.h#L843)).
6. **T12 review limits still open** (recorded, not fixed): a rejected apply result still carries
   speculative inserted IDs; a wire-end port binding snaps the port wire's endpoint instead of
   translating it, without a warning; pin binding to an already-wired host pin is refused; grid
   refinement is skipped when a pin binding fixes the view
   ([execution T12](../implementation/execution.md)).

---

## 5. What this packet could not verify

- **No `tests/gui/**` suite exists** in this worktree, so no GUI interaction suite was run. This is
  the single largest A19 interaction gap and is recorded as a handoff in
  [execution T13/T15](../implementation/execution.md).
- **No CTest re-run in this session.** The merged-tree CTest 14/14 is the recorded run against
  `.agents/build/pv-integration` (195.61 s, 2026-12-06 09:03); this packet re-read it instead of
  re-executing, per the task instruction. Fresh `--selftest`, i18n, harness, GUI smoke and the
  resource probe were executed here.
- **No Windows, macOS, Android or iOS execution.** No runner, toolchain, display or device exists
  here; those platform-matrix rows are `BLOCKED`, not "failed".
- **No CI run.** The Linux Xvfb GUI gate and the MCP-stdio harness gate are committed and locally
  validated, but no Actions run for this tree was observed.
- **`--spice-xcheck` could not produce cross-engine agreement:** `/usr/bin/ngspice` exists but no
  `libngspice` shared library does, so the merged binary writes an error report with 13 skipped
  circuits and exits 0. Exit 0 is explicitly **not** treated as a pass.
- **Some recorded logs do not carry their argv** (T08 checkpoint/roundtrip, T10 connectivity,
  T13 final import re-runs, T13/T12 drivers). Where that is true the command is labelled "driver"
  or "argv not recorded" above rather than reconstructed.
- **Evidence-bookkeeping correction:** the `b8fa0ce` merged T16 row cites
  `t16-verify-x2Co/webrun.log` as "43/43", but that log records **42/42**
  ([webrun.log](../../../../evidence/protovirtuo/t16-verify-x2Co/webrun.log)). The 43-check run —
  whose extra check is the durable root id across a no-write reload, added by `19eadd1` — is
  `t16-rootfix-aniY/webrun.log`
  ([43/43](../../../../evidence/protovirtuo/t16-rootfix-aniY/webrun.log)); this packet cites the
  latter.
- **Ledger lag:** this worktree's [execution.md](../implementation/execution.md) predates the
  `b8fa0ce` "Record T16 completion and integration" row (that row lives on `feat-protovirtuo`), so
  the T16 integration text was read from that commit's diff and the evidence files directly. A16
  here is PASS because the evidence exists; the ledger itself still shows A16 as `NOT RUN` and is
  not edited by this packet (documentation outside the T17 lease).
