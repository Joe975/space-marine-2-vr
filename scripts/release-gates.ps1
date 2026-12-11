# Checks publish-release.ps1 runs before publishing (docs/RELEASING.md). Each returns a list of
# problems; an empty list means the gate passes.

# The pre-release hangar perf check (scripts/hangar-perf-check.ps1) must have passed on this exact
# commit: build\perf\hangar-check-<commit>.json with "pass": true and the same commit inside.
function Test-Sm2HangarPerf {
    param([Parameter(Mandatory)][string]$PerfDirectory, [Parameter(Mandatory)][string]$Commit)
    $path = Join-Path $PerfDirectory "hangar-check-$Commit.json"
    if (-not (Test-Path -LiteralPath $path)) { return @("No hangar perf check for commit $Commit. Run scripts\hangar-perf-check.ps1 on it first.") }
    try { $result = [IO.File]::ReadAllText($path) | ConvertFrom-Json } catch { return @("Hangar perf result $path is not valid JSON.") }
    if ($result.commit -ne $Commit) { return @("Hangar perf result $path names commit '$($result.commit)', not $Commit.") }
    if ($result.pass -ne $true) { return @("The hangar perf check failed on commit $Commit ($path). Find the slowdown, or change config\hangar_perf_baseline.json and say why in docs/RELEASING.md.") }
    return @()
}
