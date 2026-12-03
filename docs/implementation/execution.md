# ProtoVirtuo execution status

## Integration boundaries

- Integration branch: `feat-protovirtuo`, started from `3acc9296232945c4ee71075cb9d441e26dd25fad`. The original `main` worktree (including the untracked user plan) is preserved.
- Exact plan SHA `33b41b0390688feb07590ef6b6b91cda4725ce13` was fetched by SHA only; no branch/tag/remote was changed. Its common ancestor with the starting HEAD is `58f52d8a0264c460671fbccbaca7b1526bfcf22f`; the plan SHA's only unique change was a README commit. The starting HEAD includes three other commits, among them 0.9.0 named nets, breadboard auto-routing and return-path analysis. Keep 0.9.0 product behavior and the additional legacy marker/version `designElectronics` v4 in migration tests.
- No release, tag push, repository rename or project-site redirect is authorized here.

## Environment and scheduling

| Check | Result | Evidence / scope |
| --- | --- | --- |
| Plan package | PASS | `sha256sum --quiet -c MANIFEST.sha256` and `python3 tools/validate_plan.py`, 176 checks / 22 tasks; optional `jsonschema` not installed. Not product acceptance. |
| WSL2 native tools | PASS (preflight only) | Ubuntu 24.04.5 LTS, kernel `6.18.58.1-microsoft-standard-WSL2`; Xvfb and xauth available; `python3 tools/gui_smoke_headless.py --preflight` exit 0. No GUI frame executed by preflight. |
| i18n | PASS | `python3 tools/i18n_check.py --strict` on initial HEAD: 1,661 keys, 617 referenced, 0 errors or warnings. |
| DSH ego browser | PASS (capability only) | `ego_doctor` returned an alive Google Chrome session with `headless=true` and an active headless override. Runtime exposes navigation, canvas coordinates, screenshots, upload/download and page-state probes. No ProtoVirtuo Web page was tested or dedicated context proved. |
| T00 baseline worker | STARTED | Native DSH managed route `openai-codex/gpt-6.2-sol/medium`; dedicated worktree. Project builds and PNG baselines are separate from preliminary checks. |
| T02, T08, T13, T14B, T15 worker dispatches | BLOCKED (Flash routing) | Explicit `dsh-opencode-go/deepseek-v4.1-flash` preflight: Host model selection absent or disabled; only the exact parent route is permitted. Provider query also returns `LLM provider "dsh-opencode-go" is not allowed for this Session`. Provider presence elsewhere would not grant Host authorization. No substitute worker was spawned. |

## Session handoff

- The previous execution session remains paused. The current session resumed on the same integration worktree, without changing `main` or the previous session's state.
- T00 fixtures, probe and [baseline report](baseline.md) were independently reviewed and integrated in `aaedb9d` and `ffd0e27`. The baseline report locates durable local screenshots, trace excerpts and status evidence; fixture hashes are tracked. Follow-up `ego_doctor` readback confirmed `alive=true headless=true`; product Web navigation and isolated browser-context verification were not performed.
- The recovered T01 skeleton built, but its independent pre-review found freeze blockers in legacy named-net/part compatibility, interoperable wire shapes and operation identity. The revised draft adds explicit compatibility rules, typed operation scope and sample closure/hash vectors; downstream implementation is not yet authorized to treat this draft as frozen. Consumer confirmation and the isolated legacy GND migration-oracle check remain pending.
- The current Host allowlist includes `dsh-opencode-go/deepseek-v4.1-flash` and `openai-codex/gpt-6.2-sol`. Exact T02 Flash `low`, T00 Sol `medium` and additional T01 contract pre-review Sol `xhigh` preflights passed. The earlier Flash block was specific to the previous session; other task routes still require their own preflight at dispatch.
- The resumed T00 worker activated but exited without a handoff or an observed change to the baseline checkout. Lead recovered the existing artifacts: both native binaries, both probe captures and legacy/recent GUI reports. The four template goldens matched both captures; all nine recorded commands returned zero on each baseline. Each of the eight GUI captures had a 1280×800 valid PNG, `Created renderer: software`, a successful X11 socket connection and an artifact write in the same application's file trace. These are static renders, not UI interaction or real live-bridge tests. The independent T00 evidence review confirmed both source trees, all goldens, all static renders and the scoped trace observations.
- The recovered T01 draft compiled in the WSL2 Release build, passed `ctest` (1/1), `--selftest`, strict i18n and the existing stdio MCP and mock/fake bridge tests. The four T01 Xvfb captures reported `x11` and `software`; `--screenshot` with no output path and with a directory as the output both exited `1`. These tests did not exercise new resource or transaction behavior. Local evidence: `/tmp/pv-t01-build.ghlb24.log`, `/tmp/pv-t01-native.Sziqjp`, `/tmp/pv-t01-gui.lMuHQ0`.

