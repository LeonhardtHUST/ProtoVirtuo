#!/usr/bin/env bash
# ProtoVirtuo repo-owned real-GUI interaction suite (G4/A19).
#
#   PV_TEST_BINARY=/path/to/designElectronics bash tests/gui/run.sh
#
# Optional: PV_TEST_OUT=<scratch dir>, PV_TEST_ONLY=<comma-separated scenario names>.
#
# Drives the real binary as an ordinary GUI session on a fresh Xvfb display and
# interacts with it through genuine X11 input: xdotool XTEST pointer events into
# the real window, and `import -window` (or xwd + convert) for the screenshots.
# No --screenshot/--events/in-process event injection is used.
#
# Needs bash, python3 (stdlib), Xvfb, xdotool, and import (ImageMagick) or
# xwd + convert; xdpyinfo is used as the display readiness probe. Exits 0 when
# every selected scenario passes, 1 on a failure, 2 when a scenario is BLOCKED
# (environment/capability gap).
set -u

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
python=${PYTHON:-python3}

if ! command -v "$python" >/dev/null 2>&1; then
    echo "BLOCKED tests/gui: $python not found" >&2
    exit 2
fi
if ! command -v Xvfb >/dev/null 2>&1; then
    echo "BLOCKED tests/gui: Xvfb not found (install xvfb/xauth and re-run)" >&2
    exit 2
fi
if ! command -v xdotool >/dev/null 2>&1; then
    echo "BLOCKED tests/gui: xdotool not found (XTEST input is required; install xdotool)" >&2
    exit 2
fi
if ! command -v import >/dev/null 2>&1 && ! { command -v xwd >/dev/null 2>&1 && command -v convert >/dev/null 2>&1; }; then
    echo "BLOCKED tests/gui: no X11 capture tool (install ImageMagick import, or xwd + convert)" >&2
    exit 2
fi

exec "$python" -u "$here/run.py" "$@"
