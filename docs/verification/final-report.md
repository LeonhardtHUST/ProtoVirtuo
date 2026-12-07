# ProtoVirtuo final report (T19)

Status: **released as `v1.0.0` (and previously `v0.9.0`/`v0.9.1`) under explicit owner authorization; the 1.0 source rename is complete.** The repository was
renamed to `LeonhardtHUST/ProtoVirtuo`, `main` was fast-forwarded to the integrated tree, GitHub
Pages now serves the new path, and the GitHub Release `v0.9.0` publishes the three platform
packages. Release evidence: [release.json](../../../../evidence/protovirtuo/t19-release-Azhi/release.json), [URL checks](../../../../evidence/protovirtuo/t19-release-Azhi/urls.txt),
[asset SHA-256 + package self-test](../../../../evidence/protovirtuo/t19-release-Azhi/sha256.txt), [Pages](https://leonhardthust.github.io/ProtoVirtuo/).

- Integrated branch: `main` after PR #1 (upstream mobile CI, drone/LGA parts, MCP measure) merged on top of the release tree; the product tree under test for the release was `e1d9aea` plus the release workflow fix, and this report records the follow-up undo fix (`bdff36b`) and the Windows-host evidence.
- Product tree under test: same branch; helper commits in `docs/implementation/execution.md`.
- Per-item evidence: [acceptance-matrix](acceptance-matrix.md); per-task status:
  [execution ledger](../implementation/execution.md); A-row status:
  [acceptance-status](../implementation/acceptance-status.md).
- Independent audit: a read-only `critical`-risk review of the integrated tree produced the P0/P1
  findings below; its corrections (stale ledger rows, gate-evidence alignment, probe wording) were
  applied before this report.

## 1. What is delivered

| Area | State | Evidence |
| --- | --- | --- |
| Frozen v1 contract (T01) | Frozen and consumed by every layer | `docs/contracts/v1.md`, `pv_contract_examples` |
| Strict resource model + store (T04/T05) | Integrated; receipts, CAS, recovery, fault injection | `pv_resource_unit`, `pv_storage`, `pv_contract_examples` |
| Document v4 + legacy migration (T06) | Integrated; 0.8.7 differential, native world anchors | `pv_document_v4`, [differential log](../../../../evidence/protovirtuo/t06-merged-Gpo4jz/differential.log) |
| Geometry, templates, electrical (T07–T09) | Integrated; 669 electrical checks | [electrical log](../../../../evidence/protovirtuo/t09-fix2-1796489426/electrical.log) |
| Shared conductive graph (T10) | Integrated; T12/T09 consume it | `pv_connectivity`, `pv_assembly` |
| Catalog bundle (T11) | Integrated; atomic install, replay, export | `pv_catalog_bundle`, [Xvfb commit log](../../../../evidence/protovirtuo/t13-import-fix-7L1E/catalog.log) |
| Assembly bundle (T12) | Integrated; capture, insert, one document transaction/undo at `Document::restoreSnapshot` level, ports (app-side undo-stack integration is a handoff) | `pv_assembly` (199 + 260 checks) |
| Resource manager UI (T13) | Integrated; real Xvfb pointer runs (harness at `98db574`, pre-final evidence) | [import logs](../../../../evidence/protovirtuo/t13-import-fix-7L1E/), [scenes](../../../../evidence/protovirtuo/t13-merged-1796508435/gui.log) |
| MCP core + 19 new tools (T14A/B) | Integrated; 42 tools, same services | [resource suite](../../../../evidence/protovirtuo/t14b-verify-MH3JU4/resources.log), `pv_mcp_contract` |
| Live attach and recovery (T14C) | Integrated; 69 PASS / 0 FAIL / 2 BLOCKED | [live2.log](../../../../evidence/protovirtuo/t14c-merged-1796475541/live2.log) |
| Rename inventory + platform display names (T15) | Integrated (display scope) | [BRAND_RENAME](../BRAND_RENAME.md) |
| Web durable library (T16) | Integrated; 43 browser + 12 unit checks | [webrun.log](../../../../evidence/protovirtuo/t16-rootfix-aniY/webrun.log), [unit.log](../../../../evidence/protovirtuo/t16-rootfix-aniY/unit.log) |
| Harness, oracle, replay (T17) | Integrated; A01–A19 packet | [acceptance-matrix](acceptance-matrix.md) |
| Agent evaluation scaffold (T18) | Integrated; no-model replay 7 PASS / 0 FAIL / 2 UNKNOWN | [model-routing report](model-routing-report.md) |
| Post-release features (Fritzing, derived resources, MESH, specs, look) | On `main` after `v0.9.0`; not in the published assets | CTest 16/16 + GUI 8/8 on `f0581b5` ([evidence](../../../../evidence/protovirtuo/main-f0581b5-Ymkm/)) |

Merged-tree verification at the final integration head: native **CTest 14/14**
([log](../../../../evidence/protovirtuo/t19-final-Dx3t/ctest-postfix.log) after the final `bind()` fix; the earlier merged run is [here](../../../../evidence/protovirtuo/t16-merged-native-1796518752/ctest.log)), `--selftest`
659 lines ending `All tests passed.`, `i18n --strict` 0/0, harness **44 tests** +
**11** GUI lifecycle tests, MCP gate probe 12/12, Web **43/43** browser checks against a rebuild
of the merged tree.

## 2. Release artifact evidence

| Item | Value |
| --- | --- |
| Current GitHub Release | **`v1.0.0`**, built from `84b4699` by the tag workflow with all five platform jobs green ([release](../../../../evidence/protovirtuo/v100-release-UdzR/release.json)) |
| Assets | `designElectronics-Linux-x86_64.tar.gz` 11 957 313 B; `designElectronics-macOS.zip` 16 509 817 B; `designElectronics-Windows-x64.zip` 10 200 035 B (implementation renamed to `ProtoVirtuo`; filenames kept for link compatibility) |
| Asset verification | the published Linux asset was downloaded, unpacked (`ProtoVirtuo/ProtoVirtuo`), passed `--selftest`, and its MCP endpoint reports `serverInfo ProtoVirtuo 1.0.0` with **47 tools** ([mcp.log](../../../../evidence/protovirtuo/v100-release-UdzR/mcp.log), [selftest.log](../../../../evidence/protovirtuo/v100-release-UdzR/selftest.log), [hashes](../../../../evidence/protovirtuo/v100-release-UdzR/sha256.txt)) |
| Previous releases | `v0.9.1` and `v0.9.0` remain downloadable for rollback |
| Web artifacts | built locally with Emscripten 7.0.3 ([baseline](../../../../evidence/protovirtuo/web-build-yuSB/)); Pages deploys the CI build |
| MCP startup | `tools/list` returns 47 tools; `initialize` advertises `2025-06-18` |

Release asset names deliberately keep `designElectronics-*` so existing download URLs stay valid
after the repository rename.

## 3. Gates

| Gate | State | Basis |
| --- | --- | --- |
| G0 | PASS | Headless rules/runner, real WSL2 builds, frozen baseline |
| G1 | PASS | Frozen contract, reviewed configuration, MCP boundary |
| G2 | PASS (scoped, WSL2) | Resource embed/export/reload with connectivity and electrical preservation |
| G3 | PASS (scoped, WSL2) | Both bundles: atomic import, exact closure, isolated insertion |
| G4 | PARTIAL | The committed `tests/gui` suite drives **eleven** scenarios through real XTEST input and real X11 capture (11/11 twice), including resource export/default-template (`s8`), two-insert undo/redo (`s7`), both bundles, failure paths and a GUI/MCP diagnostics parity test; the CI gate runs it ([log](../../../../evidence/protovirtuo/g4-export-ni7P/gui.log), [report](../../../../evidence/protovirtuo/g4-export-ni7P/report.json)). The Fritzing import dialog is now covered through the documented `PV_TEST_OPEN_PATH` seam. Still open: the living-specs AI panel needs a live agent session, and the two commit orchestrations remain. |
| G5 | NOT RUN | Needs cross-platform fault/recovery and the full legacy migration; only WSL2 Linux + Web/WASM were executed |
| G6 | PARTIAL | `v1.0.0` release, authorized rename/Pages, release notes and downloaded-asset self-test are live. A manually opened dependency-upgrade PR was merged as **simulated updater evidence** ([PR #18](https://github.com/LeonhardtHUST/ProtoVirtuo/pull/18), clearly not Dependabot-authored); Dependabot's own scheduled run is still pending |

G2/G3 scope is explicit: they are met on WSL2 Linux with the assembled product, not on the other
platforms or through a CI-built artifact.

## 4. P0/P1 findings from the final audit

No **P0** (data loss, silent corruption, protocol incompatibility, crash) was found.

- **P1 — stale-save guarantee is unproven in production.** `DocumentSaveAdapter::publish`
  (`src/document_session.h`) has no production call site; the GUI sets `savedRevision` directly
  (`src/app.cpp`). The guarantee is exercised in tests only and must be wired before saves become
  asynchronous.
- ~~**P1 — latent dangling plan pointer.**~~ **Fixed** at `edbc946`: `bind()` now resets
  `trustedService_`, `planService_`, the plan and pending choices; the post-fix CTest run is the
  one linked above.
- **P2 — rejected assembly apply still returns speculative inserted IDs** (T18 `D01` records it as
  a development defect with passing preconditions).
- **P2 — two commit orchestrations.** The GUI pins/commits inline while MCP uses
  `installCatalog`; the primitive layer is shared, but the paths should converge.
- **P3 — live attach "not authorised" race** observed once in a merged-tree live run and passing on
  rerun; flaky, not lossy.
- **Fixed during the release round:** the GUI `undo`/`redo` rewound `Document::liveRevision`
  because it restored through `deserialize`; it now uses the document CAS (`Document::restoreSnapshot`),
  so revisions stay monotonic and the committed XTEST `s7-two-inserts-undo` scenario passes
  (two inserts 0→1→2, content removal/restore, distinct state frames).
- **Known product limitation, not a regression:** durable uninstall is refused
  (`UNINSTALL_REQUIRES_STORE_REMOVAL`) until T05 gains a store removal commit.

## 5. Explicitly not verified / blocked

| Item | Reason |
| --- | --- |
| Windows/macOS/Android/iOS **runtime UI** | **Owner decision:** accepted as a permanent PARTIAL tradeoff (2026-12-07) and not to be re-raised. CI builds all five platforms; Windows was smoke-tested on the real host (self-test + MCP + `.pvt`/legacy), macOS/iOS/Android remain compile-only |
| Web CI artifact parity with local Emscripten | CI and Pages now build and deploy (`pages.yml`), but the CI Emscripten version differs from the local 7.0.3 used for the Web test suite; the deployed page was checked only by HTTP 200, not by the browser suite |
| Firefox/Safari and true private mode | Headless Chromium only; private mode simulated with a storage failpoint |
| `--spice-xcheck` | No `libngspice` on the host; the backend reports `error` and circuits are skipped |
| Web/cross-platform live bridge | No path executed |
| GUI clean quit | The XTEST suite ends sessions with SIGTERM (SIGKILL when the unsaved-changes dialog appears); the GUI ready/quit adapter gap is unchanged |
| G4 remaining GUI paths | `tests/gui/**` runs 10 real-XTEST scenarios (resources, bundles, export/default, insert/undo, failure paths, settings persistence, canvas drag placement). The Fritzing import dialog needs a native file chooser that is unavailable headless, and the living-specs AI panel needs a live agent session; both remain unscripted |
| Dependabot "real updater" run | Config is on `main` and security updates are enabled, but the weekly version-update schedule has not produced a PR yet; a real updater parse/PR/CI record is still pending ([dependabot.yml](../../.github/dependabot.yml)). CLA `pull_request_target` runs now succeed, so that ops item is closed. |
| Updater activation (app auto-update) | Not applicable: the product has no auto-updater implementation; the plan's "updater" is the Dependabot Actions updater above |
| A18 model pilot, token/cost/quality comparison | **PARTIAL pilot:** one authorized flash/high P01 run passed 17/17 assertions in 0.799 s with 7 MCP calls and no tool errors ([result](../../benchmarks/protovirtuo/pilot-20261208/result.json)); cost is `unknown` (no token metering), and this is explicitly not a full/held-out evaluation |
| Two-instance/three-view matrix, durable uninstall execution | Not implemented/covered yet |

## 6. Reproduction

```bash
# native build + merged regression
cmake -S . -B build -DCMAKE_PREFIX_PATH=<sdl-prefix> -DCMAKE_DISABLE_FIND_PACKAGE_CURL=TRUE
cmake --build build --parallel 2 && ctest --test-dir build --output-on-failure

# harness (real binary) and gate probe
PV_TEST_BINARY=$PWD/build/designElectronics python3 -B -m unittest discover -s tests/harness -p 'test_*.py'
python3 -B tests/harness/gate_resources_probe.py $PWD/build/designElectronics /tmp/g2-g3

# Web (Emscripten SDK required)
emcmake cmake -S . -B build-web -DDE_VENDOR_SDL=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --parallel 3
PV_WEB_BUILD=$PWD/build-web node tests/web_library/run.mjs

# agent benchmark (no model)
T18_RUN_ID=local PV_TEST_BINARY=$PWD/build/designElectronics benchmarks/protovirtuo/run.sh
```

Every status above is reproducible from the linked evidence; nothing beyond the stated scope is
claimed. The owner authorized the rename/release on 2026-12-06 and the release was executed as documented in [RELEASE_PROTO_VIRTUO](../RELEASE_PROTO_VIRTUO.md).
