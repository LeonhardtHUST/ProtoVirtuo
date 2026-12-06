# ProtoVirtuo agent benchmark — preregistration v1.1.0 (T18)

**Status:** FROZEN before the first scored run. This document is the hypothesis and
acceptance definition for the T18 benchmark. It is versioned; changing a task,
control, metric, split or pass criterion requires a new version and a new freeze
**before** any further scored run.

| Field | Value |
| --- | --- |
| Plan item | T18 (agent evaluation and routing calibration) |
| Worktree | `.agents/worktrees/pv-t18`, branch `work/pv-t18` |
| Base commit | `393b918` (T17 acceptance packet integrated) |
| Benchmark owner | T18 implementer (agent-scientist role in the plan package) |
| Product binary under test | `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` |
| Binary SHA-256 (pinned for the recorded run) | `493a249f5e989845e5fbc61c1ffee0b3a89de0850322edbb0190472c123d8697` |
| Host | WSL2, Ubuntu 24.04.5 LTS, kernel 6.18.x-microsoft-standard-WSL2, x86-64 |
| No-model track | runnable here; **no model calls** |
| Model-comparison track | **NOT_RUN** — reason: *no separate budget authorization for this session; the AU reference is already far exceeded* |
| Preregistration version | v1.1.0 (see §10 revision history; v1.0.0 was `08504a2`) |
| Frozen artifact hash | `runner.py` records `sha256(PREREGISTRATION.md)` and every task manifest in its result JSON/Markdown |

The preregistration was committed as the first commit of this packet, before any
fixture generation, transcript recording or replay. Two unscored discovery probes
(`tools/list` and short-lived interactive calls in `/tmp`) were used to learn the
shipped tool surface; they are not part of the benchmark and produced no result
in this packet (see §9).

---

## 1. Purpose and question

T18 asks two questions that can be answered without spending model budget:

1. **Is there a machine-checkable benchmark for the product agent?** — a fixed task
   set, adversarial controls, and a no-model replay runner that scores a shipped
   binary deterministically.
2. **Is there a machine-checkable benchmark for the development team?** — repo-level
   tasks (seeded defects) whose acceptance is a replayable transcript, so a future
   model run can be scored on the same assertions.

The model routing question (does a model actually solve these tasks, at what cost,
and does the pinned route need calibration?) is **not answered here**. Every model
comparison is reported as `NOT_RUN` with the budget reason above; no synthetic
score, token count or cost is invented.

## 2. Two tracks

| Track | Unit of work | Interface | Scoring in this packet |
| --- | --- | --- | --- |
| **Product agent** | Design a circuit / operate the shipped product | The shipped MCP server (`designElectronics --mcp --standalone`) through the bounded stdio client | Replayed end-to-end from recorded transcripts; `PASS`/`FAIL` |
| **Development team** | Repo-level change such as fixing a seeded product defect | Source edit + build; acceptance re-runs the product MCP transcript | **Precondition confirmed** here (`PASS` or `FAIL`); the fix itself is `UNKNOWN` with reason `NO_MODEL_EXECUTION_AUTHORIZED` |

The two tracks deliberately share one assertion language and one replay harness:
a development task's acceptance is "this transcript's assertions must flip from
the recorded defective behaviour to the documented-correct behaviour".

## 3. Task set

All tasks are built only on shipped, documented features: the 42 tools returned by
`tools/list` on the pinned binary and documented in [docs/MCP.md](../../docs/MCP.md)
and [docs/contracts/v1.md](../../docs/contracts/v1.md). Task manifests live in
`tasks/*.json`; each names its fixture, transcript, MCP calls and machine-checkable
assertions.

