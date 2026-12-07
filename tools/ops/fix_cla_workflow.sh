#!/usr/bin/env bash
# Diagnose (default) or propose a fix for the CLA workflow's pull_request_target
# startup_failure. Requires an authenticated `gh` with repo write access.
#
#   bash tools/ops/fix_cla_workflow.sh                # read-only diagnosis
#   bash tools/ops/fix_cla_workflow.sh --apply        # branch + PR with the fix
#
# The script never pushes to main and never force-updates anything.
set -euo pipefail
REPO="${REPO:-LeonhardtHUST/ProtoVirtuo}"
APPLY=0
[ "${1:-}" = "--apply" ] && APPLY=1

echo "== repository =="
gh api "repos/$REPO" --jq '{full_name,default_branch,has_issues,archived}'
echo
echo "== workflow state =="
gh api "repos/$REPO/actions/workflows" --jq '.workflows[] | select(.name=="CLA") | {name,path,state}'
echo
echo "== recent CLA runs =="
gh api "repos/$REPO/actions/runs?per_page=30" \
  --jq '.workflow_runs[] | select(.name=="CLA") | [.id,.event,.conclusion,.created_at]' | head -12
echo
echo "== action pin =="
gh api repos/contributor-assistant/github-action/commits/ca4a40a7d1004f18d9960b404b97e5f30a505a08 \
  --jq '.sha[0:12], .commit.message' 2>/dev/null || echo "action commit not found"
echo
echo "== actions permissions =="
gh api "repos/$REPO/actions/permissions" --jq '.' 2>/dev/null || true
gh api "repos/$REPO/actions/permissions/workflow" --jq '.' 2>/dev/null || true

if [ "$APPLY" -eq 0 ]; then
  cat <<'TXT'

Diagnosis mode only. Known facts to check:
  * `issue_comment` CLA runs succeed; every `pull_request_target` run ends in
    startup_failure at 0 s, so the failure is trigger/config-specific, not code.
  * The pinned action SHA exists. A tag (`@v2.6.1`) is easier for GitHub to
    resolve and is the first thing to try.
  * `actions: write` is unnecessary for CLA; removing it narrows the token.

Re-run with --apply to open a PR that:
  1. uses contributor-assistant/github-action@v2.6.1 (tag, not SHA),
  2. drops `actions: write`,
  3. adds `workflow_dispatch` plus a guard so the job can be started manually,
  4. keeps issue_comment/pull_request_target behaviour otherwise unchanged.
TXT
  exit 0
fi

git fetch origin
git switch -c fix/cla-pull-request-target origin/main
python3 - <<'PY'
from pathlib import Path
p = Path('.github/workflows/cla.yml')
s = p.read_text()
s = s.replace('on:\n  issue_comment:', 'on:\n  workflow_dispatch:\n  issue_comment:')
s = s.replace('  actions: write\n', '')
s = s.replace('contributor-assistant/github-action@ca4a40a7d1004f18d9960b404b97e5f30a505a08',
              'contributor-assistant/github-action@v2.6.1')
s = s.replace('''      - name: CLA Assistant
        if: (github.event.comment.body == 'recheck' || github.event.comment.body == 'I have read the CLA Document and I hereby sign the CLA') || github.event_name == 'pull_request_target' ''',
              '''      - name: CLA Assistant
        if: github.event_name != 'workflow_dispatch' && ((github.event.comment.body == 'recheck' || github.event.comment.body == 'I have read the CLA Document and I hereby sign the CLA') || github.event_name == 'pull_request_target') ''')
p.write_text(s)
PY
git add .github/workflows/cla.yml
git -c commit.gpgsign=false commit -m "ci: try a tag-pinned CLA action and a manual trigger"
git push -u origin fix/cla-pull-request-target
gh pr create --repo "$REPO" --base main --head fix/cla-pull-request-target \
  --title "ci: fix the CLA workflow's pull_request_target startup failure" \
  --body "Diagnosis: issue_comment CLA runs succeed, every pull_request_target run fails at startup (0 s). This PR uses the released tag instead of a commit SHA, drops the unnecessary actions:write token, and adds workflow_dispatch with a guard so the workflow can be started manually. No behaviour change to signing."
echo "PR opened. If the pull_request_target run still fails, the repository's Actions policy for pull_request_target is the remaining suspect."
