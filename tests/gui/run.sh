#!/usr/bin/env bash
# ProtoVirtuo repo-owned GUI interaction suite (G4/A19).
#
#   PV_TEST_BINARY=/path/to/designElectronics bash tests/gui/run.sh
#
# Optional: PV_TEST_OUT=<scratch dir>, PV_TEST_ONLY=<comma-separated scenario names>.
# Drives the real binary through real X11 events on a fresh Xvfb display per
# scenario; needs only bash, python3 (stdlib), Xvfb and xauth/xdpyinfo as
# provided by the host. Exits 0 when every selected scenario passes, 1 on a
# failure, 2 when a scenario is BLOCKED (environment/capability gap).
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

exec "$python" -u "$here/run.py" "$@"
