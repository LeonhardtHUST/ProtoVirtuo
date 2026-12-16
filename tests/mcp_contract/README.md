# MCP contract and typed command service tests (T14A)

Run against a native binary built from the same checkout:

```sh
# Black-box protocol/schema contract (stdio, isolated data dirs, no network).
python3 -B tests/mcp_contract/contract.py build/ProtoVirtuo
python3 -B tests/mcp_contract/discovery.py build/ProtoVirtuo

# All native end-to-end scenarios, including loopback transport on Python 3.10+.
ctest --test-dir build -L e2e --no-tests=error --output-on-failure
xvfb-run -a -s '-screen 0 1440x960x24 -dpi 96 -nolisten tcp' python3 -B tests/mcp_contract/bench.py build/ProtoVirtuo --live

# Normal GUI, separate X11 display, live tool calls and real Ctrl+Z.
xvfb-run -a -s '-screen 0 1440x960x24 -dpi 96 -nolisten tcp' python3 -B tests/mcp_contract/live_parity.py build/ProtoVirtuo --undo

# In-process command service + hook test. Needs a Linux Unix Makefiles build with
# CMAKE_EXPORT_COMPILE_COMMANDS=ON (it links the app objects, like the T03
# session-hook runner; it opens no SDL window and no socket).
python3 -B tests/mcp_contract/run.py build
```

`pv_mcp_vep` builds a project with both virtual parts, reads the drill and copper files from the exported Gerber ZIP, then checks the BOM and netlist after reopening the project. It tests how the same circuit behaves with and without a driver. `pv_vep_transport` runs the SDK and gateway against real solver processes. Use `-L e2e -LE loopback` for the offline subset.

`pv_mcp_contract` reopens a board with a hand-placed bend. It reads the saved paths before and after opting in to reroute manual wires. The command service test checks the internal hooks, revision counters and connectivity partitions.

`pv_mcp_bench_e2e` drives the native executable through stdio. It checks default wire styles, a loaded supply in CV and CC, ripple and reverse drive, then rewires the same project, saves and reopens it, and measures two scope channels, triggering and arbitrary waveforms. The electrical suite retains solver timing, protection latches and invalid input tests. The optional `--live` run also checks a real GUI clock and frozen samples through the same isolated attachment fixture as `live_parity.py`.

`contract.py` checks the MCP layer only through the wire:

- `initialize` answers `2025-06-18` for a supported, an older and a future requested
  revision; the client's unsupported version is never echoed back as supported, and
  the `tools` and `prompts` capabilities are declared (`listChanged: false`).
- One table lists all tools including the 23 frozen names. Descriptors contain only the standard
  `name`/`description`/`inputSchema`/`outputSchema`/`annotations` fields; internal
  effect traits, handlers and legacy markers never leak into `tools/list`.
- Every input schema is enforced at runtime: required fields, types, `enum`,
  `uniqueItems`, exclusive import sources and unknown fields are rejected instead
  of being coerced to defaults.
- Successful calls keep their legacy `content[0].text` JSON shape (checked against
  a frozen allowed-fields table) and add the same value as `structuredContent`,
  which is validated against the declared `outputSchema` by an independent oracle.
- Error layering: malformed JSON is `-32700`, an invalid envelope `-32600`, an
  unknown method `-32601`, invalid initialize/list parameters `-32602`, and a
  legitimate domain failure is a tool result with `isError: true` plus structured
  `issues` (code/severity/pointer/message). No response is sent for a notification.
- Every rejection leaves the design unchanged.
- `PV_MCP_PROTOCOL_ERRORS=strict` switches unknown tools and invalid tool arguments
  to JSON-RPC `-32602` with an argument pointer. The default mode keeps the legacy
  tool-result channel because `tests/mcp_regression_cases/standalone.py` (T03)
  freezes that wording; the strict mode is the target wire contract once that
  oracle is migrated.

`run.py` checks the typed command service and the MCP session hooks without a GUI:
an applied edit advances the live revision once and fires begin/after; a repeated
edit is a successful no-op that fires no hook and advances no revision; a domain
rejection never reaches the command service; a stale epoch/revision binding and a
throwing staging callback are rejected without touching the document; a replacement
starts a new epoch at revision 0 and fires begin/after/replaced in order. The
`McpSession::onCommand` observer sees exactly one event per attempt, including
no-op, stale and rejected ones.

## Capability discovery

`discovery.py` compares every packaged prompt with its source, checks example
arguments against live tool schemas and exercises result-dependent tips with
the feature on and off. CTest registers it as `pv_mcp_discovery`.
`live_parity.py` checks the same recovery guidance and issue payload across
standalone and attached modes, validates a real PNG from `look`, and verifies
that the subsequent invalid request cannot reuse that image.
