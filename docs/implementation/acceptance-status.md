# ProtoVirtuo acceptance evidence ledger

This ledger tracks the plan's A01–A19, not mere task activation. `PARTIAL` means the listed evidence exists but does not satisfy the acceptance item. `BLOCKED` identifies the stopped operation, not provider availability. `NOT RUN` records that no acceptance testcase has run. The baseline gate is tracked separately in [execution status](execution.md).

| ID | Status | Evidence and outstanding requirement |
| --- | --- | --- |
| A01 | PARTIAL | T02 is reviewed and integrated: [Actions-only YAML](../../.github/dependabot.yml) matched the plan and the [inventory](../DEPENDENCIES.md) lists all workflow refs and CI boundaries. No config rollout or real updater run. T19 owns actual updater evidence. |
| A02 | NOT RUN | Product, package, OS-entry and MCP naming migration not yet integrated. |
| A03 | PARTIAL | [T00 native probe](baseline.md) froze four legacy templates, holes and buses. New embedded definitions and HUST defaults are not verified. |
| A04 | NOT RUN | Draft contract has raw geometry and bus rules; no new resource validator exists to exercise them. |
| A05 | PARTIAL | [T00 inventory](../../tests/baseline/evidence/start-probe.json) records existing model tags/parameters. It is not electrical-description coverage or per-model simulation evidence. |
| A06 | NOT RUN | No new built-in resource export/isolated reinstall or no-unpack assertion. |
| A07 | NOT RUN | No new DataRoot transaction, rollback, conflict, or restart test. |
| A08 | NOT RUN | The catalog sample is a provisional shape/reference fixture, not a product import test. |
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

1. **T01:** Get a non-cancelled review for regenerating the revised shape/hash/receipt fixtures. The separate legacy GND oracle now runs; the previously committed sample checker still verifies the provisional examples, not the revised format. Verify the new vectors and close consumer review before freezing.
2. **T04/T05:** Separate parser/registry and storage leases start in parallel after T01; T06 additionally needs T04. Consumer consultations are read-only and do not authorize early implementation.
3. **T19:** The reviewed T02 configuration is integrated locally; actual updater evidence still requires an authorized downstream run. No rollout happened in T02.

No remote rename, push, tag, updater activation or release is authorized by this ledger.
