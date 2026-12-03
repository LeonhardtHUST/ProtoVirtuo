# MCP input and edit-hook regressions (T03)

Run against a native binary already built from the same checkout:

```sh
python3 tests/mcp_regression_cases/standalone.py build/designElectronics
python3 -B tests/mcp_regression_cases/late_attach.py build/designElectronics
```

`standalone.py` (also registered as `pv_mcp_standalone_regression` when Python is available) uses stdio with `--standalone` and a synthetic project. It checks that valid part/pin aliases and rotations still work, invalid calls return an error, readback is unchanged after every rejection, and rejected transformed geometry leaves the next placement cursor and object ID unchanged. `late_attach.py` starts its own loopback fake peer and publishes a synthetic record in an isolated instance directory. It checks that failed requests and listing examples leave late attach eligible, while a successful edit retains the self-contained design. It does not connect to a real editor.

For the in-process session-hook test, build on Linux with Unix Makefiles and `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, then run:

```sh
python3 -B tests/mcp_regression_cases/run_session_hooks.py build
```

The hook test links against the application's existing build objects, without opening SDL or a network socket. It checks document/undo-hook state after rejection and verifies that repeated successful replacement advances the legacy cache revision. It does not establish real GUI undo, atomic file replacement, durable operation receipts, or live-bridge behavior.
