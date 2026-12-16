#!/bin/sh
set -eu
[ -e .git ] || exit 0
current=$(git config --get core.hooksPath || true)
case "$current" in
    .githooks) exit 0 ;;
    "") ;;
    *) echo "Keeping existing core.hooksPath ($current). Chain .githooks/commit-msg manually." >&2; exit 0 ;;
esac
for hook in "$(git rev-parse --git-path hooks)"/*; do
    case "$hook" in *.sample) continue ;; esac
    if [ -f "$hook" ] && [ -x "$hook" ]; then
        echo "Keeping existing hooks. Chain .githooks/commit-msg manually." >&2
        exit 0
    fi
done
git config --local core.hooksPath .githooks
