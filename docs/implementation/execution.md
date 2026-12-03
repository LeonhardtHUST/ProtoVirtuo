# ProtoVirtuo execution status

## Integration boundaries

- Integration branch: `feat-protovirtuo`, started from `3acc9296232945c4ee71075cb9d441e26dd25fad`. The original `main` worktree (including the untracked user plan) is preserved.
- Exact plan SHA `33b41b0390688feb07590ef6b6b91cda4725ce13` was fetched by SHA only; no branch/tag/remote was changed. Its common ancestor with the starting HEAD is `58f52d8a0264c460671fbccbaca7b1526bfcf22f`; the plan SHA's only unique change was a README commit. The starting HEAD includes three other commits, among them 0.9.0 named nets, breadboard auto-routing and return-path analysis. Keep 0.9.0 product behavior and the additional legacy marker/version `designElectronics` v4 in migration tests.
- No release, tag push, repository rename or project-site redirect is authorized here.

## Environment and scheduling

| Check | Result | Evidence / scope |
| --- | --- | --- |
| Plan package | PASS | `sha256sum --quiet -c MANIFEST.sha256` and `python3 tools/validate_plan.py`, 176 checks / 22 tasks; optional `jsonschema` not installed. Not product acceptance. |
| WSL2 native tools | PASS (preflight only) | Ubuntu 24.04.5 LTS, kernel `6.18.58.1-microsoft-standard-WSL2`; Xvfb and xauth available; `python3 tools/gui_smoke_headless.py --preflight` exit 0. No GUI frame executed by preflight. |
| i18n | PASS | `python3 tools/i18n_check.py --strict` on initial HEAD: 1,661 keys, 617 referenced, 0 errors or warnings. |
| DSH ego browser | PASS (capability only) | `ego_doctor` returned an alive Google Chrome session with `headless=true` and an active headless override. Runtime exposes navigation, canvas coordinates, screenshots, upload/download and page-state probes. No ProtoVirtuo Web page was tested or dedicated context proved. |
| T00 baseline worker | STARTED | Native DSH managed route `openai-codex/gpt-6.2-sol/medium`; dedicated worktree. Project builds and PNG baselines are separate from preliminary checks. |
| T02, T08, T13, T14B, T15 worker dispatches | BLOCKED (Flash routing) | Explicit `dsh-opencode-go/deepseek-v4.1-flash` preflight: Host model selection absent or disabled; only the exact parent route is permitted. Provider query also returns `LLM provider "dsh-opencode-go" is not allowed for this Session`. Provider presence elsewhere would not grant Host authorization. No substitute worker was spawned. |

## Gate status

| Gate | Status | Reason |
| --- | --- | --- |
| G0 | IN PROGRESS | Root Headless rules/runner landed. Old behavior fixture, builds, GUI baselines and review pending. |
| G1 | NOT RUN | T01 must freeze against the baseline; T02 routing and actual updater evidence pending. |
| G2–G6 | NOT RUN | Product features and later independent/platform verification pending. |
