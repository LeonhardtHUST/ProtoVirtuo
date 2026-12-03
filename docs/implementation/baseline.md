# ProtoVirtuo T00 executable baseline

This capture freezes the legacy implementation and the integration starting point separately. It does not award T00/G0 or certify later interaction or migration work.

## Source identity and delta

| Role | Commit | Use |
|---|---|---|
| Exact plan reference | `33b41b0390688feb07590ef6b6b91cda4725ce13` | 0.8.7 legacy producer / runtime. Initially absent locally; lead retrieved the exact object. |
| Verified remote-tracking release / merge-base | `58f52d8a0264c460671fbccbaca7b1526bfcf22f` | 0.8.7 corroboration. The plan side changes only the root README relative to this merge-base. |
| Starting integration source / worker base | `3acc9296232945c4ee71075cb9d441e26dd25fad` | 0.9.0 behavior, not a rollback target. |

Starting HEAD has three commits not in the 0.8.7 release: `44e6adf` (named nets, breadboard auto-wiring, return-path analysis; version 4 adds `netLabels` while unlabelled saves still emit v3), `f456c8a` (multi-selection/pin actions), and `3acc929` (LCEDA Pro shortcuts / inspector rotation). The legacy generator and catalogue sources are unchanged across these commits. The checkout was not reset, and the original Windows MSVC build and SDK were inspected but not run or modified. The local raw environment and Git delta log is not part of the fixture set.

## Fixtures and coverage

- [Native test probe](../../tests/baseline/probe.cpp) calls the original `Document`, `getPartDef`, `partDefToJson`, `Connectivity`, and `partLibrary`. [The linker helper](../../tests/baseline/link_probe.py) reuses unchanged CMake objects, replacing only the app entry-point object in a separate executable. Golden definition bytes retain ordered pin names/positions, bus membership, graphics, and the other serialized definition fields. The probe separately asserts that each hole appears in exactly one bus, every bus maps to exactly one unique connectivity net, and that no hole is left out. Effective join count is `holes − isolated board nets`; these are not user-drawn wires. Hole count means electrical breadboard pins, not decorative mounting circles.
- [v1 LED project](../../tests/baseline/projects/v1-led.dez) is the checked-in example copied without edits from `7d8ad27ed26f7b46d82ed723cfdbc3a819ea75e5`. [v2 project](../../tests/baseline/projects/v2-annotations.dez) is a synthetic v2-shaped back-version from the 0.8.7 serializer, with real annotation data and no hierarchy. [v3 project](../../tests/baseline/projects/v3-same-type.dez) is an actual legacy serialization (save timestamp removed). Both resistor instances share `type=resistor` but differ in value and through-hole/SMD geometry, and the v3 project keeps their hierarchy group. The legacy file embeds one definition per type; built-in variants are regenerated from instance properties, not selected by a persisted variant identifier. These are not claims that old custom definitions with the same type can coexist.
- [v4 project](../../tests/baseline/projects/v4-named-net.dez) is written by the 0.9.0 baseline, with labels on otherwise unwired resistor pins. The probe checks the named pins merge, the other wire remains a distinct net, and reserialization keeps the v4 project and label state. This is **legacy 0.9.0 v4**, not the proposed ProtoVirtuo format.
- The probe inventories every catalogue preset and its resolved model tag, model parameters, pin count, and view mask. A model tag is inventory, not proof that every preset has been simulated. Numerical and feature coverage comes from native selftest separately; user and third-party installed libraries are excluded.

## Reproduce

1. Export the exact legacy commit into a temporary source directory (`git archive <legacy SHA> | tar -x -C <legacy-source>`), leaving the starting checkout intact. Configure both source directories with Unix Makefiles using `-DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_PREFIX_PATH=<SDL-prefix>` and build them independently.
2. For each build, run `python3 tests/baseline/link_probe.py <build-dir> <probe-path>` (`--legacy` on the legacy build). Generate projects into a **new** fixture directory with `<probe-path> --generate-projects <fixture-dir>`; the legacy probe emits v2/v3 and the starting probe emits v4. Copy v1 with `git show 7d8ad27:examples/LED_with_battery.dez`. Collect into independent empty directories with `<probe-path> <fixture-dir> <capture-dir>`; stdout contains the JSON inventory and assertions' readback.
3. Create each probe capture directory before calling the probe. From each matching source directory run [the evidence collector](../../tests/baseline/run_native.sh) via `bash <collector> <app-binary> <plan-smoke-runner> <new-output-dir>`. The collector records exact commands, stdout, stderr, exits and isolated paths. Optionally set `DE_NGSPICE_LIB` to the native shared library and `BASELINE_STRACE` to an executable strace for filesystem/X11 evidence. It does not change the calling account's `HOME`.

## Native baseline readback

On Ubuntu 24.04.5 LTS, kernel `6.18.58.1-microsoft-standard-WSL2`, both Release binaries were built with GCC 13.3, CMake 3.28, SDL 3.4.20 and SDL_ttf 3.2.2. Both sets recorded exit 0 for native selftest, strict i18n, MCP stdio, fake agent bridge, fake attach, share-link, GitHub mock, headless preflight and native GUI rendering smoke. Native selftest's numerical coverage is that of each version's existing selftest, not the full SPICE cross-check matrix.

Each binary produced four 1280×800 PNGs (breadboard, schematic, PCB, Simplified Chinese settings). Beyond the runner's PNG checks, all eight cases reported `Created renderer: software`; each corresponding application PID trace showed a successful X11 socket connection and creation of the new PNG. In those same PID traces, the successful writable `openat` calls were limited to four expected PNGs per suite, all inside their case directories. This assertion does not cover subprocesses, arbitrary filesystem syscalls, or a normal live GUI session. No interactive GUI scenario or real live bridge was run for this gate. The Host browser's headless capability was checked separately, without a ProtoVirtuo Web exercise.

Replaying both native probes with fresh isolated paths reproduced the [0.8.7](../../tests/baseline/evidence/old-probe.json) and [0.9.0](../../tests/baseline/evidence/start-probe.json) reports byte for byte. All four freshly generated template definitions match the frozen 0.8.7 goldens for both binaries. The raw local evidence remains under `/tmp/pv-baseline-t00` and the replay under `/tmp/pv-t00-replay.4fIomi`; binaries, traces and PNGs are not committed.
