#!/usr/bin/env bash
# From the chosen source root: run_native.sh BINARY PLAN_RUNNER NEW_EVIDENCE_DIR
# Optional DE_NGSPICE_LIB must point to an isolated or system ngspice ELF library.
set -euo pipefail
bin=$(realpath "${1:?binary}")
runner=$(realpath "${2:?plan runner}")
mkdir "${3:?new output directory}"
out=$(realpath "$3")
mkdir -p "$out"/{data,config,cache,runtime,history,parts,live,pv-data}
chmod 700 "$out/runtime"
export XDG_DATA_HOME="$out/data" XDG_CONFIG_HOME="$out/config" XDG_CACHE_HOME="$out/cache" XDG_RUNTIME_DIR="$out/runtime"
export DE_HISTORY_DIR="$out/history" DE_PARTS_DIR="$out/parts" DE_LIVE_DIR="$out/live" PV_DATA_DIR="$out/pv-data"
export SDL_VIDEO_DRIVER=x11 SDL_RENDER_DRIVER=software SDL_AUDIO_DRIVER=dummy SDL_LOGGING=render=info DE_NO_LIVE=1
unset DISPLAY WAYLAND_DISPLAY XAUTHORITY SDL_VIDEODRIVER SDL_AUDIODRIVER
run() {
  local name=$1 code=0; shift
  printf '%q ' "$@" > "$out/$name.command"
  printf '\n' >> "$out/$name.command"
  timeout --kill-after=5s 180s "$@" > "$out/$name.stdout.log" 2> "$out/$name.stderr.log" || code=$?
  printf '%d\n' "$code" > "$out/$name.exit"
  printf '%s %d\n' "$name" "$code"
}
printf '%s\n' "DE_NGSPICE_LIB=${DE_NGSPICE_LIB:-}" "XDG_DATA_HOME=$XDG_DATA_HOME" \
  "XDG_CONFIG_HOME=$XDG_CONFIG_HOME" "XDG_CACHE_HOME=$XDG_CACHE_HOME" "XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR" \
  "DE_HISTORY_DIR=$DE_HISTORY_DIR" "DE_PARTS_DIR=$DE_PARTS_DIR" "DE_LIVE_DIR=$DE_LIVE_DIR" \
  'SDL_VIDEO_DRIVER=x11 SDL_RENDER_DRIVER=software SDL_AUDIO_DRIVER=dummy SDL_LOGGING=render=info DE_NO_LIVE=1' > "$out/requested-env.log"
run selftest xvfb-run -a -e "$out/selftest.xvfb.log" -s '-screen 0 1600x1000x24 -dpi 96 -nolisten tcp' "$bin" --selftest
run i18n python3 tools/i18n_check.py --strict
run mcp-smoke python3 tests/mcp_smoke_test.py "$bin"
run agent-fake python3 tests/agent_bridge_test.py "$bin"
run attach-fake python3 tests/mcp_attach_test.py "$bin"
run share-link python3 tests/share_link_test.py "$bin"
run github-mock python3 tests/github_mock_test.py "$bin"
run preflight python3 "$runner" --preflight
if [[ -n ${BASELINE_STRACE:-} ]]; then
  run gui "$BASELINE_STRACE" -ff -s 384 -e 'trace=%file,connect,bind' -o "$out/gui.trace" \
    python3 "$runner" --binary "$bin" --out "$out/gui"
else
  run gui python3 "$runner" --binary "$bin" --out "$out/gui"
fi
# This harness is an evidence collector, but still signals any actual failure.
python3 - "$out" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
raise SystemExit(any(x.read_text().strip() != '0' for x in p.glob('*.exit')))
PY
