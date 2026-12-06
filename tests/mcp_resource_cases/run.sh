#!/usr/bin/env bash
# T14B MCP resource/bundle/transaction regression.
#
# Black-box stdio scenarios against an already built binary: the suite starts a
# real long-lived MCP server per scenario with its own isolated XDG/HOME tree and
# its own transactional library root (PV_DATA_DIR), so it never reads or writes
# user data. It also re-runs the T14A contract oracle (unmodified and with the
# sanctioned tool-list extension) to prove the frozen twenty-three tools kept
# their names, descriptors and payload shapes.
#
# Usage:
#   tests/mcp_resource_cases/run.sh <path-to-designElectronics>
#   PV_TEST_MCP_BIN=build/designElectronics tests/mcp_resource_cases/run.sh
set -euo pipefail
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
binary="${1:-${PV_TEST_MCP_BIN:-}}"
if [ -z "$binary" ]; then
  printf 'usage: %s <path-to-designElectronics>\n' "$0" >&2
  exit 2
fi
if [ ! -x "$binary" ]; then
  printf 'not an executable: %s\n' "$binary" >&2
  exit 2
fi
printf 'binary=%s\n' "$binary"
printf 'client=%s\n' "$(python3 --version 2>&1)"
uname -a
export LC_ALL=C.UTF-8 TZ=UTC
python3 -B "$root/tests/mcp_resource_cases/cases.py" "$(cd "$(dirname "$binary")" && pwd)/$(basename "$binary")"
