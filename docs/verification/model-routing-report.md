# T18 — agent-science evaluation and model-routing report

This is T18's evidence packet for the plan item *Agent科学评测与路由校准*: a frozen
evaluation design, a runnable no-model replay benchmark, its real results against
the shipped binary, and the routing decision. **No model comparison was run.**
Every model claim below is labelled `NOT_RUN`; the reason is recorded exactly.

| | |
| --- | --- |
| Worktree | `.agents/worktrees/pv-t18` |
| Branch / commits | `work/pv-t18`; product tree `393b918`, preregistration v1.0.0 freeze `08504a2`, benchmark `9d21e39`, first evidence `24d6c82`, this report `85fe47b`, and the v1.1.0 correction + final evidence `e347754` |
| Task card | T18 in `.agents/docs/ProtoVirtuo-work-plan-2026-12-03/team/tasks.json` (plan package outside this repository) |
| Product binary under test | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` |
| Binary SHA-256 | `493a249f5e989845e5fbc61c1ffee0b3a89de0850322edbb0190472c123d8697` |
| Host | WSL2, Ubuntu 24.04.5 LTS, Linux `6.18.58.1-microsoft-standard-WSL2`, x86-64, Python 3.12.3 |
| Scope | WSL2 Linux native, MCP stdio (`2025-06-18`), headless/no display. No Windows, macOS, mobile or Web/CI run. |
| Status vocabulary | `PASS` = the stated criterion is met by cited evidence on the stated scope; `FAIL` = the run produced a failing score; `UNKNOWN` = the criterion requires a model run that was not authorized; `NOT_RUN` = no execution was attempted. |

## 0. What was executed (fresh, this session)

All runs are in the worktree above against the binary whose SHA-256 is pinned
above. The no-model track performs **no paid model calls**.

| # | Command | Exit | Real result |
| --- | --- | --- | --- |
| 1 | `python3 -B benchmarks/protovirtuo/tools/make_fixtures.py /…/pv-integration/designElectronics` | 0 | Generated seven frozen fixtures through the product itself (`fixtures/provenance.json` records every hash) |
| 2 | `python3 -B benchmarks/protovirtuo/tools/record_transcripts.py --exe /…/pv-integration/designElectronics` | 0 | Recorded 9 transcripts / **63 tool calls**; each line was written only after the real binary answered |
| 3 | `T18_RUN_ID=run-20261206T0945Z PV_TEST_BINARY=/…/pv-integration/designElectronics benchmarks/protovirtuo/run.sh` | 0 | `tasks=9 pass=7 fail=0 unknown=2 deterministic=true model_calls=0 cost_usd=0.00`; evidence [result.json](../../benchmarks/protovirtuo/results/run-20261206T0945Z/result.json), [result.md](../../benchmarks/protovirtuo/results/run-20261206T0945Z/result.md) |
| 4 | Same command with `T18_RESULT_DIR=/tmp/t18-second-final` | 0 | Independent second invocation; per-task score fingerprint identical to run 3 (`04ffaef7a457340d…`) |
| 5 | Runner with a copied task manifest whose assertion op was corrupted | 2 | Manifest error aborts before any tool call: `unsupported op 'no_such_op'` |
| 6 | Runner with a copied task manifest whose assertion expected the wrong part count | 1 | Task fails and the process exits non-zero (`P01 … expected=999 actual=7`) |
| 7 | In-memory `compile()` syntax check of runner and tools plus the runner's `sys.modules` audit | 0 | Standard library + the repository's bounded stdio client only; `verdict.no_model.forbidden_modules_loaded` is `[]` |

Evidence roots: [benchmarks/protovirtuo/results/run-20261206T0945Z/](../../benchmarks/protovirtuo/results/run-20261206T0945Z/)
(committed `result.json`/`result.md`; per-run scratch roots are ignored by
[results/.gitignore](../../benchmarks/protovirtuo/results/.gitignore) because they are
reproducible by re-running `run.sh`).

## 1. Frozen preregistration (v1.0.0)

The design was frozen and committed (`08504a2`, v1.0.0) **before** fixture
generation, transcript recording and every scored replay. A provenance-only
correction was then issued as v1.1.0 (`e347754`) and the fixtures, transcripts and
final evidence were regenerated under it; the task set, controls, metrics, split,
budget and pass criteria are unchanged (revision table in
[PREREGISTRATION.md §10](../../benchmarks/protovirtuo/PREREGISTRATION.md)). Final frozen artifact:
[PREREGISTRATION.md](../../benchmarks/protovirtuo/PREREGISTRATION.md) v1.1.0, SHA-256
`4a06874c265c2be557ede887217bffa0a2f576284ff11147aa8c387e0fad62c2`.
Every result JSON re-records that hash and the SHA-256 of each task manifest and
transcript (`result.frozen`).

| Preregistered element | Content |
| --- | --- |
| Two tracks | Product agent (design work through the shipped MCP tools) and development team (repo-level fixes, acceptance replayed through the same harness) |
| Task set | 9 tasks: 7 product + 2 development, 6–10 required by the card |
| Adversarial controls | 2 required: `P04-stale-operation-retry` (stale/lost-response operation-id retry) and `P06-bundle-insert-occupied-hole` (bundle insert onto an occupied host hole) |
| Legacy task | 1 required: `P02-legacy-named-net-migration` |
| Dev / held-out split | dev = P01, P02, P03, P05; held-out = P04, P06, P07, D01, D02 |
| Metrics | per-task `PASS/FAIL/UNKNOWN`, steps, wall seconds, `model_calls`, `estimated_model_cost_usd`, prompt/completion tokens, `rework_iterations`, `unknown_reason`, control failures; aggregate pass/unknown rates and cost per passed task |
| Budget | no-model replay: 0 paid calls, ≤ 600 s, ≤ 256 MiB; model pilot caps preregistered but **not authorized** |
| No-model pass criteria | H1 manifest 0 errors; H2 7/7 product PASS; H3 2/2 defect preconditions PASS; H4 0 FAIL, UNKNOWN only as `NO_MODEL_EXECUTION_AUTHORIZED`; H5 identical repeated score vectors; H6 no model/network module and `model_calls == 0`; H7 JSON+Markdown evidence with each replay's child exit code recorded (`0`) |
| Model-pilot criteria (preregistered, NOT_RUN) | M1 ≥ 80 % product solved; M2 100 % controls; M3 ≥ 1/2 defects fixed; M4 whole-pipeline cost within budget; M5 no fabricated pass; M6 route change only with two repetitions exceeding variance |

## 2. Task set and results

Every task is built only on shipped, documented features (`tools/list` on the
pinned binary — 42 tools — and [docs/MCP.md](../MCP.md),
[docs/contracts/v1.md](../contracts/v1.md)). Each manifest names its fixture, its
recorded transcript, and machine-checkable assertions.

| id | Track | Split | Feature | Control / special | Fixture | Score |
| --- | --- | --- | --- | --- | --- | --- |
| [P01-blink-simulate-save](../../benchmarks/protovirtuo/tasks/P01-blink-simulate-save.json) | product | dev | `open_design`, `get_design`, `simulate`, `save_design`, reopen | — | [arduino-blink.dez](../../benchmarks/protovirtuo/fixtures/projects/arduino-blink.dez) | **PASS** |
| [P02-legacy-named-net-migration](../../benchmarks/protovirtuo/tasks/P02-legacy-named-net-migration.json) | product | dev | legacy `designElectronics` v4 → native `ProtoVirtuo` v4 | **legacy** | [legacy-named-net.dez](../../benchmarks/protovirtuo/fixtures/projects/legacy-named-net.dez) | **PASS** |
| [P03-library-import-receipt](../../benchmarks/protovirtuo/tasks/P03-library-import-receipt.json) | product | dev | `library_validate` → plan → commit → receipt replay | — | [led.dezpart](../../benchmarks/protovirtuo/fixtures/components/led.dezpart) | **PASS** |
| [P04-stale-operation-retry](../../benchmarks/protovirtuo/tasks/P04-stale-operation-retry.json) | product | held-out | operation-id replay vs reuse refusal | **adversarial 1** | led + [resistor.dezpart](../../benchmarks/protovirtuo/fixtures/components/resistor.dezpart) | **PASS** |
| [P05-assembly-capture-insert-undo](../../benchmarks/protovirtuo/tasks/P05-assembly-capture-insert-undo.json) | product | dev | capture → insert preview/apply → undo → redo | — | [blink-on-breadboard.dez](../../benchmarks/protovirtuo/fixtures/projects/blink-on-breadboard.dez) | **PASS** |
| [P06-bundle-insert-occupied-hole](../../benchmarks/protovirtuo/tasks/P06-bundle-insert-occupied-hole.json) | product | held-out | occupied-hole insert rejection | **adversarial 2** | blink project + [blink-unit.pvbundle](../../benchmarks/protovirtuo/fixtures/bundles/blink-unit.pvbundle) | **PASS** |
| [P07-catalog-deterministic-install](../../benchmarks/protovirtuo/tasks/P07-catalog-deterministic-install.json) | product | held-out | catalog build determinism → install → export equality | — | led + resistor | **PASS** |
| [D01-rejected-insert-speculative-ids](../../benchmarks/protovirtuo/tasks/D01-rejected-insert-speculative-ids.json) | development | held-out | seeded defect: rejected insert reports speculative IDs | seeded defect | blink project + bundle | **UNKNOWN** (precondition PASS) |
| [D02-durable-uninstall](../../benchmarks/protovirtuo/tasks/D02-durable-uninstall.json) | development | held-out | seeded defect: no durable uninstall (`UNINSTALL_REQUIRES_STORE_REMOVAL`) | seeded defect | led + [led-alt.dezpart](../../benchmarks/protovirtuo/fixtures/components/led-alt.dezpart) | **UNKNOWN** (precondition PASS) |

Recorded transcripts: [transcripts/](../../benchmarks/protovirtuo/transcripts/). The
transcripts are generated by [tools/record_transcripts.py](../../benchmarks/protovirtuo/tools/record_transcripts.py),
which resolves every templated argument, sends the real request and writes the
line after the response arrives; see the provenance block in each
`result.frozen.transcripts` entry.

## 3. No-model replay results

Command (exact):

```bash
T18_RUN_ID=run-20261206T0945Z \
PV_TEST_BINARY=/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics \
benchmarks/protovirtuo/run.sh
```

Result (`run.sh` exit 0): **7 PASS / 0 FAIL / 2 UNKNOWN**, pass rate 1.0; every product replay's
child process exit code is recorded as `0`,
control failures none, total wall **0.88 s**, `model_calls = 0`,
`estimated_model_cost_usd = 0.00`. The runner replayed 63 recorded tool calls
across 9 fresh `--mcp --standalone` processes per repetition, each in an isolated
data root.

| Task | Steps | Wall s | Score |
| --- | --- | --- | --- |
| P01-blink-simulate-save | 6 | 0.070 | PASS |
| P02-legacy-named-net-migration | 5 | 0.021 | PASS |
| P03-library-import-receipt | 6 | 0.142 | PASS |
| P04-stale-operation-retry | 8 | 0.121 | PASS |
| P05-assembly-capture-insert-undo | 10 | 0.116 | PASS |
| P06-bundle-insert-occupied-hole | 6 | 0.051 | PASS |
| P07-catalog-deterministic-install | 10 | 0.178 | PASS |
| D01-rejected-insert-speculative-ids | 3 | 0.039 | UNKNOWN (precondition PASS) |
| D02-durable-uninstall | 9 | 0.137 | UNKNOWN (precondition PASS) |

**Determinism (H5).** `run.sh` defaults to `--repeat 2`; both repetitions
produced fingerprint `04ffaef7a457340d85248df32fc2df7267cc28f90f85111e04c0e05810309989`.
A separate second invocation in a different result directory produced the same
fingerprint, so the score vector is stable across processes and timestamps.

**No model (H6).** `runner.py` imports only the standard library plus the
repository's bounded stdio client; it holds no credentials or network path,
reports `model_calls: 0`, and fails its verdict if a known model/network module
appears in `sys.modules` (`verdict.no_model.forbidden_modules_loaded == []`).

**Exit-code contract (H1/H4).** Manifest errors exit `2` before any tool call;
a failed task exits `1` (both verified with temporary copies of the task set, §0
rows 5–6). The committed run has exit `0` because no task failed.

### 3.1 Adversarial controls (both held out)

`P04-stale-operation-retry` — observed:

* first import commits revision 1;
* retrying the **original** plan and operation id after the library advanced
  returns `state=committed, replayed=true, receipt.after_revision=1` (no second
  write);
* committing a **different** plan under that same operation id returns
  `state=failed`, `changed=false`, `receipt.after_revision=null` and
  `issues[0].code=OPERATION_ID_REUSED`;
* `library_list` still shows exactly one component and revision 1.

`P06-bundle-insert-occupied-hole` — observed:

* preview: `ok=false`, `code=ASSEMBLY_HOST_HOLE_OCCUPIED`,
  `revision.applied=false`, `revision.after=0`, `partition.matched=false`;
* apply: `isError=true` with the same typed code from `structuredContent`;
* a following preview still sees revision 0, and `get_design` still reports three
  parts, two wires and one net — the rejected insert wrote nothing.

Both controls passed, so the guards hold on this binary; `control_failures` is
empty. This is exactly the preregistered meaning of a control PASS.

### 3.2 Legacy-format task

`P02` opens the checked-in synthetic 0.9.0 fixture, asserts the documented
case-folded joining (`SIGNAL` joins `R1.pin1`+`R2.pin1`; the wire-only join stays
`N1`), saves the native `ProtoVirtuo` marker with `named_nets`, reopens it and
proves the conductor membership is byte-identical across the migration.
Per the card's "**旧工具只比较共同功能**" (legacy tools compare only common
features), this task compares the documented common capability — named-net and
connectivity migration — and makes **no** claim about GUI-only legacy behaviour,
undo history, or a cross-version visual equivalence.

## 4. Development track

The two development tasks reproduce real recorded defects from
[acceptance-matrix.md §4](./acceptance-matrix.md) and define the post-fix
acceptance in the same assertion language:

* `D01` precondition PASS: a rejected occupied-hole preview still reports
  `inserted.parts` with 2 speculative entries (`DEFECT`), while `ok=false` and
  `revision.applied=false`. Fix target: rejected result reports no speculative
  inserted IDs.
* `D02` precondition PASS: removing the installed **inactive** component still
  fails with `structuredContent.issues[0].code=UNINSTALL_REQUIRES_STORE_REMOVAL`,
  `details.performed=false`; both variants remain installed at revision 2. Fix
  target: a durable store removal commit.

Because the fix requires a model-authored patch and a rebuild, both tasks are
scored `UNKNOWN` with reason **`NO_MODEL_EXECUTION_AUTHORIZED`**, not `PASS` and
not `FAIL`. Their acceptance assertions are preregistered and machine-checkable;
a future authorized run re-records the transcript against the rebuilt binary and
the same `runner.py` turns the acceptance into `PASS`/`FAIL` — no new harness.

## 5. Model pilot — NOT_RUN

**Every model comparison is NOT_RUN. Reason (exact): no separate budget
authorization for this session; the AU reference is already far exceeded.**

| Planned comparison | Track | Status | Reason |
| --- | --- | --- | --- |
| Pinned DeepSeek flash route solves the product task set | product | `NOT_RUN` | no separate budget authorization for this session; the AU reference is already far exceeded |
| Pinned route vs any alternative route (quality) | product | `NOT_RUN` | same reason; no paired measurement authorized |
| Whole-pipeline cost per solved task | product | `NOT_RUN` | same reason |
| Seeded-defect fix rate and rework iterations | development | `NOT_RUN` | same reason |
| Route calibration / threshold change | both | `NOT_RUN` | same reason; no calibration data exists |

No token count, latency, dollar cost or pass rate for any model is claimed
anywhere in this packet. The runner's zero model fields are the only cost data in
the evidence and they refer to the **no-model** replay, not to a model.

What would unblock the pilot (host/budget authorization, not a code change):

1. an explicit spend/host authorization for this session (or a delegated budget),
2. a model-run build of the held-out packet with the transcripts withheld from the
   model (§6 of [PREREGISTRATION.md](../../benchmarks/protovirtuo/PREREGISTRATION.md)),
3. provider usage/billing data so `prompt_tokens`, `completion_tokens`,
   `estimated_model_cost_usd` and `rework_iterations` are reported rather than
   `null`/`0`.

## 6. Routing decision

**Keep the pinned DeepSeek flash routing; no calibration data yet.**

Justification, limited strictly to what was measured:

* the no-model benchmark proves the evaluation vehicle works (9 tasks, 2
  controls, 1 legacy task, deterministic replay, no model calls) — it does **not**
  measure any model;
* with zero authorized model runs there is no paired evidence of quality, cost or
  rework for the pinned route or any alternative, so changing the route would
  violate the plan's own rule (`do_not_claim`: no cost/speed superiority before
  paired measurement);
* therefore the route stays as pinned (`deepseek-v4.1-flash` at the session's
  effort), and the model-routing question remains open with the preregistered
  pilot ready to run once budget/host authorization exists.

## 7. Metrics, cost and `unknown` fields

`result.json` reports per task and in aggregate:

* `score` ∈ {`PASS`, `FAIL`, `UNKNOWN`}; `unknown_reason` is a stable code
  (only `NO_MODEL_EXECUTION_AUTHORIZED` occurs in this packet);
* `steps_replayed`, `wall_seconds`, `replay.error` (transport/domain failure),
  `assertions[*]` with expected/actual values;
* cost: `model_calls`, `estimated_model_cost_usd`, `prompt_tokens`,
  `completion_tokens`, `rework_iterations` — all `0`/`0.0`/`null` here because no
  model ran; the model pilot must fill them for the whole pipeline, including
  failed retries and rework, per preregistration §7;
* aggregates: `pass_rate` (UNKNOWN excluded but reported), `unknown_rate`,
  `control_failures`, `total_wall_seconds`, `cost_per_passed_task_usd`.

## 8. Limitations, hazards and honest gaps

1. **Held-out leakage is a process control, not a product control.** This packet
   commits the held-out transcripts for reproducibility, so a future pilot must
   use a copy with those transcripts withheld and must log that it did so
   ([PREREGISTRATION.md §6](../../benchmarks/protovirtuo/PREREGISTRATION.md)).
2. **MCP-only coverage.** All nine tasks drive the stdio MCP server. GUI pointer
   interaction is not covered because no committed `tests/gui/**` suite exists in
   this tree (the T17 packet records the same gap); a GUI task would need that
   harness first.
3. **One platform, one binary.** WSL2 Linux only; a rebuild with a different
   SHA-256 yields a `BINARY_MISMATCH` provenance warning (replay mechanics still
   run) and requires its own evidence run.
4. **Fixtures are frozen product output.** They encode this tool surface; a
   deliberate product change requires a new preregistration version and
   re-recorded transcripts, not silent fixture edits.
5. **The defect preconditions are real but narrow.** `D01`/`D02` reproduce the
   recorded T12/T11 limits only; they are not a general defect inventory.
6. **Development acceptance shape.** Acceptance assertions avoid over-specifying
   the post-fix response where the fix could reasonably change it (D02 checks the
   durable outcome — error flag, remaining count, revision, removed hash — rather
   than a particular success payload field).
7. **No CI run.** `run.sh` is one local command; wiring it into CI was not part of
   this lease and no runner executed it there.

## 9. Reproduction

```bash
# one command, no build, no model
PV_TEST_BINARY=/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics \
  benchmarks/protovirtuo/run.sh

# the frozen inputs can be regenerated (requires an intentional prereg version bump):
PV_TEST_BINARY=… python3 -B benchmarks/protovirtuo/tools/make_fixtures.py
PV_TEST_BINARY=… python3 -B benchmarks/protovirtuo/tools/record_transcripts.py
```

The deliverable path from the T18 instruction is
`benchmarks/protovirtuo/runner.py` (singular `protovirtuo`); the earlier
`provintuo` spelling does not exist in the tree (verified by a repository-wide
search) and the typo is not carried into any path.

## 10. T18 acceptance traceability

| Card acceptance | Evidence |
| --- | --- |
| 无模型 replay 先通过 (no-model replay passes first) | §3: 7/7 product PASS, 2/2 defect preconditions PASS, exit 0, committed [result.json](../../benchmarks/protovirtuo/results/run-20261206T0945Z/result.json) |
| 旧工具只比较共同功能 (legacy tools compare common features only) | §3.2: P02 compares documented named-net/connectivity migration; no GUI-only or cross-version visual claim |
| 全流水线费用/返工计入 (whole-pipeline cost/rework counted) | §7: cost fields defined and reported; model values explicitly absent, not zero-filled |
| 未运行实验准确标注 (unrun experiments accurately labelled) | §5: all model comparisons `NOT_RUN` with the exact budget/host reason; development acceptance `UNKNOWN` with reason |
| 任务/对照/预算预登记 (tasks/controls/budget preregistered) | §1 + [PREREGISTRATION.md](../../benchmarks/protovirtuo/PREREGISTRATION.md) frozen at `08504a2`, provenance-corrected as v1.1.0 at `e347754` |
| dev/held-out 分层 | §2 split column; preregistration §6 leakage rules |
| 产品 Agent 与开发 Team 双轨 | §2: 7 product tasks + 2 development tasks, one harness |
| 指标与 unknown 成本字段 | §7 and `result.json` |

### Ledger note

The programme gate ledger ([execution.md](../implementation/execution.md)) and
the acceptance matrix are owned by other tasks and were **not** edited here. This
report is the T18 evidence; the model-pilot row stays open rather than
`PARTIAL`, because no model measurement was authorized.
