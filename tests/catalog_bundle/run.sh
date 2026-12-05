#!/usr/bin/env bash
# T11 catalog bundle regression: offline build against an existing SDL3 prefix
# (the test target itself does not link SDL), at most 2 build workers, and every
# runtime path inside one freshly created temporary root. No user data, no
# network, no GUI.
set -euo pipefail
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/pv-catalog-bundle.XXXXXX")
printf 'scratch=%s\n' "$scratch"
uname -a
mkdir -p "$scratch"/{build,results,xdg-data,xdg-config,xdg-cache,data,home}
export XDG_DATA_HOME="$scratch/xdg-data" XDG_CONFIG_HOME="$scratch/xdg-config" XDG_CACHE_HOME="$scratch/xdg-cache"
export HOME="$scratch/home"
export PV_DATA_DIR="$scratch/data"
export LC_ALL=C TMPDIR="$scratch/results"
cmake -S "$root/tests/catalog_bundle" -B "$scratch/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DPV_RESOURCE_TREE="$root" > "$scratch/configure.log" 2>&1
cmake --build "$scratch/build" --parallel 2 > "$scratch/build.log" 2>&1
(
  cd "$scratch/results"
  ctest --test-dir "$scratch/build" --output-on-failure | tee ctest.log
  grep -q '100% tests passed' ctest.log
  "$scratch/build/pv_catalog_bundle_test" "$root/docs/contracts/examples" | tee run.log
  grep -q '^PASS pv_catalog_bundle_test' run.log
)
printf 'PASS pv_catalog_bundle_test (ctest + standalone)\n'
