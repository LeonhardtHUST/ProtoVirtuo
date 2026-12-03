# ProtoVirtuo acceptance evidence ledger

This ledger tracks the plan's A01–A19, not mere task activation. `PARTIAL` means the listed evidence exists but does not satisfy the acceptance item. `BLOCKED` identifies the stopped operation, not provider availability. `NOT RUN` records that no acceptance testcase has run. The baseline gate is tracked separately in [execution status](execution.md).

| ID | Status | Evidence and outstanding requirement |
| --- | --- | --- |
| A01 | PARTIAL | T02 is reviewed and integrated: [Actions-only YAML](../../.github/dependabot.yml) matched the plan and the [inventory](../DEPENDENCIES.md) lists all workflow refs and CI boundaries. No config rollout or real updater run. T19 owns actual updater evidence. |
| A02 | NOT RUN | Product, package, OS-entry and MCP naming migration not yet integrated. |
| A03 | PARTIAL | [T00 native probe](baseline.md) froze four legacy templates, holes and buses. New embedded definitions and HUST defaults are not verified. |
| A04 | PARTIAL | The unmerged T04 candidate validates raw JSON, missing pin coordinates and invalid bus references before PartDef conversion. [Candidate GCC tests](../../../../evidence/protovirtuo/t04-recheck-HlY5Bn/resources.log) and Clang 18 + ASan/UBSan tests in [standard](../../../../evidence/protovirtuo/t04-clang-sanitize-0mcpjG/standard/run.log) and [portable-float](../../../../evidence/protovirtuo/t04-clang-sanitize-0mcpjG/portable/run.log) modes passed on WSL2. This does not establish other-platform behavior; production template-only geometry validation still belongs to T07. |
| A05 | PARTIAL | [T00 inventory](../../tests/baseline/evidence/start-probe.json) records existing model tags/parameters. It is not electrical-description coverage or per-model simulation evidence. |
| A06 | NOT RUN | No new built-in resource export/isolated reinstall or no-unpack assertion. |
| A07 | PARTIAL | The isolated, unmerged T05 candidate passed [WSL2 storage tests](../../../../evidence/protovirtuo/t05-native-YLyvkF/ctest.log), including durable replay, no-op generations, migration conflicts, eight injected failures and interruption/reopen. The desktop build candidate `23c2e5d` repeated those assertions three times under [Clang ASan/UBSan](../../../../evidence/protovirtuo/t05-sanitize-cu2Wna/ctest.log), with no reported findings. Product startup, other platforms, and power-loss safety are not verified. |
| A08 | PARTIAL | The frozen catalog example and unmerged T04 validator exercise exact closure, conflicts, and all-or-nothing planning. The isolated T05 runner verifies native publication and recovery of complete generations; no integrated product bundle import or T11 UI/MCP evidence yet. |
| A09 | NOT RUN | The assembly sample is provisional. Real graph closure, buses, explicit junctions and ports are unverified. |
| A10 | NOT RUN | No two-instance, three-view, local-net isolation or single-undo test. |
| A11 | NOT RUN | No resource manager UI or failure/conflict interaction test. |
| A12 | NOT RUN | Existing stdio and synthetic attach regressions do not verify equivalent new product features over ordinary GUI/live MCP. |
| A13 | PARTIAL | [T03 regression](../../tests/mcp_regression_cases/README.md) checks rejection without document or cursor changes and fake editor hooks/attach. Lost-response replay and durable receipts remain T14/T17. |
| A14 | PARTIAL | T03 tests the existing cache counter across successful replacement. Bound instance/epoch, operation CAS and save-path guarantees are not implemented or verified. |
| A15 | PARTIAL | [T00](baseline.md) exercised legacy v1–v4 inputs. The [old-reader GND oracle](../../tests/contracts/check_legacy_named_net.py) confirms that simply dropping v4 labels disconnects the unwired resistor pin and ground symbol. The new ProtoVirtuo reader/writer and persistent-directory migration remain unverified. |
| A16 | NOT RUN | Host Headless capability was observed; no product Web storage, reload, quota or flush test ran. |
| A17 | PARTIAL | Native WSL2 integration build `f5c7720` with the baseline libcurl/SDL configuration passed all nine [native commands](../../../../evidence/protovirtuo/t03-https-qrp11N/exit-summary.log), including the loopback GitHub mock, and [CTest 3/3](../../../../evidence/protovirtuo/t03-https-qrp11N/ctest.log). [ngspice](../../../../evidence/protovirtuo/t03-https-qrp11N/spice-xcheck.md): 12 OK, 1 WARN, 0 BAD/errors under the existing threshold. Other CI platforms and new product oracles remain unverified. |
| A18 | NOT RUN | Exact delegated routes were recorded; the paired Harness pilot and costs were not measured. |
| A19 | PARTIAL | [Headless workflow](../HEADLESS_GUI_TESTING.md) is in the branch and four final-build native WSL2/Xvfb screenshots passed with actual X11 and SDL software rendering; this is rendering-only evidence. Real UI events, isolated ordinary GUI/live, Web persistence, and release-platform evidence are still required. |

## Resume points

1. **T01:** Frozen after the approved examples, independent review and reported consumer clarification. The [fixture checker](../../tests/contracts/check_examples.py) and old GND oracle pass; neither is a new production parser or transaction test.
2. **T04:** Independent source review signed off on the final numeric-name correction `f9a2773`; it is not in staged product build `37852eb`. The older cherry-pick was cancelled, not timed out, and must not be replayed. Resume with an authorized combined candidate, verify the assembled diff and run product CTest and classic headless regression before merging. T06 and T07 wait for T04 integration.
3. **T05:** Storage and desktop linkage are reviewed and tested, but still isolated. Once compatible T04 code is landed, rerun the staged CTest against that exact revision. Real GUI bootstrap must establish the storage path before the classic installed-model scan, without changing config/autosave/history/live location semantics or implicitly reading the real legacy directory on explicit test-root starts. Screenshot/viewer invocations and attach-only MCP must not perform ordinary startup migration. Test normal startup, explicit-root startup and pending-cutover rejection independently; the isolated transaction runner is not a substitute.
4. **T19:** The reviewed T02 configuration is integrated locally; actual updater evidence still requires an authorized downstream run. No rollout happened in T02.

No remote rename, push, tag, updater activation or release is authorized by this ledger.