- After the user asked to retry, the pinned Flash `low` preflight and T02 dispatch succeeded. Sol `medium` review checked the offline configuration against the plan and prompted documentation-only corrections. Both commits are integrated. The previous cancellation was not a provider failure.
- The authorized 0.9.0/0.8.7 standalone GND oracle ran. An initial test compared the wrong direction of the number of reported nets; the corrected check compares exact pin membership and passes. The [synthetic fixture](../../tests/contracts/legacy-v4-global-net.dez) is physically unwired; 0.9.0 merges `R1.pin0` with `GND1.gnd`, and 0.8.7 does not once the v4 labels are removed. This is evidence against a lossy downgrade, not verification of the future migration implementation. The raw readbacks and corrected oracle log are under `.agents/evidence/protovirtuo/t01-legacy-gnd-7RaEyQ/` in the original workspace.
- A first example-generation retry still returned `review-cancelled`; after the user explicitly confirmed the approval card and requested another invocation, the five local JSON samples were generated successfully. T04, T05, T06 and T14C consumer reviews and the independent Sol `high` follow-up were processed before freeze. The final two clarifications require compatible PCB layers for explicit attachments and durable replay lookup under the store lock. The revised CTest oracle verified template/source digests, materialized variant IDs, exact references, topology and the unchanged receipt vector.

## G1 implementation queue

| Task | Status | Scope |
| --- | --- | --- |
| T01 | FROZEN | [Contract v1.0](../contracts/v1.md), exact-reference/normalization/replay vectors, legacy GND oracle, and explicit consumer confirmations are recorded. This freezes interfaces, not the unimplemented production adapters. |
| T02 | REVIEWED, INTEGRATED | Exact Flash `low` worker, then Sol `medium` review. Local YAML matches the plan and inventories all eight distinct workflow action refs. Integrated as `1fd972e` and `47671dd`; no actual updater was enabled or run. |
| T03 | REVIEWED, INTEGRATED | Worker patch recovered from `work/pv-t03`; independent Sol `high` review approved `3d77464` after coordinate bounds, cache revisions and no-view connect were corrected. Integrated as `eeb4e91`. The final WSL2 build passed native CTest (3/3), including 36 unchanged standalone rejections plus placement cursor/ID preservation, eight in-process fake-hook rejections, five successful edits, and synthetic late attach. Prior worker-tree evidence also covers existing MCP smoke, mock agent and fake attach. Logs: `/tmp/pv-t03-integrated.ivnyKB`, `/tmp/pv-t03-final.WBtkRA`. Full-document save staging cost is deferred; real GUI/live, durable receipts and file atomicity were not verified here. |
| T04 | INDEPENDENT REVIEW STARTED, NOT MERGED | Sol `high` worker committed `7a98652` in `work/pv-t04`. The independent review preflight resolved, but dispatch was refused because the root had `-3593.0252 AU` available vs `60 AU` predicted. Lead independently reran the standalone build and resource tests with exit 0; archived readback in `.agents/evidence/protovirtuo/t04-recheck-HlY5Bn/` in the original workspace. Lead then staged build registration only in `work/pv-t04-buildprep` (`cc0aeb2` on `7a98652`), with dedicated scratch dirs and fail-closed file shims for the in-memory classic adapter test. Candidate product build and native CTest 5/5 passed; four Xvfb captures confirmed actual `x11/software`. Numeric serialization matched ECMAScript on 12,286 sampled finite binary64 inputs in both native and forced-portable modes. Local archives: `.agents/evidence/protovirtuo/t04-buildprep-final-k3737h/` and `t04-numeric-etlVTW/`. This test replay is not independent code review; neither candidate commit is merged. T06/T07 still wait for T04 integration. |
| T05 | IMPLEMENTATION STARTED | After the user confirmed the budget change, the original Sol `high` route accepted `pv-t05-storage` on the isolated `work/pv-t05` lease from `c6b8659`. Reference overage is now reported as tracking-only. A worker activation is not implementation or acceptance. |

The same retry started independent Sol `high` review `pv-t04-implementation-review` against `cc0aeb2`, including the build registration. T04 is still unmerged. The historical T04 budget refusal above no longer blocks this review.

The frozen T01 shape and canonicalization examples are checked by `tests/contracts/check_examples.py`, registered in native CTest when Python is available. The revised tests passed in WSL2. They verify the static fixtures, not a production parser, serializer, or compatibility migration. The first final-tree native sweep without libcurl failed only the loopback GitHub mock (`no HTTPS support`; evidence in `.agents/evidence/protovirtuo/t03-integrated-DsFAqm/` in the original workspace). Reconfiguring with the already verified T00 libcurl paths and rebuilding from `f5c7720` yielded nine native commands passing, CTest 3/3, four actual X11/software captures and a passing existing ngspice threshold (12 OK, 1 WARN). The [acceptance ledger](acceptance-status.md) links the archived rerun. No product migration, interactive/live or release gate is implied.

## Gate status

See the [A01–A19 acceptance ledger](acceptance-status.md) for scoped evidence and prerequisites.

| Gate | Status | Reason |
| --- | --- | --- |
| G0 | PASS | Root headless rules/runner, both real WSL2 builds, frozen baseline assets, eight static X11/software screenshots, independent review and durable local evidence. |
| G1 | PASS | T01 contract frozen, T02 local configuration reviewed, and T03 deterministic MCP regressions integrated. Lost-response retry belongs to T14; actual updater evidence belongs to the release gate. |
| G2–G6 | NOT RUN | Resource/transaction features and later independent/platform/interactive verification pending. |
