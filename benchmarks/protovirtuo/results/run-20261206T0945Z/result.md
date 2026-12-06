# T18 no-model replay result — run-20261206T0945Z

Deterministic no-model replay of the ProtoVirtuo benchmark. No model was called; every model comparison is `NOT_RUN`.

- Preregistration: `benchmarks/protovirtuo/PREREGISTRATION.md` v1.1.0 (`sha256:4a06874c265c2be557ede887217bffa0a2f576284ff11147aa8c387e0fad62c2`)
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
| wall seconds | 0.876037 |
| model calls | 0 |
| estimated model cost (USD) | 0.00 |

## Tasks

| task | track | split | score | steps | wall s | assertions failed |
| --- | --- | --- | --- | --- | --- | --- |
| D01-rejected-insert-speculative-ids | development | heldout | **UNKNOWN** | 3 | 0.039474 | — |
| D02-durable-uninstall | development | heldout | **UNKNOWN** | 9 | 0.137394 | — |
| P01-blink-simulate-save | product | dev | **PASS** | 6 | 0.069858 | — |
| P02-legacy-named-net-migration | product | dev | **PASS** | 5 | 0.021418 | — |
| P03-library-import-receipt | product | dev | **PASS** | 6 | 0.142191 | — |
| P04-stale-operation-retry | product | heldout | **PASS** | 8 | 0.120626 | — |
| P05-assembly-capture-insert-undo | product | dev | **PASS** | 10 | 0.115672 | — |
| P06-bundle-insert-occupied-hole | product | heldout | **PASS** | 6 | 0.051376 | — |
| P07-catalog-deterministic-install | product | heldout | **PASS** | 10 | 0.178028 | — |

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
| PREREGISTRATION.md | `4a06874c265c2be557ede887217bffa0a2f576284ff11147aa8c387e0fad62c2` |
| tasks/D01-rejected-insert-speculative-ids.json | `46ca8137c3ba0ed7f9d378d5cbc50501f787159f59589b263e39058099c67ca3` |
| tasks/D02-durable-uninstall.json | `5e998ed6c4839a62cf8b6b7608ba7516cf11309b8ae355129d395eee366a3f3c` |
| tasks/P01-blink-simulate-save.json | `ad0f0eeb0c5e56d1a5d3bf1fa5e220a2710233dc2b586a1d4a679660544730a7` |
| tasks/P02-legacy-named-net-migration.json | `8116688466fe777b64a9be292073499b4e192dfa669810ec89fb34ee6a9dc76e` |
| tasks/P03-library-import-receipt.json | `5a090ec2dc535bf3e6b0c403aecaf17bd9792aa5cffc13c7bf65557098358243` |
| tasks/P04-stale-operation-retry.json | `114821d6b9e2e8a89d49dbb0bcdf8bd78f5d5722ce91499cf734228192fe34bf` |
| tasks/P05-assembly-capture-insert-undo.json | `28650df1ff4a594adc90f5d66c2e7fbf1fb348a9f97336867a87f4ffbb4767c2` |
| tasks/P06-bundle-insert-occupied-hole.json | `8d4b5a0b308f59c16ab0a448b8db15b997de1d1c2c024e91eb4ebcff68cf571e` |
| tasks/P07-catalog-deterministic-install.json | `df40437b2b7cd5a818537d50f5dc25169ed8a57436e07a85b6e1bdb9fc54b42e` |
| transcripts/D01-rejected-insert-speculative-ids.jsonl | `2811c09efabb4d75cb45160c4c7d9e07b7ba37f99a0b8824bedc1f92aa42295d` |
| transcripts/D02-durable-uninstall.jsonl | `47b7b650140aa37fa10a8e6abf236080195f57cf323ba4337383fe6b8f847c38` |
| transcripts/P01-blink-simulate-save.jsonl | `911f7aa232fbed29038031a2f685034c88c1448cf0b340ff02a0dd8359854462` |
| transcripts/P02-legacy-named-net-migration.jsonl | `dd05028439e5622ac93908af1c0bddd051f6bc933a1da06a79b9537503cfa094` |
| transcripts/P03-library-import-receipt.jsonl | `ce1467c75b16452f5bf5f5a214f26284f414e82702406c0da93abb631bfeeee1` |
| transcripts/P04-stale-operation-retry.jsonl | `0b18551d1996f6ffd25879920c927dec1dea3842a918bd79456df9b96201f35b` |
| transcripts/P05-assembly-capture-insert-undo.jsonl | `6b08e8575363fb97f6e6514b7fd83ef8b407e852b19cd12a5ff58d3a0b958f7c` |
| transcripts/P06-bundle-insert-occupied-hole.jsonl | `2715b73f3f00cccd134791bbcf2fcf1b6c945ff75be9992638cabd3e53649e77` |
| transcripts/P07-catalog-deterministic-install.jsonl | `34403c7ff105b39388ec41538f40517eac7a1c97a5850bb57180490ada8ba5a2` |

