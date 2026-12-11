# Pre-release hangar performance check (docs/RELEASING.md). One unattended launch of the current
# build: drive to the hangar, run the still and rotate steps of hangar-route.ps1, close, and score the
# stereo pair rate against config/hangar_perf_baseline.json (scripts/hangar_perf_check.py).
# The result is saved as build\perf\hangar-check-<commit>.json; publish-release.ps1 refuses to publish
# a commit without a passing one.
#
# Usage: hangar-perf-check.ps1 [-Extra '<launcher switches>'] [-AllowDirty]
#   Build the DLL from the commit first (scripts\build-mod.bat). Nobody needs to wear the headset, but
#   SteamVR must be running; cover the Index proximity sensor (docs/GAME_AUTOMATION.md). Takes the
#   session:game-vr lease yourself before running it (C:\Repos\AGENTS.md). About 6 minutes.
#   The render resolution is pinned (baseline file) so the result doesn't depend on the saved settings.
param([string]$Extra = '', [switch]$AllowDirty)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$python = Join-Path $root '.venv\Scripts\python.exe'
$baselinePath = Join-Path $root 'config\hangar_perf_baseline.json'
$baseline = Get-Content -Raw $baselinePath | ConvertFrom-Json
$dirty = git -C $root status --porcelain --untracked-files=no
if ($dirty -and -not $AllowDirty) { throw "Uncommitted changes: the result is recorded against a commit. Commit first, or pass -AllowDirty for an unrecorded try." }
$commit = (git -C $root rev-parse HEAD).Trim()
$stamp = 'hangar_perf_' + (Get-Date -Format 'yyyyMMdd_HHmmss')
$flags = "-RenderResolution $($baseline.render_resolution) $Extra".Trim()
& (Join-Path $PSScriptRoot 'own-queue-hangar-ab.ps1') -Order 'A' -Arms "A=$flags" -Route 'still,rotate' -Stamp $stamp
$route = Join-Path $root "build\drive\own_queue_ab_$stamp"
$out = Join-Path $root "build\perf\hangar-check-$(if ($dirty) { 'dirty-' })$commit.json"
& $python -I (Join-Path $PSScriptRoot 'hangar_perf_check.py') $route --name 1A --baseline $baselinePath --commit $commit --out $out
$code = $LASTEXITCODE
Write-Output "result: $out"
exit $code
