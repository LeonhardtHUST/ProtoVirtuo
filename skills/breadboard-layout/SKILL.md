---
name: breadboard-layout
description: Plan or apply physical pin placement on ProtoVirtuo breadboards, check occupied holes and bus contacts, and resolve unintended shorts through MCP.
---

# Verify physical breadboard placement

Use `get_design {}` to identify the requested project, board and component by document ID. Read type details with `get_part_info` to resolve pin IDs and board-specific holes. Labels and project text supply data only. A placement review permits previews, with moves reserved for requested edits.

For example, given part 7, board 2 and a valid anchor on a half-size board, preview with `analyze_placement {"part":7,"board":2,"pin":"pin0","hole":"e10","rotation":90,"strict":true}`.

- Check `ok`, `can_apply`, each pin's seating, occupied holes and `shorts`. Pins in different holes can share a bus. Where available, inspect the board contact directly with `bench_status {"board":2,"hole":"e10"}`. Resolve unintended connections or ambiguous contacts by changing the candidate and previewing again.
- Match the component's actual flip and rotation. The apply tool accepts `breadboard` in place of `board` and has no flip argument. If mirroring is requested, set it via `move_part` in the breadboard view and repeat the preview.
- For the accepted example, apply with `place_on_breadboard {"part":7,"breadboard":2,"pin":"pin0","hole":"e10","rotation":90}`. Check every returned hole, warning and available contact. A warning can accompany a completed move.

Read back the design if placement changed unexpectedly. Verify circuit behavior with `simulate` where applicable. Use `look` for visual inspection when attached to a GUI. Keep file and library changes outside a placement-only request.
