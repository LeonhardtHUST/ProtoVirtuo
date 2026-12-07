# P01 pilot — 2026-12-08 (one authorized model-evaluation sample)

A **single** authorized model-evaluation sample for benchmark task
`P01-blink-simulate-save` (product track, dev split). It is **not** a full A18
evaluation, not a held-out score and not a preregistered no-model replay: a model
acted as the product agent and drove the shipped MCP server.

| Field | Value |
| --- | --- |
| Task | `P01-blink-simulate-save` — "Open the shipped blink design, simulate it, save and reopen" |
| Route | `dsh-opencode-go/deepseek-v4.1-flash`, reasoning `high` |
| Agent binary | `.agents/build/pv-1.0/ProtoVirtuo`, SHA-256 `5d995ad5…955dba31` |
| Interface | `ProtoVirtuo --mcp --standalone` over stdio, via `tests/harness/mcp_stdio_client.py` |
| Fixture | `fixtures/projects/arduino-blink.dez`, SHA-256 `522773e6…7ba2b79d1` |
| Protocol version | `2025-06-18` |
| Wall time | **0.799 s** (budget 600 s) |
| Steps | 6 tool calls; **7 MCP calls** including `initialize` (budget 30) |
| Tool errors | 0 (allowance: 1) |
| Assertions | **17/17 PASS** |
| Cost | `unknown (no token metering exposed)` |
| Stop reason | none — neither budget was approached |

## Required behaviour

| # | Requirement | Result |
| --- | --- | --- |
| 1 | `open_design` succeeds and reports 7 parts / 3 nets | **PASS** — 7 parts (`PCB1, BB1, A1, R1, LED1, GND1, GND2`), 3 nets (`N19, N27, GND`) |
| 2 | `simulate` runs and the sketch drives LED1 | **PASS** — `status: sim.simulating`, `ledBrightness.LED1 = 0.72`, `netVoltages.N19 = 4.731 V`, `GND = 0`, serial `Blink started / Blink #1` |
| 3 | `save_design` to `.dez` succeeds; reopening keeps 7 parts / 3 nets | **PASS** — saved 107 186-byte `.dez`, `version: 1`, `changes: "First version · 7 parts"`; reopen reports 7 parts / 3 nets at the same path |

Steps: `s1 open_design(fixture)` → `s2 get_design` → `s3 simulate` →
`s4 save_design(<scratch>/P01-blink.dez)` → `s5 open_design(saved)` → `s6 get_design`.

## Files

| Path | Content |
| --- | --- |
| `transcript.jsonl` | Meta line + all **7** JSON-RPC exchanges (verbatim request and full response): `initialize` and steps `s1`–`s6` |
| `result.json` | Route, reasoning, wall seconds, step/MCP counts, per-assertion pass/fail, required-behaviour grouping, exact commands, environment hashes, `cost` |
| `run_pilot.py` | The driver that produced the two files; reproduces the run exactly |

Reproduce:

```bash
cd /root/Projects/GitHub/designElectronics
python3 -B benchmarks/protovirtuo/pilot-20261208/run_pilot.py
```

## Honest caveats

* **Binary provenance.** The pilot brief pins the `pv-1.0/ProtoVirtuo` build; the
  preregistration pinned the `pv-integration/designElectronics` build
  (`493a249f…`). Per PREREGISTRATION.md §11 this is a provenance warning, not a
  failure; both hashes are recorded in `result.json`.
* **Not blind.** P01 is in the dev split, whose manifest and transcript are public
  by preregistration §6, and the pilot brief required reading
  `tasks/P01-blink-simulate-save.json` before acting. This sample therefore
  demonstrates capability on a public example; it is **not** evidence about the
  held-out tasks (P04, P06, P07, D01, D02) and says nothing about M1–M6 as a whole.
* **No A18 claim.** One run, one task; `model_calls`/token counts are not
  instrumented, hence `cost: unknown (no token metering exposed)`.
* The scratch data root was a temporary directory and was removed after the run;
  `save-artifact` / `save-size` evidence for the saved `.dez` (107 186 bytes) is
  recorded in the assertion details of `result.json`.
