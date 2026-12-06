# T18 no-model replay result — run-20261206T0945Z

Deterministic no-model replay of the ProtoVirtuo benchmark. No model was called; every model comparison is `NOT_RUN`.

- Preregistration: `benchmarks/protovirtuo/PREREGISTRATION.md` v1.0.0 (`sha256:c42a7305a87fca476801542c28ea9275a92d3fe70acc2511b90489f7f8b27215`)
- Product binary: `/root/Projects/GitHub/designElectronics/.agents/build/pv-integration/designElectronics` (`sha256:493a249f5e989845…`)
- Host: Linux 6.18.58.1-microsoft-standard-WSL2 x86_64 (Python 3.12.3)
- Repeats: 2 (identical score vectors: true)
- Verdict: **OK**

## Summary

| metric | value |
| --- | --- |
| tasks | 9 |
| pass / fail / unknown | 7 / 0 / 2 |
| pass rate (PASS/(PASS+FAIL)) | 1.0 |
| unknown rate | 0.222222 |
| adversarial control failures | none |
| wall seconds | 0.969666 |
| model calls | 0 |
| estimated model cost (USD) | 0.00 |

## Tasks

| task | track | split | score | steps | wall s | assertions failed |
| --- | --- | --- | --- | --- | --- | --- |
| D01-rejected-insert-speculative-ids | development | heldout | **UNKNOWN** | 3 | 0.037533 | — |
| D02-durable-uninstall | development | heldout | **UNKNOWN** | 9 | 0.170145 | — |
| P01-blink-simulate-save | product | dev | **PASS** | 6 | 0.089971 | — |
| P02-legacy-named-net-migration | product | dev | **PASS** | 5 | 0.028825 | — |
| P03-library-import-receipt | product | dev | **PASS** | 6 | 0.11793 | — |
| P04-stale-operation-retry | product | heldout | **PASS** | 8 | 0.123855 | — |
| P05-assembly-capture-insert-undo | product | dev | **PASS** | 10 | 0.139288 | — |
| P06-bundle-insert-occupied-hole | product | heldout | **PASS** | 6 | 0.087675 | — |
| P07-catalog-deterministic-install | product | heldout | **PASS** | 10 | 0.174444 | — |

## Unknown (no model run authorized)

| task | reason | precondition | acceptance |
| --- | --- | --- | --- |
| D01-rejected-insert-speculative-ids | `NO_MODEL_EXECUTION_AUTHORIZED` | PASS | `UNKNOWN` |
| D02-durable-uninstall | `NO_MODEL_EXECUTION_AUTHORIZED` | PASS | `UNKNOWN` |

These development tasks reproduce the recorded defect (precondition `PASS`) and define the post-fix acceptance assertions, but the fix requires a model-run build. Reason: **no separate budget authorization for this session; the AU reference is already far exceeded**.

## Repetitions

| repeat | fingerprint | scores |
| --- | --- | --- |
| 1 | `04ffaef7a457340d…` | D01-rejected-insert-speculative-ids=UNKNOWN, D02-durable-uninstall=UNKNOWN, P01-blink-simulate-save=PASS, P02-legacy-named-net-migration=PASS, P03-library-import-receipt=PASS, P04-stale-operation-retry=PASS, P05-assembly-capture-insert-undo=PASS, P06-bundle-insert-occupied-hole=PASS, P07-catalog-deterministic-install=PASS |
| 2 | `04ffaef7a457340d…` | D01-rejected-insert-speculative-ids=UNKNOWN, D02-durable-uninstall=UNKNOWN, P01-blink-simulate-save=PASS, P02-legacy-named-net-migration=PASS, P03-library-import-receipt=PASS, P04-stale-operation-retry=PASS, P05-assembly-capture-insert-undo=PASS, P06-bundle-insert-occupied-hole=PASS, P07-catalog-deterministic-install=PASS |

## Frozen artifacts

| artifact | sha256 |
| --- | --- |
| PREREGISTRATION.md | `c42a7305a87fca476801542c28ea9275a92d3fe70acc2511b90489f7f8b27215` |
| tasks/D01-rejected-insert-speculative-ids.json | `46ca8137c3ba0ed7f9d378d5cbc50501f787159f59589b263e39058099c67ca3` |
| tasks/D02-durable-uninstall.json | `5e998ed6c4839a62cf8b6b7608ba7516cf11309b8ae355129d395eee366a3f3c` |
| tasks/P01-blink-simulate-save.json | `ad0f0eeb0c5e56d1a5d3bf1fa5e220a2710233dc2b586a1d4a679660544730a7` |
| tasks/P02-legacy-named-net-migration.json | `8116688466fe777b64a9be292073499b4e192dfa669810ec89fb34ee6a9dc76e` |
| tasks/P03-library-import-receipt.json | `5a090ec2dc535bf3e6b0c403aecaf17bd9792aa5cffc13c7bf65557098358243` |
| tasks/P04-stale-operation-retry.json | `114821d6b9e2e8a89d49dbb0bcdf8bd78f5d5722ce91499cf734228192fe34bf` |
| tasks/P05-assembly-capture-insert-undo.json | `28650df1ff4a594adc90f5d66c2e7fbf1fb348a9f97336867a87f4ffbb4767c2` |
| tasks/P06-bundle-insert-occupied-hole.json | `8d4b5a0b308f59c16ab0a448b8db15b997de1d1c2c024e91eb4ebcff68cf571e` |
| tasks/P07-catalog-deterministic-install.json | `df40437b2b7cd5a818537d50f5dc25169ed8a57436e07a85b6e1bdb9fc54b42e` |
| transcripts/D01-rejected-insert-speculative-ids.jsonl | `c27cd7581aaf91f344bff7541e8675afe0ceeac52307efa49a726e1b47df6e8e` |
| transcripts/D02-durable-uninstall.jsonl | `71091d52b2d8cd50aaccb1ab30eeefbd10703befd28098132fbc4dfbeb8db4fb` |
| transcripts/P01-blink-simulate-save.jsonl | `37f6ec59917364424058919bd7d041663ab62772b88af35fdf628246f9f7e0bd` |
| transcripts/P02-legacy-named-net-migration.jsonl | `70e8154b4140c85ab5c62249437521a36187138f0e123c5c8388806a255a4d50` |
| transcripts/P03-library-import-receipt.jsonl | `739e61a5e199eda6ae2941a51e2ba98d1b4846a10654dd2e41c2334257ca5287` |
| transcripts/P04-stale-operation-retry.jsonl | `83b205470ed4fc63cff293cb5f5b60030aee4b2ac915e49f59491c832c0218aa` |
| transcripts/P05-assembly-capture-insert-undo.jsonl | `e8b752a98d7ae0866ac21ab94c7264f1a495bface90e6ac86a13293aae148a4f` |
| transcripts/P06-bundle-insert-occupied-hole.jsonl | `7782c57b82ca61486e7dd4993182be1cac0359d1d5c3aaf8be5b3f207e001433` |
| transcripts/P07-catalog-deterministic-install.jsonl | `40519186b87f26207c7da2978bf2310f13e003e5da683fd81d6f426fd0a3c004` |

