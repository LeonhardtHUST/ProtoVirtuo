#!/usr/bin/env bash
# T18 benchmark entry point — builds nothing, calls no model.
#
#   PV_TEST_BINARY=/path/to/designElectronics benchmarks/protovirtuo/run.sh
#
# Runs the deterministic no-model replay against the shipped binary and exits
# non-zero on any failed task, any manifest error, non-deterministic repetitions
# or the detection of a model/network dependency. The runner records JSON and
# Markdown results under results/<run-id>/ unless T18_RESULT_DIR is set.
#
# Optional environment:
#   T18_RUN_ID      run identifier (default: UTC timestamp)
#   T18_RESULT_DIR  result directory (default: results/<run-id>)
#   T18_REPEATS     repetitions for the determinism check (default: 2)
#
# Extra arguments are forwarded to runner.py (e.g. --task P01-blink-simulate-save).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [[ -z "${PV_TEST_BINARY:-}" ]]; then
    echo "run.sh: set PV_TEST_BINARY to the designElectronics binary" >&2
    exit 2
fi
if [[ ! -f "$PV_TEST_BINARY" || ! -x "$PV_TEST_BINARY" ]]; then
    echo "run.sh: PV_TEST_BINARY is not an executable file: $PV_TEST_BINARY" >&2
    exit 2
fi

RUN_ID="${T18_RUN_ID:-run-$(date -u +%Y%m%dT%H%M%SZ)}"
OUT="${T18_RESULT_DIR:-$HERE/results/$RUN_ID}"
REPEATS="${T18_REPEATS:-2}"

exec python3 -B "$HERE/runner.py" \
    --exe "$PV_TEST_BINARY" \
    --out "$OUT" \
    --run-id "$RUN_ID" \
    --repeat "$REPEATS" \
    "$@"
