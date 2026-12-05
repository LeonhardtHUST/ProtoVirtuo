# Acceptance fixtures (T17 early slice)

Synthetic fixtures only. They contain no user data, no credentials and no
account-specific identifiers.

## `netlist/`

Hand-authored projects for `tests/harness/netlist_oracle.py`. Native fixtures use
the `ProtoVirtuo` v4 wire shape (`resources` + `named_nets` + `junctions`); the
`content_hash` values are placeholders because the oracle is an independent
reader and does not verify resource identity.

| Fixture | Covers |
| --- | --- |
| `native-bus-contact.v4.dez` | internal buses from the definition, 15 mil pin contact, a three-wire explicit junction, 3 mil free-end contact (1.5 mil joins, 5 mil does not), scoped/global named nets and a netProp symbol winning the display name |
| `native-scoped-nets.v4.dez` | `(scope, folded name)` identity: same-scope labels join, a different local scope with the same name stays separate, global names fold, a label joins a symbol |
| `native-pcb-layers.v4.dez` | SMD pad layers, same-layer free-end contact, a top/bottom explicit `via` junction, and a rejected layer-incompatible wire binding |
| `legacy-v4-named-net.dez` | 0.9.0 label cleanup (trim/control bytes), case-folded joining, last-valid-entry-wins, and a wire-only join |
| `legacy-v1-symbol-case.dez` | 0.8.7 verbatim symbol-name matching (`GND` != `gnd`); the same file re-versioned to 4 folds the names in 0.9.0 semantics. The real product rejects the 0.8.7 partition as `LEGACY_CONNECTIVITY_UNREPRESENTABLE` |

The legacy v4 fixture is loaded by the real product during the opt-in
cross-check; it uses a custom (non-builtin) part type so the conservative legacy
override check can resolve the embedded definition.

## `fake_mcp_server.py`

A deterministic JSON-RPC-over-stdio server for the replay tests. It answers
`initialize`, `tools/list`, `tools/call` and `ping`, and follows a fault plan
from `PV_FAKE_MCP_FAULTS`:

```json
[{"match": {"ordinal": 2}, "mode": "drop_response", "times": 1}]
```

`initialize` is request ordinal 1. Modes: `drop_response`, `delay_response`,
`exit_before_response`, `duplicate_response`, `wrong_id_response`. Each fired
rule is appended to `PV_FAKE_MCP_LOG` so the replay report shows real evidence of
the injected fault. `tools/call` with `exit_now` exits with status 23.

## `replay/`

One JSONL scenario per assertion. `config` sets the deadline budget and fault
plan (handed to the fake server); steps are `request`, `tools_call` or `notify`
and each declares its expected classification.

| Scenario | Expected classification |
| --- | --- |
| `happy_path.jsonl` | all steps `ok` |
| `lost_response.jsonl` | `TIMEOUT` (dropped response) |
| `delay_timeout.jsonl` | `TIMEOUT` (answer after 1.5 s, deadline 0.4 s) |
| `kill_mid_request.jsonl` | `EARLY_EXIT` (server exits before answering) |
| `duplicate_request_id.jsonl` | second use of id 7 is `DUPLICATED_REQUEST_ID`; the session stays usable |
| `duplicate_response.jsonl` | `DUPLICATED_RESPONSE` (stray second line detected) |
| `wrong_id.jsonl` | `UNEXPECTED_ID` |
| `real_binary_smoke.jsonl` | fault-free `tools/list` + `get_design` against a real binary |
