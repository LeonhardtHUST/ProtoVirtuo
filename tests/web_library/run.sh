#!/usr/bin/env bash
# Headless Web test entry point (T16): durable library persistence.
#
#   tests/web_library/run.sh            # unit state-machine test + real browser run
#   tests/web_library/run.sh --unit     # only the hermetic Node unit test
#   tests/web_library/run.sh --browser  # only the headless Chromium run
#
# Defaults resolve the *main* repository (works from a git worktree), so the
# shared Emscripten build directory and the evidence directory are found without
# hard-coded absolute paths:
#   PV_WEB_BUILD     build dir with designElectronics.{js,wasm,data}
#                    default: <main-repo>/.agents/build/pv-t16-web
#   PV_WEB_EVIDENCE  evidence dir (result.json, screenshots/)
#                    default: <main-repo>/.agents/evidence/protovirtuo/t16-web
#   CHROME_PATH      Chromium/Chrome executable (default: auto-detect)
#   NODE             node executable (default: node; Node 22+ for WebSocket/CDP)
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
common_dir="$(git -C "$repo" rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)"
if [ -n "$common_dir" ]; then
  main_repo="$(cd "$(dirname "$common_dir")" && pwd)"
else
  main_repo="$repo"
fi

build="${PV_WEB_BUILD:-$main_repo/.agents/build/pv-t16-web}"
evidence="${PV_WEB_EVIDENCE:-$main_repo/.agents/evidence/protovirtuo/t16-web}"
node_bin="${NODE:-node}"

mode="all"
for arg in "$@"; do
  case "$arg" in
    --unit) mode="unit" ;;
    --browser) mode="browser" ;;
    *) ;;
  esac
done

for artifact in designElectronics.js designElectronics.wasm designElectronics.data; do
  if [ ! -f "$build/$artifact" ]; then
    echo "BLOCKED missing Web artifact: $build/$artifact" >&2
    echo "  build it with: source .agents/build/emsdk/emsdk_env.sh" >&2
    echo "                 emcmake cmake -S . -B $build -DDE_VENDOR_SDL=ON -DCMAKE_BUILD_TYPE=Release" >&2
    echo "                 cmake --build $build --parallel 3" >&2
    exit 3
  fi
done

if [ "$mode" != "browser" ]; then
  echo "== unit: loader storage state machine (no browser) =="
  "$node_bin" "$here/unit/loader_store_unit.mjs"
fi

if [ "$mode" != "unit" ]; then
  echo "== headless: real page, real WASM, isolated profile/port =="
  "$node_bin" "$here/run.mjs" --build "$build" --evidence "$evidence"
fi
