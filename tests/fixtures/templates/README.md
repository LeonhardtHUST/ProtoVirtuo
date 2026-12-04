# T08 checkpoint and handoff

Scope: four standalone v1 assets and a proposed builtin manifest; no shared build or runtime files changed. Manifest legacy keys mirror the built-in `breadboard` size options in `src/partlib.cpp`; it is data for a trusted compiled-in mapping, not a mechanism to accept aliases from imported files.

From the worktree root, on Linux, with a private temporary build directory:

```sh
build=$(mktemp -d /tmp/pv-t08-build.XXXXXXXX)
c++ -std=c++17 -O1 -pthread -Isrc tests/fixtures/templates/checkpoint.cpp src/json.cpp src/resources/{template_model,resource_validation,resource_registry,resource_service}.cpp -o "$build/checkpoint"
python3 tests/fixtures/templates/checkpoint.py "$build/checkpoint"
```

Result: PASS: mini 170, half-plus 396, full-plus 834, HUST 2800, total 4200 ordered IDs and anchor-relative BB coordinates; buses equal in order. The harness uses production ResourceService preview and normalizeTemplate, then compares the pinned normalized projection to frozen T00 fixtures. It does not test other view geometry, rendering, export, import, or store integration.

Integration request: shared owner should embed the listed files with the existing cmake embedding mechanism, validate each through the production resource normalizer, install as immutable builtins, and implement the fixed mapping in trusted code. Preserve the existing HUST default in `src/app.cpp`; adjust normalized board placement by the transformed original anchor when converting legacy layouts. Do not trust external manifest aliases.

HUST region/address metadata is not asserted here: the original golden's pin names and graphics remain intact, but this checkpoint does not claim a separately sourced address model. Strict isolated export/re-import and GUI default behavior remain integration acceptance work.
