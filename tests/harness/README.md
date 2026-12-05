# Shared test harness (T17 early slice)

Reusable, independent pieces for the T17 harness. Nothing here links product
code; the modules parse documented payloads and drive the product only through
its existing stdio MCP entry point when an opt-in cross-check is enabled.

## `netlist_oracle.py`

An independent conductor-partition oracle. It applies the rules documented in
[`docs/contracts/v1.md`](../../docs/contracts/v1.md) directly (explicit wires,
junctions, definition buses, 15 mil pin contact, 3 mil free-end contact, PCB
layer rules, scoped named nets) and diffs the result against a product payload.

```bash
# Oracle on a native or legacy .dez project, compared with a get_design payload
python3 -B tests/harness/netlist_oracle.py \
    --project tests/fixtures/acceptance/netlist/native-bus-contact.v4.dez \
    --get-design /tmp/get_design.json --json

# ... or against an export netlist (XML or the MCP JSON wrapper)
python3 -B tests/harness/netlist_oracle.py --project project.dez --netlist netlist.xml
```

Exit codes: `0` matched, `1` differences, `2` malformed/unresolvable input,
`3` unverifiable (the source does not document enough rules — for example a bare
`get_design` payload, which has no pin geometry, wire points, junctions or net
labels).

The diff reports `merged` (product joins conductors the oracle keeps apart),
`split` (one oracle conductor spread over several product nets), `missing`
(conductor absent from the payload), `added` (payload net the oracle cannot
explain) and `omitted` (one-pin conductors both payloads omit by contract).
Rows are sorted by stable conductor key, so repeated runs are byte-identical.

## `mcp_replay.py`

JSONL scenario replay with deterministic fault injection around the bounded
stdio client (`mcp_stdio_client.py`, reused unchanged except that it is imported;
see provenance below).

```bash
python3 -B tests/harness/mcp_replay.py \
    --exe tests/fixtures/acceptance/fake_mcp_server.py \
    --scenario tests/fixtures/acceptance/replay/lost_response.jsonl \
    --out /tmp/report.json
```

`lost_response`, `delay_timeout`, `kill_mid_request`, `duplicate_request_id`,
`duplicate_response` and `wrong_id` each assert the expected classification
(`TIMEOUT`, `EARLY_EXIT`, `DUPLICATED_REQUEST_ID`, `DUPLICATED_RESPONSE`,
`UNEXPECTED_ID`) while the scenario budget guarantees the runner cannot hang.
On a terminal fault the server process group is reclaimed explicitly and the
report records `process_reclaimed`.

The same runner drives a real binary with the fault-free
`real_binary_smoke.jsonl` scenario.

## Running the tests

```bash
# Synthetic unit tests (no product binary, no user data)
python3 -B -m unittest discover -s tests/harness -p 'test_netlist_oracle.py' -v
python3 -B -m unittest discover -s tests/harness -p 'test_mcp_replay.py' -v

# Opt-in real-binary cross-check (never builds the product)
PV_TEST_BINARY=/path/to/designElectronics \
  python3 -B -m unittest discover -s tests/harness -p 'test_netlist_oracle.py' -v
PV_TEST_BINARY=/path/to/designElectronics \
  python3 -B -m unittest discover -s tests/harness -p 'test_mcp_replay.py' -v
```

The cross-check builds a synthetic design over stdio MCP, saves it, and compares
the oracle's partition with both `get_design` and the exported netlist; it also
opens the checked-in legacy fixture (0.9.0 named nets) and checks that the 0.8.7
symbol-case partition is rejected as `LEGACY_CONNECTIVITY_UNREPRESENTABLE`.

## Provenance

`mcp_stdio_client.py` is the bounded stdio client from the parallel T17 slice
commit `77fb27a` ("Add bounded MCP stdio client and replay harness",
`work/pv-t17-harness`). It is imported verbatim here because this branch is based
on `d08a300`, which predates it; the replay layer must not grow a second process
plumbing implementation.
