#!/usr/bin/env bash
# Read-only local inventory. Commit messages and filenames are private review inputs.
set -euo pipefail
if (( $# != 1 )); then
  echo 'usage: bash inventory.sh PREVIOUS_RELEASE_TAG_OR_COMMIT' >&2
  exit 2
fi
cd "$(git rev-parse --show-toplevel)"
base=$(git rev-parse --verify --end-of-options "$1^{commit}")
head=$(git rev-parse --verify HEAD)
if ! git merge-base --is-ancestor "$base" "$head"; then
  echo 'Baseline is not a known ancestor of HEAD. Check the release and history.' >&2
  exit 1
fi
printf 'Baseline %s\nCandidate %s\n' "$base" "$head"
git log --reverse --format='%h %s' "$base..$head"
printf '\nCommitted changes\n'
git diff --stat "$base" "$head" --
printf '\nLocal changes and untracked inputs\n'
git status --short --untracked-files=all
