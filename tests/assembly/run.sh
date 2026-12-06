#!/usr/bin/env bash
# T12 checkpoint A standalone domain regression: assembly capture closure,
# support preview, boundary ports, partition equality, deterministic digest,
# structured rejection and the read-only command layer.
#
# Builds offline from the checked-out source against an existing SDL3/SDL3_ttf
# prefix, uses at most 2 build workers, and keeps every runtime path in a fresh
# temporary root (no user data, no network).
set -euo pipefail
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
: "${PV_TEST_SDL_PREFIX:?point to an existing SDL3 and SDL3_ttf installation}"
scratch=$(mktemp -d "${TMPDIR:-/tmp}/pv-assembly.XXXXXX")
printf 'scratch=%s\n' "$scratch"
uname -a
mkdir -p "$scratch"/{build,results,xdg-data,xdg-config,xdg-cache,data,history,parts,live,home}
export XDG_DATA_HOME="$scratch/xdg-data" XDG_CONFIG_HOME="$scratch/xdg-config" XDG_CACHE_HOME="$scratch/xdg-cache"
export HOME="$scratch/home"
export PV_DATA_DIR="$scratch/data" DE_HISTORY_DIR="$scratch/history" DE_PARTS_DIR="$scratch/parts" DE_LIVE_DIR="$scratch/live"
export LC_ALL=C
cmake -S "$root/tests/assembly" -B "$scratch/build" \
  -DCMAKE_PREFIX_PATH="$PV_TEST_SDL_PREFIX" -DCMAKE_BUILD_TYPE=Release \
  -DDE_SOURCE_ROOT="$root" > "$scratch/configure.log" 2>&1
cmake --build "$scratch/build" --parallel 2 > "$scratch/build.log" 2>&1
cd "$scratch/results"
"$scratch/build/pv_assembly_test" "$root" | tee run.log
grep -q '^PASS pv_assembly_test' run.log
"$scratch/build/pv_assembly_insert_test" "$root" | tee insert.log
grep -q '^PASS pv_assembly_insert_test' insert.log
