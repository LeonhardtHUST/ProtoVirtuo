#!/usr/bin/env bash
# Linux/WSL standalone domain test with an exact historical reader. No downloads.
set -euo pipefail
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
: "${PV_TEST_SDL_PREFIX:?point to an existing SDL3 and SDL3_ttf installation}"
scratch=$(mktemp -d "${TMPDIR:-/tmp}/pv-document-v4.XXXXXX")
printf 'scratch=%s\n' "$scratch"
uname -a
mkdir -p "$scratch"/{old,results,xdg-data,xdg-config,xdg-cache,data,history,parts,live}
export XDG_DATA_HOME="$scratch/xdg-data" XDG_CONFIG_HOME="$scratch/xdg-config" XDG_CACHE_HOME="$scratch/xdg-cache"
export PV_DATA_DIR="$scratch/data" DE_HISTORY_DIR="$scratch/history" DE_PARTS_DIR="$scratch/parts" DE_LIVE_DIR="$scratch/live"
export LC_ALL=C
old=33b41b0390688feb07590ef6b6b91cda4725ce13
git -C "$root" archive "$old" | tar -x -C "$scratch/old"
cmake -S "$root/tests/document_v4" -B "$scratch/current" -DCMAKE_PREFIX_PATH="$PV_TEST_SDL_PREFIX"
cmake --build "$scratch/current" --parallel 2
cmake -S "$root/tests/document_v4" -B "$scratch/historical" -DCMAKE_PREFIX_PATH="$PV_TEST_SDL_PREFIX" -DDE_SOURCE_ROOT="$scratch/old" -DOLD_READER=ON
cmake --build "$scratch/historical" --parallel 2
cd "$scratch/results"
"$scratch/current/pv_document_probe" substrate-schema unused
fixture="$root/tests/baseline/projects/v1-led.dez"
"$scratch/current/pv_document_probe" half-plus-fixture "$fixture"
"$scratch/current/pv_document_probe" world-boards half-native.dez > native-half.txt
"$scratch/historical/pv_document_probe" world-boards half-historical.dez > historical-half.txt
diff -u historical-half.txt native-half.txt
printf 'PASS v1 Half+ world geometry, pin IDs and buses against exact historical reader\n'
"$scratch/current/pv_document_probe" substrate-fixture "$fixture"
"$scratch/current/pv_document_probe" substrate-evidence substrate-native.dez > native-substrate.txt
"$scratch/historical/pv_document_probe" substrate-evidence "$fixture" > historical-substrate.txt
diff -u historical-substrate.txt native-substrate.txt
printf 'PASS real v1 fixture substrate geometry and layer semantics against exact historical reader\n'
"$scratch/current/pv_document_probe" test "$root/docs/contracts/examples/project.v4.json"
"$scratch/current/pv_document_probe" read same-native.dez > expected.txt
"$scratch/historical/pv_document_probe" read accepted-v3.dez > historical.txt
diff -u expected.txt historical.txt
printf 'PASS semantic reload against exact old reader %s\n' "$old"
"$scratch/current/pv_document_probe" world-boards boards-v4.dez > native-world.txt
"$scratch/historical/pv_document_probe" world-boards boards-v3.dez > historical-world.txt
diff -u historical-world.txt native-world.txt
printf 'PASS four-board world geometry, stable IDs and buses against exact historical reader\n'
set +e
"$scratch/historical/pv_document_probe" read named-v4.dez > old-v4.stdout 2> old-v4.stderr
status=$?
set -e
[[ $status == 2 && $(<old-v4.stderr) == 'Not a designElectronics file.' ]]
printf 'PASS old reader rejected new marker (exit %s)\n' "$status"
