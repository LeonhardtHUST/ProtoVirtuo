# Benchmark fixtures

Frozen inputs for the T18 no-model replay. Generate them once with the shipped
binary (never while scoring):

```bash
PV_TEST_BINARY=/path/to/designElectronics \
  python3 -B benchmarks/protovirtuo/tools/make_fixtures.py
```

`provenance.json` records the generating binary's SHA-256 and the SHA-256 of every
fixture. The fixtures contain synthetic designs and builtin part definitions
only — no user data, credentials, MCP tokens or account identifiers.

| Fixture | Source |
| --- | --- |
| `projects/arduino-blink.dez` | `load_example(name="Arduino LED on pin 13")` + `save_design`. The shipped `examples/Arduino_LED_on_pin_13.dez` is a legacy `designElectronics` v1 file that the product refuses by design (`AMBIGUOUS_LEGACY_OVERRIDE`), so the native v4 form is captured through the documented loader instead. |
| `projects/blink-on-breadboard.dez` | `new_design` → `add_part` ×3 (breadboard, resistor, led) → `place_on_breadboard` ×2 (R1 at `e10`, LED1 anode at `e13`) → `connect` → `save_design`. |
| `projects/legacy-named-net.dez` | Byte copy of `tests/fixtures/acceptance/netlist/legacy-v4-named-net.dez` (synthetic legacy named-net fixture from T17). |
| `components/led.dezpart`, `components/resistor.dezpart` | `export_part_model(type=led|resistor)` — legacy-compatible descriptors accepted on the documented compatibility path. |
| `components/led-alt.dezpart` | The exported `led` descriptor with `meta.name` changed, so it has the same logical id but a different content hash; used for the inactive-install/uninstall conflict path. |
| `bundles/blink-unit.pvbundle` | `assembly_bundle_capture` of `R1`+`LED1` on `blink-on-breadboard.dez`; the file is the exact canonical `bundle_content` bytes (no trailing newline). |