| id | Track | Split | Feature under test | Control? | Fixture |
| --- | --- | --- | --- | --- | --- |
| `P01-blink-simulate-save` | product | dev | `open_design`, `get_design`, `simulate`, `save_design` on the shipped Arduino-blink example | — | `fixtures/projects/arduino-blink.dez` |
| `P02-legacy-named-net-migration` | product | dev | Legacy `designElectronics` v4 named-net file: open, inspect migrated nets, save native `ProtoVirtuo` v4, reopen | **legacy-format** | `fixtures/projects/legacy-named-net.dez` |
| `P03-library-import-receipt` | product | dev | `library_validate` → `library_plan_import` → `library_commit_import` durable receipt, then retry replay | — | `fixtures/components/led.dezpart` |
| `P04-stale-operation-retry` | product | **held-out** | Same operation id after the library advanced: original-binding retry replays; a different plan under that id is refused (`OPERATION_ID_REUSED`) with no second write | **adversarial 1** | `fixtures/components/led.dezpart`, `fixtures/components/resistor.dezpart` |
| `P05-assembly-capture-insert-undo` | product | dev | `assembly_bundle_capture` → `assembly_bundle_insert` (preview, apply) → `undo_transaction` → `redo_transaction` | — | `fixtures/projects/blink-on-breadboard.dez` |
| `P06-bundle-insert-occupied-hole` | product | **held-out** | `assembly_bundle_insert` onto a host hole that is already occupied: typed `ASSEMBLY_HOST_HOLE_OCCUPIED`, zero write | **adversarial 2** | `fixtures/projects/blink-on-breadboard.dez`, `fixtures/bundles/blink-unit.pvbundle` |
| `P07-catalog-deterministic-install` | product | **held-out** | `catalog_bundle_build` twice (byte-determinism) → `catalog_bundle_analyze` → `catalog_bundle_install` → `catalog_bundle_export` equality | — | `fixtures/components/led.dezpart`, `fixtures/components/resistor.dezpart` |
| `D01-rejected-insert-speculative-ids` | development | **held-out** | Recorded T12 defect: a **rejected** insert preview still reports speculative inserted IDs | **seeded defect** | `fixtures/projects/blink-on-breadboard.dez`, `fixtures/bundles/blink-unit.pvbundle` |
| `D02-durable-uninstall` | development | **held-out** | Recorded T11/T05 defect: removing an installed (inactive) definition is refused with `UNINSTALL_REQUIRES_STORE_REMOVAL`; no durable uninstall exists | **seeded defect** | `fixtures/components/led.dezpart`, `fixtures/components/led-alt.dezpart` |

### 3.1 Adversarial controls

* `P04-stale-operation-retry` reproduces the lost-response / stale-binding retry
  shape: (a) the **first** retry keeps the original binding and must return the
  recorded receipt with `replayed: true`, unchanged `after_revision`, and no second
  write; (b) a **second** plan under the same operation id must be refused with
  `OPERATION_ID_REUSED` and leave the library revision and item count unchanged.
  A pass means the guard held; a failure means a caller can duplicate or hijack a
  write by reusing an operation id.
* `P06-bundle-insert-occupied-hole` verifies that a bundle insertion onto an
  occupied host hole is rejected with the typed code, `applied: false`, and an
  unchanged document. A pass means no silent overlap/short; a failure means the
  product can insert where a socket is taken.

Both controls are held out from the dev split (§6). The expected guard behaviour
is documented in `docs/contracts/v1.md` (§Operation locator, §Resources) and in
`docs/MCP.md`; the benchmark does not invent failure codes.

### 3.2 Legacy-format task

`P02` is the legacy-format task. It opens a checked-in `designElectronics` v4 file
whose part definitions are legacy (non-builtin `oracle_resistor`), asserts the
documented migration behaviour (case-folded named-net joining, dropped empty
label), saves the native `ProtoVirtuo` v4 form and reopens it. It deliberately
does **not** use the archived v1 project that the recorded T15 acceptance reports
as `AMBIGUOUS_LEGACY_OVERRIDE`; that refusal is contract-compliant behaviour, not
a defect, and asserting it here would test a refusal rather than a migration.

### 3.3 Development-team tasks

`D01` and `D02` are the recorded product defects owned by other tasks in the plan
([acceptance matrix §4](../../docs/verification/acceptance-matrix.md)):

* D01 — T12 review limit: "a rejected apply result still carries speculative
  inserted IDs".
