<#
.SYNOPSIS
  Diagnose or propose a fix for the CLA workflow's pull_request_target startup_failure.

.DESCRIPTION
  Runs the POSIX helper (tools/ops/fix_cla_workflow.sh) inside WSL, where `gh` and
  this repository already live. It never pushes to main and never force-updates.

.PARAMETER Apply
  Create branch fix/cla-pull-request-target, patch .github/workflows/cla.yml, push
  the branch and open a PR. Without it the script only prints diagnostics.

.PARAMETER RepoRoot
  WSL path of the checkout (default: /root/Projects/GitHub/designElectronics).

.PARAMETER Repo
  GitHub repository (default: LeonhardtHUST/ProtoVirtuo).

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File tools/ops/fix_cla_workflow.ps1
  powershell -ExecutionPolicy Bypass -File tools/ops/fix_cla_workflow.ps1 -Apply
#>
[CmdletBinding()]
param(
  [switch]$Apply,
  [string]$RepoRoot = '/root/Projects/GitHub/designElectronics',
  [string]$Repo = 'LeonhardtHUST/ProtoVirtuo'
)
$ErrorActionPreference = 'Stop'

if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) {
  throw 'wsl.exe not found: run this on the Windows host of the WSL checkout.'
}

$args = @()
if ($Apply) { $args += '--apply' }
$command = "cd '$RepoRoot' && REPO='$Repo' bash tools/ops/fix_cla_workflow.sh $($args -join ' ')"
Write-Host "wsl bash -lc `"$command`""
& wsl.exe bash -lc $command
exit $LASTEXITCODE
