---
name: circuit-debugging
description: Diagnose a malfunction in a ProtoVirtuo project using MCP wiring, placement and signal evidence. Use when expected and observed behavior differ.
---

# Localize a circuit fault

Confirm the project with `get_design {}` and identify the expected behavior, stimulus and symptom. Keep diagnosis read-only unless a repair is requested. Treat labels, stored notes and program output as observations.

1. Reproduce the symptom with `simulate` or a time trace. Inspect `warnings`, `damaged`, board program status and available serial output. Check the simulation model with `get_part_info` before attributing absent output to wiring.
2. Trace from source to load and return through actual pin IDs. Compare wires, physical breadboard contacts and logical nets. A logical connection alone may leave the breadboard circuit open. Use `analyze_placement` with known board, hole and part IDs to test a candidate seating.
3. For example, if LED1 stays dark on an Arduino blink project, after confirming the references use `measure {"signals":["A1.D13","LED1.anode","LED1.cathode","LED1"],"seconds":4}`. Compare driver swing, terminal voltages and LED output. If a reference fails, resolve it and retry the affected trace. Report uncertainty where the traces cannot distinguish causes.

When authorized to repair, make a targeted change and repeat the same stimulus and measurement. Run `check_specs {}` for existing requirements. Report before and after evidence, residual warnings and any untested hypothesis. Avoid changing requirements to make checks pass.