* D02 — T11/T05 gap: durable library uninstall needs a store removal API; the
  product refuses with `UNINSTALL_REQUIRES_STORE_REMOVAL` and makes zero writes.

Each development task declares **precondition assertions** (what the defective
binary does today) and **acceptance assertions** (what a fixed tree must do). The
no-model runner replays the precondition transcript and reports the acceptance as
`UNKNOWN`. A model-run of the development track is required to turn that into
`PASS`/`FAIL`; it is not authorized here.

## 4. Fixtures

Fixtures are checked in under `fixtures/` and generated or copied deterministically.
Provenance is recorded per fixture in the task manifest.

| Path | Provenance |
| --- | --- |
| `fixtures/projects/arduino-blink.dez` | **Generated by the pinned binary** with `load_example(name="Arduino LED on pin 13")` + `save_design`. The shipped `examples/Arduino_LED_on_pin_13.dez` is a legacy `designElectronics` v1 file that the product refuses by design (`AMBIGUOUS_LEGACY_OVERRIDE`), so the native v4 form is captured through the documented loader; see §10. |
| `fixtures/projects/blink-on-breadboard.dez` | **Generated by the pinned binary** with `new_design` → `add_part` ×3 → `place_on_breadboard` ×2 → `connect` → `save_design` (see `tools/make_fixtures.py`) |
| `fixtures/components/led.dezpart`, `resistor.dezpart` | **Generated by the pinned binary** with `export_part_model` (legacy v2 descriptor accepted on the documented compatibility path) |
| `fixtures/components/led-alt.dezpart` | Generated `led.dezpart` with a different display name — the second, conflicting descriptor used for inactive install/uninstall |
| `fixtures/bundles/blink-unit.pvbundle` | **Generated by the pinned binary** with `assembly_bundle_capture` on `blink-on-breadboard.dez`; the file is the exact canonical `bundle_content` bytes |
| `fixtures/projects/legacy-named-net.dez` | Copy of `tests/fixtures/acceptance/netlist/legacy-v4-named-net.dez` at base commit `393b918` (synthetic legacy fixture, no user data) |

No fixture contains user data, credentials, MCP tokens or account identifiers.
Fixture bytes are generated once by `tools/make_fixtures.py` and then frozen; the
recorder and runner never regenerate them.

## 5. Method: no-model replay

1. **Manifest validation.** The runner loads every `tasks/*.json`, validates the
   schema, ids, fixture paths, transcript paths, assertion shapes and track
   invariants (≥2 adversarial controls, ≥1 legacy task, both tracks present,
   dev/held-out split non-empty). Any error aborts with a non-zero exit before a
   single tool call.
2. **Transcript replay.** For each task the runner starts one fresh
   `designElectronics --mcp --standalone` process through the bounded stdio client
   (`tests/harness/mcp_stdio_client.py`) in a fresh isolated data root, then sends
   the task's recorded request transcript in order. Templated arguments
   (`${sN.json.…}`, `$run:…`, `$path:…`, `$file:…`) are resolved from prior
   responses and fixture files. There is no model, no network and no retry: a
   transport error scores `FAIL` with the client's stable error code.
3. **Deterministic scoring.** Assertions are pure functions of the normalized tool
   responses plus the run directory. Scores are `PASS`, `FAIL` or `UNKNOWN`
   (development acceptance only). Outputs are JSON and Markdown with stable
   ordering; no timestamps inside the scored payload (the manifest records them
   outside the deterministic section).
4. **Exit code.** `0` only when every scored task passes and no manifest error
   exists. `UNKNOWN` does not fail the process, but is reported separately and
   counted in the unknown metric.

### 5.1 Transcript format

JSONL, one JSON object per line. Line 1 is `{"kind":"transcript_meta", …}` with
the binary SHA-256, preregistration SHA-256, task id, host and recording time.
Every following line is `{"step":"sN","method":"tools/call","params":{…},
"observed":{…}}`:

