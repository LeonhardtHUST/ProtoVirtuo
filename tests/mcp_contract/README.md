# MCP contract and typed command service tests (T14A)

Run against a native binary built from the same checkout:

```sh
# Black-box protocol/schema contract (stdio, isolated data dirs, no network).
python3 -B tests/mcp_contract/contract.py build/designElectronics

# In-process command service + hook test. Needs a Linux Unix Makefiles build with
# CMAKE_EXPORT_COMPILE_COMMANDS=ON (it links the app objects, like the T03
# session-hook runner; it opens no SDL window and no socket).
python3 -B tests/mcp_contract/run.py build
```

`contract.py` checks the MCP layer only through the wire:

- `initialize` answers `2025-06-18` for a supported, an older and a future requested
  revision; the client's unsupported version is never echoed back as supported, and
  only the `tools` capability is declared (`listChanged: false`).
- One table lists the 23 frozen tool names. Descriptors contain only the standard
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

## CMake registration (request for the lead)

`contract.py` can be registered next to the existing MCP regression in the
`Python3_Interpreter_FOUND` block of `CMakeLists.txt`:

```cmake
      add_test(NAME pv_mcp_contract
        COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/tests/mcp_contract/contract.py" "$<TARGET_FILE:${DE_TARGET}>")
      set_tests_properties(pv_mcp_contract PROPERTIES TIMEOUT 180)
```

`run.py` stays a manual runner for the same reason as the T03 session-hook test:
it links an executable from `compile_commands.json` and
`CMakeFiles/designElectronics.dir/link.txt`, which only exist for a Unix Makefiles
build. It has no extra source files or CMake target requirements.