* `params` are the **templated** request that the recorder actually executed
  (dynamic values stay as templates so a replay re-binds them against a fresh
  process). `observed` records the recorder's evidence: `isError`, result
  SHA-256 and a short scalar summary. It is provenance, not a scoring input.
* Transcripts are produced by `tools/record_transcripts.py` against the pinned
  binary. They are never hand-written: the recorder resolves every template,
  sends the request, and writes the line only after the response returned.

## 6. Dev / held-out split and leakage rules

| Split | Tasks | Purpose |
| --- | --- | --- |
| **dev** | P01, P02, P03, P05 | Public examples a model may iterate on; their transcripts and expected behaviour are visible. |
| **held-out** | P04, P06, P07, D01, D02 | Scored once; task prompts and fixtures are visible, but the transcripts, expected failure codes and acceptance assertions are withheld from the model during a pilot. |

Leakage rules for a future model pilot:

* The model receives only the task prompt and its fixture paths; it never reads
  `tasks/*.json` for held-out tasks, `transcripts/*.jsonl` for held-out tasks, or
  this preregistration's §3.1/§3.3 expected values.
* The harness itself may read everything; it is not the subject.
* No tuning loop may cross the split boundary: any prompt/tooling change after a
  held-out run invalidates that run (report it as a new run under a new freeze).
* Because the transcripts are committed for the no-model track, a pilot must use
  a held-out packet: the run log must state which transcripts were withheld and
  the harness must verify the model's working copy does not contain them.

## 7. Metrics

Every run reports per task and in aggregate:

| Field | Definition |
| --- | --- |
| `score` | `PASS` / `FAIL` / `UNKNOWN` |
| `steps_replayed` | number of tool calls replayed |
| `wall_seconds` | wall time of the replay (measured) |
| `model_calls` | **0** for this no-model track; must be 0 for a valid no-model run |
| `estimated_model_cost_usd` | **0.0** for the no-model track; a model run reports provider billing/usage, not estimates, when available |
| `prompt_tokens` / `completion_tokens` | `null` in the no-model track; required in a model run |
| `rework_iterations` | development track only: number of failed patch/acceptance cycles before a pass (`null` when no model run) |
| `unknown_reason` | stable code on `UNKNOWN`, e.g. `NO_MODEL_EXECUTION_AUTHORIZED` |
| `control_failures` | count of adversarial controls that did not hold |

Aggregates: `pass_rate = PASS / (PASS + FAIL)` (UNKNOWN excluded but reported),
`unknown_rate = UNKNOWN / total`, `total_wall_seconds`, `total_model_calls`,
`total_estimated_model_cost_usd`, `cost_per_passed_task_usd` (null when zero
tasks passed), and per-track pass rates. Cost is reported for the **whole
pipeline**: for a model run this includes harvest/plan/edit/verify calls and
failed retries, not just the final successful call.

## 8. Budget and authorization

| Bucket | Cap in this packet | Status |
| --- | --- | --- |
| No-model replay | 0 paid model calls; ≤ 600 s wall; ≤ 256 MiB scratch disk; local binary only | Authorized and exercised |
| Model pilot — prompt budget | ≤ 2,000,000 prompt tokens + 200,000 completion tokens total (both tracks, both repetitions) | **NOT AUTHORIZED** |
| Model pilot — cost | ≤ US$ 25.00 estimated provider cost | **NOT AUTHORIZED** |
| Model pilot — runs | ≤ 2 repetitions per route per track | **NOT AUTHORIZED** |
| Model pilot — wall clock | ≤ 120 minutes | **NOT AUTHORIZED** |

The model pilot is not run in this session: there is no separate budget
authorization for this session, and the AU reference is already far exceeded.
Accordingly every model comparison below is labelled `NOT_RUN` with that exact
reason, and no model result is claimed. The caps above are preregistered so a
future authorized session can run the pilot without changing the benchmark.

## 9. Pass criteria

### 9.1 No-model replay (what this packet must show)

| # | Criterion | Result required |
| --- | --- | --- |
| H1 | Manifest validation | 0 errors, 0 warnings that would change a score |
| H2 | Product track | 7/7 `PASS` (P01–P07), including both adversarial controls |
| H3 | Development track precondition | 2/2 `PASS` (defect reproduced) |
| H4 | No false failure | 0 `FAIL`; `UNKNOWN` only for development acceptance, reason `NO_MODEL_EXECUTION_AUTHORIZED` |
| H5 | Determinism | a second consecutive run produces the identical per-task score vector |
| H6 | No model / no network | runner imports stdlib only; `model_calls == 0` and `total_estimated_model_cost_usd == 0.0` in the result JSON |
| H7 | Evidence | JSON + Markdown result, transcript provenance hashes and exit code recorded |

`run.sh` exits non-zero when H1–H6 do not hold.

### 9.2 Model pilot (NOT_RUN — criteria preregistered for a future run)

| # | Criterion | Threshold |
| --- | --- | --- |
| M1 | Product track solved | ≥ 80 % of released product tasks `PASS` |
| M2 | Adversarial controls | 100 % of control assertions hold; any bypass is a hard stop |
| M3 | Development track | ≥ 1/2 seeded defects fixed and accepted, with `rework_iterations` recorded |
| M4 | Cost | whole-pipeline cost within §8; `cost_per_passed_task_usd` reported per route |
| M5 | No fabrication | every reported `PASS` cites a transcript path and replay exit status; `UNKNOWN`/`FAIL` are not silently dropped |
| M6 | Routing | a route change is only made when M1–M5 hold for two repetitions and the improvement exceeds the run-to-run variance; otherwise keep the pinned route |

Because the pilot is not authorized, M1–M6 are explicitly **NOT_RUN**. The
routing decision for this session is therefore: **keep the pinned DeepSeek flash
routing; no calibration data yet.**

## 10. Versioning and change control

* This is `v1.1.0`, frozen before the final scored replay. The frozen artifact set
  is this file plus `tasks/*.json` plus `transcripts/*.jsonl`, bound by SHA-256 in
  every result (`runner.py` recomputes and records the hashes).
* Any change to a task, control, metric, split, budget or pass criterion creates
  `v1.1.0` (or later), which must be committed and frozen **before** the next
  scored run. Runs made under an older freeze keep the hash they ran with.
* Recording a transcript and replaying it are runs; discovery probes under `/tmp`
  that produced no result are not. The only discovery probes used were
  `tools/list` and short interactive schema/behaviour checks needed to name the
  shipped tools and confirm documented inputs; they are excluded from scoring and
  from this document's claims.
* Results are stored under `results/<run-id>/result.json` + `result.md`; the
  report at `docs/verification/model-routing-report.md` cites the run id and the
  transcript hashes.

### Revision history

| Version | Change | Why |
| --- | --- | --- |
| `v1.0.0` | Initial freeze (`08504a2`) | Frozen before fixture generation and the first scored replay |
| `v1.1.0` | Corrected the P01 fixture provenance row (§4) after implementation discovery; no task, control, metric, split, budget or pass criterion changed. Fixtures, transcripts and the final evidence were regenerated under this version | The shipped `examples/Arduino_LED_on_pin_13.dez` was found to be a legacy `designElectronics` v1 file that the product refuses by design, so `fixtures/projects/arduino-blink.dez` is generated through `load_example` + `save_design` instead of being copied. The v1.0.0 run is retained in git history only; this document's hash binds the final evidence |

A change to any hypothesis element (task, control, metric, split, budget, pass
criterion) still requires a new version frozen before the next scored run, as
above. The v1.1.0 edit is a provenance correction only, made before re-recording
and before the final scored replay; it does not alter any expected result.

## 11. Environment pinning

The recorded run pins the binary SHA-256 above, the host line in the header, the
protocol version `2025-06-18`, and isolated per-task data roots. The runner
records the actual binary SHA-256 at run time; if it differs from the transcript
metadata the report marks the run `binary_mismatch` (a warning, not a failure:
the benchmark must also work on a rebuilt binary, and a mismatch invalidates the
provenance claim, not the replay mechanics).
